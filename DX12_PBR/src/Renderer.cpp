// =============================================================================
// Renderer.cpp : DirectX 12 による PBR レンダラーの実装
// =============================================================================
#include "Renderer.h"
#include "Mesh.h"

// ビルド時に FXC でコンパイルされたシェーダーバイトコード (vcxproj の FxCompile 設定を参照)
#include "PbrVS.h"
#include "PbrPS.h"
#include "SkyVS.h"
#include "SkyPS.h"

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

using Microsoft::WRL::ComPtr;
using namespace DirectX;

namespace
{
    constexpr DXGI_FORMAT BackBufferFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
    constexpr DXGI_FORMAT RtvFormat        = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; // 書き込み時にガンマ補正
    constexpr DXGI_FORMAT DepthFormat      = DXGI_FORMAT_D32_FLOAT;

    constexpr uint32_t GridSize      = 7;    // 7x7 の球
    constexpr float    GridSpacing   = 2.5f;
    constexpr float    SphereRadius  = 1.0f;

    struct AlbedoPreset
    {
        const wchar_t* name;
        XMFLOAT3       color; // リニア色空間
    };

    constexpr AlbedoPreset AlbedoPresets[] =
    {
        { L"Gold",    XMFLOAT3(1.000f, 0.766f, 0.336f) },
        { L"Copper",  XMFLOAT3(0.955f, 0.638f, 0.538f) },
        { L"Silver",  XMFLOAT3(0.972f, 0.960f, 0.915f) },
        { L"Red",     XMFLOAT3(0.800f, 0.050f, 0.050f) },
        { L"Blue",    XMFLOAT3(0.050f, 0.200f, 0.800f) },
    };

    inline void ThrowIfFailed(HRESULT hr, const char* what)
    {
        if (FAILED(hr))
        {
            char buffer[256];
            sprintf_s(buffer, "%s failed (HRESULT = 0x%08X)", what, static_cast<unsigned>(hr));
            throw std::runtime_error(buffer);
        }
    }

    inline uint32_t AlignTo256(uint32_t size) { return (size + 255u) & ~255u; }

    D3D12_HEAP_PROPERTIES HeapProps(D3D12_HEAP_TYPE type)
    {
        D3D12_HEAP_PROPERTIES props = {};
        props.Type = type;
        props.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
        props.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
        props.CreationNodeMask = 1;
        props.VisibleNodeMask = 1;
        return props;
    }

    D3D12_RESOURCE_DESC BufferDesc(uint64_t size)
    {
        D3D12_RESOURCE_DESC desc = {};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        desc.Width = size;
        desc.Height = 1;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_UNKNOWN;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        return desc;
    }

    D3D12_RESOURCE_BARRIER TransitionBarrier(ID3D12Resource* resource,
                                             D3D12_RESOURCE_STATES before,
                                             D3D12_RESOURCE_STATES after)
    {
        D3D12_RESOURCE_BARRIER barrier = {};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = resource;
        barrier.Transition.StateBefore = before;
        barrier.Transition.StateAfter = after;
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        return barrier;
    }

    // アップロードヒープにバッファを作り、データをコピーする
    ComPtr<ID3D12Resource> CreateUploadBuffer(ID3D12Device* device, const void* data, uint64_t size)
    {
        ComPtr<ID3D12Resource> buffer;
        const auto heap = HeapProps(D3D12_HEAP_TYPE_UPLOAD);
        const auto desc = BufferDesc(size);
        ThrowIfFailed(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&buffer)), "CreateCommittedResource(upload)");

        void* mapped = nullptr;
        const D3D12_RANGE readRange = { 0, 0 };
        ThrowIfFailed(buffer->Map(0, &readRange, &mapped), "Map");
        std::memcpy(mapped, data, static_cast<size_t>(size));
        buffer->Unmap(0, nullptr);
        return buffer;
    }
}

// -----------------------------------------------------------------------------
// 初期化 / 終了
// -----------------------------------------------------------------------------
Renderer::~Renderer()
{
    Shutdown();
}

