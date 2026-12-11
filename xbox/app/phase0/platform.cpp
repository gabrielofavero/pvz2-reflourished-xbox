/* WinRT plumbing for Phase 0: where to write, what the OS says about memory,
 * the packaged DLL, and the pad. No rendering here.
 *
 * SPDX-License-Identifier: MIT
 */
#include "phase0.h"

#include <roapi.h>
#include <winstring.h>
#include <wrl.h>
#include <wrl/client.h>
#include <wrl/wrappers/corewrappers.h>
#include <windows.foundation.h>
#include <windows.foundation.collections.h>
#include <windows.applicationmodel.h>
#include <windows.storage.h>
#include <windows.system.h>
#include <windows.gaming.input.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Wrappers::HString;
using Microsoft::WRL::Wrappers::HStringReference;

namespace {

wchar_t g_dir[MAX_PATH] = L"";   /* LocalFolder, no trailing separator */
FILE *g_log = nullptr;
unsigned long long g_t0 = 0;

bool hstring_copy(HSTRING s, wchar_t *out, size_t cch)
{
    UINT32 len = 0;
    PCWSTR buf = s ? WindowsGetStringRawBuffer(s, &len) : nullptr;
    if (!buf) return false;
    if (len >= cch) len = (UINT32)cch - 1;
    memcpy(out, buf, (size_t)len * sizeof(wchar_t));
    out[len] = 0;
    return true;
}

/* The package's LocalFolder. Empty when the app is not running packaged, which
 * is itself a Phase 0 answer: the log then only reaches the debugger. */
bool resolve_local_folder(wchar_t *out, size_t cch)
{
    using namespace ABI::Windows::Storage;
    ComPtr<IActivationFactory> factory;
    if (FAILED(RoGetActivationFactory(
            HStringReference(RuntimeClass_Windows_Storage_ApplicationData).Get(), IID_PPV_ARGS(&factory))))
        return false;
    ComPtr<IApplicationDataStatics> statics;
    if (FAILED(factory.As(&statics))) return false;
    ComPtr<IApplicationData> data;
    if (FAILED(statics->get_Current(&data))) return false;
    ComPtr<IStorageFolder> folder;
    if (FAILED(data->get_LocalFolder(&folder))) return false;
    /* Path lives on IStorageItem; IStorageFolder only adds the folder verbs. */
    ComPtr<IStorageItem> item;
    if (FAILED(folder.As(&item))) return false;
    HString path;
    if (FAILED(item->get_Path(path.GetAddressOf()))) return false;
    return hstring_copy(path.Get(), out, cch);
}

void read_package_identity(phase0_metrics *m)
{
    using namespace ABI::Windows::ApplicationModel;
    ComPtr<IActivationFactory> factory;
    if (FAILED(RoGetActivationFactory(
            HStringReference(RuntimeClass_Windows_ApplicationModel_Package).Get(), IID_PPV_ARGS(&factory))))
        return;
    ComPtr<IPackageStatics> statics;
    if (FAILED(factory.As(&statics))) return;
    ComPtr<IPackage> package;
    if (FAILED(statics->get_Current(&package))) return;
    ComPtr<IPackageId> id;
    if (FAILED(package->get_Id(&id))) return;
    HString family;
    if (SUCCEEDED(id->get_FamilyName(family.GetAddressOf())))
        hstring_copy(family.Get(), m->family, _countof(m->family));
    /* PackageVersion is a value struct, not an interface. */
    ABI::Windows::ApplicationModel::PackageVersion version = {};
    if (SUCCEEDED(id->get_Version(&version))) {
        swprintf_s(m->app_version, _countof(m->app_version), L"%u.%u.%u.%u",
                   version.Major, version.Minor, version.Build, version.Revision);
    }
}

void read_memory_numbers(unsigned long long *usage, unsigned long long *limit)
{
    *usage = 0;
    *limit = 0;
    ComPtr<ABI::Windows::System::IMemoryManagerStatics> statics;
    if (FAILED(RoGetActivationFactory(
            HStringReference(RuntimeClass_Windows_System_MemoryManager).Get(), IID_PPV_ARGS(&statics))))
        return;
    statics->get_AppMemoryUsage(usage);
    statics->get_AppMemoryUsageLimit(limit);
}

} /* namespace */

