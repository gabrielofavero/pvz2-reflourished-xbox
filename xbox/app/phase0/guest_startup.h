/* Shared by the Xbox host and the desktop AOT probe. The startup check stops at
 * the first Android service it cannot provide. SPDX-License-Identifier: MIT */
#ifndef GUEST_STARTUP_H
#define GUEST_STARTUP_H

#ifdef SNX_GUEST_CTORS_BEFORE_JNI

#pragma comment(lib, "bcrypt.lib")

enum {
    STARTUP_VM_GET_ENV = 3840,
    STARTUP_JNI_BASE = 3848,
    STARTUP_JNI_SLOTS = 233,
    JNI_FIND_CLASS = 6,
    JNI_NEW_GLOBAL_REF = 21,
    JNI_DELETE_LOCAL_REF = 23,
    JNI_GET_METHOD_ID = 33,
    JNI_CALL_OBJECT_METHOD_V = 35,
    JNI_REGISTER_NATIVES = 215,
    JNI_EXCEPTION_CHECK = 228,
    JNI_VERSION_1_4 = 0x10004,
    JNI_VERSION_1_6 = 0x10006,
    STARTUP_RANDOM_FD = 3,
};

enum {
    CLASS_GAME_APP = 1,
    CLASS_DOWNLOADER,
    CLASS_ACTIVITY,
    CLASS_NIMBLE_CALLBACK,
    CLASS_CLASS,
    CLASS_CLASS_LOADER,
    REF_CLASS_LOADER,
    METHOD_GET_CLASS_LOADER,
    METHOD_LOAD_CLASS,
};

#define STARTUP_EXCEPTION ((DWORD)0xE0565A32)

typedef struct {
    int attempted;
    unsigned constructors;
    int jni_entered;
    int jni_version;
    int nimble_jni_version;
    unsigned natives_registered;
    unsigned hooks_installed;
    int ok;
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
    uint32_t flags, padding;
    uint64_t handler, mask, restorer;
} startup_sigaction;

typedef struct {
    uint32_t flags, padding;
    uint64_t stack_base, stack_size, guard_size;
    int32_t policy, priority;
    char reserved[16];
} startup_thread_attr;

/* The native declarations used during libPVZ2's JNI_OnLoad, verified against
 * the pinned APK. The initialization signature also matches Darwin's driver. */
#define SEXY_FRAMEWORK "com/popcap/SexyAppFramework/"
static const char *const kStartupClasses[] = {
    NULL,  /* JNI null handle */
    SEXY_FRAMEWORK "AndroidGameApp",
    "com/popcap/PvZ2/PvZ2DownloaderService",
    SEXY_FRAMEWORK "SexyAppFrameworkActivity",
    "com/ea/nimble/bridge/BaseNativeCallback",
    "java/lang/Class",
    "java/lang/ClassLoader",
};
static const struct {
    unsigned class_handle;
    const char *name;
    const char *signature;
} kStartupNatives[] = {
    {CLASS_GAME_APP, "Native_GameAppInitialize", "(L" SEXY_FRAMEWORK "AndroidSurfaceView;"
        "L" SEXY_FRAMEWORK "AndroidHttpProxy;L" SEXY_FRAMEWORK "cloud/Cloud;"
        "L" SEXY_FRAMEWORK "GooglePlay/GooglePlayConnect;"
        "L" SEXY_FRAMEWORK "GooglePlay/GooglePlayAchievements;"
        "L" SEXY_FRAMEWORK "GooglePlay/GooglePlayLeaderboard;"
        "L" SEXY_FRAMEWORK "AndroidNotification;)Z"},
    {CLASS_GAME_APP, "Native_GameAppTeardown", "()V"},
    {CLASS_DOWNLOADER, "Native_getGooglePlayAPIKey", "()Ljava/lang/String;"},
    {CLASS_ACTIVITY, "Native_createNativeApplicationLifecycleObserver", "()V"},
};
#undef SEXY_FRAMEWORK

#define STARTUP_NATIVE_COUNT (sizeof kStartupNatives / sizeof *kStartupNatives)

