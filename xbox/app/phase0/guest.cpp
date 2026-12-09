/* The host half of the Phase 1 seam.
 *
 * The app loads the guest image out of its own package (the AOT delivery path
 * Phase 0 proved), hands it the host services it will need, and calls it. Today
 * the image is guest_stub.cpp; later it is the build-time translation of the
 * game's four libraries. The host code does not change between the two.
 *
 * SPDX-License-Identifier: MIT
 */
#include "phase0.h"

#include "../../guest/pvz2_guest.h"

/* Generated at build time from ScarletNX's cpu.h and from the probe guest's symbol table:
 * the CPU layout translated code expects, and the addresses it was translated for. Neither
 * is a copy of another project's header — see tools/abi_offsets.c. */
#include "snx_offsets.h"
#include "aot_probe_pcs.h"

#include <string.h>

namespace {

/* ---- host services the guest calls ------------------------------------- */

uint64_t host_resolve(const char *name)
{
    if (!name) return 0;
    /* A real build answers from the shim's import table. For the seam test any
     * non-zero value is enough, but the name still has to be one we know, so a
     * nonsense lookup is distinguishable from a good one. */
    static const char *const known[] = {
        "pthread_create", "pthread_join", "malloc", "free", "dlopen", "dlsym",
        "JNI_OnLoad", "eglGetDisplay", "glGetError", "slCreateEngine",
    };
    for (size_t i = 0; i < _countof(known); ++i)
        if (strcmp(name, known[i]) == 0) return 0x7F0000000000ull + i;
    return 0;
}

int host_svc(uint32_t number, uint64_t *args)
{
    (void)args;
    return (int)number;   /* echo, so a wrong dispatch is visible */
}

uint64_t host_export_raw(const char *name, void *fn, const char *signature)
{
    (void)name;
    (void)signature;
    return (uint64_t)(uintptr_t)fn;
}

} /* namespace */

void phase0_guest_probe(phase0_metrics *m)
{
    HMODULE dll = LoadPackagedLibrary(L"pvz2_guest.dll", 0);
    if (dll) {
        strncpy_s(m->guest_via, sizeof m->guest_via, "packaged", _TRUNCATE);
    } else {
        dll = LoadLibraryW(L"pvz2_guest.dll");
        if (dll) strncpy_s(m->guest_via, sizeof m->guest_via, "loadlibrary", _TRUNCATE);
    }
    if (!dll) {
        phase0_log("guest: pvz2_guest.dll not loadable (%lu)", GetLastError());
        return;
    }
    m->guest_loaded = 1;

    pvz2_guest_init_fn init = (pvz2_guest_init_fn)(void *)GetProcAddress(dll, "pvz2_guest_init");
    pvz2_guest_probe_fn probe = (pvz2_guest_probe_fn)(void *)GetProcAddress(dll, "pvz2_guest_probe");
    if (!init || !probe) {
        phase0_log("guest: exports missing (init=%d probe=%d)", init != nullptr, probe != nullptr);
        return;
    }

    pvz2_guest_api api = {};
    api.abi_version = PVZ2_GUEST_ABI;
    api.resolve = host_resolve;
    api.svc = host_svc;
    api.export_raw = host_export_raw;

    pvz2_guest_info info = {};
    m->guest_init = init(&api, &info);
    m->guest_entry = info.entry_pc;
    if (info.build) strncpy_s(m->guest_build, sizeof m->guest_build, info.build, _TRUNCATE);

    const int seed = 7;
    const int expected = ((seed * 1000003) ^ 0x5A5A) & 0x00FFFFFF;
    m->guest_probe_value = probe(seed);
    m->guest_probe_ok = (m->guest_probe_value == expected) ? 1 : 0;

    phase0_log("guest: via=%s init=%d entry=0x%llx probe=%d (expected %d) build=\"%s\" -> %s",
               m->guest_via, m->guest_init, (unsigned long long)m->guest_entry,
               m->guest_probe_value, expected, m->guest_build,
               m->guest_probe_ok ? "SEAM PASS" : "SEAM FAIL");
}

/* The translated image, as the recompiler's linker emits it on Windows: a PE32+ DLL with no
 * imports, .text/.rdata/.bss/.pdata/.reloc, and one export — a function that returns the
 * module's descriptor. The descriptor is how a host finds every translated function, so
 * loading it and reading a sane descriptor is the whole "is this runnable here" question.
 *
 * The layout is the one library.c writes field by field (see Descriptor there). Kept as
 * offsets rather than a shared header on purpose: the image is built by another compiler,
 * from another repository, and this file must not silently change with it. */
