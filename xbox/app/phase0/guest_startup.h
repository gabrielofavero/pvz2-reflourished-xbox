/* Shared by the Xbox host and the desktop AOT probe. The startup check stops at
 * the first Android service it cannot provide. SPDX-License-Identifier: MIT */
#ifndef GUEST_STARTUP_H
#define GUEST_STARTUP_H

#ifdef SNX_GUEST_CTORS_BEFORE_JNI

#include <locale.h>
#include <stdio.h>

enum {
    STARTUP_VM_GET_ENV = 3840,
    STARTUP_JNI_BASE = 3848,
    STARTUP_JNI_SLOTS = 233,
};

#define STARTUP_EXCEPTION ((DWORD)0xE0565A32)

typedef struct {
    int attempted;
    unsigned constructors;
    int jni_entered;
    int jni_version;
    int fault;
    int unhandled_svc;
    unsigned long long entry;
    char detail[128];
} guest_startup_result;

typedef struct startup_exit_callback {
    unsigned long long function, argument, dso;
    struct startup_exit_callback *next;
} startup_exit_callback;

typedef struct {
    guest_startup_result *result;
    HANDLE heap;
    unsigned long long vm;
    unsigned long long env;
    unsigned long long armcap_value;
    startup_exit_callback *exit_callbacks;
    _locale_t c_locale;
    unsigned long long thread_locale;
    DWORD pthread_key;
    int have_pthread_key;
} guest_startup_state;

static guest_startup_state startup;

static const char *startup_service_name(int imm)
{
    if (imm < 0) return "none";
    if (imm == STARTUP_JNI_BASE + 6) return "JNI.FindClass";
    if (imm >= STARTUP_JNI_BASE && imm < STARTUP_JNI_BASE + STARTUP_JNI_SLOTS)
        return "JNI environment";
    if (imm >= STARTUP_VM_GET_ENV && imm < STARTUP_JNI_BASE) return "JavaVM";
    if (imm < SNX_GUEST_STUB_COUNT && kStubSymbols[imm]) return kStubSymbols[imm];
    return "unknown";
}

static void *startup_host_ptr(void *cpu, unsigned long long address)
{
    return (void *)((uintptr_t)*(void **)((char *)cpu + SNX_CPU_MEM) + (uintptr_t)address);
}

static void startup_stop(void)
{
    if (startup.result) RaiseException(STARTUP_EXCEPTION, EXCEPTION_NONCONTINUABLE, 0, NULL);
}