typedef struct {
    guest_startup_result *result;
    HANDLE heap;
    unsigned long long vm;
    unsigned long long env;
    unsigned long long armcap_value;
    unsigned long long guest_errno;
    unsigned long long guest_lconv;
    unsigned long long native_pc[STARTUP_NATIVE_COUNT];
    void **dispatch;
    unsigned long long code_lo, code_hi;
    unsigned long long maps_handle;
    size_t maps_cursor, maps_size;
    char maps[512];
    int random_open;
    startup_sigaction signals[65];
    startup_exit_callback *exit_callbacks;
    _locale_t c_locale;
    unsigned long long thread_locale;
    DWORD pthread_keys[8];
    unsigned pthread_key_count;
} guest_startup_state;

static guest_startup_state startup;

static const char *startup_service_name(int imm)
{
    if (imm < 0) return "none";
    if (imm == STARTUP_JNI_BASE + JNI_FIND_CLASS) return "JNI.FindClass";
    if (imm == STARTUP_JNI_BASE + JNI_GET_METHOD_ID) return "JNI.GetMethodID";
    if (imm == STARTUP_JNI_BASE + JNI_CALL_OBJECT_METHOD_V) return "JNI.CallObjectMethodV";
    if (imm == STARTUP_JNI_BASE + JNI_REGISTER_NATIVES) return "JNI.RegisterNatives";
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

static int startup_has_code(unsigned long long pc)
{
    return pc >= startup.code_lo && pc < startup.code_hi && !(pc & 3) &&
           startup.dispatch[(pc - startup.code_lo) >> 2] != NULL;
}

static void startup_hook_failure(uint32_t imm, unsigned long long site,
                                 unsigned long long replacement)
{
    if (!startup.result) return;
    startup.result->unhandled_svc = (int)imm;
    snprintf(startup.result->detail, sizeof startup.result->detail,
             "hook site 0x%llx, replacement 0x%llx", site, replacement);
    startup_stop();
}

static int startup_jni(void *cpu, unsigned slot, unsigned long long *x)
{
    if (x[0] != startup.env) return 0;
    const size_t class_count = sizeof kStartupClasses / sizeof *kStartupClasses;
    if (slot == JNI_FIND_CLASS && x[1]) {
        const char *name = (const char *)startup_host_ptr(cpu, x[1]);
        for (size_t i = 1; i < class_count; ++i) {
            if (!strcmp(kStartupClasses[i], name)) {
                x[0] = i;
                return 1;
            }
        }
        snprintf(startup.result->detail, sizeof startup.result->detail, "%.127s", name);
    }
    /* The class handles are immutable and live for the entire guest startup. */
    if (slot == JNI_NEW_GLOBAL_REF && x[1] <= REF_CLASS_LOADER) {
        x[0] = x[1];
        return 1;
    }
    if (slot == JNI_DELETE_LOCAL_REF && x[1] <= REF_CLASS_LOADER) return 1;
    if (slot == JNI_GET_METHOD_ID && x[1] && x[1] < class_count && x[2] && x[3]) {
        const char *name = (const char *)startup_host_ptr(cpu, x[2]);
        const char *sig = (const char *)startup_host_ptr(cpu, x[3]);
        if (x[1] == CLASS_CLASS && !strcmp(name, "getClassLoader") &&
            !strcmp(sig, "()Ljava/lang/ClassLoader;")) {
            x[0] = METHOD_GET_CLASS_LOADER;
            return 1;
        }
        if (x[1] == CLASS_CLASS_LOADER && !strcmp(name, "loadClass") &&
            !strcmp(sig, "(Ljava/lang/String;)Ljava/lang/Class;")) {
            x[0] = METHOD_LOAD_CLASS;
            return 1;
        }
        snprintf(startup.result->detail, sizeof startup.result->detail, "%.48s.%.30s %.40s",
                 kStartupClasses[x[1]], name, sig);
    }
    if (slot == JNI_CALL_OBJECT_METHOD_V && x[1] == CLASS_NIMBLE_CALLBACK &&
        x[2] == METHOD_GET_CLASS_LOADER) {
        x[0] = REF_CLASS_LOADER;
        return 1;
    }
    if (slot == JNI_EXCEPTION_CHECK) {
        x[0] = 0;
        return 1;
    }
    if (slot == JNI_REGISTER_NATIVES && x[1] && x[1] < class_count &&
        x[2] && (uint32_t)x[3] <= STARTUP_NATIVE_COUNT) {
        unsigned long long pending[STARTUP_NATIVE_COUNT];
        memcpy(pending, startup.native_pc, sizeof pending);
        const unsigned long long *methods = (const unsigned long long *)startup_host_ptr(cpu, x[2]);
        for (unsigned i = 0; i < (uint32_t)x[3]; ++i, methods += 3) {
            if (!methods[0] || !methods[1]) return 0;
            const char *name = (const char *)startup_host_ptr(cpu, methods[0]);
            const char *sig = (const char *)startup_host_ptr(cpu, methods[1]);
            size_t index;
            for (index = 0; index < STARTUP_NATIVE_COUNT; ++index) {
                if (kStartupNatives[index].class_handle == x[1] &&
                    !strcmp(kStartupNatives[index].name, name) &&
                    !strcmp(kStartupNatives[index].signature, sig)) break;
            }
            if (index == STARTUP_NATIVE_COUNT || !startup_has_code(methods[2])) {
                snprintf(startup.result->detail, sizeof startup.result->detail,
                         "%.72s %.36s @ 0x%llx", name, sig, methods[2]);
                return 0;
            }
            pending[index] = methods[2];
        }
        memcpy(startup.native_pc, pending, sizeof pending);
        x[0] = 0;
        return 1;
    }
    return 0;
}

static void startup_set_errno(void *cpu, int error)
{
    *(int32_t *)startup_host_ptr(cpu, startup.guest_errno) = error;
}

static void startup_mbsrtowcs(void *cpu, unsigned long long *x)
{
    unsigned long long *source = (unsigned long long *)startup_host_ptr(cpu, x[1]);
    const unsigned char *in = (const unsigned char *)startup_host_ptr(cpu, *source);
    uint32_t *out = x[0] ? (uint32_t *)startup_host_ptr(cpu, x[0]) : NULL;
    const size_t capacity = out ? (size_t)x[2] : SIZE_MAX;
    size_t count = 0;
    while (count < capacity) {
        if (in[count] >= 128) {
            if (out) *source += count;
            startup_set_errno(cpu, 84); /* EILSEQ in Bionic */
            x[0] = UINT64_MAX;
            return;
        }
        if (out) out[count] = in[count];
        if (!in[count]) {
            if (out) *source = 0;
            x[0] = count;
            return;
        }
        ++count;
    }
    if (out) *source += count;
    x[0] = count;
}

static int startup_maps(void *cpu, const char *name, unsigned long long *x)
{
    if (!strcmp(name, "fopen") && x[0] && x[1] &&
        !strcmp((const char *)startup_host_ptr(cpu, x[0]), "/proc/self/maps")) {
        const char *mode = (const char *)startup_host_ptr(cpu, x[1]);
        if (strcmp(mode, "r") && strcmp(mode, "rt")) return 0;
        startup.maps_size = 0;
        for (size_t i = 0; i < sizeof kGuestModules / sizeof *kGuestModules; ++i) {
            const struct guest_module *module = &kGuestModules[i];
            const size_t space = sizeof startup.maps - startup.maps_size;
            const int written = snprintf(startup.maps + startup.maps_size, space,
                "%llx-%llx r-xp 00000000 00:00 0 /lib/%s\n",
                module->base, module->base + module->span, module->name);
            if (written < 0 || (size_t)written >= space) return 0;
            startup.maps_size += written;
        }
        startup.maps_cursor = 0;
        x[0] = startup.maps_handle;
        return 1;
    }
    if (!strcmp(name, "fgets") && x[2] == startup.maps_handle && x[0] && (int32_t)x[1] > 0) {
        if (startup.maps_cursor == startup.maps_size) {
            x[0] = 0;
            return 1;
        }
        char *out = (char *)startup_host_ptr(cpu, x[0]);
        size_t i = 0;
        while (i + 1 < (uint32_t)x[1] && startup.maps_cursor < startup.maps_size) {
            if ((out[i++] = startup.maps[startup.maps_cursor++]) == '\n') break;
        }
        out[i] = 0;
        return 1;
    }
    if (!strcmp(name, "fclose") && x[0] == startup.maps_handle) {
        startup.maps_cursor = startup.maps_size = 0;
        x[0] = 0;
        return 1;
    }
    return 0;
}

static void startup_svc(void *cpu, uint32_t imm)
{
    unsigned long long *x = cpu_x(cpu);
    const char *name = imm < SNX_GUEST_STUB_COUNT ? kStubSymbols[imm] : NULL;
    if (imm == STARTUP_VM_GET_ENV && x[0] == startup.vm && x[1]) {
        const uint32_t version = (uint32_t)x[2];
        if (version != 0x10002 && version != JNI_VERSION_1_4 && version != JNI_VERSION_1_6) {
            x[0] = (uint32_t)-3;  /* JNI_EVERSION */
        } else {
            *(unsigned long long *)startup_host_ptr(cpu, x[1]) = startup.env;
            x[0] = 0;
        }
        return;
    }
    if (imm >= STARTUP_JNI_BASE && imm < STARTUP_JNI_BASE + STARTUP_JNI_SLOTS &&
        startup_jni(cpu, imm - STARTUP_JNI_BASE, x)) return;
    if (name && startup_maps(cpu, name, x)) return;
    if (name && !strcmp(name, "__errno")) {
        x[0] = startup.guest_errno;
        return;
    }
    if (name && !strcmp(name, "sigaction")) {
        const uint32_t sig = (uint32_t)x[0];
        if (!sig || sig >= sizeof startup.signals / sizeof *startup.signals ||
            (x[1] && (sig == 9 || sig == 19))) {
            startup_set_errno(cpu, 22); /* EINVAL */
            x[0] = (uint32_t)-1;
            return;
        }
        /* Save the guest disposition. Windows exceptions are handled by the host. */
        const startup_sigaction old = startup.signals[sig];
        if (x[1]) startup.signals[sig] = *(const startup_sigaction *)startup_host_ptr(cpu, x[1]);
        if (x[2]) *(startup_sigaction *)startup_host_ptr(cpu, x[2]) = old;
        x[0] = 0;
        return;
    }
    if (name && !strcmp(name, "mprotect")) {
        const struct guest_module *mod = &kGuestModules[3];
        const unsigned long long end = mod->base + mod->span;
        /* The mod prepares trampoline storage in its own writable AOT data.
         * The precompiled code and baked hook trampolines already execute. */
        if (x[0] >= mod->base && x[0] < end && !(x[0] & 4095) &&
            x[1] <= end - x[0] && x[2] == 7) {
            x[0] = 0;
            return;
        }
    }
    if (name && !strcmp(name, "open") && x[0] && !x[1] && !startup.random_open &&
        !strcmp((const char *)startup_host_ptr(cpu, x[0]), "/dev/urandom")) {
        startup.random_open = 1;
        x[0] = STARTUP_RANDOM_FD;
        return;
    }
    if (name && !strcmp(name, "read") && x[0] == STARTUP_RANDOM_FD && startup.random_open) {
        const ULONG count = x[2] > ULONG_MAX ? ULONG_MAX : (ULONG)x[2];
        if (!count || BCryptGenRandom(NULL, (PUCHAR)startup_host_ptr(cpu, x[1]), count,
                                       BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0) {
            x[0] = count;
        } else {
            startup_set_errno(cpu, 5); /* EIO */
            x[0] = UINT64_MAX;
        }
        return;
    }
    if (name && !strcmp(name, "close") && x[0] == STARTUP_RANDOM_FD && startup.random_open) {
        startup.random_open = 0;
        x[0] = 0;
        return;
    }
    if (name && !strcmp(name, "strstr")) {
        const char *haystack = (const char *)startup_host_ptr(cpu, x[0]);
        const char *needle = (const char *)startup_host_ptr(cpu, x[1]);
        const char *found = strstr(haystack, needle);
        x[0] = found ? x[0] + (found - haystack) : 0;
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
    if (name && !strcmp(name, "mbsrtowcs")) {
        startup_mbsrtowcs(cpu, x);
        return;
    }
    if (name && !strcmp(name, "wctob")) {
        if (x[0] >= 128) x[0] = (uint32_t)-1;
        return;
    }
    if (name && !strcmp(name, "btowc")) {
        if (x[0] >= 128) x[0] = (uint32_t)-1; /* Bionic WEOF */
        return;
    }
    if (name && !strcmp(name, "__ctype_get_mb_cur_max")) {
        x[0] = 1; /* C locale */
        return;
    }
    if (name && !strcmp(name, "localeconv")) {
        x[0] = startup.guest_lconv;
        return;
    }
    if (name && x[1] == (uintptr_t)startup.c_locale) {
        if (!strcmp(name, "toupper_l")) {
            x[0] = (uint32_t)_toupper_l((int)x[0], startup.c_locale);
            return;
        }
        if (!strcmp(name, "tolower_l")) {
            x[0] = (uint32_t)_tolower_l((int)x[0], startup.c_locale);
            return;
        }
        if (!strcmp(name, "iswspace_l")) {
            x[0] = x[0] < 128 ? (uint32_t)_isspace_l((int)x[0], startup.c_locale) : 0;
            return;
        }
        if (!strcmp(name, "iswdigit_l")) {
            x[0] = x[0] >= '0' && x[0] <= '9';
            return;
        }
        if (!strcmp(name, "towupper_l")) {
            if (x[0] < 128) x[0] = (uint32_t)_toupper_l((int)x[0], startup.c_locale);
            return;
        }
        if (!strcmp(name, "towlower_l")) {
            if (x[0] < 128) x[0] = (uint32_t)_tolower_l((int)x[0], startup.c_locale);
            return;
        }
    }
    if (name && !strcmp(name, "strftime_l") && x[4] == (uintptr_t)startup.c_locale) {
        const int32_t *in = (const int32_t *)startup_host_ptr(cpu, x[3]);
        const struct tm time = {in[0], in[1], in[2], in[3], in[4], in[5], in[6], in[7], in[8]};
        x[0] = _strftime_l((char *)startup_host_ptr(cpu, x[0]), (size_t)x[1],
                           (const char *)startup_host_ptr(cpu, x[2]), &time, startup.c_locale);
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
    if (name && (!strcmp(name, "wmemcpy") || !strcmp(name, "wmemmove")) &&
        x[2] <= SIZE_MAX / sizeof(uint32_t)) {
        memmove(startup_host_ptr(cpu, x[0]), startup_host_ptr(cpu, x[1]),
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
    if (name && !strcmp(name, "strcmp")) {
        x[0] = (uint32_t)strcmp((const char *)startup_host_ptr(cpu, x[0]),
                               (const char *)startup_host_ptr(cpu, x[1]));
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
    if (name && (!strcmp(name, "strtoul") || !strcmp(name, "strtoull"))) {
        const char *start = (const char *)startup_host_ptr(cpu, x[0]);
        char *end;
        const unsigned long long value = _strtoui64(start, &end, (int)x[2]);
        if (x[1]) *(unsigned long long *)startup_host_ptr(cpu, x[1]) = x[0] + (end - start);
        x[0] = value;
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
    if (name && !strcmp(name, "pthread_mutexattr_init")) {
        *(uint32_t *)startup_host_ptr(cpu, x[0]) = 0;
        x[0] = 0;
        return;
    }
    if (name && !strcmp(name, "pthread_mutexattr_destroy")) {
        x[0] = 0;
        return;
    }
    if (name && !strcmp(name, "pthread_mutexattr_settype")) {
        const uint32_t type = (uint32_t)x[1];
        if (type <= 2) *(uint32_t *)startup_host_ptr(cpu, x[0]) = type;
        x[0] = type <= 2 ? 0 : 22; /* EINVAL */
        return;
    }
    if (name && !strcmp(name, "pthread_mutex_init")) {
        const uint32_t type = x[1] ? *(const uint32_t *)startup_host_ptr(cpu, x[1]) : 0;
        uint32_t *mutex = (uint32_t *)startup_host_ptr(cpu, x[0]);
        memset(mutex, 0, 40);  /* Bionic LP64 pthread_mutex_t */
        mutex[0] = type << 14;
        x[0] = 0;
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
    if (name && !strcmp(name, "pthread_cond_init") && !x[1]) {
        memset(startup_host_ptr(cpu, x[0]), 0, 48); /* Bionic LP64 pthread_cond_t */
        x[0] = 0;
        return;
    }
    if (name && !strcmp(name, "pthread_cond_broadcast")) {
        /* Only this thread is running and the check stops on any condition wait. */
        x[0] = 0;
        return;
    }
    if (name && !strcmp(name, "pthread_attr_init")) {
        startup_thread_attr *attr = (startup_thread_attr *)startup_host_ptr(cpu, x[0]);
        memset(attr, 0, sizeof *attr);
        attr->stack_size = 1024 * 1024;
        attr->guard_size = 4096;
        x[0] = 0;
        return;
    }
    if (name && !strcmp(name, "pthread_attr_destroy")) {
        x[0] = 0;
        return;
    }
    if (name && !strcmp(name, "pthread_attr_setdetachstate")) {
        startup_thread_attr *attr = (startup_thread_attr *)startup_host_ptr(cpu, x[0]);
        const uint32_t mode = (uint32_t)x[1];
        if (mode <= 1) attr->flags = (attr->flags & ~1u) | mode;
        x[0] = mode <= 1 ? 0 : 22; /* EINVAL */
        return;
    }
    if (name && !strcmp(name, "pthread_attr_setstacksize")) {
        startup_thread_attr *attr = (startup_thread_attr *)startup_host_ptr(cpu, x[0]);
        if (x[1] >= 16384) attr->stack_size = x[1];
        x[0] = x[1] >= 16384 ? 0 : 22; /* EINVAL */
        return;
    }
    if (name && !strcmp(name, "pthread_create")) {
        snprintf(startup.result->detail, sizeof startup.result->detail,
                 "guest thread entry 0x%llx, caller 0x%llx", x[2], x[30]);
    }
    if (name && !strcmp(name, "pthread_key_create") &&
        startup.pthread_key_count < sizeof startup.pthread_keys / sizeof *startup.pthread_keys) {
        /* The startup probe never exits the guest thread. Its key destructor
         * would run on a guest pthread_exit, which still stops the probe. */
        const DWORD key = TlsAlloc();
        if (key != TLS_OUT_OF_INDEXES) {
            *(uint32_t *)startup_host_ptr(cpu, x[0]) = key;
            startup.pthread_keys[startup.pthread_key_count++] = key;
            x[0] = 0;
            return;
        }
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
    startup.dispatch = disp;
    startup.code_lo = lo;
    startup.code_hi = *(const unsigned long long *)((char *)cpu + SNX_CPU_CODE_HI);
    startup.maps_handle = scratch + 0x130;
    startup.guest_errno = scratch + 0x138;
    startup_set_errno(cpu, 0);
    startup.guest_lconv = scratch + 0x300;
    /* Bionic LP64 lconv for the C locale. All strings are guest pointers. */
    unsigned long long *lconv = (unsigned long long *)startup_host_ptr(cpu, startup.guest_lconv);
    const unsigned long long decimal = startup.guest_lconv + 0x60;
    memcpy(startup_host_ptr(cpu, decimal), ".", sizeof ".");
    lconv[0] = decimal;
    for (size_t i = 1; i < 10; ++i) lconv[i] = decimal + 1;
    memset(lconv + 10, 127, 14);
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
            result.entry = SNX_GUEST_NIMBLE_ONLOAD_PC;
            result.nimble_jni_version = call(disp, lo, cpu, result.entry, jni_args, 2, &result.fault);
            if (result.fault || result.nimble_jni_version != JNI_VERSION_1_6) break;
            result.entry = SNX_GUEST_JNI_ONLOAD_PC;
            const int version = call(disp, lo, cpu, result.entry, jni_args, 2, &result.fault);
            result.jni_entered = result.fault < 2;
            if (result.fault) break;
            result.jni_version = version;
            for (size_t n = 0; n < STARTUP_NATIVE_COUNT; ++n)
                result.natives_registered += startup.native_pc[n] != 0;
            if (version != JNI_VERSION_1_4 || result.natives_registered != STARTUP_NATIVE_COUNT) break;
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

    for (size_t n = 0; n < HOOK_SITES_COUNT; ++n) {
        const unsigned long long replacement =
            *(const unsigned long long *)startup_host_ptr(cpu, kHookSlots[n]);
        result.hooks_installed += replacement != 0 && startup_has_code(replacement);
    }
    result.ok = !result.entry && !result.fault && result.hooks_installed == HOOK_SITES_COUNT;
    for (unsigned i = 0; i < startup.pthread_key_count; ++i)
        TlsFree(startup.pthread_keys[i]);
    if (startup.c_locale) _free_locale(startup.c_locale);
    HeapDestroy(startup.heap);
    memset(&startup, 0, sizeof startup);
    return result;
}

#endif /* SNX_GUEST_CTORS_BEFORE_JNI */
#endif /* GUEST_STARTUP_H */
