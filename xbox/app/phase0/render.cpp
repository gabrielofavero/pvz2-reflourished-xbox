/* Rendering for Phase 0: D3D11 to the CoreWindow's swapchain, plus a Direct2D
 * text overlay. The overlay is best-effort on purpose: the authoritative answer
 * is phase0-report.json, so a console that refuses D2D (or the font) still
 * produces a result.
 *
 * SPDX-License-Identifier: MIT
 */
#include "phase0.h"

#include <d3d11.h>
#include <dxgi1_2.h>
#include <d2d1.h>
#include <d2d1helper.h>
#include <dwrite.h>
#include <wrl.h>
#include <wrl/client.h>

#include <stdio.h>
#include <string.h>
#include <string>

using Microsoft::WRL::ComPtr;

namespace {

ComPtr<ID3D11Device> g_device;
ComPtr<ID3D11DeviceContext> g_context;
ComPtr<IDXGISwapChain1> g_swapchain;
ComPtr<ID3D11RenderTargetView> g_rtv;

ComPtr<ID2D1Factory> g_d2d;
ComPtr<ID2D1RenderTarget> g_d2d_target;
ComPtr<IDWriteFactory> g_dwrite;
ComPtr<IDWriteTextFormat> g_text;
ComPtr<IDWriteTextFormat> g_text_small;

/* Direct2D and DirectWrite are optional and loaded by hand: delayimp.lib is a
 * desktop-only library, and this package links the Store CRT. A console without
 * them still starts and reports; only the overlay is lost. */
bool init_d2d_factories()
{
    HMODULE d2d = LoadLibraryExW(L"d2d1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!d2d) d2d = LoadLibraryW(L"d2d1.dll");
    HMODULE dwrite = LoadLibraryExW(L"DWrite.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dwrite) dwrite = LoadLibraryW(L"DWrite.dll");
    if (!d2d || !dwrite) {
        phase0_log("d2d: module open failed (d2d=%lu dwrite=%lu)",
                   d2d ? 0UL : GetLastError(), dwrite ? 0UL : GetLastError());
    }
    typedef HRESULT(WINAPI * d2d_create_fn)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS *, void **);
    typedef HRESULT(WINAPI * dwrite_create_fn)(DWRITE_FACTORY_TYPE, REFIID, IUnknown **);

    d2d_create_fn create2d = d2d ? (d2d_create_fn)(void *)GetProcAddress(d2d, "D2D1CreateFactory") : nullptr;
    dwrite_create_fn create_dw = dwrite ? (dwrite_create_fn)(void *)GetProcAddress(dwrite, "DWriteCreateFactory") : nullptr;
    if (!create2d || !create_dw) {
        phase0_log("d2d: d2d1.dll or DWrite.dll not available");
        return false;
    }
    if (FAILED(create2d(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr,
                        (void **)g_d2d.GetAddressOf())))
        return false;
    if (FAILED(create_dw(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                         (IUnknown **)g_dwrite.GetAddressOf())))
        return false;

    g_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 28.0f,
                               L"en-us", g_text.GetAddressOf());
    g_dwrite->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                               DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 20.0f,
                               L"en-us", g_text_small.GetAddressOf());
    return true;
}

int g_width = 0;
int g_height = 0;

void make_d2d_target()
{
    g_d2d_target.Reset();
    if (!g_d2d || !g_swapchain) return;

    ComPtr<IDXGISurface> surface;
    if (FAILED(g_swapchain->GetBuffer(0, IID_PPV_ARGS(&surface)))) return;

    D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        0.0f, 0.0f, D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);

    if (FAILED(g_d2d->CreateDxgiSurfaceRenderTarget(surface.Get(), &props, g_d2d_target.GetAddressOf())))
        return;

    g_d2d_target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
}

bool make_rtv()
{
    g_rtv.Reset();
    if (!g_device || !g_swapchain) return false;

    ComPtr<ID3D11Texture2D> buffer;
    if (FAILED(g_swapchain->GetBuffer(0, IID_PPV_ARGS(&buffer)))) return false;

    D3D11_TEXTURE2D_DESC desc = {};
    buffer->GetDesc(&desc);
    g_width = (int)desc.Width;
    g_height = (int)desc.Height;

    return SUCCEEDED(g_device->CreateRenderTargetView(buffer.Get(), nullptr, g_rtv.GetAddressOf()));
}

std::wstring widen(const char *utf8)
{
    if (!utf8 || !*utf8) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    if (n <= 1) return std::wstring();
    std::wstring out((size_t)n - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, &out[0], n);
    return out;
}

} /* namespace */

