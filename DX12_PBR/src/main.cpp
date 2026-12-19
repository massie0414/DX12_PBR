// =============================================================================
// main.cpp : ウィンドウ作成とメッセージループ
// =============================================================================
#include "Renderer.h"

#include <windowsx.h>
#include <chrono>
#include <cstdio>
#include <exception>
#include <string>

namespace
{
    constexpr wchar_t WindowClassName[] = L"DX12PbrWindowClass";
    constexpr wchar_t WindowTitle[]     = L"DirectX 12 PBR";

    Renderer* g_renderer = nullptr;

    void UpdateWindowTitle(HWND hwnd, double fps)
    {
        wchar_t title[256];
        swprintf_s(title, L"%s  |  %.0f FPS  |  Albedo: %s  |  Exposure: %.2f  |  "
                          L"[Drag] Orbit  [Wheel] Zoom  [Space] Lights  [C] Color  [+/-] Exposure",
                   WindowTitle, fps, g_renderer->GetAlbedoPresetName(), g_renderer->GetExposure());
        SetWindowTextW(hwnd, title);
    }

    LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
    {
        switch (msg)
        {
        case WM_SIZE:
            if (g_renderer && wParam != SIZE_MINIMIZED)
            {
                g_renderer->Resize(LOWORD(lParam), HIWORD(lParam));
            }
            return 0;

        case WM_LBUTTONDOWN:
            if (g_renderer)
            {
                SetCapture(hwnd);
                g_renderer->OnMouseDown(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            }
            return 0;

        case WM_LBUTTONUP:
            if (g_renderer)
            {
                ReleaseCapture();
                g_renderer->OnMouseUp();
            }
            return 0;

        case WM_MOUSEMOVE:
            if (g_renderer)
            {
                g_renderer->OnMouseMove(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
            }
            return 0;

        case WM_MOUSEWHEEL:
            if (g_renderer)
            {
                g_renderer->OnMouseWheel(GET_WHEEL_DELTA_WPARAM(wParam));
            }
            return 0;

        case WM_KEYDOWN:
            if (!g_renderer)
            {
                break;
            }
            switch (wParam)
            {
            case VK_ESCAPE:   DestroyWindow(hwnd); break;
            case VK_SPACE:    g_renderer->ToggleLightAnimation(); break;
            case 'C':         g_renderer->NextAlbedoPreset(); break;
            case VK_OEM_PLUS:
            case VK_ADD:      g_renderer->AdjustExposure(1.1f); break;
            case VK_OEM_MINUS:
            case VK_SUBTRACT: g_renderer->AdjustExposure(1.0f / 1.1f); break;
            default: break;
            }
            return 0;

        case WM_GETMINMAXINFO:
        {
            auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
            info->ptMinTrackSize.x = 320;
            info->ptMinTrackSize.y = 240;
            return 0;
        }

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;

        default:
            break;
        }
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

int WINAPI wWinMain(_In_ HINSTANCE hInstance, _In_opt_ HINSTANCE, _In_ LPWSTR, _In_ int nCmdShow)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.lpszClassName = WindowClassName;
    RegisterClassExW(&wc);

    const UINT dpi = GetDpiForSystem();
    RECT rect = { 0, 0, MulDiv(1280, dpi, 96), MulDiv(720, dpi, 96) };
    AdjustWindowRectExForDpi(&rect, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);

    HWND hwnd = CreateWindowExW(0, WindowClassName, WindowTitle, WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top,
        nullptr, nullptr, hInstance, nullptr);
    if (!hwnd)
    {
        return 1;
    }

    Renderer renderer;
    try
    {
        RECT client;
        GetClientRect(hwnd, &client);
        renderer.Initialize(hwnd, static_cast<uint32_t>(client.right - client.left),
                                  static_cast<uint32_t>(client.bottom - client.top));
        g_renderer = &renderer;

        ShowWindow(hwnd, nCmdShow);

        using Clock = std::chrono::steady_clock;
        auto previous = Clock::now();
        auto fpsTimer = previous;
        uint32_t frameCounter = 0;

        MSG msg = {};
        while (msg.message != WM_QUIT)
        {
            if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                continue;
            }

            if (IsIconic(hwnd))
            {
                WaitMessage(); // 最小化中は描画しない
                previous = Clock::now();
                continue;
            }

            const auto now = Clock::now();
            const float dt = std::chrono::duration<float>(now - previous).count();
            previous = now;

            renderer.Update(dt);
            renderer.Render();

            ++frameCounter;
            const double elapsed = std::chrono::duration<double>(now - fpsTimer).count();
            if (elapsed >= 0.5)
            {
                UpdateWindowTitle(hwnd, frameCounter / elapsed);
                frameCounter = 0;
                fpsTimer = now;
            }
        }

        g_renderer = nullptr;
        renderer.Shutdown();
        return static_cast<int>(msg.wParam);
    }
    catch (const std::exception& e)
    {
        g_renderer = nullptr;
        const std::string what = e.what();
        const std::wstring message(what.begin(), what.end());
        MessageBoxW(hwnd, message.c_str(), L"DirectX 12 PBR - Error", MB_OK | MB_ICONERROR);
        return 1;
    }
}