void Renderer::Initialize(HWND hwnd, uint32_t width, uint32_t height)
{
    m_width  = std::max(width, 1u);
    m_height = std::max(height, 1u);

    CreateDevice();
    CreateCommandObjects();
    CreateSwapChain(hwnd);
    CreateDescriptorHeaps();
    CreateRenderTargets();
    CreateDepthBuffer();
    CreateFrameResources();
    CreateRootSignature();
    CreatePipelineStates();
    CreateSphereMesh();

    m_initialized = true;
}

void Renderer::Shutdown()
{
    if (!m_initialized)
    {
        return;
    }
    WaitForGpu();
    for (auto& frame : m_frames)
    {
        if (frame.constantBuffer && frame.mappedConstants)
        {
            frame.constantBuffer->Unmap(0, nullptr);
            frame.mappedConstants = nullptr;
        }
    }
    if (m_fenceEvent)
    {
        CloseHandle(m_fenceEvent);
        m_fenceEvent = nullptr;
    }
    m_initialized = false;
}

void Renderer::CreateDevice()
{
    UINT factoryFlags = 0;

#if defined(_DEBUG)
    // デバッグレイヤーを有効化 (Graphics Tools がインストールされている場合)
    ComPtr<ID3D12Debug> debug;
    if (SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&debug))))
    {
        debug->EnableDebugLayer();
        factoryFlags |= DXGI_CREATE_FACTORY_DEBUG;
    }
#endif

    ThrowIfFailed(CreateDXGIFactory2(factoryFlags, IID_PPV_ARGS(&m_factory)), "CreateDXGIFactory2");

    // 高性能 GPU を優先してハードウェアアダプターを探す
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT i = 0;
         m_factory->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter)) != DXGI_ERROR_NOT_FOUND;
         ++i)
    {
        DXGI_ADAPTER_DESC1 desc;
        adapter->GetDesc1(&desc);
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)
        {
            continue;
        }
        if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device))))
        {
            break;
        }
    }

    // 見つからなければ WARP (ソフトウェアラスタライザ) にフォールバック
    if (!m_device)
    {
        ComPtr<IDXGIAdapter> warp;
        ThrowIfFailed(m_factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)), "EnumWarpAdapter");
        ThrowIfFailed(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&m_device)), "D3D12CreateDevice(WARP)");
    }
}

void Renderer::CreateCommandObjects()
{
    D3D12_COMMAND_QUEUE_DESC queueDesc = {};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    queueDesc.Flags = D3D12_COMMAND_QUEUE_FLAG_NONE;
    ThrowIfFailed(m_device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&m_commandQueue)), "CreateCommandQueue");

    for (auto& frame : m_frames)
    {
        ThrowIfFailed(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
            IID_PPV_ARGS(&frame.allocator)), "CreateCommandAllocator");
    }

    ThrowIfFailed(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
        m_frames[0].allocator.Get(), nullptr, IID_PPV_ARGS(&m_commandList)), "CreateCommandList");
    ThrowIfFailed(m_commandList->Close(), "CommandList::Close");

    ThrowIfFailed(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&m_fence)), "CreateFence");
    m_fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!m_fenceEvent)
    {
        ThrowIfFailed(HRESULT_FROM_WIN32(GetLastError()), "CreateEvent");
    }
}

void Renderer::CreateSwapChain(HWND hwnd)
{
    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = m_width;
    desc.Height = m_height;
    desc.Format = BackBufferFormat;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = FrameCount;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    ComPtr<IDXGISwapChain1> swapChain1;
    ThrowIfFailed(m_factory->CreateSwapChainForHwnd(m_commandQueue.Get(), hwnd, &desc,
        nullptr, nullptr, &swapChain1), "CreateSwapChainForHwnd");
    ThrowIfFailed(m_factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER), "MakeWindowAssociation");
    ThrowIfFailed(swapChain1.As(&m_swapChain), "IDXGISwapChain3");
}