unsigned long long phase0_now_us(void)
{
    static LARGE_INTEGER freq = {};
    if (!freq.QuadPart) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (unsigned long long)((now.QuadPart * 1000000) / freq.QuadPart);
}

/* Wide to UTF-8, for the log. A thread-local buffer keeps the call sites simple;
 * the log is written as bytes, never through a CRT code-page mode. */
const char *phase0_utf8(const wchar_t *in)
{
    /* A ring, not one buffer: the report hands several of these to a single snprintf,
     * and with one buffer every field would carry whichever argument was converted
     * last (which is how "package_family" came out as the version number). */
    static thread_local char ring[8][1024];
    static thread_local unsigned next = 0;
    char *buf = ring[next++ & 7u];
    buf[0] = 0;
    if (!in) return buf;
    int n = WideCharToMultiByte(CP_UTF8, 0, in, -1, buf, (int)sizeof ring[0], nullptr, nullptr);
    if (n <= 0) buf[0] = 0;
    else buf[sizeof ring[0] - 1] = 0;
    return buf;
}

void phase0_log_start(void)
{
    g_t0 = phase0_now_us();
    if (!resolve_local_folder(g_dir, _countof(g_dir))) {
        /* Unpackaged (a desktop smoke run), or a package whose ApplicationData
         * cannot be resolved: use the process's local app data, then temp. */
        wchar_t la[MAX_PATH];
        DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", la, _countof(la));
        if (n > 0 && n < _countof(la)) {
            swprintf_s(g_dir, L"%s\\PvZ2ReflourishedPhase0", la);
            CreateDirectoryW(g_dir, nullptr);
        } else {
            wchar_t tmp[MAX_PATH];
            n = GetTempPathW(_countof(tmp), tmp);
            if (n == 0 || n >= _countof(tmp)) {
                g_dir[0] = 0;
                OutputDebugStringW(L"phase0: nowhere to write\n");
                return;
            }
            swprintf_s(g_dir, L"%sPvZ2ReflourishedPhase0", tmp);
            CreateDirectoryW(g_dir, nullptr);
        }
    }
    wchar_t path[MAX_PATH];
    swprintf_s(path, L"%s\\phase0.log", g_dir);
    g_log = _wfopen(path, L"wb");   /* bytes: the caller already wrote UTF-8 */
    if (!g_log) {
        OutputDebugStringW(L"phase0: the log could not be opened\n");
        return;
    }
    phase0_log("phase0 log: %s", phase0_utf8(path));
}

const wchar_t *phase0_local_folder(void)
{
    return g_dir;
}

void phase0_log(const char *fmt, ...)
{
    char line[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);

    char stamped[1152];
    double sec = g_t0 ? (double)(phase0_now_us() - g_t0) / 1e6 : 0.0;
    snprintf(stamped, sizeof stamped, "[%8.3fs] %s\n", sec, line);
    OutputDebugStringA(stamped);
    if (g_log) {
        fputs(stamped, g_log);
        fflush(g_log);   /* a hang or a kill must not lose the last line */
    }
}

