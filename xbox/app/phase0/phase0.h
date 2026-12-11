/* Phase 0 bring-up: the go/no-go gate for the Xbox target.
 *
 * Answers exactly four questions on the console, and nothing else:
 *   1. does a DLL shipped inside the MSIX load (LoadPackagedLibrary) and execute?
 *   2. what is the real memory budget, both as reported (MemoryManager) and as
 *      measured (how much a commit loop can actually touch)?
 *   3. can we present frames at vsync, and how fast without it?
 *   4. does Windows.Gaming.Input see the pad, and what does it report?
 *
 * Everything is written to phase0-report.json in the app's LocalFolder, so the
 * answer survives even if the overlay cannot draw.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef PHASE0_H
#define PHASE0_H

#include <windows.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- pad ---------------------------------------------------------------- */
enum {
    P0_MENU   = 1u << 0,
    P0_VIEW   = 1u << 1,
    P0_A      = 1u << 2,
    P0_B      = 1u << 3,
    P0_X      = 1u << 4,
    P0_Y      = 1u << 5,
    P0_UP     = 1u << 6,
    P0_DOWN   = 1u << 7,
    P0_LEFT   = 1u << 8,
    P0_RIGHT  = 1u << 9,
    P0_LB     = 1u << 10,
    P0_RB     = 1u << 11,
    P0_LS     = 1u << 12,
    P0_RS     = 1u << 13,
};

typedef struct phase0_pad {
    uint32_t buttons;
    float lx, ly, rx, ry;
    float lt, rt;
} phase0_pad;

/* ---- results ------------------------------------------------------------ */
typedef struct phase0_metrics {
    /* gate 1: packaged code runs */
    int dll_loaded;          /* 1 when LoadPackagedLibrary succeeded */
    int dll_called;          /* 1 when its export returned the expected value */
    int dll_value;
    char dll_build[64];      /* a string read out of the DLL's .rdata */
    char dll_via[16];        /* "packaged", "loadlibrary" or "none" */

    /* gate 2: memory */
    unsigned long long mem_usage;    /* MemoryManager::AppMemoryUsage */
    unsigned long long mem_limit;    /* MemoryManager::AppMemoryUsageLimit (0 = unknown) */
    unsigned long long mem_ceiling;  /* bytes committed and touched by the probe */
    int mem_ceiling_complete;        /* 1 when the probe ran, 0 when skipped */

    /* gate 3: presentation */
    int device_ok;
    int feature_level;       /* D3D_FEATURE_LEVEL as an int, 0 when no device */
    int swapchain_ok;
    int width, height;       /* back buffer */
    int d2d_ok;
    double fps_vsync;
    double fps_free;
    double ms_p50, ms_p99;

    /* what this SystemOS actually ships (0 = the module is not there) */
    int has_d3d11;
    int has_dxgi;
    int has_d2d1;
    int has_dwrite;

    /* gate 4: input */
    int pad_connected;
    uint32_t pad_buttons;
    int pad_samples;         /* frames that saw a reading */

    /* housekeeping */
    unsigned int frames;
    unsigned int run_ms;
    unsigned int probe_ms;            /* when the probe finished, from app start */
    wchar_t app_version[32];
    wchar_t family[128];

    /* Phase 1 prerequisite: can this process create and run code at run time?
     * "Sanctioned" is VirtualAllocFromApp + VirtualProtectFromApp; "rwx" is the
     * plain Win32 allocation desktop allows. A value other than -1 means the stub
     * ran and returned it. */
    int codegen_fromapp_alloc;
    int codegen_fromapp_exec;
    int codegen_fromapp_value;
    int codegen_rwx_alloc;
    int codegen_rwx_value;

    /* The Phase 1 seam: the guest image shipped in the package, initialised with
     * the host services and called back. */
    int guest_loaded;
    int guest_init;               /* 0 from the guest means it accepted the API */
    int guest_probe_value;
    int guest_probe_ok;
    unsigned long long guest_entry;
    char guest_via[16];
    char guest_build[64];

    /* The translated image: the module the build-time translator produced, loaded from the
     * package and asked for its descriptor. This is the part that cannot use a JIT, so it is
     * the part the console has to accept on its own terms. */
    int aot_loaded;
    int aot_ok;                   /* descriptor sane and its code inside the loaded image */
    unsigned int aot_abi;
    unsigned int aot_entries;
    unsigned long long aot_first_entry;
    int aot_fn_in_image;          /* the first translated function really lives in that module */
    char aot_via[16];

    /* Execution: a translated guest with nothing in it but arithmetic, called through the
     * descriptor. If these numbers come back right, translated code runs here. */
    int exec_loaded;
    int exec_ok;
    int exec_fault;               /* which call faulted, 0 for none */
    unsigned int exec_entries;
    int exec_mul3;                /* snx_probe_mul3(5) should be 22 */
    long long exec_add;           /* snx_probe_add(100000, 234000) should be 334000 */
    int exec_sum;                 /* snx_probe_sum(10) should be 45 */
    char exec_via[16];

    /* Guest memory: the probe's two globals, stored and loaded through translated code.
     * The answer decides how the real guest's four libraries get mapped — `cpu->mem` is a
     * flat base (mem = arena - base; the offset placement), or guest addresses must be real
     * host addresses (the image at its own base, mem = 0; the absolute placement). */
    int exec_mem_loaded;          /* 1 when snx_probe.img was read and its size matched */
    unsigned int exec_mem_span;   /* bytes the guest's address space occupies */
    int exec_mem_seed;            /* what .data held: 0x5a5a1234 */
    int exec_mem_put;             /* what the store returned */
    int exec_mem_get;             /* what a later call loaded */
    int exec_mem_fault;
    int exec_mem_ok;              /* the offset placement passed */
    int exec_mem_absolute;        /* 1 passed, 0 failed, -2 the address range was not free */

    /* The real guest: the game's four libraries at the runtime's addresses, their memory
     * image (relocations and host-call stubs in place), and calls that prove the pieces
     * meet. guard1/guard2 are libc++abi's once-guard answers (1, then 0), guard_word what
     * it wrote to guest memory, stub_value what stub 0 answered through the host. */
    int gi_loaded;
    int gi_ok;
    unsigned int gi_entries;
    unsigned int gi_span_mb;
    unsigned int gi_dispatch_mb;
    int gi_guard1, gi_guard2;
    unsigned long long gi_guard_word;
    int gi_stub_value;
    int gi_svc_calls, gi_svc_missing, gi_svc_first;
    int gi_hook_before, gi_hook_after, gi_hook_tramp;  /* 7, 9, 7: the hook self-test */
    int gi_hook_miss;
    int gi_fault;                 /* which call faulted, 0 for none */
    unsigned long long gi_miss_pc, gi_undef_pc;
    int boot_attempted, boot_jni_entered, boot_jni_version, boot_fault, boot_unhandled_svc;
    int boot_nimble_jni_version;
    const char *boot_service;
    unsigned boot_constructors;
    unsigned boot_natives_registered, boot_hooks_installed, boot_hooks_baked;
    unsigned boot_threads_started, boot_threads_exited;
    int boot_ok;
    unsigned long long boot_entry, boot_stop_pc, boot_worker_entry, boot_first_uninstalled_hook;
} phase0_metrics;