void Renderer::CreateDescriptorHeaps()
{
    D3D12_DESCRIPTOR_HEAP_DESC rtvDesc = {};
    rtvDesc.NumDescriptors = FrameCount;
    rtvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    ThrowIfFailed(m_device->CreateDescriptorHeap(&rtvDesc, IID_PPV_ARGS(&m_rtvHeap)), "CreateDescriptorHeap(RTV)");
    m_rtvDescriptorSize = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    D3D12_DESCRIPTOR_HEAP_DESC dsvDesc = {};
    dsvDesc.NumDescriptors = 1;
    dsvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    ThrowIfFailed(m_device->CreateDescriptorHeap(&dsvDesc, IID_PPV_ARGS(&m_dsvHeap)), "CreateDescriptorHeap(DSV)");
}

void Renderer::CreateRenderTargets()
{
    D3D12_RENDER_TARGET_VIEW_DESC rtvDesc = {};
    rtvDesc.Format = RtvFormat;
    rtvDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;

    D3D12_CPU_DESCRIPTOR_HANDLE handle = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    for (uint32_t i = 0; i < FrameCount; ++i)
    {
        ThrowIfFailed(m_swapChain->GetBuffer(i, IID_PPV_ARGS(&m_renderTargets[i])), "GetBuffer");
        m_device->CreateRenderTargetView(m_renderTargets[i].Get(), &rtvDesc, handle);
        handle.ptr += m_rtvDescriptorSize;
    }
}

void Renderer::CreateDepthBuffer()
{
    D3D12_RESOURCE_DESC desc = {};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Width = m_width;
    desc.Height = m_height;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DepthFormat;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

    D3D12_CLEAR_VALUE clear = {};
    clear.Format = DepthFormat;
    clear.DepthStencil.Depth = 1.0f;

    const auto heap = HeapProps(D3D12_HEAP_TYPE_DEFAULT);
    ThrowIfFailed(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
        D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear, IID_PPV_ARGS(&m_depthBuffer)), "CreateCommittedResource(depth)");

    D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc = {};
    dsvDesc.Format = DepthFormat;
    dsvDesc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    m_device->CreateDepthStencilView(m_depthBuffer.Get(), &dsvDesc, Dsv());
}

void Renderer::CreateFrameResources()
{
    const uint32_t cbSize = AlignTo256(sizeof(FrameConstants));
    const auto heap = HeapProps(D3D12_HEAP_TYPE_UPLOAD);
    const auto desc = BufferDesc(cbSize);

    for (auto& frame : m_frames)
    {
        ThrowIfFailed(m_device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&frame.constantBuffer)), "CreateCommittedResource(CB)");

        // アップロードヒープは永続的にマップしたままで良い
        const D3D12_RANGE readRange = { 0, 0 };
        ThrowIfFailed(frame.constantBuffer->Map(0, &readRange,
            reinterpret_cast<void**>(&frame.mappedConstants)), "Map(CB)");
    }
}

void Renderer::CreateRootSignature()
{
    // [0] b0 : フレーム定数 (ルート CBV)
    // [1] b1 : オブジェクト定数 (ルート 32bit 定数)
    D3D12_ROOT_PARAMETER params[2] = {};

    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[0].Descriptor.ShaderRegister = 0;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[1].Constants.ShaderRegister = 1;
    params[1].Constants.Num32BitValues = sizeof(ObjectConstants) / 4;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_ROOT_SIGNATURE_DESC desc = {};
    desc.NumParameters = _countof(params);
    desc.pParameters = params;
    desc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    ComPtr<ID3DBlob> blob;
    ComPtr<ID3DBlob> error;
    const HRESULT hr = D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error);
    if (FAILED(hr) && error)
    {
        OutputDebugStringA(static_cast<const char*>(error->GetBufferPointer()));
    }
    ThrowIfFailed(hr, "D3D12SerializeRootSignature");
    ThrowIfFailed(m_device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
        IID_PPV_ARGS(&m_rootSignature)), "CreateRootSignature");
}