int phase0_render_create(void *core_window, phase0_metrics *m)
{
    D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0, D3D_FEATURE_LEVEL_9_3,
    };
    D3D_FEATURE_LEVEL chosen = (D3D_FEATURE_LEVEL)0;

    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        levels, _countof(levels), D3D11_SDK_VERSION,
        g_device.GetAddressOf(), &chosen, g_context.GetAddressOf());
    if (FAILED(hr)) {
        phase0_log("d3d11: D3D11CreateDevice failed hr=0x%08lx", (unsigned long)hr);
        return 0;
    }
    m->device_ok = 1;
    m->feature_level = (int)chosen;
    phase0_log("d3d11: device created, feature level 0x%x", (unsigned)chosen);

    ComPtr<IDXGIDevice> dxgi_device;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    if (FAILED(g_device.As(&dxgi_device)) ||
        FAILED(dxgi_device->GetAdapter(adapter.GetAddressOf())) ||
        FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) {
        phase0_log("dxgi: cannot reach IDXGIFactory2");
        return 1;   /* device answers questions 2-4 even without a swapchain */
    }

    ComPtr<IDXGIAdapter2> adapter2;
    if (SUCCEEDED(adapter.As(&adapter2))) {
        DXGI_ADAPTER_DESC2 desc = {};
        if (SUCCEEDED(adapter2->GetDesc2(&desc)))
            phase0_log("dxgi: adapter \"%ls\" vendor=0x%04x device=0x%04x",
                       desc.Description, desc.VendorId, desc.DeviceId);
    }

    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.Scaling = DXGI_SCALING_ASPECT_RATIO_STRETCH;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    hr = factory->CreateSwapChainForCoreWindow(
        g_device.Get(), reinterpret_cast<IUnknown *>(core_window), &desc, nullptr,
        g_swapchain.GetAddressOf());
    if (FAILED(hr)) {
        phase0_log("dxgi: CreateSwapChainForCoreWindow failed hr=0x%08lx", (unsigned long)hr);
        return 1;
    }
    m->swapchain_ok = 1;

    if (!make_rtv()) {
        phase0_log("dxgi: no render target view");
        return 1;
    }
    m->width = g_width;
    m->height = g_height;
    phase0_log("dxgi: swapchain %dx%d, 2 buffers, FLIP_SEQUENTIAL", g_width, g_height);

    if (init_d2d_factories()) {
        make_d2d_target();
        m->d2d_ok = g_d2d_target ? 1 : 0;
        phase0_log("d2d: overlay %s", m->d2d_ok ? "ready" : "unavailable");
    } else {
        phase0_log("d2d: overlay unavailable");
    }
    return 1;
}

/* The full-trust path: same device, a swapchain for a plain Win32 window. */
int phase0_render_create_hwnd(void *hwnd, phase0_metrics *m)
{
    D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0, D3D_FEATURE_LEVEL_9_3,
    };
    D3D_FEATURE_LEVEL chosen = (D3D_FEATURE_LEVEL)0;

    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        levels, _countof(levels), D3D11_SDK_VERSION,
        g_device.GetAddressOf(), &chosen, g_context.GetAddressOf());
    if (FAILED(hr)) {
        phase0_log("d3d11(hwnd): D3D11CreateDevice failed hr=0x%08lx", (unsigned long)hr);
        return 0;
    }
    m->device_ok = 1;
    m->feature_level = (int)chosen;
    phase0_log("d3d11(hwnd): device created, feature level 0x%x", (unsigned)chosen);

    ComPtr<IDXGIDevice> dxgi_device;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    if (FAILED(g_device.As(&dxgi_device)) ||
        FAILED(dxgi_device->GetAdapter(adapter.GetAddressOf())) ||
        FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) {
        phase0_log("dxgi(hwnd): cannot reach IDXGIFactory2");
        return 1;
    }

    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = 0;
    desc.Height = 0;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

    hr = factory->CreateSwapChainForHwnd(g_device.Get(), (HWND)hwnd, &desc, nullptr, nullptr,
                                        g_swapchain.GetAddressOf());
    if (FAILED(hr)) {
        phase0_log("dxgi(hwnd): CreateSwapChainForHwnd failed hr=0x%08lx", (unsigned long)hr);
        return 1;
    }
    m->swapchain_ok = 1;
    if (!make_rtv()) {
        phase0_log("dxgi(hwnd): no render target view");
        return 1;
    }
    m->width = g_width;
    m->height = g_height;
    phase0_log("dxgi(hwnd): swapchain %dx%d", g_width, g_height);

    if (init_d2d_factories()) {
        make_d2d_target();
        m->d2d_ok = g_d2d_target ? 1 : 0;
        phase0_log("d2d: overlay %s", m->d2d_ok ? "ready" : "unavailable");
    }
    return 1;
}