/* ---- paths, log, report ------------------------------------------------- */
/* Creates/truncates phase0.log in LocalFolder; safe to call before anything else. */
void phase0_log_start(void);
void phase0_log(const char* fmt, ...);
const char* phase0_utf8(const wchar_t* in);
const wchar_t* phase0_local_folder(void);
/* Writes phase0-report.json beside the log. Call after each probe so a later
 * hang or kill still leaves the last known answer on disk. */
void phase0_report(const phase0_metrics* m);
/* The same report as text, for the channels that do not use a file. */
void phase0_report_text(const phase0_metrics* m, char* out, size_t cap);

/* The report channel that works on this console: a TCP listener the PC connects
 * to, since the portal cannot read our files and Direct2D is missing there. */
void phase0_net_start(void);
void phase0_net_publish(const char* text, size_t len);

/* ---- probes ------------------------------------------------------------- */
int  phase0_load_probe_dll(phase0_metrics* m);          /* gate 1 */
void phase0_memory_probe(phase0_metrics* m);            /* gate 2 */
int  phase0_pad_poll(phase0_pad* out);                  /* gate 4; 1 when a pad was read */
void phase0_identity(phase0_metrics* m);                /* package version and family */
/* Which graphics modules this SystemOS has. Every one of them is delay-loaded,
 * so the app starts and reports even when one is missing. */
void phase0_check_modules(phase0_metrics* m);
/* Runtime code generation, the question Phase 1 turns on. */
void phase0_codegen_probe(phase0_metrics* m);
/* Loads the guest image from the package and exercises the host API contract. */
void phase0_guest_probe(phase0_metrics* m);
void phase0_aot_probe(phase0_metrics* m);
void phase0_exec_probe(phase0_metrics* m);
/* The real guest: its translated image, its memory image, and calls through host stubs. */
void phase0_guest_image_probe(phase0_metrics* m);

/* ---- rendering ---------------------------------------------------------- */
int  phase0_render_create(void* core_window, phase0_metrics* m);  /* IDXGI core window */
int  phase0_render_create_hwnd(void* hwnd, phase0_metrics* m);    /* full-trust window */
void phase0_render_resize(int w, int h);
void phase0_render_frame(float seconds, const phase0_metrics* m, const char* footer);
int  phase0_render_present(int vsync);
void phase0_render_destroy(void);

/* monotonic microseconds */
unsigned long long phase0_now_us(void);

/* The full-trust path: a plain Win32 window, used when the process was started
 * as a full-trust app (runFullTrust) instead of a UWP CoreWindow app. */
int  phase0_fulltrust_main(void);

#ifdef __cplusplus
}
#endif

#endif /* PHASE0_H */