int phase0_load_probe_dll(phase0_metrics *m)
{
    HMODULE dll = LoadPackagedLibrary(L"phase0_probe.dll", 0);
    if (dll) {
        strncpy_s(m->dll_via, sizeof m->dll_via, "packaged", _TRUNCATE);
    } else {
        DWORD err = GetLastError();
        phase0_log("probe dll: LoadPackagedLibrary failed (%lu), trying LoadLibraryW", err);
        dll = LoadLibraryW(L"phase0_probe.dll");
        if (dll) strncpy_s(m->dll_via, sizeof m->dll_via, "loadlibrary", _TRUNCATE);
    }
    if (!dll) {
        phase0_log("probe dll: not loadable at all, GetLastError=%lu", GetLastError());
        return 0;
    }
    m->dll_loaded = 1;
    phase0_log("probe dll: loaded via %s", m->dll_via);

    typedef int(__cdecl * value_fn)(void);
    typedef const char *(__cdecl * build_fn)(void);
    typedef int(__cdecl * mix_fn)(int, int);
    typedef int(__cdecl * packaged_fn)(void);

    value_fn value = (value_fn)(void *)GetProcAddress(dll, "phase0_probe_value");
    build_fn build = (build_fn)(void *)GetProcAddress(dll, "phase0_probe_build");
    mix_fn mix = (mix_fn)(void *)GetProcAddress(dll, "phase0_probe_mix");
    packaged_fn packaged = (packaged_fn)(void *)GetProcAddress(dll, "phase0_probe_packaged");

    if (!value || !build || !mix || !packaged) {
        phase0_log("probe dll: loaded but an export is missing (value=%d build=%d mix=%d packaged=%d)",
                   value != nullptr, build != nullptr, mix != nullptr, packaged != nullptr);
        return 1;
    }

    m->dll_value = value();
    const char *b = build();
    if (b) strncpy_s(m->dll_build, sizeof m->dll_build, b, _TRUNCATE);
    int mixed = mix(1000, 7);

    m->dll_called = (m->dll_value == 20260101 && mixed == 31007 && packaged() != 0) ? 1 : 0;
    phase0_log("probe dll: loaded, value=%d mix=%d packaged=%d build=\"%s\" -> %s",
               m->dll_value, mixed, packaged(), m->dll_build,
               m->dll_called ? "GATE PASS" : "GATE FAIL");
    return 1;
}

void phase0_memory_probe(phase0_metrics *m)
{
    read_memory_numbers(&m->mem_usage, &m->mem_limit);
    phase0_log("memory: AppMemoryUsage=%llu MB  AppMemoryUsageLimit=%llu MB",
               m->mem_usage / (1024 * 1024), m->mem_limit / (1024 * 1024));

    /* Commit and touch until the allocation fails. Real pages, not reservations:
     * a reservation would succeed against a limit it can never back. */
    const SIZE_T step = 32ull << 20;
    const int max_chunks = 96;                 /* 3 GB */
    static void *chunks[max_chunks];
    int n = 0;
    unsigned long long total = 0;
    while (n < max_chunks) {
        void *p = VirtualAlloc(nullptr, step, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!p) break;
        volatile unsigned char *q = (volatile unsigned char *)p;
        for (SIZE_T i = 0; i < step; i += 4096) q[i] = (unsigned char)i;
        chunks[n++] = p;
        total += step;
    }
    m->mem_ceiling = total;
    m->mem_ceiling_complete = 1;
    phase0_log("memory: could commit and touch %llu MB before the allocator refused",
               total / (1024 * 1024));
    for (int i = 0; i < n; ++i) VirtualFree(chunks[i], 0, MEM_RELEASE);
}