namespace {

struct aot_descriptor {
    unsigned int abi;
    unsigned int reserved;
    unsigned long long count;              /* entries: every leader of every function */
    const unsigned long long *addresses;   /* ascending */
    void *const *functions;                /* the function each leader belongs to */
    void *interp;                          /* NULL: nothing is interpreted */
    unsigned char *stale;
};

typedef const struct aot_descriptor *(*aot_descriptor_fn)(void);

/* The ABI the module must have been built with: cpu.h's SNX_ABI at the ScarletNX commit the
 * translator is pinned to. A mismatch means the image and this host disagree about the CPU
 * structure, which is not recoverable at run time. */
const unsigned int kAotAbi = 18;

} /* namespace */

void phase0_aot_probe(phase0_metrics *m)
{
    HMODULE dll = LoadPackagedLibrary(L"pvz2_native.dll", 0);
    if (dll) {
        strncpy_s(m->aot_via, sizeof m->aot_via, "packaged", _TRUNCATE);
    } else {
        dll = LoadLibraryW(L"pvz2_native.dll");
        if (dll) strncpy_s(m->aot_via, sizeof m->aot_via, "loadlibrary", _TRUNCATE);
    }
    if (!dll) {
        phase0_log("aot: pvz2_native.dll not loadable (%lu)", GetLastError());
        return;
    }
    m->aot_loaded = 1;

    aot_descriptor_fn get = (aot_descriptor_fn)(void *)GetProcAddress(dll, "snx_lib_module");
    if (!get) {
        phase0_log("aot: the image exports no snx_lib_module (%lu)", GetLastError());
        return;
    }
    const struct aot_descriptor *d = get();
    if (!d) {
        phase0_log("aot: the descriptor function returned nothing");
        return;
    }
    m->aot_abi = d->abi;
    m->aot_entries = (unsigned int)(d->count > 0xFFFFFFFFull ? 0xFFFFFFFFull : d->count);
    if (d->count && d->addresses && d->functions) {
        m->aot_first_entry = d->addresses[0];
        /* The function pointer has to resolve back to this very module: that proves the loader
         * mapped the code, not that a table merely holds numbers. */
        HMODULE owner = nullptr;
        m->aot_fn_in_image =
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCWSTR)(void *)d->functions[0], &owner)
            && owner == dll;
        m->aot_ok = (d->abi == kAotAbi && m->aot_fn_in_image) ? 1 : 0;
    }

    phase0_log("aot: via=%s abi=%u entries=%u first_entry=0x%llx fn_in_image=%d -> %s",
               m->aot_via, m->aot_abi, m->aot_entries, m->aot_first_entry, m->aot_fn_in_image,
               m->aot_ok ? "IMAGE PASS" : "IMAGE FAIL");
}

/* ---- running translated code ------------------------------------------- */

/* Everything above proves the loader accepts an image. This proves the code in it runs.
 *
 * The image is a guest with nothing in it but arithmetic (tools/probe-guest), so a failure
 * can only be the translation, the loader, or the CPU contract — never the game. The three
 * functions are called through the same dispatch table the real guest will use. */
namespace {

/* Every slot of the runtime table a translated function might call. Filled with one stub:
 * the probe's functions ask for nothing, and a call to a wrong address faults visibly. */
long long rt_stub(void) { return 0; }

/* RtAPI is a table of fixed-size slots; 16 of them covers this contract with room spare. */
const size_t kRtSlots = 16;

struct rt_table {
    long long (*slot[kRtSlots])(void);
};

inline unsigned long long *cpu_x(void *cpu) { return (unsigned long long *)((char *)cpu + SNX_CPU_X); }
inline void cpu_ptr(void *cpu, size_t offset, void *value) { *(void **)((char *)cpu + offset) = value; }
inline void cpu_u64(void *cpu, size_t offset, unsigned long long value)
{
    *(unsigned long long *)((char *)cpu + offset) = value;
}

/* The call itself, in a function with nothing that needs unwinding: a fault has to be caught
 * and reported, not take the app with it. */
int call_guest(void *fn, void *cpu, unsigned long long pc)
{
    __try {
        ((void (*)(void *, unsigned long long))fn)(cpu, pc);
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 1;
    }
}

/* Calls one guest function with its arguments in x0..xN and returns x0. */
int run_function(void **disp, unsigned long long lo, void *cpu, unsigned long long pc,
                 const unsigned long long *args, int nargs, int *fault)
{
    if (pc < lo || (pc & 3)) {
        *fault = 2;
        return 0;
    }
    void *fn = disp[(pc - lo) >> 2];
    if (!fn) {
        *fault = 3;
        return 0;
    }
    void *x = cpu_x(cpu);
    memset(x, 0, 32 * sizeof(unsigned long long));
    for (int i = 0; i < nargs; ++i) ((unsigned long long *)x)[i] = args[i];
    /* the return address: the translated function's RET writes it to cpu->pc */
    ((unsigned long long *)x)[30] = 0xDEADBEEF0ull;
    cpu_u64(cpu, SNX_CPU_PC, pc);
    *fault = call_guest(fn, cpu, pc);
    return (int)((unsigned long long *)x)[0];
}

} /* namespace */