void Renderer::CreatePipelineStates()
{
    // --- 共通ステート ---
    D3D12_RASTERIZER_DESC raster = {};
    raster.FillMode = D3D12_FILL_MODE_SOLID;
    raster.CullMode = D3D12_CULL_MODE_BACK;
    raster.FrontCounterClockwise = FALSE;
    raster.DepthClipEnable = TRUE;

    D3D12_BLEND_DESC blend = {};
    blend.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

    D3D12_DEPTH_STENCIL_DESC depth = {};
    depth.DepthEnable = TRUE;
    depth.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ALL;
    depth.DepthFunc = D3D12_COMPARISON_FUNC_LESS;

    // --- PBR メッシュ用 PSO ---
    const D3D12_INPUT_ELEMENT_DESC inputLayout[] =
    {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, position), D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
        { "NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT, 0, offsetof(Vertex, normal),   D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0 },
    };

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso = {};
    pso.pRootSignature = m_rootSignature.Get();
    pso.VS = { g_PbrVS, sizeof(g_PbrVS) };
    pso.PS = { g_PbrPS, sizeof(g_PbrPS) };
    pso.InputLayout = { inputLayout, _countof(inputLayout) };
    pso.RasterizerState = raster;
    pso.BlendState = blend;
    pso.DepthStencilState = depth;
    pso.SampleMask = UINT_MAX;
    pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pso.NumRenderTargets = 1;
    pso.RTVFormats[0] = RtvFormat;
    pso.DSVFormat = DepthFormat;
    pso.SampleDesc.Count = 1;
    ThrowIfFailed(m_device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_pbrPso)), "CreateGraphicsPipelineState(PBR)");

    // --- 空 (背景) 用 PSO : 頂点入力なし、深度テストなし ---
    pso.VS = { g_SkyVS, sizeof(g_SkyVS) };
    pso.PS = { g_SkyPS, sizeof(g_SkyPS) };
    pso.InputLayout = { nullptr, 0 };
    pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pso.DepthStencilState.DepthEnable = FALSE;
    pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
    ThrowIfFailed(m_device->CreateGraphicsPipelineState(&pso, IID_PPV_ARGS(&m_skyPso)), "CreateGraphicsPipelineState(Sky)");
}

void Renderer::CreateSphereMesh()
{
    const MeshData mesh = CreateSphere(SphereRadius, 64, 32);

    // 静的で小さなメッシュなので、簡単のためアップロードヒープに直接置く
    const uint32_t vbSize = static_cast<uint32_t>(mesh.vertices.size() * sizeof(Vertex));
    const uint32_t ibSize = static_cast<uint32_t>(mesh.indices.size() * sizeof(uint32_t));
    m_vertexBuffer = CreateUploadBuffer(m_device.Get(), mesh.vertices.data(), vbSize);
    m_indexBuffer  = CreateUploadBuffer(m_device.Get(), mesh.indices.data(), ibSize);

    m_vbView.BufferLocation = m_vertexBuffer->GetGPUVirtualAddress();
    m_vbView.SizeInBytes = vbSize;
    m_vbView.StrideInBytes = sizeof(Vertex);

    m_ibView.BufferLocation = m_indexBuffer->GetGPUVirtualAddress();
    m_ibView.SizeInBytes = ibSize;
    m_ibView.Format = DXGI_FORMAT_R32_UINT;

    m_indexCount = static_cast<uint32_t>(mesh.indices.size());
}

// -----------------------------------------------------------------------------
// リサイズ
// -----------------------------------------------------------------------------
void Renderer::Resize(uint32_t width, uint32_t height)
{
    if (!m_initialized || width == 0 || height == 0)
    {
        return;
    }
    if (width == m_width && height == m_height)
    {
        return;
    }

    WaitForGpu();

    for (auto& rt : m_renderTargets)
    {
        rt.Reset();
    }
    m_depthBuffer.Reset();

    m_width = width;
    m_height = height;

    ThrowIfFailed(m_swapChain->ResizeBuffers(FrameCount, m_width, m_height, BackBufferFormat, 0), "ResizeBuffers");
    CreateRenderTargets();
    CreateDepthBuffer();
}