int phase0_pad_poll(phase0_pad *out)
{
    static ComPtr<ABI::Windows::Gaming::Input::IGamepadStatics> statics;
    if (!statics) {
        RoGetActivationFactory(
            HStringReference(RuntimeClass_Windows_Gaming_Input_Gamepad).Get(), IID_PPV_ARGS(&statics));
    }
    memset(out, 0, sizeof *out);
    if (!statics) return 0;

    /* The collection's element is the runtime class pointer, but its items come
     * back as the interface: ABI class types are opaque by design. */
    ComPtr<ABI::Windows::Foundation::Collections::IVectorView<ABI::Windows::Gaming::Input::Gamepad *>> list;
    if (FAILED(statics->get_Gamepads(&list)) || !list) return 0;
    UINT32 count = 0;
    list->get_Size(&count);
    if (count == 0) return 0;

    ComPtr<ABI::Windows::Gaming::Input::IGamepad> pad;
    if (FAILED(list->GetAt(0, pad.GetAddressOf())) || !pad) return 0;
    ABI::Windows::Gaming::Input::GamepadReading r = {};
    if (FAILED(pad->GetCurrentReading(&r))) return 0;

    using namespace ABI::Windows::Gaming::Input;
    uint32_t b = 0;
    if (r.Buttons & GamepadButtons_Menu) b |= P0_MENU;
    if (r.Buttons & GamepadButtons_View) b |= P0_VIEW;
    if (r.Buttons & GamepadButtons_A) b |= P0_A;
    if (r.Buttons & GamepadButtons_B) b |= P0_B;
    if (r.Buttons & GamepadButtons_X) b |= P0_X;
    if (r.Buttons & GamepadButtons_Y) b |= P0_Y;
    if (r.Buttons & GamepadButtons_DPadUp) b |= P0_UP;
    if (r.Buttons & GamepadButtons_DPadDown) b |= P0_DOWN;
    if (r.Buttons & GamepadButtons_DPadLeft) b |= P0_LEFT;
    if (r.Buttons & GamepadButtons_DPadRight) b |= P0_RIGHT;
    if (r.Buttons & GamepadButtons_LeftShoulder) b |= P0_LB;
    if (r.Buttons & GamepadButtons_RightShoulder) b |= P0_RB;
    if (r.Buttons & GamepadButtons_LeftThumbstick) b |= P0_LS;
    if (r.Buttons & GamepadButtons_RightThumbstick) b |= P0_RS;

    out->buttons = b;
    out->lx = (float)r.LeftThumbstickX;
    out->ly = (float)r.LeftThumbstickY;
    out->rx = (float)r.RightThumbstickX;
    out->ry = (float)r.RightThumbstickY;
    out->lt = (float)r.LeftTrigger;
    out->rt = (float)r.RightTrigger;
    return 1;
}

void phase0_report(const phase0_metrics *m)
{
    char text[4096];
    phase0_report_text(m, text, sizeof text);

    /* Always publish: the TCP listener is the channel that works on this console. */
    phase0_net_publish(text, strlen(text));

    if (!g_dir[0]) return;
    wchar_t path[MAX_PATH];
    swprintf_s(path, L"%s\\phase0-report.json", g_dir);
    FILE *f = _wfopen(path, L"wb");
    if (!f) {
        phase0_log("report: cannot open %s", phase0_utf8(path));
        return;
    }
    fputs(text, f);
    fclose(f);
    phase0_log("report: written to %s", phase0_utf8(path));
}

