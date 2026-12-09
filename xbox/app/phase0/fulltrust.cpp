/* The full-trust path: a plain Win32 window with no CoreWindow.
 *
 * Xbox homebrew is packaged with the runFullTrust restricted capability, and
 * this is what that looks like: the same probes, the same report, but the app
 * owns an HWND instead of a CoreWindow, and D3D presents into that window.
 *
 * SPDX-License-Identifier: MIT
 */
#include "phase0.h"

#include <algorithm>
#include <math.h>
#include <stdio.h>

namespace {

volatile bool g_quit = false;
float g_seconds = 0.0f;

LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CLOSE:
    case WM_DESTROY:
        g_quit = true;
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void pump(void)
{
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

double percentile(const double *sorted, int n, double p)
{
    if (n <= 0) return 0.0;
    int i = (int)floor(p * (double)(n - 1) + 0.5);
    if (i < 0) i = 0;
    if (i >= n) i = n - 1;
    return sorted[i];
}

struct stats { double fps, p50_ms, p99_ms; };

stats measure(phase0_metrics *m, int frames, int vsync)
{
    static double times[600];
    if (frames > (int)_countof(times)) frames = (int)_countof(times);

    unsigned long long start = phase0_now_us();
    unsigned long long last = start;

    for (int i = 0; i < frames && !g_quit; i++) {
        pump();
        phase0_render_frame(g_seconds, m, "measuring (full trust)...");
        if (phase0_render_present(vsync) < 0) break;

        unsigned long long now = phase0_now_us();
        double dt = (double)(now - last) / 1000.0;
        last = now;
        times[i] = dt;
        g_seconds += (float)(dt / 1000.0);
        m->frames++;

        phase0_pad pad;
        if (phase0_pad_poll(&pad)) {
            m->pad_connected = 1;
            m->pad_buttons = pad.buttons;
            m->pad_samples++;
        }
    }

    double elapsed = (double)(phase0_now_us() - start) / 1e6;
    stats s = {};
    s.fps = elapsed > 0.0 ? (double)frames / elapsed : 0.0;
    std::sort(times, times + frames);
    s.p50_ms = percentile(times, frames, 0.50);
    s.p99_ms = percentile(times, frames, 0.99);
    return s;
}

} /* namespace */

int phase0_fulltrust_main(void)
{
    const unsigned long long t0 = phase0_now_us();
    phase0_metrics m = {};
    phase0_identity(&m);
    phase0_log("== phase0 start (full trust): app %s family %s ==",
               phase0_utf8(m.app_version[0] ? m.app_version : L"?"),
               phase0_utf8(m.family[0] ? m.family : L"-"));

    phase0_load_probe_dll(&m);
    phase0_check_modules(&m);
    phase0_report(&m);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof wc;
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"PvZ2ReflourishedPhase0";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    if (!RegisterClassExW(&wc)) phase0_log("window: RegisterClassExW failed %lu", GetLastError());

    HWND hwnd = CreateWindowExW(0, L"PvZ2ReflourishedPhase0", L"PvZ2 Reflourished - Phase 0",
                                WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 1280, 720,
                                nullptr, nullptr, wc.hInstance, nullptr);
    phase0_log("window: %s (%p)", hwnd ? "created" : "FAILED", (void *)hwnd);
    if (hwnd && m.has_d3d11 && m.has_dxgi) phase0_render_create_hwnd(hwnd, &m);
    phase0_report(&m);

    if (hwnd) {
        stats warm = measure(&m, 30, 1);
        (void)warm;
        stats vs = measure(&m, 240, 1);
        m.fps_vsync = vs.fps;
        m.ms_p50 = vs.p50_ms;
        m.ms_p99 = vs.p99_ms;
        phase0_log("present: vsync %.2f fps, p50 %.2f ms, p99 %.2f ms", vs.fps, vs.p50_ms, vs.p99_ms);
        stats fr = measure(&m, 240, 0);
        m.fps_free = fr.fps;
        phase0_log("present: unthrottled %.2f fps", fr.fps);
    }

    m.run_ms = (unsigned int)((phase0_now_us() - t0) / 1000);
    phase0_report(&m);

    /* Last, because it takes everything the budget allows. */
    phase0_memory_probe(&m);
    m.probe_ms = (unsigned int)((phase0_now_us() - t0) / 1000);
    phase0_report(&m);
    phase0_log("== phase0 complete: %s ==", m.dll_called ? "GATE PASS" : "GATE FAIL");

    while (!g_quit) {
        pump();
        phase0_render_frame(g_seconds, &m,
                            "PHASE 0 COMPLETE (full trust) - LocalState\\phase0-report.json");
        if (phase0_render_present(1) < 0) break;
        g_seconds += 1.0f / 60.0f;
        phase0_pad pad;
        if (phase0_pad_poll(&pad)) {
            m.pad_connected = 1;
            m.pad_buttons = pad.buttons;
        }
    }

    phase0_render_destroy();
    return 0;
}