// -----------------------------------------------------------------------------
// 更新
// -----------------------------------------------------------------------------
void Renderer::Update(float deltaSeconds)
{
    if (m_animateLights)
    {
        m_lightTime += deltaSeconds;
    }
    if (!m_dragging)
    {
        m_cameraYaw += deltaSeconds * 0.05f; // ゆっくり自動回転
    }
}

void Renderer::UpdateFrameConstants(FrameResource& frame)
{
    // --- カメラ (原点を注視するオービットカメラ) ---
    const float cp = std::cos(m_cameraPitch);
    const XMVECTOR eye = XMVectorSet(
        m_cameraDistance * cp * std::sin(m_cameraYaw),
        m_cameraDistance * std::sin(m_cameraPitch),
        -m_cameraDistance * cp * std::cos(m_cameraYaw),
        1.0f);
    const XMVECTOR target = XMVectorZero();
    const XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);

    const float aspect = static_cast<float>(m_width) / static_cast<float>(m_height);
    const XMMATRIX view = XMMatrixLookAtLH(eye, target, up);
    const XMMATRIX proj = XMMatrixPerspectiveFovLH(XMConvertToRadians(45.0f), aspect, 0.1f, 200.0f);
    const XMMATRIX viewProj = view * proj;
    const XMMATRIX invViewProj = XMMatrixInverse(nullptr, viewProj);

    FrameConstants& fc = m_frameConstants;
    fc = {};
    // HLSL は既定で列優先なので転置して格納する
    XMStoreFloat4x4(&fc.viewProj, XMMatrixTranspose(viewProj));
    XMStoreFloat4x4(&fc.invViewProj, XMMatrixTranspose(invViewProj));
    XMStoreFloat3(&fc.cameraPos, eye);
    fc.exposure = m_exposure;

    // --- 平行光源 (太陽) ---
    XMStoreFloat3(&fc.sunDirection, XMVector3Normalize(XMVectorSet(0.7f, -0.5f, 0.35f, 0.0f)));
    fc.sunColor = XMFLOAT3(1.8f, 1.7f, 1.55f);
    fc.ambientIntensity = 0.3f;

    // --- 点光源 : 球の手前を周回する 4 色のライト ---
    static const XMFLOAT3 lightColors[MaxPointLights] =
    {
        XMFLOAT3(1.0f, 0.35f, 0.25f),
        XMFLOAT3(0.30f, 0.60f, 1.0f),
        XMFLOAT3(0.40f, 1.0f, 0.45f),
        XMFLOAT3(1.0f, 0.90f, 0.60f),
    };
    const float lightIntensity = 120.0f;

    fc.pointLightCount = MaxPointLights;
    for (uint32_t i = 0; i < MaxPointLights; ++i)
    {
        const float phase = m_lightTime * 0.7f + XM_2PI * static_cast<float>(i) / MaxPointLights;
        fc.pointLightPos[i] = XMFLOAT4(
            std::cos(phase) * 7.0f,
            std::sin(phase * 1.3f) * 5.0f,
            -5.0f + std::sin(phase) * 2.0f,
            1.0f);
        fc.pointLightColor[i] = XMFLOAT4(
            lightColors[i].x * lightIntensity,
            lightColors[i].y * lightIntensity,
            lightColors[i].z * lightIntensity,
            0.0f);
    }

    std::memcpy(frame.mappedConstants, &fc, sizeof(fc));
}