static void startup_svc(void *cpu, uint32_t imm)
{
    unsigned long long *x = cpu_x(cpu);
    const char *name = imm < SNX_GUEST_STUB_COUNT ? kStubSymbols[imm] : NULL;
    if (imm == STARTUP_VM_GET_ENV && x[0] == startup.vm) {
        const uint32_t version = (uint32_t)x[2];
        if (version != 0x10002 && version != 0x10004 && version != 0x10006) {
            x[0] = (uint32_t)-3;  /* JNI_EVERSION */
        } else {
            *(unsigned long long *)startup_host_ptr(cpu, x[1]) = startup.env;
            x[0] = 0;
        }
        return;
    }
    if (name && (!strcmp(name, "malloc") || !strcmp(name, "calloc"))) {
        const int zero = name[0] == 'c';
        size_t bytes = (size_t)x[0];
        void *ptr = NULL;
        if (!zero || !x[1] || bytes <= SIZE_MAX / x[1]) {
            if (zero) bytes *= (size_t)x[1];
            ptr = HeapAlloc(startup.heap, zero ? HEAP_ZERO_MEMORY : 0, bytes ? bytes : 1);
        }
        x[0] = ptr ? (uintptr_t)ptr - (uintptr_t)startup_host_ptr(cpu, 0) : 0;
        return;
    }
    if (name && !strcmp(name, "free")) {
        if (x[0]) HeapFree(startup.heap, 0, startup_host_ptr(cpu, x[0]));
        return;
    }
    if (name && !strcmp(name, "__cxa_atexit")) {
        /* Preserve the guest registrations for this process. The startup check
         * discards the whole process state when it stops. */
        startup_exit_callback *callback = (startup_exit_callback *)HeapAlloc(
            startup.heap, 0, sizeof *callback);
        if (!callback) {
            x[0] = (uint32_t)-1;
            return;
        }
        callback->function = x[0];
        callback->argument = x[1];
        callback->dso = x[2];
        callback->next = startup.exit_callbacks;
        startup.exit_callbacks = callback;
        x[0] = 0;
        return;
    }
    if (name && !strcmp(name, "newlocale") && (!x[2] || x[2] == (uintptr_t)startup.c_locale)) {
        const char *locale_name = (const char *)startup_host_ptr(cpu, x[1]);
        if (!strcmp(locale_name, "C") || !strcmp(locale_name, "POSIX")) {
            if (!startup.c_locale) startup.c_locale = _create_locale(LC_ALL, "C");
            x[0] = (uintptr_t)startup.c_locale;
            return;
        }
    }
    if (name && !strcmp(name, "freelocale") && x[0] == (uintptr_t)startup.c_locale) return;
    if (name && !strcmp(name, "uselocale") &&
        (!x[0] || x[0] == (uintptr_t)startup.c_locale || x[0] == UINT64_MAX)) {
        const unsigned long long previous = startup.thread_locale;
        if (x[0]) startup.thread_locale = x[0];
        x[0] = previous;
        return;
    }
    if (name && !strcmp(name, "mbtowc")) {
        if (!x[1]) {
            x[0] = 0; /* The C locale has no shift state. */
            return;
        }
        if (!x[2]) {
            x[0] = (uint32_t)-1;
            return;
        }
        const unsigned char c = *(const unsigned char *)startup_host_ptr(cpu, x[1]);
        if (c < 128) {
            if (x[0]) *(uint32_t *)startup_host_ptr(cpu, x[0]) = c;
            x[0] = c ? 1 : 0;
            return;
        }
    }
    if (name && !strcmp(name, "__ctype_get_mb_cur_max")) {
        x[0] = 1; /* C locale */
        return;
    }
    if (name && !strcmp(name, "gettimeofday") && !x[1]) {
        FILETIME time;
        GetSystemTimePreciseAsFileTime(&time);
        const uint64_t ticks = (((uint64_t)time.dwHighDateTime << 32) | time.dwLowDateTime)
                               - UINT64_C(116444736000000000);
        int64_t *tv = (int64_t *)startup_host_ptr(cpu, x[0]);
        tv[0] = (int64_t)(ticks / 10000000);
        tv[1] = (int64_t)(ticks % 10000000 / 10);
        x[0] = 0;
        return;
    }
    if (name && !strcmp(name, "wcslen")) {
        const uint32_t *start = (const uint32_t *)startup_host_ptr(cpu, x[0]);
        const uint32_t *end = start;
        while (*end) ++end;
        x[0] = (unsigned long long)(end - start);
        return;
    }
    if (name && !strcmp(name, "wmemcpy") && x[2] <= SIZE_MAX / sizeof(uint32_t)) {
        memcpy(startup_host_ptr(cpu, x[0]), startup_host_ptr(cpu, x[1]),
               (size_t)x[2] * sizeof(uint32_t));
        return;
    }
    if (name && !strcmp(name, "wcscmp")) {
        const uint32_t *a = (const uint32_t *)startup_host_ptr(cpu, x[0]);
        const uint32_t *b = (const uint32_t *)startup_host_ptr(cpu, x[1]);
        while (*a && *a == *b) { ++a; ++b; }
        x[0] = (uint32_t)((*a > *b) - (*a < *b));
        return;
    }
    if (name && !strcmp(name, "strlen")) {
        x[0] = strlen((const char *)startup_host_ptr(cpu, x[0]));
        return;
    }
    if (name && !strcmp(name, "memcmp")) {
        x[0] = (uint32_t)memcmp(startup_host_ptr(cpu, x[0]), startup_host_ptr(cpu, x[1]),
                                (size_t)x[2]);
        return;
    }
    if (name && !strcmp(name, "getenv")) {
        const char *key = (const char *)startup_host_ptr(cpu, x[0]);
        x[0] = !strcmp(key, "OPENSSL_armcap") ? startup.armcap_value : 0;
        return;
    }
    if (name && !strcmp(name, "strtoul") && !x[1]) {
        x[0] = _strtoui64((const char *)startup_host_ptr(cpu, x[0]), NULL, (int)x[2]);
        return;
    }
    if (name && !strcmp(name, "getauxval")) {
        switch (x[0]) {
        case 6: x[0] = 4096; return; /* AT_PAGESZ */
        case 16: x[0] = 3; return;   /* AT_HWCAP: FP and ASIMD */
        case 23:                    /* AT_SECURE */
        case 26: x[0] = 0; return;   /* AT_HWCAP2 */
        }
    }
    if (name && !strcmp(name, "memset")) {
        memset(startup_host_ptr(cpu, x[0]), (int)x[1], (size_t)x[2]);
        return;
    }
    if (name && (!strcmp(name, "memcpy") || !strcmp(name, "memmove"))) {
        memmove(startup_host_ptr(cpu, x[0]), startup_host_ptr(cpu, x[1]), (size_t)x[2]);
        return;
    }
    if (name && (!strcmp(name, "pthread_mutex_lock") || !strcmp(name, "pthread_mutex_unlock"))) {
        /* The startup check runs one guest thread. Track its lock depth in the
         * mutex object and stop if a normal mutex would block that thread. */
        uint32_t *mutex = (uint32_t *)startup_host_ptr(cpu, x[0]);
        const unsigned type = (mutex[0] >> 14) & 3;
        if (!strcmp(name, "pthread_mutex_unlock")) {
            x[0] = mutex[1] ? 0 : 1; /* EPERM */
            if (mutex[1]) --mutex[1];
            return;
        }
        if (!mutex[1] || type == 1) {
            ++mutex[1];
            x[0] = 0;
            return;
        }
        if (type == 2) {
            x[0] = 35; /* EDEADLK */
            return;
        }
    }
    if (name && !strcmp(name, "pthread_cond_broadcast")) {
        /* Only this thread is running and the check stops on any condition wait. */
        x[0] = 0;
        return;
    }
    if (name && !strcmp(name, "pthread_key_create") && !startup.have_pthread_key) {
        /* The startup probe never exits the guest thread. Its key destructor
         * would run on a guest pthread_exit, which still stops the probe. */
        startup.pthread_key = TlsAlloc();
        if (startup.pthread_key != TLS_OUT_OF_INDEXES) {
            *(uint32_t *)startup_host_ptr(cpu, x[0]) = startup.pthread_key;
            startup.have_pthread_key = 1;
            x[0] = 0;
            return;
        }
    }
    if (imm == STARTUP_JNI_BASE + 6) {
        snprintf(startup.result->detail, sizeof startup.result->detail, "%.127s",
                 (const char *)startup_host_ptr(cpu, x[1]));
    }
    startup.result->unhandled_svc = (int)imm;
    startup_stop();
}