void phase0_report_text(const phase0_metrics *m, char *out, size_t cap)
{
    snprintf(out, cap,
             "{\n"
             "  \"app_version\": \"%s\",\n"
             "  \"package_family\": \"%s\",\n"
             "  \"gate_packaged_dll\": {\"loaded\": %d, \"called\": %d, \"value\": %d, \"via\": \"%s\", \"build\": \"%s\"},\n"
             "  \"gate_memory\": {\"usage_mb\": %llu, \"limit_mb\": %llu, \"ceiling_mb\": %llu, \"complete\": %d},\n"
             "  \"gate_present\": {\"device\": %d, \"feature_level\": \"0x%x\", \"swapchain\": %d, "
             "\"w\": %d, \"h\": %d, \"d2d\": %d, \"fps_vsync\": %.2f, \"fps_free\": %.2f, "
             "\"ms_p50\": %.3f, \"ms_p99\": %.3f},\n"
             "  \"modules\": {\"d3d11\": %d, \"dxgi\": %d, \"d2d1\": %d, \"dwrite\": %d},\n"
             "  \"gate_input\": {\"pad\": %d, \"buttons\": %u, \"samples\": %d},\n"
             "  \"codegen\": {\"fromapp_alloc\": %d, \"fromapp_exec\": %d, \"fromapp_value\": %d, "
             "\"rwx_alloc\": %d, \"rwx_value\": %d},\n"
             "  \"guest\": {\"loaded\": %d, \"via\": \"%s\", \"init\": %d, \"entry\": %llu, "
             "\"probe\": %d, \"probe_ok\": %d, \"build\": \"%s\"},\n"
             "  \"aot\": {\"loaded\": %d, \"via\": \"%s\", \"abi\": %u, \"entries\": %u, "
             "\"first_entry\": %llu, \"fn_in_image\": %d, \"ok\": %d},\n"
             "  \"exec\": {\"loaded\": %d, \"via\": \"%s\", \"entries\": %u, \"mul3\": %d, "
             "\"add\": %lld, \"sum\": %d, \"fault\": %d, \"ok\": %d},\n"
             "  \"exec_mem\": {\"loaded\": %d, \"span\": %u, \"seed\": \"0x%x\", \"put\": \"0x%x\", "
             "\"get\": \"0x%x\", \"fault\": %d, \"ok\": %d, \"absolute\": %d},\n"
             "  \"guest_image\": {\"loaded\": %d, \"entries\": %u, \"span_mb\": %u, "
             "\"dispatch_mb\": %u, \"guard\": %d, \"guard_again\": %d, \"word\": %llu, "
             "\"stub_value\": %d, \"svc_calls\": %d, \"svc_first\": %d, \"svc_missing\": %d, "
             "\"hook\": [%d, %d, %d], \"hook_miss\": %d, "
             "\"miss_pc\": %llu, \"undef_pc\": %llu, \"fault\": %d, \"ok\": %d},\n"
             "  \"game_startup\": {\"attempted\": %d, \"constructors\": %u, \"jni_entered\": %d, \"jni_version\": %d, "
             "\"nimble_jni_version\": %d, \"natives_registered\": %u, \"hooks_installed\": %u, \"hooks_baked\": %u, "
             "\"threads_started\": %u, \"threads_exited\": %u, \"worker_entry\": %llu, "
             "\"first_uninstalled_hook\": %llu, "
             "\"fault\": %d, \"unhandled_svc\": %d, \"service\": \"%s\", \"entry\": %llu, \"stop_pc\": %llu, \"ok\": %d},\n"
             "  \"run\": {\"frames\": %u, \"ms\": %u, \"probe_ms\": %u}\n"
             "}\n",
             phase0_utf8(m->app_version), phase0_utf8(m->family),
             m->dll_loaded, m->dll_called, m->dll_value, m->dll_via, m->dll_build,
             m->mem_usage / (1024 * 1024), m->mem_limit / (1024 * 1024),
             m->mem_ceiling / (1024 * 1024), m->mem_ceiling_complete,
             m->device_ok, (unsigned)m->feature_level, m->swapchain_ok, m->width, m->height, m->d2d_ok,
             m->fps_vsync, m->fps_free, m->ms_p50, m->ms_p99,
             m->has_d3d11, m->has_dxgi, m->has_d2d1, m->has_dwrite,
             m->pad_connected, m->pad_buttons, m->pad_samples,
             m->codegen_fromapp_alloc, m->codegen_fromapp_exec, m->codegen_fromapp_value,
             m->codegen_rwx_alloc, m->codegen_rwx_value,
             m->guest_loaded, m->guest_via, m->guest_init, m->guest_entry,
             m->guest_probe_value, m->guest_probe_ok, m->guest_build,
             m->aot_loaded, m->aot_via, m->aot_abi, m->aot_entries,
             m->aot_first_entry, m->aot_fn_in_image, m->aot_ok,
             m->exec_loaded, m->exec_via, m->exec_entries, m->exec_mul3,
             m->exec_add, m->exec_sum, m->exec_fault, m->exec_ok,
             m->exec_mem_loaded, m->exec_mem_span, (unsigned)m->exec_mem_seed,
             (unsigned)m->exec_mem_put, (unsigned)m->exec_mem_get, m->exec_mem_fault,
             m->exec_mem_ok, m->exec_mem_absolute,
             m->gi_loaded, m->gi_entries, m->gi_span_mb, m->gi_dispatch_mb,
             m->gi_guard1, m->gi_guard2, m->gi_guard_word, m->gi_stub_value,
             m->gi_svc_calls, m->gi_svc_first, m->gi_svc_missing,
             m->gi_hook_before, m->gi_hook_after, m->gi_hook_tramp, m->gi_hook_miss,
             m->gi_miss_pc, m->gi_undef_pc, m->gi_fault, m->gi_ok,
             m->boot_attempted, m->boot_constructors, m->boot_jni_entered, m->boot_jni_version,
             m->boot_nimble_jni_version, m->boot_natives_registered, m->boot_hooks_installed, m->boot_hooks_baked,
             m->boot_threads_started, m->boot_threads_exited, m->boot_worker_entry,
             m->boot_first_uninstalled_hook,
             m->boot_fault, m->boot_unhandled_svc, m->boot_service ? m->boot_service : "",
             m->boot_entry, m->boot_stop_pc, m->boot_ok,
             m->frames, m->run_ms, m->probe_ms);
}