void phase0_exec_probe(phase0_metrics *m)
{
    HMODULE dll = LoadPackagedLibrary(L"snx_probe.dll", 0);
    if (dll) {
        strncpy_s(m->exec_via, sizeof m->exec_via, "packaged", _TRUNCATE);
    } else {
        dll = LoadLibraryW(L"snx_probe.dll");
        if (dll) strncpy_s(m->exec_via, sizeof m->exec_via, "loadlibrary", _TRUNCATE);
    }
    if (!dll) {
        phase0_log("exec: snx_probe.dll not loadable (%lu)", GetLastError());
        return;
    }
    m->exec_loaded = 1;

    aot_descriptor_fn get = (aot_descriptor_fn)(void *)GetProcAddress(dll, "snx_lib_module");
    if (!get) {
        phase0_log("exec: the probe image exports no descriptor (%lu)", GetLastError());
        return;
    }
    const struct aot_descriptor *d = get();
    if (!d || d->abi != kAotAbi || !d->count) {
        phase0_log("exec: descriptor missing or ABI %u (want %u)", d ? d->abi : 0, kAotAbi);
        return;
    }
    m->exec_entries = (unsigned int)(d->count > 0xFFFFFFFFull ? 0xFFFFFFFFull : d->count);

    /* The code range the CPU is given: every entry the descriptor names lies inside it. */
    unsigned long long lo = d->addresses[0], hi = d->addresses[0];
    for (unsigned long long i = 0; i < d->count; ++i) {
        if (d->addresses[i] < lo) lo = d->addresses[i];
        if (d->addresses[i] > hi) hi = d->addresses[i];
    }
    hi += 4;
    const size_t slots = (size_t)((hi - lo) / 4);

    void **disp = (void **)VirtualAlloc(nullptr, slots * sizeof(void *), MEM_COMMIT | MEM_RESERVE,
                                        PAGE_READWRITE);
    /* Guest memory is flat: cpu->mem is the host address of guest address 0, so the
     * allocation has to reach past the highest address the guest uses. */
    const size_t guest_bytes = 0x12000000;   /* just past this guest; the real one needs its own map */
    void *mem = VirtualAlloc(nullptr, guest_bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    void *cpu = VirtualAlloc(nullptr, SNX_CPU_SIZE, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    struct rt_table *rt = (struct rt_table *)VirtualAlloc(nullptr, sizeof(struct rt_table),
                                                          MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!disp || !mem || !cpu || !rt) {
        phase0_log("exec: out of memory (disp=%p mem=%p cpu=%p rt=%p)", disp, mem, cpu, rt);
        return;
    }
    memset(disp, 0, slots * sizeof(void *));
    memset(cpu, 0, SNX_CPU_SIZE);
    for (size_t i = 0; i < kRtSlots; ++i) rt->slot[i] = rt_stub;
    for (unsigned long long i = 0; i < d->count; ++i) {
        unsigned long long a = d->addresses[i];
        if (a < lo || a >= hi || (a & 3)) continue;
        disp[(a - lo) >> 2] = d->functions[i];
    }

    cpu_ptr(cpu, SNX_CPU_MEM, mem);
    cpu_ptr(cpu, SNX_CPU_DISP, disp);
    cpu_u64(cpu, SNX_CPU_CODE_LO, lo);
    cpu_u64(cpu, SNX_CPU_CODE_HI, hi);
    cpu_ptr(cpu, SNX_CPU_RT, rt);

    struct {
        unsigned long long args[2];
        int nargs;
        int expect;
        unsigned long long pc;
        int got;
        int fault;
    } cases[3] = {
        {{5, 0}, 1, 22, SNX_PROBE_MUL3_PC, 0, 0},
        {{100000, 234000}, 2, 334000, SNX_PROBE_ADD_PC, 0, 0},
        {{10, 0}, 1, 45, SNX_PROBE_SUM_PC, 0, 0},
    };
    for (int i = 0; i < 3; ++i)
        cases[i].got = run_function(disp, lo, cpu, cases[i].pc, cases[i].args, cases[i].nargs, &cases[i].fault);

    m->exec_mul3 = cases[0].got;
    m->exec_add = cases[1].got;
    m->exec_sum = cases[2].got;
    m->exec_fault = cases[0].fault ? cases[0].fault : (cases[1].fault ? cases[1].fault : cases[2].fault);
    m->exec_ok = (!m->exec_fault && m->exec_mul3 == 22 && m->exec_add == 334000 && m->exec_sum == 45) ? 1 : 0;

    phase0_log("exec: via=%s entries=%u mul3(5)=%d add(100000,234000)=%lld sum(10)=%d fault=%d -> %s",
               m->exec_via, m->exec_entries, m->exec_mul3, m->exec_add, m->exec_sum, m->exec_fault,
               m->exec_ok ? "EXEC PASS" : "EXEC FAIL");
}