typedef int (*startup_call)(void **disp, unsigned long long lo, void *cpu,
                            unsigned long long pc, const unsigned long long *args,
                            int nargs, int *fault);

static guest_startup_result startup_run(void **disp, unsigned long long lo, void *cpu,
                                        unsigned long long scratch, startup_call call)
{
    guest_startup_result result = {0};
    result.attempted = 1;
    result.unhandled_svc = -1;
    if (SNX_GUEST_STUB_COUNT < STARTUP_JNI_BASE + STARTUP_JNI_SLOTS) {
        result.fault = 4;
        return result;
    }
    startup.heap = HeapCreate(0, 0, 0);
    if (!startup.heap) {
        result.fault = 4;
        return result;
    }
    startup.result = &result;
    startup.thread_locale = UINT64_MAX; /* LC_GLOBAL_LOCALE */

    /* These are guest pointers to guest tables, with translated SVC stubs as entries. */
    const unsigned long long vm_table = scratch + 0x1000;
    const unsigned long long env_table = scratch + 0x1100;
    startup.vm = scratch + 0x120;
    startup.env = scratch + 0x128;
    *(unsigned long long *)startup_host_ptr(cpu, startup.vm) = vm_table;
    *(unsigned long long *)startup_host_ptr(cpu, startup.env) = env_table;
    unsigned long long *vm = (unsigned long long *)startup_host_ptr(cpu, vm_table);
    unsigned long long *env = (unsigned long long *)startup_host_ptr(cpu, env_table);
    for (unsigned i = 3; i < 8; ++i)
        vm[i] = SNX_GUEST_STUB_BASE + 8ull * (i == 6 ? STARTUP_VM_GET_ENV : STARTUP_VM_GET_ENV + i - 2);
    for (unsigned i = 4; i < STARTUP_JNI_SLOTS; ++i)
        env[i] = SNX_GUEST_STUB_BASE + 8ull * (STARTUP_JNI_BASE + i);
    cpu_u64(cpu, SNX_CPU_TPIDR, scratch + 0x2000);

    /* The upstream driver initializes dependencies and the game, calls the game's
     * JNI_OnLoad, and then initializes the mod so its hooks see registered natives. */
    const unsigned long long argv = scratch + 0x2100;
    const unsigned long long envp = argv + 16;
    const unsigned long long arg0 = envp + 16;
    const unsigned long long armcap = arg0 + sizeof "app_process64";
    *(unsigned long long *)startup_host_ptr(cpu, argv) = arg0;
    *(unsigned long long *)startup_host_ptr(cpu, envp) = armcap;
    memcpy(startup_host_ptr(cpu, arg0), "app_process64", sizeof "app_process64");
    /* Select OpenSSL's portable routines. Its ARM feature probes rely on Unix
     * signal delivery around optional CPU instructions. */
    memcpy(startup_host_ptr(cpu, armcap), "OPENSSL_armcap=0", sizeof "OPENSSL_armcap=0");
    startup.armcap_value = armcap + sizeof "OPENSSL_armcap=" - 1;
    const unsigned long long ctor_args[] = {1, argv, envp};
    const unsigned long long jni_args[] = {startup.vm, 0};
    const size_t count = sizeof kGuestConstructors / sizeof *kGuestConstructors - 1;
    for (size_t i = 0; i <= count; ++i) {
        if (i == SNX_GUEST_CTORS_BEFORE_JNI) {
            result.entry = SNX_GUEST_JNI_ONLOAD_PC;
            const int version = call(disp, lo, cpu, result.entry, jni_args, 2, &result.fault);
            result.jni_entered = result.fault < 2;
            if (result.fault) break;
            result.jni_version = version;
            if (version != 0x10006) break;
        }
        if (i == count) {
            result.entry = 0;
            break;
        }
        result.entry = kGuestConstructors[i + 1];
        call(disp, lo, cpu, result.entry, ctor_args, 3, &result.fault);
        if (result.fault) break;
        ++result.constructors;
    }

    if (startup.have_pthread_key) TlsFree(startup.pthread_key);
    if (startup.c_locale) _free_locale(startup.c_locale);
    HeapDestroy(startup.heap);
    memset(&startup, 0, sizeof startup);
    return result;
}

#endif /* SNX_GUEST_CTORS_BEFORE_JNI */
#endif /* GUEST_STARTUP_H */
