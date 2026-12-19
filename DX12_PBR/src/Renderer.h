// =============================================================================
// Renderer.h : DirectX 12 による PBR レンダラー
// =============================================================================
#pragma once

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>
#include <DirectXMath.h>

#include <array>
#include <cstdint>
#include <vector>

class Renderer
{
public:
    static constexpr uint32_t FrameCount     = 2; // ダブルバッファリング
    static constexpr uint32_t MaxPointLights = 4;

    Renderer() = default;
    ~Renderer();

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;

    void Initialize(HWND hwnd, uint32_t width, uint32_t height);
    void Shutdown();
    void Resize(uint32_t width, uint32_t height);
    void Update(float deltaSeconds);
    void Render();

    // 入力
    void OnMouseDown(int x, int y);
    void OnMouseUp();
    void OnMouseMove(int x, int y);
    void OnMouseWheel(int delta);
    void ToggleLightAnimation() { m_animateLights = !m_animateLights; }
    void NextAlbedoPreset();
    void AdjustExposure(float factor);

    const wchar_t* GetAlbedoPresetName() const;
    float GetExposure() const { return m_exposure; }

private:
    // GPU に送る定数 (Common.hlsli の FrameConstants と同じレイアウト)
    struct FrameConstants
    {
        DirectX::XMFLOAT4X4 viewProj;
        DirectX::XMFLOAT4X4 invViewProj;
        DirectX::XMFLOAT3   cameraPos;
        float               exposure;
        DirectX::XMFLOAT3   sunDirection;
        float               ambientIntensity;
        DirectX::XMFLOAT3   sunColor;
        uint32_t            pointLightCount;
        DirectX::XMFLOAT4   pointLightPos[MaxPointLights];
        DirectX::XMFLOAT4   pointLightColor[MaxPointLights];
    };

    // ルート定数 (Common.hlsli の ObjectConstants と同じレイアウト)
    struct ObjectConstants
    {
        DirectX::XMFLOAT4X4 world;
        DirectX::XMFLOAT3   albedo;
        float               metallic;
        float               roughness;
        float               ao;
        float               emissive;
        float               padding;
    };
    static_assert(sizeof(ObjectConstants) % 4 == 0, "root constants must be 32-bit aligned");

    struct FrameResource
    {
        Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator;
        Microsoft::WRL::ComPtr<ID3D12Resource>         constantBuffer;
        uint8_t*                                       mappedConstants = nullptr;
        uint64_t                                       fenceValue = 0;
    };

    void CreateDevice();
    void CreateCommandObjects();
    void CreateSwapChain(HWND hwnd);
    void CreateDescriptorHeaps();
    void CreateRenderTargets();
    void CreateDepthBuffer();
    void CreateFrameResources();
    void CreateRootSignature();
    void CreatePipelineStates();
    void CreateSphereMesh();

    void UpdateFrameConstants(FrameResource& frame);
    void WaitForGpu();
    void MoveToNextFrame();

    D3D12_CPU_DESCRIPTOR_HANDLE CurrentRtv() const;
    D3D12_CPU_DESCRIPTOR_HANDLE Dsv() const;

    // --- D3D12 オブジェクト ---
    Microsoft::WRL::ComPtr<IDXGIFactory6>              m_factory;
    Microsoft::WRL::ComPtr<ID3D12Device>               m_device;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue>         m_commandQueue;
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList>  m_commandList;
    Microsoft::WRL::ComPtr<IDXGISwapChain3>            m_swapChain;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>       m_rtvHeap;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>       m_dsvHeap;
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, FrameCount> m_renderTargets;
    Microsoft::WRL::ComPtr<ID3D12Resource>             m_depthBuffer;
    Microsoft::WRL::ComPtr<ID3D12RootSignature>        m_rootSignature;
    Microsoft::WRL::ComPtr<ID3D12PipelineState>        m_pbrPso;
    Microsoft::WRL::ComPtr<ID3D12PipelineState>        m_skyPso;

    Microsoft::WRL::ComPtr<ID3D12Resource>             m_vertexBuffer;
    Microsoft::WRL::ComPtr<ID3D12Resource>             m_indexBuffer;
    D3D12_VERTEX_BUFFER_VIEW                           m_vbView = {};
    D3D12_INDEX_BUFFER_VIEW                            m_ibView = {};
    uint32_t                                           m_indexCount = 0;

    std::array<FrameResource, FrameCount>              m_frames;
    uint32_t                                           m_frameIndex = 0;
    Microsoft::WRL::ComPtr<ID3D12Fence>                m_fence;
    uint64_t                                           m_nextFenceValue = 1;
    HANDLE                                             m_fenceEvent = nullptr;

    uint32_t m_rtvDescriptorSize = 0;
    uint32_t m_width = 0;
    uint32_t m_height = 0;
    bool     m_initialized = false;

    // --- シーン状態 ---
    FrameConstants m_frameConstants = {};
    float m_cameraYaw      = 0.0f;
    float m_cameraPitch    = 0.15f;
    float m_cameraDistance = 24.0f;
    bool  m_dragging       = false;
    int   m_lastMouseX     = 0;
    int   m_lastMouseY     = 0;

    bool  m_animateLights  = true;
    float m_lightTime      = 0.0f;
    float m_exposure       = 1.0f;
    uint32_t m_albedoPreset = 0;
};