// -----------------------------------------------------------------------------
// 描画
// -----------------------------------------------------------------------------
void Renderer::Render()
{
    if (!m_initialized)
    {
        return;
    }

    FrameResource& frame = m_frames[m_frameIndex];

    // このフレームリソースを前回使ったコマンドの完了を待つ
    if (m_fence->GetCompletedValue() < frame.fenceValue)
    {
        ThrowIfFailed(m_fence->SetEventOnCompletion(frame.fenceValue, m_fenceEvent), "SetEventOnCompletion");
        WaitForSingleObject(m_fenceEvent, INFINITE);
    }

    UpdateFrameConstants(frame);

    ThrowIfFailed(frame.allocator->Reset(), "CommandAllocator::Reset");
    ThrowIfFailed(m_commandList->Reset(frame.allocator.Get(), m_skyPso.Get()), "CommandList::Reset");

    const uint32_t backBufferIndex = m_swapChain->GetCurrentBackBufferIndex();
    ID3D12Resource* backBuffer = m_renderTargets[backBufferIndex].Get();

    auto toRenderTarget = TransitionBarrier(backBuffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    m_commandList->ResourceBarrier(1, &toRenderTarget);

    const D3D12_VIEWPORT viewport = { 0.0f, 0.0f, static_cast<float>(m_width), static_cast<float>(m_height), 0.0f, 1.0f };
    const D3D12_RECT scissor = { 0, 0, static_cast<LONG>(m_width), static_cast<LONG>(m_height) };
    m_commandList->RSSetViewports(1, &viewport);
    m_commandList->RSSetScissorRects(1, &scissor);

    const D3D12_CPU_DESCRIPTOR_HANDLE rtv = CurrentRtv();
    const D3D12_CPU_DESCRIPTOR_HANDLE dsv = Dsv();
    m_commandList->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
    m_commandList->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);

    m_commandList->SetGraphicsRootSignature(m_rootSignature.Get());
    m_commandList->SetGraphicsRootConstantBufferView(0, frame.constantBuffer->GetGPUVirtualAddress());

    // --- 1. 背景の空 (画面全体を覆うので RT のクリアは不要) ---
    m_commandList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_commandList->DrawInstanced(3, 1, 0, 0);

    // --- 2. PBR の球 ---
    m_commandList->SetPipelineState(m_pbrPso.Get());
    m_commandList->IASetVertexBuffers(0, 1, &m_vbView);
    m_commandList->IASetIndexBuffer(&m_ibView);

    const XMFLOAT3 albedo = AlbedoPresets[m_albedoPreset].color;
    const float half = (GridSize - 1) * 0.5f;

    // 横方向 (列) : ラフネス 0 → 1, 縦方向 (行) : メタリック 0 (下) → 1 (上)
    for (uint32_t row = 0; row < GridSize; ++row)
    {
        for (uint32_t col = 0; col < GridSize; ++col)
        {
            ObjectConstants oc = {};
            const XMMATRIX world = XMMatrixTranslation(
                (static_cast<float>(col) - half) * GridSpacing,
                (static_cast<float>(row) - half) * GridSpacing,
                0.0f);
            XMStoreFloat4x4(&oc.world, XMMatrixTranspose(world));
            oc.albedo = albedo;
            oc.metallic = static_cast<float>(row) / (GridSize - 1);
            oc.roughness = static_cast<float>(col) / (GridSize - 1);
            oc.ao = 1.0f;
            oc.emissive = 0.0f;

            m_commandList->SetGraphicsRoot32BitConstants(1, sizeof(oc) / 4, &oc, 0);
            m_commandList->DrawIndexedInstanced(m_indexCount, 1, 0, 0, 0);
        }
    }

    // --- 3. 点光源の位置を示す小さな発光球 ---
    //   (アップロードヒープは書き込み結合メモリなので、CPU 側のコピーから読む)
    const FrameConstants* fc = &m_frameConstants;
    for (uint32_t i = 0; i < fc->pointLightCount; ++i)
    {
        ObjectConstants oc = {};
        const XMFLOAT4& p = fc->pointLightPos[i];
        const XMMATRIX world = XMMatrixScaling(0.15f, 0.15f, 0.15f) * XMMatrixTranslation(p.x, p.y, p.z);
        XMStoreFloat4x4(&oc.world, XMMatrixTranspose(world));
        const XMFLOAT4& c = fc->pointLightColor[i];
        const float maxC = std::max({ c.x, c.y, c.z });
        oc.albedo = XMFLOAT3(c.x / maxC, c.y / maxC, c.z / maxC);
        oc.emissive = 1.5f;

        m_commandList->SetGraphicsRoot32BitConstants(1, sizeof(oc) / 4, &oc, 0);
        m_commandList->DrawIndexedInstanced(m_indexCount, 1, 0, 0, 0);
    }

    auto toPresent = TransitionBarrier(backBuffer, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    m_commandList->ResourceBarrier(1, &toPresent);

    ThrowIfFailed(m_commandList->Close(), "CommandList::Close");
    ID3D12CommandList* lists[] = { m_commandList.Get() };
    m_commandQueue->ExecuteCommandLists(_countof(lists), lists);

    ThrowIfFailed(m_swapChain->Present(1, 0), "Present"); // VSync 有効

    MoveToNextFrame();
}

void Renderer::MoveToNextFrame()
{
    FrameResource& frame = m_frames[m_frameIndex];
    frame.fenceValue = m_nextFenceValue++;
    ThrowIfFailed(m_commandQueue->Signal(m_fence.Get(), frame.fenceValue), "Signal");
    m_frameIndex = (m_frameIndex + 1) % FrameCount;
}

void Renderer::WaitForGpu()
{
    if (!m_commandQueue || !m_fence)
    {
        return;
    }
    const uint64_t value = m_nextFenceValue++;
    if (FAILED(m_commandQueue->Signal(m_fence.Get(), value)))
    {
        return;
    }
    if (m_fence->GetCompletedValue() < value)
    {
        m_fence->SetEventOnCompletion(value, m_fenceEvent);
        WaitForSingleObject(m_fenceEvent, INFINITE);
    }
}

D3D12_CPU_DESCRIPTOR_HANDLE Renderer::CurrentRtv() const
{
    D3D12_CPU_DESCRIPTOR_HANDLE handle = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    handle.ptr += static_cast<SIZE_T>(m_swapChain->GetCurrentBackBufferIndex()) * m_rtvDescriptorSize;
    return handle;
}

D3D12_CPU_DESCRIPTOR_HANDLE Renderer::Dsv() const
{
    return m_dsvHeap->GetCPUDescriptorHandleForHeapStart();
}

// -----------------------------------------------------------------------------
// 入力
// -----------------------------------------------------------------------------
void Renderer::OnMouseDown(int x, int y)
{
    m_dragging = true;
    m_lastMouseX = x;
    m_lastMouseY = y;
}

void Renderer::OnMouseUp()
{
    m_dragging = false;
}

void Renderer::OnMouseMove(int x, int y)
{
    if (!m_dragging)
    {
        return;
    }
    const int dx = x - m_lastMouseX;
    const int dy = y - m_lastMouseY;
    m_lastMouseX = x;
    m_lastMouseY = y;

    m_cameraYaw   -= static_cast<float>(dx) * 0.005f;
    m_cameraPitch += static_cast<float>(dy) * 0.005f;
    m_cameraPitch  = std::clamp(m_cameraPitch, -1.4f, 1.4f);
}

void Renderer::OnMouseWheel(int delta)
{
    m_cameraDistance *= (delta > 0) ? 0.9f : 1.1f;
    m_cameraDistance = std::clamp(m_cameraDistance, 6.0f, 80.0f);
}

void Renderer::NextAlbedoPreset()
{
    m_albedoPreset = (m_albedoPreset + 1) % _countof(AlbedoPresets);
}

void Renderer::AdjustExposure(float factor)
{
    m_exposure = std::clamp(m_exposure * factor, 0.05f, 20.0f);
}

const wchar_t* Renderer::GetAlbedoPresetName() const
{
    return AlbedoPresets[m_albedoPreset].name;
}
