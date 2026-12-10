/* Phase 0 entry point: the UWP framework view chain, no XAML, no C++/CX.
 *
 * The app measures, writes the answer to LocalFolder, and then stays up showing
 * the result so a screenshot through the Device Portal tells the same story.
 *
 * SPDX-License-Identifier: MIT
 */
#include "phase0.h"

#include <roapi.h>
#include <activation.h>
#include <winstring.h>
#include <wrl.h>
#include <wrl/client.h>
#include <wrl/implements.h>
#include <wrl/wrappers/corewrappers.h>
#include <windows.foundation.h>
#include <windows.applicationmodel.core.h>
#include <windows.ui.core.h>

#include <algorithm>
#include <math.h>
#include <stdio.h>
#include <string.h>

using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Make;
using Microsoft::WRL::RuntimeClass;
using Microsoft::WRL::RuntimeClassFlags;
using Microsoft::WRL::WinRtClassicComMix;
using Microsoft::WRL::Wrappers::HStringReference;

using ABI::Windows::ApplicationModel::Core::ICoreApplicationView;
using ABI::Windows::ApplicationModel::Core::IFrameworkView;
using ABI::Windows::ApplicationModel::Core::IFrameworkViewSource;
using ABI::Windows::UI::Core::ICoreDispatcher;
using ABI::Windows::UI::Core::ICoreWindow;
using ABI::Windows::UI::Core::CoreProcessEventsOption_ProcessAllIfPresent;