void phase0_identity(phase0_metrics *m)
{
    read_package_identity(m);
}

/* A stub that returns 42: mov eax, 42; ret. Kept in a function with no C++
 * objects, because a fault here has to be caught without unwinding. */
typedef int (*codegen_fn)(void);

static int call_codegen(void *code)
{
    __try {
        return ((codegen_fn)code)();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

void phase0_codegen_probe(phase0_metrics *m)
{
    /* mov eax, 42; ret */
    unsigned char code[8] = {0xB8, 42, 0, 0, 0, 0xC3, 0, 0};

    /* The sanctioned pair: read/write, then flip to execute. */
    void *mem = VirtualAllocFromApp(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    m->codegen_fromapp_alloc = mem ? 1 : 0;
    if (mem) {
        memcpy(mem, code, sizeof code);
        DWORD old = 0;
        BOOL flipped = VirtualProtectFromApp(mem, 4096, PAGE_EXECUTE_READ, &old);
        m->codegen_fromapp_exec = flipped ? 1 : 0;
        if (flipped) {
            FlushInstructionCache(GetCurrentProcess(), mem, sizeof code);
            m->codegen_fromapp_value = call_codegen(mem);
        } else {
            m->codegen_fromapp_value = -2;
        }
        VirtualFree(mem, 0, MEM_RELEASE);
    } else {
        m->codegen_fromapp_value = -3;
    }
    phase0_log("codegen: fromapp alloc=%d exec=%d value=%d",
               m->codegen_fromapp_alloc, m->codegen_fromapp_exec, m->codegen_fromapp_value);

    /* The plain Win32 route. */
    void *rwx = VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    m->codegen_rwx_alloc = rwx ? 1 : 0;
    if (rwx) {
        memcpy(rwx, code, sizeof code);
        FlushInstructionCache(GetCurrentProcess(), rwx, sizeof code);
        m->codegen_rwx_value = call_codegen(rwx);
        VirtualFree(rwx, 0, MEM_RELEASE);
    } else {
        m->codegen_rwx_value = -3;
    }
    phase0_log("codegen: rwx alloc=%d value=%d", m->codegen_rwx_alloc, m->codegen_rwx_value);
}

void phase0_check_modules(phase0_metrics *m)
{
    /* Delay-loaded everywhere else, so this is the app's first honest look at
     * what the console provides. Keep the handles: the delay-load thunks reuse
     * the loaded module. */
    struct { const wchar_t *name; int *flag; } wanted[] = {
        {L"d3d11.dll", &m->has_d3d11},
        {L"dxgi.dll", &m->has_dxgi},
        {L"d2d1.dll", &m->has_d2d1},
        {L"DWrite.dll", &m->has_dwrite},
    };
    for (size_t i = 0; i < _countof(wanted); ++i) {
        /* System modules are reachable by name in AppContainer; LoadPackagedLibrary
         * is for modules that shipped inside the package, so it comes second. */
        HMODULE mod = LoadLibraryW(wanted[i].name);
        if (!mod) mod = LoadLibraryExW(wanted[i].name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!mod) mod = LoadPackagedLibrary(wanted[i].name, 0);
        *wanted[i].flag = mod ? 1 : 0;
        phase0_log("module %-12s %s", phase0_utf8(wanted[i].name), mod ? "present" : "MISSING");
    }
}