void phase0_render_resize(int w, int h)
{
    if (!g_swapchain) return;
    g_rtv.Reset();
    g_d2d_target.Reset();
    HRESULT hr = g_swapchain->ResizeBuffers(0, (UINT)w, (UINT)h, DXGI_FORMAT_UNKNOWN, 0);
    if (FAILED(hr)) {
        phase0_log("dxgi: ResizeBuffers(%d,%d) failed hr=0x%08lx", w, h, (unsigned long)hr);
        return;
    }
    make_rtv();
    make_d2d_target();
}

void phase0_render_frame(float seconds, const phase0_metrics *m, const char *footer)
{
    if (g_context && g_rtv) {
        /* A colour that moves, so a screenshot proves frames are new. */
        float t = 0.5f + 0.5f * sinf(seconds * 0.9f);
        const float color[4] = {0.03f + 0.03f * t, 0.07f + 0.05f * t, 0.25f + 0.15f * t, 1.0f};
        g_context->ClearRenderTargetView(g_rtv.Get(), color);
    }

    if (!g_d2d_target) return;

    char lines[1400];
    snprintf(lines, sizeof lines,
             "PvZ2 Reflourished - Phase 0 - %ls  (family %ls)\n"
             "1 packaged dll : %s  value=%d  build=\"%s\"\n"
             "2 memory       : usage %llu MB / limit %llu MB   ceiling %llu MB%s\n"
             "3 present      : FL 0x%x  %dx%d  d2d %s\n"
             "                 vsync %.1f fps   free %.1f fps   p50 %.2f ms   p99 %.2f ms\n"
             "4 input        : pad %s  buttons 0x%04x  samples %d\n"
             "%s",
             m->app_version[0] ? m->app_version : L"?",
             m->family[0] ? m->family : L"-",
             m->dll_called ? "PASS" : (m->dll_loaded ? "LOADED/FAIL" : "FAIL"),
             m->dll_value, m->dll_build,
             m->mem_usage / (1024 * 1024), m->mem_limit / (1024 * 1024),
             m->mem_ceiling / (1024 * 1024),
             m->mem_ceiling_complete ? "" : " (not run yet)",
             (unsigned)m->feature_level, m->width, m->height, m->d2d_ok ? "ok" : "no",
             m->fps_vsync, m->fps_free, m->ms_p50, m->ms_p99,
             m->pad_connected ? "yes" : "no", m->pad_buttons, m->pad_samples,
             footer ? footer : "");

    std::wstring text = widen(lines);

    g_d2d_target->BeginDraw();
    D2D1_SIZE_F size = g_d2d_target->GetSize();
    D2D1_RECT_F panel = D2D1::RectF(24.0f, 24.0f, size.width - 24.0f, 24.0f + 230.0f);
    ComPtr<ID2D1SolidColorBrush> brush;
    if (SUCCEEDED(g_d2d_target->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.55f),
                                                      brush.GetAddressOf())))
        g_d2d_target->FillRectangle(panel, brush.Get());

    /* A bar that moves every frame: the cheapest possible "it is really drawing". */
    if (brush) {
        brush->SetColor(D2D1::ColorF(0.35f, 0.75f, 0.30f, 0.9f));
        float x = 24.0f + (size.width - 48.0f) * (0.5f + 0.5f * sinf(seconds * 1.7f));
        g_d2d_target->FillRectangle(D2D1::RectF(x, size.height - 40.0f, x + 120.0f, size.height - 32.0f),
                                    brush.Get());
    }

    if (g_text && brush) {
        brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f));
        g_d2d_target->DrawText(text.c_str(), (UINT32)text.size(), g_text.Get(),
                               D2D1::RectF(40.0f, 40.0f, size.width - 40.0f, size.height - 40.0f),
                               brush.Get());
    }

    HRESULT hr = g_d2d_target->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        phase0_log("d2d: device lost, recreating the target");
        make_d2d_target();
    }
}

int phase0_render_present(int vsync)
{
    if (!g_swapchain) return 0;
    HRESULT hr = g_swapchain->Present(vsync ? 1 : 0, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        phase0_log("dxgi: device removed (0x%08lx)", (unsigned long)hr);
        return -1;
    }
    return SUCCEEDED(hr) ? 1 : 0;
}

void phase0_render_destroy(void)
{
    g_d2d_target.Reset();
    g_text.Reset();
    g_text_small.Reset();
    g_dwrite.Reset();
    g_d2d.Reset();
    g_rtv.Reset();
    g_swapchain.Reset();
    g_context.Reset();
    g_device.Reset();
}