namespace {

volatile bool g_closed = false;
float g_seconds = 0.0f;

/* Boot trace: the first thing that runs, using nothing but kernel32, so a crash
 * before the CRT logger still leaves evidence in the package's temp folder.
 * (The console showed exactly that: a process that died with no log at all.) */
void boot_trace(const char *step)
{
    wchar_t dir[MAX_PATH];
    DWORD n = GetTempPathW((DWORD)_countof(dir), dir);
    if (n == 0 || n >= (DWORD)_countof(dir)) {
        dir[0] = L'.';
        dir[1] = 0;
    }
    wchar_t path[MAX_PATH];
    size_t i = 0;
    while (dir[i] && i + 20 < _countof(path)) { path[i] = dir[i]; i++; }
    const wchar_t *name = L"phase0-boot.txt";
    for (size_t j = 0; name[j] && i + 1 < _countof(path); ++j) path[i++] = name[j];
    path[i] = 0;

    /* The package temp folder does not exist until something creates it, so a
     * trace written before the first log would otherwise vanish silently. */
    wchar_t partial[MAX_PATH];
    size_t k = 0;
    for (size_t j = 0; dir[j] && k + 2 < _countof(partial); ++j) {
        partial[k++] = dir[j];
        if (dir[j] == L'\\') { partial[k] = 0; CreateDirectoryW(partial, nullptr); }
    }

    /* CreateFile2 is the AppContainer-legal open; CreateFileW is desktop only. */
    HANDLE h = CreateFile2(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, OPEN_ALWAYS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER zero = {};
    SetFilePointerEx(h, zero, nullptr, FILE_END);
    DWORD written = 0;
    size_t len = 0;
    while (step[len]) len++;
    WriteFile(h, step, (DWORD)len, &written, nullptr);
    WriteFile(h, "\r\n", 2, &written, nullptr);
    CloseHandle(h);
}

void pump(ICoreDispatcher *dispatcher)
{
    if (dispatcher) dispatcher->ProcessEvents(CoreProcessEventsOption_ProcessAllIfPresent);
}

struct frame_stats {
    double fps;
    double p50_ms;
    double p99_ms;
};

double percentile(const double *sorted, int n, double p)
{
    if (n <= 0) return 0.0;
    int i = (int)floor(p * (double)(n - 1) + 0.5);
    if (i < 0) i = 0;
    if (i >= n) i = n - 1;
    return sorted[i];
}

/* Runs `frames` frames, returns the rate and the frame-time percentiles. */
frame_stats measure(ICoreWindow *window, ICoreDispatcher *dispatcher, phase0_metrics *m,
                    int frames, int vsync)
{
    static double times[600];
    if (frames > (int)_countof(times)) frames = (int)_countof(times);

    unsigned long long start = phase0_now_us();
    unsigned long long last = start;

    for (int i = 0; i < frames; i++) {
        ABI::Windows::Foundation::Rect bounds = {};
        if (SUCCEEDED(window->get_Bounds(&bounds))) {
            static float last_w = 0.0f, last_h = 0.0f;
            if (bounds.Width != last_w || bounds.Height != last_h) {
                last_w = bounds.Width;
                last_h = bounds.Height;
                phase0_render_resize(0, 0);   /* 0,0 = the window's own size */
            }
        }

        pump(dispatcher);
        phase0_render_frame(g_seconds, m, "measuring...");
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

    frame_stats s = {};
    s.fps = elapsed > 0.0 ? (double)frames / elapsed : 0.0;
    std::sort(times, times + frames);
    s.p50_ms = percentile(times, frames, 0.50);
    s.p99_ms = percentile(times, frames, 0.99);
    return s;
}

} /* namespace */

class Phase0View : public RuntimeClass<RuntimeClassFlags<WinRtClassicComMix>, IFrameworkView>
{
public:
    HRESULT STDMETHODCALLTYPE Initialize(ICoreApplicationView *) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE SetWindow(ICoreWindow *window) override
    {
        window_ = window;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Load(HSTRING) override { return S_OK; }

    HRESULT STDMETHODCALLTYPE Uninitialize() override { return S_OK; }

    HRESULT STDMETHODCALLTYPE Run() override
    {
        phase0_log_start();
        boot_trace("10 view Run()");
        phase0_net_start();
        phase0_metrics m = {};
        phase0_identity(&m);
        phase0_log("== phase0 start: app %s family %s ==",
                   phase0_utf8(m.app_version[0] ? m.app_version : L"?"),
                   phase0_utf8(m.family[0] ? m.family : L"-"));

        /* Gate 1 first: it is the one that decides the whole plan. */
        phase0_load_probe_dll(&m);
        phase0_check_modules(&m);
        phase0_report(&m);

        ComPtr<ICoreDispatcher> dispatcher;
        if (window_) {
            window_->get_Dispatcher(dispatcher.GetAddressOf());
            window_->Activate();
            /* No Closed handler on purpose: the delegate type MIDL generates for
             * the event is specialised for a runtime class this ABI-only app does
             * not have. Phase 0 does not need a clean exit - its answer is on
             * disk after the first second, and the shell kills the process. */
        } else {
            phase0_log("window: none was given to the view");
        }

        /* Gate 3 needs a device; when there is none the other gates still run. */
        if (m.has_d3d11 && m.has_dxgi) {
            phase0_render_create(window_.Get(), &m);
        } else {
            phase0_log("present: skipped, d3d11/dxgi not available on this system");
        }
        phase0_report(&m);

        frame_stats warm = measure(window_.Get(), dispatcher.Get(), &m, 30, 1);
        (void)warm;

        frame_stats vsync = measure(window_.Get(), dispatcher.Get(), &m, 240, 1);
        m.fps_vsync = vsync.fps;
        m.ms_p50 = vsync.p50_ms;
        m.ms_p99 = vsync.p99_ms;
        phase0_log("present: vsync %.2f fps, p50 %.2f ms, p99 %.2f ms", vsync.fps, vsync.p50_ms, vsync.p99_ms);

        frame_stats free_run = measure(window_.Get(), dispatcher.Get(), &m, 240, 0);
        m.fps_free = free_run.fps;
        phase0_log("present: unthrottled %.2f fps", free_run.fps);

        m.run_ms = (unsigned int)(phase0_now_us() / 1000);   /* UWP: adjusted below */
        phase0_report(&m);

        /* Gate 2 last: it takes everything the budget allows, then gives it back. */
        phase0_memory_probe(&m);
        m.probe_ms = (unsigned int)(phase0_now_us() / 1000);
        phase0_report(&m);
        phase0_log("== phase0 complete: %s ==", m.dll_called ? "GATE PASS" : "GATE FAIL");

        /* Phase 1's first question, answered after everything else is published so
         * a fault here cannot cost us the reports above. */
        phase0_guest_probe(&m);
        phase0_report(&m);
        phase0_codegen_probe(&m);
        phase0_report(&m);
        phase0_log("== codegen probe complete ==");

        /* The translated image, last of all: it is the largest thing the package carries, and
         * if the loader refuses it nothing above is affected. */
        phase0_aot_probe(&m);
        phase0_report(&m);
        phase0_log("== aot image probe complete ==");

        /* And then the point of all of it: translated code actually running. */
        phase0_exec_probe(&m);
        phase0_report(&m);
        phase0_log("== exec probe complete ==");

        /* The real guest: its four libraries' memory, the translated image, and the host's
         * side of the calls they make. Largest first, since it is the one that needs room. */
        phase0_guest_image_probe(&m);
        phase0_report(&m);
        phase0_log("== guest image probe complete ==");

        /* Stay up: the screenshot is the human-readable copy of the report. */
        while (!g_closed) {
            ABI::Windows::Foundation::Rect bounds = {};
            if (window_ && SUCCEEDED(window_->get_Bounds(&bounds))) {
                static float last_w = 0.0f, last_h = 0.0f;
                if (bounds.Width != last_w || bounds.Height != last_h) {
                    last_w = bounds.Width;
                    last_h = bounds.Height;
                    phase0_render_resize(0, 0);
                }
            }
            pump(dispatcher.Get());
            phase0_render_frame(g_seconds, &m,
                                "PHASE 0 COMPLETE - copy LocalState\\phase0-report.json off the console");
            if (phase0_render_present(1) < 0) break;
            g_seconds += 1.0f / 60.0f;

            phase0_pad pad;
            if (phase0_pad_poll(&pad)) {
                m.pad_connected = 1;
                m.pad_buttons = pad.buttons;
            }
        }

        phase0_log("== phase0 exit ==");
        phase0_render_destroy();
        return S_OK;
    }

private:
    ComPtr<ICoreWindow> window_;
};

class Phase0ViewSource
    : public RuntimeClass<RuntimeClassFlags<WinRtClassicComMix>, IFrameworkViewSource>
{
public:
    HRESULT STDMETHODCALLTYPE CreateView(IFrameworkView **view) override
    {
        if (!view) return E_POINTER;
        ComPtr<Phase0View> made = Make<Phase0View>();
        if (!made) return E_OUTOFMEMORY;
        *view = made.Detach();
        return S_OK;
    }
};

/* The shell activates the app by its manifest EntryPoint, so the class has to be
 * a real activatable class: the manifest registers it as an in-process server
 * pointing at this exe, and this is the factory that registration resolves to.
 * Without it, ActivateApplication fails with "failed to launch" and wWinMain is
 * never reached - which is exactly what the console reported the first time. */
class Phase0AppFactory
    : public RuntimeClass<RuntimeClassFlags<WinRtClassicComMix>,
                          ::IActivationFactory>
{
public:
    HRESULT STDMETHODCALLTYPE ActivateInstance(IInspectable **instance) override
    {
        if (!instance) return E_POINTER;
        *instance = nullptr;
        ComPtr<IFrameworkViewSource> source = Make<Phase0ViewSource>();
        if (!source) return E_OUTOFMEMORY;
        return source->QueryInterface(IID_PPV_ARGS(instance));
    }
};

extern "C" __declspec(dllexport) HRESULT WINAPI
DllGetActivationFactory(HSTRING classId, ::IActivationFactory **factory)
{
    if (!factory) return E_POINTER;
    *factory = nullptr;
    /* Which name the shell asks for is worth knowing; it also documents the
     * manifest's ActivatableClassId. */
    const wchar_t *name = WindowsGetStringRawBuffer(classId, nullptr);
    phase0_log("DllGetActivationFactory: \"%s\"", phase0_utf8(name ? name : L"<null>"));
    if (!name || wcscmp(name, L"PvZ2Reflourished.Phase0.App") != 0) return CLASS_E_CLASSNOTAVAILABLE;
    ComPtr<Phase0AppFactory> made = Make<Phase0AppFactory>();
    if (!made) return E_OUTOFMEMORY;
    return made->QueryInterface(IID_PPV_ARGS(factory));
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    /* Nothing but the runtime and CoreApplication::Run happens here: the framework
     * sets up the app's activation context before it calls into the view, and the
     * reference probe that runs on this console does exactly this. Touching WinRT
     * before Run is the difference between "black screen, back to the dashboard"
     * and an app that starts. */
    boot_trace("01 wWinMain");

    /* Multithreaded: no XAML owns this thread, and D3D work is ours. */
    Microsoft::WRL::Wrappers::RoInitializeWrapper initialize(RO_INIT_MULTITHREADED);
    if (FAILED(initialize)) {
        boot_trace("02 RoInitialize FAILED");
        return 1;
    }
    boot_trace("02 RoInitialize ok");

    ComPtr<ABI::Windows::ApplicationModel::Core::ICoreApplication> app;
    HRESULT hr = RoGetActivationFactory(
        HStringReference(RuntimeClass_Windows_ApplicationModel_Core_CoreApplication).Get(),
        IID_PPV_ARGS(&app));
    if (FAILED(hr) || !app) {
        boot_trace("03 CoreApplication activation FAILED");
        return 2;
    }
    boot_trace("03 CoreApplication bound");

    ComPtr<IFrameworkViewSource> source = Make<Phase0ViewSource>();
    boot_trace("06 view source made");
    hr = app->Run(source.Get());
    boot_trace("07 Run returned");
    phase0_log("CoreApplication::Run returned 0x%08lx", (unsigned long)hr);
    return (int)hr;
}




