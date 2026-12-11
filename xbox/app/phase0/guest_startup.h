/* Shared by the Xbox host and the desktop AOT probe. The startup check stops at
 * the first Android service it cannot provide. SPDX-License-Identifier: MIT */
#ifndef GUEST_STARTUP_H
#define GUEST_STARTUP_H

#ifdef SNX_GUEST_CTORS_BEFORE_JNI

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "ws2_32.lib")

enum {
    STARTUP_VM_GET_ENV = 3840,
    STARTUP_JNI_BASE = 3848,
    STARTUP_JNI_SLOTS = 233,
    JNI_FIND_CLASS = 6,
    JNI_PUSH_LOCAL_FRAME = 19,
    JNI_POP_LOCAL_FRAME = 20,
    JNI_NEW_GLOBAL_REF = 21,
    JNI_DELETE_LOCAL_REF = 23,
    JNI_GET_OBJECT_CLASS = 31,
    JNI_GET_METHOD_ID = 33,
    JNI_CALL_OBJECT_METHOD = 34,
    JNI_CALL_OBJECT_METHOD_V = 35,
    JNI_CALL_INT_METHOD = 49,
    JNI_CALL_INT_METHOD_V = 50,
    JNI_CALL_VOID_METHOD = 61,
    JNI_CALL_VOID_METHOD_V = 62,
    JNI_GET_STATIC_METHOD_ID = 113,
    JNI_CALL_STATIC_OBJECT_METHOD = 114,
    JNI_CALL_STATIC_OBJECT_METHOD_V = 115,
    JNI_CALL_STATIC_VOID_METHOD = 141,
    JNI_CALL_STATIC_VOID_METHOD_V = 142,
    JNI_NEW_STRING_UTF = 167,
    JNI_GET_STRING_UTF_LENGTH = 168,
    JNI_GET_STRING_UTF_CHARS = 169,
    JNI_RELEASE_STRING_UTF_CHARS = 170,
    JNI_GET_ARRAY_LENGTH = 171,
    JNI_NEW_OBJECT_ARRAY = 172,
    JNI_REGISTER_NATIVES = 215,
    JNI_EXCEPTION_CHECK = 228,
    JNI_VERSION_1_4 = 0x10004,
    JNI_VERSION_1_6 = 0x10006,
    STARTUP_RANDOM_FD = 3,
    STARTUP_SOCKET_FD_BASE = 4,
};

enum {
    CLASS_GAME_APP = 1,
    CLASS_DOWNLOADER,
    CLASS_ACTIVITY,
    CLASS_NIMBLE_CALLBACK,
    CLASS_CLASS,
    CLASS_OBJECT,
    CLASS_CLASS_LOADER,
    CLASS_NIMBLE_REGISTRAR,
    CLASS_NIMBLE_LOG,
    CLASS_NIMBLE_ILOG,
    CLASS_SURFACE_VIEW,
    CLASS_HTTP_PROXY,
    CLASS_CLOUD,
    CLASS_PLAY_CONNECT,
    CLASS_PLAY_ACHIEVEMENTS,
    CLASS_PLAY_LEADERBOARD,
    CLASS_NOTIFICATION,
    REF_CLASS_LOADER,
    METHOD_GET_CLASS_LOADER,
    METHOD_LOAD_CLASS,
    METHOD_REGISTER_COMPONENT,
    METHOD_LOG_COMPONENT,
    METHOD_LOG_THRESHOLD,
    METHOD_LOG_WRITE,
    METHOD_GET_UUID,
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
    unsigned threads_started;
    unsigned threads_exited;
    int ok;
    int fault;
    int unhandled_svc;
    unsigned long long entry;
    unsigned long long worker_entry;
    unsigned long long first_uninstalled_hook;
    const char *launch_step;
    unsigned launch_natives_registered;
    int launch_ok;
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

typedef struct startup_thread {
    struct startup_thread *next;
    HANDLE handle;
    void *cpu;
    void *stack_memory;
    unsigned long long entry, argument, stack_top;
    unsigned long long guest_errno, locale, exit_value;
    unsigned id;
    int started, exiting, finished, detached, joining, joined;
    char error_text[96];
} startup_thread;

typedef struct startup_condition {
    struct startup_condition *next;
    unsigned long long address;
    CONDITION_VARIABLE changed;
} startup_condition;

typedef struct {
    DWORD index;
    unsigned long long destructor;
} startup_pthread_key;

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
    "java/lang/Object",
    "java/lang/ClassLoader",
    "com/ea/nimble/bridge/NimbleCppComponentRegistrar",
    "com/ea/nimble/Log",
    "com/ea/nimble/ILog",
    SEXY_FRAMEWORK "AndroidSurfaceView",
    SEXY_FRAMEWORK "AndroidHttpProxy",
    SEXY_FRAMEWORK "cloud/Cloud",
    SEXY_FRAMEWORK "GooglePlay/GooglePlayConnect",
    SEXY_FRAMEWORK "GooglePlay/GooglePlayAchievements",
    SEXY_FRAMEWORK "GooglePlay/GooglePlayLeaderboard",
    SEXY_FRAMEWORK "AndroidNotification",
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
    {CLASS_GAME_APP, "Native_NotifyAppRunning", "(Z)V"},
    {CLASS_GAME_APP, "Native_NotifyAudioGainedFocus", "()V"},
    {CLASS_GAME_APP, "Native_NotifyAudioLostFocus", "()V"},
    {CLASS_GAME_APP, "Native_NotifyFocusChange", "(Z)V"},
    {CLASS_GAME_APP, "Native_NotifySurfaceChange", "(Z)V"},
    {CLASS_GAME_APP, "Native_applicationDidBecomeActive", "()V"},
    {CLASS_GAME_APP, "Native_applicationDidEnterBackground", "()V"},
    {CLASS_GAME_APP, "Native_applicationDidFinishLaunching", "()V"},
    {CLASS_GAME_APP, "Native_applicationWillBecomeForeground", "()V"},
    {CLASS_GAME_APP, "Native_applicationWillFinishLaunching", "(Ljava/lang/String;)V"},
    {CLASS_GAME_APP, "Native_applicationWillResignActive", "()V"},
    {CLASS_GAME_APP, "Native_applicationWillTerminate", "()V"},
    {CLASS_GAME_APP, "Native_onOrientationChanged", "(II)V"},
    {CLASS_GAME_APP, "Native_setStartUrl", "(Ljava/lang/String;)V"},
    {CLASS_SURFACE_VIEW, "Native_onDrawFrame", "()V"},
    {CLASS_SURFACE_VIEW, "Native_onSurfaceChanged", "(II)V"},
    {CLASS_SURFACE_VIEW, "Native_onSurfaceCreated", "()V"},
    {CLASS_SURFACE_VIEW, "PumpMessageQueue", "()V"},
};

#undef SEXY_FRAMEWORK

enum { STARTUP_NATIVE_COUNT = 4 };
#define GUEST_NATIVE_COUNT (sizeof kStartupNatives / sizeof *kStartupNatives)

typedef struct startup_local_ref {
    struct startup_local_ref *next;
    unsigned frame;
    unsigned is_string;
    char text[1];
} startup_local_ref;

typedef struct {
    guest_startup_result *result;
    HANDLE heap;
    unsigned long long vm;
    unsigned long long env;
    startup_local_ref *locals;
    unsigned jni_frame;
    unsigned long long armcap_value;
    unsigned long long openssl_conf_value;
    unsigned long long guest_lconv;
    unsigned long long native_pc[GUEST_NATIVE_COUNT];
    const wchar_t *storage_root;
    void **dispatch;
    unsigned long long code_lo, code_hi;
    unsigned long long maps_handle;
    unsigned long long null_handle;
    size_t maps_cursor, maps_size;
    char maps[512];
    int random_open;
    int null_open, null_eof;
    SOCKET sockets[16];
    int winsock_ready;
    startup_sigaction signals[65];
    startup_exit_callback *exit_callbacks;
    _locale_t c_locale;
    CRITICAL_SECTION execution;
    CONDITION_VARIABLE thread_changed;
    startup_thread main_thread;
    startup_thread *workers;
    startup_condition *conditions;
    unsigned worker_count;
    int stopping, worker_fault;
    startup_pthread_key pthread_keys[8];
    unsigned pthread_key_count;
} guest_startup_state;

static guest_startup_state startup;

static const char *startup_service_name(int imm)
{
    if (imm < 0) return "none";
    if (imm == STARTUP_JNI_BASE + JNI_FIND_CLASS) return "JNI.FindClass";
    if (imm == STARTUP_JNI_BASE + JNI_GET_METHOD_ID) return "JNI.GetMethodID";
    if (imm == STARTUP_JNI_BASE + JNI_CALL_OBJECT_METHOD_V) return "JNI.CallObjectMethodV";
    if (imm == STARTUP_JNI_BASE + JNI_GET_STATIC_METHOD_ID) return "JNI.GetStaticMethodID";
    if (imm == STARTUP_JNI_BASE + JNI_NEW_STRING_UTF) return "JNI.NewStringUTF";
    if (imm == STARTUP_JNI_BASE + JNI_NEW_OBJECT_ARRAY) return "JNI.NewObjectArray";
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

static unsigned long long startup_guest_ptr(void *cpu, const void *ptr)
{
    return (uintptr_t)ptr - (uintptr_t)startup_host_ptr(cpu, 0);
}

static startup_thread *startup_current_thread(void *cpu)
{
    return *(startup_thread **)((char *)cpu + SNX_CPU_THREAD);
}

static void startup_set_errno(void *cpu, int error)
{
    *(int32_t *)startup_host_ptr(cpu, startup_current_thread(cpu)->guest_errno) = error;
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

static uint64_t startup_unix_ticks(void)
{
    FILETIME time;
    GetSystemTimePreciseAsFileTime(&time);
    return (((uint64_t)time.dwHighDateTime << 32) | time.dwLowDateTime)
           - UINT64_C(116444736000000000);
}

#include "guest_startup_threads.h"
#include "guest_storage.h"

static void startup_hook_failure(uint32_t imm, unsigned long long site,
                                 unsigned long long replacement)
{
    if (!startup.result) return;
    startup.result->unhandled_svc = (int)imm;
    snprintf(startup.result->detail, sizeof startup.result->detail,
             "hook site 0x%llx, replacement 0x%llx", site, replacement);
    startup_stop();
}

static startup_local_ref **startup_local(void *cpu, unsigned long long handle)
{
    startup_local_ref **ref = &startup.locals;
    while (*ref && startup_guest_ptr(cpu, *ref) != handle) ref = &(*ref)->next;
    return ref;
}

static unsigned long long startup_new_local(void *cpu, const char *text)
{
    const size_t size = text ? strlen(text) + 1 : 0;
    startup_local_ref *ref = (startup_local_ref *)HeapAlloc(startup.heap, 0, sizeof *ref + size);
    if (!ref) return 0;
    ref->frame = startup.jni_frame;
    ref->is_string = text != NULL;
    if (text) memcpy(ref->text, text, size);
    ref->next = startup.locals;
    startup.locals = ref;
    return startup_guest_ptr(cpu, ref);
}

/* The AArch64 va_list has three guest pointers, followed by two signed
 * offsets. The first object argument uses the GP save area if it has space. */
static unsigned long long startup_jni_object_arg(void *cpu, unsigned long long args)
{
    const unsigned long long *addresses = (const unsigned long long *)startup_host_ptr(cpu, args);
    const int32_t gp_offset = ((const int32_t *)(addresses + 3))[0];
    const unsigned long long next = gp_offset < 0 ? addresses[1] + gp_offset : addresses[0];
    return *(const unsigned long long *)startup_host_ptr(cpu, next);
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
    /* Class handles are stable. Temporary objects belong to a local frame. */
    if (slot == JNI_PUSH_LOCAL_FRAME && (int32_t)x[1] >= 0) {
        ++startup.jni_frame;
        x[0] = 0;
        return 1;
    }
    if (slot == JNI_POP_LOCAL_FRAME && startup.jni_frame) {
        startup_local_ref *keep = *startup_local(cpu, x[1]);
        if (x[1] > REF_CLASS_LOADER && !keep) return 0;
        startup_local_ref **ref = &startup.locals;
        while (*ref) {
            startup_local_ref *local = *ref;
            if (local->frame != startup.jni_frame) {
                ref = &local->next;
            } else if (local == keep) {
                --local->frame;
                ref = &local->next;
            } else {
                *ref = local->next;
                HeapFree(startup.heap, 0, local);
            }
        }
        --startup.jni_frame;
        x[0] = x[1];
        return 1;
    }
    if (slot == JNI_DELETE_LOCAL_REF) {
        if (x[1] <= REF_CLASS_LOADER) return 1;
        startup_local_ref **ref = startup_local(cpu, x[1]);
        if (*ref) {
            startup_local_ref *local = *ref;
            *ref = local->next;
            HeapFree(startup.heap, 0, local);
            return 1;
        }
    }
    if (slot == JNI_GET_OBJECT_CLASS && x[1] && x[1] < class_count) {
        /* Driver service objects use their class handle as object identity. */
        x[0] = x[1];
        return 1;
    }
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
        if (x[1] == CLASS_NIMBLE_ILOG && !strcmp(name, "getThresholdLevel") && !strcmp(sig, "()I")) {
            x[0] = METHOD_LOG_THRESHOLD;
            return 1;
        }
        if (x[1] == CLASS_NIMBLE_ILOG && !strcmp(name, "writeWithTitle") &&
            !strcmp(sig, "(ILjava/lang/String;Ljava/lang/String;[Ljava/lang/Object;)V")) {
            x[0] = METHOD_LOG_WRITE;
            return 1;
        }
        if (x[1] == CLASS_GAME_APP && !strcmp(name, "Util_GetUUIDString") &&
            !strcmp(sig, "()Ljava/lang/String;")) {
            x[0] = METHOD_GET_UUID;
            return 1;
        }
        snprintf(startup.result->detail, sizeof startup.result->detail, "%.48s.%.30s %.40s",
                 kStartupClasses[x[1]], name, sig);
    }
    if (slot == JNI_GET_STATIC_METHOD_ID && x[1] && x[1] < class_count && x[2] && x[3]) {
        const char *name = (const char *)startup_host_ptr(cpu, x[2]);
        const char *sig = (const char *)startup_host_ptr(cpu, x[3]);
        if (x[1] == CLASS_NIMBLE_REGISTRAR && !strcmp(name, "register") &&
            !strcmp(sig, "(Ljava/lang/String;)V")) {
            x[0] = METHOD_REGISTER_COMPONENT;
            return 1;
        }
        if (x[1] == CLASS_NIMBLE_LOG && !strcmp(name, "getComponent") &&
            !strcmp(sig, "()Lcom/ea/nimble/ILog;")) {
            x[0] = METHOD_LOG_COMPONENT;
            return 1;
        }
        snprintf(startup.result->detail, sizeof startup.result->detail, "%.56s.%.24s %.44s",
                 kStartupClasses[x[1]], name, sig);
    }
    if ((slot == JNI_CALL_STATIC_OBJECT_METHOD || slot == JNI_CALL_STATIC_OBJECT_METHOD_V) &&
        x[1] == CLASS_NIMBLE_LOG && x[2] == METHOD_LOG_COMPONENT) {
        x[0] = CLASS_NIMBLE_ILOG;
        return 1;
    }
    if ((slot == JNI_CALL_INT_METHOD || slot == JNI_CALL_INT_METHOD_V) &&
        x[1] == CLASS_NIMBLE_ILOG && x[2] == METHOD_LOG_THRESHOLD) {
        /* Match the desktop driver's startup logging threshold. */
        x[0] = 0;
        return 1;
    }
    if ((slot == JNI_CALL_VOID_METHOD || slot == JNI_CALL_VOID_METHOD_V) &&
        x[1] == CLASS_NIMBLE_ILOG && x[2] == METHOD_LOG_WRITE) return 1;
    if ((slot == JNI_CALL_OBJECT_METHOD || slot == JNI_CALL_OBJECT_METHOD_V) &&
        x[1] == CLASS_GAME_APP && x[2] == METHOD_GET_UUID) {
        unsigned char uuid[16];
        if (BCryptGenRandom(NULL, uuid, sizeof uuid, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0) return 0;
        uuid[6] = (uuid[6] & 0x0f) | 0x40;
        uuid[8] = (uuid[8] & 0x3f) | 0x80;
        char text[37];
        const char hex[] = "0123456789abcdef";
        char *out = text;
        for (size_t i = 0; i < sizeof uuid; ++i) {
            if (i == 4 || i == 6 || i == 8 || i == 10) *out++ = '-';
            *out++ = hex[uuid[i] >> 4];
            *out++ = hex[uuid[i] & 0xf];
        }
        *out = '\0';
        x[0] = startup_new_local(cpu, text);
        return x[0] != 0;
    }
    if ((slot == JNI_CALL_STATIC_VOID_METHOD || slot == JNI_CALL_STATIC_VOID_METHOD_V) &&
        x[1] == CLASS_NIMBLE_REGISTRAR && x[2] == METHOD_REGISTER_COMPONENT) {
        const unsigned long long name = slot == JNI_CALL_STATIC_VOID_METHOD_V && x[3] ?
            startup_jni_object_arg(cpu, x[3]) : x[3];
        /* Darwin's native driver supplies Nimble services directly. Its
         * NimbleCppComponentRegistrar.register handler also returns void. */
        const startup_local_ref *local = *startup_local(cpu, name);
        if (local && local->is_string) return 1;
    }
    if (slot == JNI_CALL_OBJECT_METHOD_V && x[1] == CLASS_NIMBLE_CALLBACK &&
        x[2] == METHOD_GET_CLASS_LOADER) {
        x[0] = REF_CLASS_LOADER;
        return 1;
    }
    if (slot == JNI_CALL_OBJECT_METHOD_V && x[1] == REF_CLASS_LOADER &&
        x[2] == METHOD_LOAD_CLASS && x[3]) {
        const startup_local_ref *name = *startup_local(cpu, startup_jni_object_arg(cpu, x[3]));
        if (!name || !name->is_string) return 0;
        for (size_t i = 1; i < class_count; ++i) {
            const char *expected = kStartupClasses[i];
            const char *actual = name->text;
            while (*expected && *actual == (*expected == '/' ? '.' : *expected)) {
                ++expected;
                ++actual;
            }
            if (!*actual && !*expected) {
                x[0] = i;
                return 1;
            }
        }
        snprintf(startup.result->detail, sizeof startup.result->detail, "%.127s", name->text);
    }
    if (slot == JNI_EXCEPTION_CHECK) {
        x[0] = 0;
        return 1;
    }
    if (slot == JNI_NEW_STRING_UTF && x[1]) {
        x[0] = startup_new_local(cpu, (const char *)startup_host_ptr(cpu, x[1]));
        return x[0] != 0;
    }
    if (slot >= JNI_GET_STRING_UTF_LENGTH && slot <= JNI_RELEASE_STRING_UTF_CHARS) {
        const startup_local_ref *string = *startup_local(cpu, x[1]);
        if (!string || !string->is_string) return 0;
        if (slot == JNI_GET_STRING_UTF_LENGTH) {
            x[0] = strlen(string->text);
        } else if (slot == JNI_GET_STRING_UTF_CHARS) {
            if (x[2]) *(uint8_t *)startup_host_ptr(cpu, x[2]) = 0;
            x[0] = startup_guest_ptr(cpu, string->text);
        } else {
            return x[2] == startup_guest_ptr(cpu, string->text);
        }
        return 1;
    }
    if (slot == JNI_NEW_OBJECT_ARRAY && (int32_t)x[1] == 0 && x[2] == CLASS_OBJECT && !x[3]) {
        /* Nimble supplies an empty Object[] to the logging callback. */
        x[0] = startup_new_local(cpu, NULL);
        return x[0] != 0;
    }
    if (slot == JNI_GET_ARRAY_LENGTH) {
        const startup_local_ref *array = *startup_local(cpu, x[1]);
        if (array && !array->is_string) {
            x[0] = 0;
            return 1;
        }
    }
    if (slot == JNI_REGISTER_NATIVES && x[1] && x[1] < class_count && x[2]) {
        const size_t allowed = startup.result->launch_step ? GUEST_NATIVE_COUNT : (size_t)STARTUP_NATIVE_COUNT;
        if ((uint32_t)x[3] > allowed) {
            snprintf(startup.result->detail, sizeof startup.result->detail,
                     "%.91s (%d methods)", kStartupClasses[x[1]], (int32_t)x[3]);
            return 0;
        }
        unsigned long long pending[GUEST_NATIVE_COUNT];
        memcpy(pending, startup.native_pc, sizeof pending);
        const unsigned long long *methods = (const unsigned long long *)startup_host_ptr(cpu, x[2]);
        for (unsigned i = 0; i < (uint32_t)x[3]; ++i, methods += 3) {
            if (!methods[0] || !methods[1]) return 0;
            const char *name = (const char *)startup_host_ptr(cpu, methods[0]);
            const char *sig = (const char *)startup_host_ptr(cpu, methods[1]);
            size_t index;
            for (index = 0; index < allowed; ++index) {
                if (kStartupNatives[index].class_handle == x[1] &&
                    !strcmp(kStartupNatives[index].name, name) &&
                    !strcmp(kStartupNatives[index].signature, sig)) break;
            }
            if (index == allowed || !startup_has_code(methods[2])) {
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

static int startup_null_file(void *cpu, const char *name, unsigned long long *x)
{
    if (!strcmp(name, "fopen") && x[0] && x[1] &&
        !strcmp((const char *)startup_host_ptr(cpu, x[0]), "/dev/null")) {
        const char *mode = (const char *)startup_host_ptr(cpu, x[1]);
        if (strcmp(mode, "r") && strcmp(mode, "rb") && strcmp(mode, "rt")) return 0;
        startup.null_open = 1;
        startup.null_eof = 0;
        x[0] = startup.null_handle;
        return 1;
    }
    if (!startup.null_open) return 0;
    if ((!strcmp(name, "fgets") && x[2] == startup.null_handle) ||
        (!strcmp(name, "fread") && x[3] == startup.null_handle)) {
        if (strcmp(name, "fread") || (x[1] && x[2])) startup.null_eof = 1;
        x[0] = 0;
        return 1;
    }
    if (x[0] != startup.null_handle) return 0;
    if (!strcmp(name, "fclose")) {
        startup.null_open = 0;
    } else if (!strcmp(name, "fgetc")) {
        startup.null_eof = 1;
        x[0] = (uint32_t)EOF;
        return 1;
    } else if (!strcmp(name, "feof")) {
        x[0] = startup.null_eof;
        return 1;
    } else if (strcmp(name, "ferror")) {
        return 0;
    }
    x[0] = 0;
    return 1;
}

static void startup_socket_error(void *cpu, unsigned long long *x, int error)
{
    startup_set_errno(cpu, error);
    x[0] = (uint32_t)-1;
}

static int startup_socket_svc(void *cpu, const char *name, unsigned long long *x)
{
    const size_t count = sizeof startup.sockets / sizeof *startup.sockets;
    if (!strcmp(name, "socket")) {
        /* Bionic uses 10 for AF_INET6. These are ordinary IP sockets;
         * keep socket handles separate from guest stdio and file descriptors. */
        const int domain = x[0] == 10 ? AF_INET6 : x[0] == 2 ? AF_INET : 0;
        const int type = (int32_t)x[1];
        if (!domain || (type != SOCK_DGRAM && type != SOCK_STREAM)) return 0;
        if (!startup.winsock_ready) {
            WSADATA info;
            if (WSAStartup(MAKEWORD(2, 2), &info) != 0) {
                startup_socket_error(cpu, x, 100); /* ENETDOWN */
                return 1;
            }
            startup.winsock_ready = 1;
            for (size_t i = 0; i < count; ++i) startup.sockets[i] = INVALID_SOCKET;
        }
        size_t slot = 0;
        while (slot < count && startup.sockets[slot] != INVALID_SOCKET) ++slot;
        if (slot == count) {
            startup_socket_error(cpu, x, 24); /* EMFILE */
            return 1;
        }
        const SOCKET handle = socket(domain, type, (int32_t)x[2]);
        if (handle == INVALID_SOCKET) {
            int error = WSAGetLastError();
            if (error >= WSABASEERR + 1 && error <= WSABASEERR + 34) error -= WSABASEERR;
            else if (error == WSAEAFNOSUPPORT) error = 97;
            else if (error == WSAEPROTONOSUPPORT) error = 93;
            else if (error == WSAENOBUFS) error = 105;
            else error = 5; /* EIO */
            startup_socket_error(cpu, x, error);
        } else {
            startup.sockets[slot] = handle;
            x[0] = STARTUP_SOCKET_FD_BASE + slot;
        }
        return 1;
    }
    const unsigned long long index = x[0] - STARTUP_SOCKET_FD_BASE;
    if (!strcmp(name, "close") && startup.winsock_ready && index < count &&
        startup.sockets[index] != INVALID_SOCKET) {
        if (closesocket(startup.sockets[index]) == 0) {
            startup.sockets[index] = INVALID_SOCKET;
            x[0] = 0;
        } else {
            startup_socket_error(cpu, x, 5); /* EIO */
        }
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
        } else if (startup_current_thread(cpu) == &startup.main_thread) {
            *(unsigned long long *)startup_host_ptr(cpu, x[1]) = startup.env;
            x[0] = 0;
        } else {
            *(unsigned long long *)startup_host_ptr(cpu, x[1]) = 0;
            x[0] = (uint32_t)-2; /* JNI_EDETACHED */
        }
        return;
    }
    if (imm >= STARTUP_JNI_BASE && imm < STARTUP_JNI_BASE + STARTUP_JNI_SLOTS &&
        startup_jni(cpu, imm - STARTUP_JNI_BASE, x)) return;
#ifdef PVZ2_GUEST_ZLIB
    if (name && !strcmp(name, "zlibVersion")) {
        x[0] = startup_guest_ptr(cpu, zlibVersion());
        return;
    }
#endif
    if (name && startup_maps(cpu, name, x)) return;
    if (name && startup_null_file(cpu, name, x)) return;
    if (name && startup_socket_svc(cpu, name, x)) return;
    if (name && !strcmp(name, "fopen") && x[0] && x[1]) {
        snprintf(startup.result->detail, sizeof startup.result->detail, "%.108s (%.12s)",
                 (const char *)startup_host_ptr(cpu, x[0]), (const char *)startup_host_ptr(cpu, x[1]));
    }
    if (name && !strcmp(name, "socket")) {
        snprintf(startup.result->detail, sizeof startup.result->detail,
                 "domain %u, type 0x%x, protocol %u, caller 0x%llx",
                 (uint32_t)x[0], (uint32_t)x[1], (uint32_t)x[2], x[30]);
    }
    if (name && !strcmp(name, "__errno")) {
        x[0] = startup_current_thread(cpu)->guest_errno;
        return;
    }
    if (name && (!strcmp(name, "statfs") || !strcmp(name, "statfs64"))) {
        startup_statfs stats;
        const int error = x[0] && x[1] ? startup_disk_stats(startup.storage_root,
            (const char *)startup_host_ptr(cpu, x[0]), &stats) : 14; /* EFAULT */
        if (error) startup_set_errno(cpu, error);
        else memcpy(startup_host_ptr(cpu, x[1]), &stats, sizeof stats);
        x[0] = error ? (uint32_t)-1 : 0;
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
    if (name && !strcmp(name, "strchr")) {
        const char *start = (const char *)startup_host_ptr(cpu, x[0]);
        const char *found = strchr(start, (int)x[1]);
        x[0] = found ? startup_guest_ptr(cpu, found) : 0;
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
    if (name && !strcmp(name, "realloc")) {
        void *old = x[0] ? startup_host_ptr(cpu, x[0]) : NULL;
        const size_t bytes = (size_t)x[1];
        void *next = NULL;
        if (!old) next = HeapAlloc(startup.heap, 0, bytes ? bytes : 1);
        else if (bytes) next = HeapReAlloc(startup.heap, 0, old, bytes);
        else HeapFree(startup.heap, 0, old);
        if (!next && (!old || bytes)) startup_set_errno(cpu, 12); /* ENOMEM */
        x[0] = next ? startup_guest_ptr(cpu, next) : 0;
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
        startup_thread *thread = startup_current_thread(cpu);
        const unsigned long long previous = thread->locale;
        if (x[0]) thread->locale = x[0];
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
        const uint64_t ticks = startup_unix_ticks();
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
    if (name && !strcmp(name, "strcpy")) {
        const char *source = (const char *)startup_host_ptr(cpu, x[1]);
        memcpy(startup_host_ptr(cpu, x[0]), source, strlen(source) + 1);
        return;
    }
    if (name && !strcmp(name, "strcmp")) {
        x[0] = (uint32_t)strcmp((const char *)startup_host_ptr(cpu, x[0]),
                               (const char *)startup_host_ptr(cpu, x[1]));
        return;
    }
    if (name && !strcmp(name, "strerror")) {
        startup_thread *thread = startup_current_thread(cpu);
        const int error = (int32_t)x[0];
        /* The common POSIX numbers agree with the CRT. The extensions used
         * by the startup services have Android's numbering. */
        const char *message = NULL;
        switch (error) {
        case 35: message = "Resource deadlock avoided"; break;
        case 38: message = "Function not implemented"; break;
        case 75: message = "Value too large for defined data type"; break;
        case 84: message = "Illegal byte sequence"; break;
        case 95: message = "Operation not supported"; break;
        case 110: message = "Connection timed out"; break;
        }
        if (message) snprintf(thread->error_text, sizeof thread->error_text, "%s", message);
        else if (error > 34 || error < 0 ||
                 strerror_s(thread->error_text, sizeof thread->error_text, error) != 0)
            snprintf(thread->error_text, sizeof thread->error_text, "Unknown error %d", error);
        x[0] = startup_guest_ptr(cpu, thread->error_text);
        return;
    }
    if (name && !strcmp(name, "memcmp")) {
        x[0] = (uint32_t)memcmp(startup_host_ptr(cpu, x[0]), startup_host_ptr(cpu, x[1]),
                                (size_t)x[2]);
        return;
    }
    if (name && !strcmp(name, "getenv")) {
        const char *key = (const char *)startup_host_ptr(cpu, x[0]);
        if (!strcmp(key, "OPENSSL_armcap")) x[0] = startup.armcap_value;
        else if (!strcmp(key, "OPENSSL_CONF")) x[0] = startup.openssl_conf_value;
        else x[0] = 0;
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
    if (name && !strcmp(name, "pthread_mutexattr_setpshared")) {
        const uint32_t mode = (uint32_t)x[1];
        x[0] = mode == 0 ? 0 : mode == 1 ? 95 : 22; /* ENOTSUP or EINVAL */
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
    if (name && !strcmp(name, "pthread_mutex_lock")) {
        uint32_t *mutex = (uint32_t *)startup_host_ptr(cpu, x[0]);
        x[0] = startup_mutex_lock(cpu, mutex);
        return;
    }
    if (name && !strcmp(name, "pthread_mutex_unlock")) {
        x[0] = startup_mutex_unlock(cpu, (uint32_t *)startup_host_ptr(cpu, x[0]));
        return;
    }
    if (name && !strcmp(name, "pthread_cond_init") && !x[1]) {
        memset(startup_host_ptr(cpu, x[0]), 0, 48); /* Bionic LP64 pthread_cond_t */
        x[0] = 0;
        return;
    }
    if (name && startup_condition_svc(cpu, name, x)) return;
    if (name && startup_semaphore_svc(cpu, name, x)) return;
    if (name && startup_rwlock_svc(cpu, name, x)) return;
    if (name && !strcmp(name, "pthread_once") && startup_once(cpu, x)) return;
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
        if (startup_create_thread(cpu, x)) return;
        snprintf(startup.result->detail, sizeof startup.result->detail,
                 "guest thread entry 0x%llx, caller 0x%llx", x[2], x[30]);
    }
    if (name && startup_thread_lifecycle_svc(cpu, name, x)) return;
    if (name && !strcmp(name, "pthread_self")) {
        x[0] = startup_current_thread(cpu)->id;
        return;
    }
    if (name && (!strcmp(name, "sched_get_priority_min") || !strcmp(name, "sched_get_priority_max")) &&
        (uint32_t)x[0] == 0) return; /* SCHED_OTHER has priority 0 */
    if (name && !strcmp(name, "pthread_setschedparam") && (uint32_t)x[1] == 0 &&
        x[2] && *(const int32_t *)startup_host_ptr(cpu, x[2]) == 0) {
        const startup_thread *thread = startup_find_worker(x[0]);
        x[0] = thread || x[0] == startup.main_thread.id ? 0 : 3; /* ESRCH */
        return;
    }
    if (name && !strcmp(name, "pthread_exit") && startup_current_thread(cpu) != &startup.main_thread) {
        startup_thread *thread = startup_current_thread(cpu);
        thread->exit_value = x[0];
        thread->exiting = 1;
        startup_stop();
    }
    if (name && startup_thread_key_svc(cpu, name, x)) return;
    startup.result->unhandled_svc = (int)imm;
    startup_stop();
}

typedef int (*startup_call)(void **disp, unsigned long long lo, void *cpu,
                            unsigned long long pc, const unsigned long long *args,
                            int nargs, int *fault);

static guest_startup_result startup_run(void **disp, unsigned long long lo, void *cpu,
                                        unsigned long long scratch, startup_call call,
                                        const wchar_t *storage_root, int launch)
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
    startup.storage_root = storage_root;
    startup.dispatch = disp;
    startup.code_lo = lo;
    startup.code_hi = *(const unsigned long long *)((char *)cpu + SNX_CPU_CODE_HI);
    startup.maps_handle = scratch + 0x130;
    startup.null_handle = scratch + 0x140;
    InitializeCriticalSection(&startup.execution);
    InitializeConditionVariable(&startup.thread_changed);
    EnterCriticalSection(&startup.execution);
    startup.main_thread.id = 1;
    startup.main_thread.guest_errno = scratch + 0x138;
    startup.main_thread.locale = UINT64_MAX; /* LC_GLOBAL_LOCALE */
    cpu_ptr(cpu, SNX_CPU_THREAD, &startup.main_thread);
    startup_set_errno(cpu, 0);
    startup.guest_lconv = scratch + 0x300;
    /* Bionic LP64 lconv for the C locale. All strings are guest pointers. */
    unsigned long long *lconv = (unsigned long long *)startup_host_ptr(cpu, startup.guest_lconv);
    const unsigned long long decimal = startup.guest_lconv + 0x60;
    memcpy(startup_host_ptr(cpu, decimal), ".", sizeof ".");
    lconv[0] = decimal;
    for (size_t i = 1; i < 10; ++i) lconv[i] = decimal + 1;
    memset(lconv + 10, 127, 14);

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
    const unsigned long long arg0 = envp + 24;
    const unsigned long long armcap = arg0 + sizeof "app_process64";
    const unsigned long long openssl_conf = armcap + sizeof "OPENSSL_armcap=0";
    *(unsigned long long *)startup_host_ptr(cpu, argv) = arg0;
    *(unsigned long long *)startup_host_ptr(cpu, envp) = armcap;
    *(unsigned long long *)startup_host_ptr(cpu, envp + 8) = openssl_conf;
    memcpy(startup_host_ptr(cpu, arg0), "app_process64", sizeof "app_process64");
    /* Select OpenSSL's portable routines. Its ARM feature probes rely on Unix
     * signal delivery around optional CPU instructions. */
    memcpy(startup_host_ptr(cpu, armcap), "OPENSSL_armcap=0", sizeof "OPENSSL_armcap=0");
    startup.armcap_value = armcap + sizeof "OPENSSL_armcap=" - 1;
    /* OpenSSL's packaged default path points at its build machine. Give it an
     * empty guest configuration during startup. */
    memcpy(startup_host_ptr(cpu, openssl_conf), "OPENSSL_CONF=/dev/null", sizeof "OPENSSL_CONF=/dev/null");
    startup.openssl_conf_value = openssl_conf + sizeof "OPENSSL_CONF=" - 1;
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

    if (launch && !result.entry && !result.fault) {
        result.launch_step = "Nimble onApplicationLaunch";
        result.entry = SNX_GUEST_NIMBLE_LAUNCH_PC;
        const unsigned long long launch_args[] = {startup.env, 0, 0};
        call(disp, lo, cpu, result.entry, launch_args, 3, &result.fault);
        if (!result.fault) {
            result.launch_step = "Native_GameAppInitialize";
            result.entry = startup.native_pc[0];
            const unsigned long long init_args[] = {startup.env, CLASS_GAME_APP,
                CLASS_SURFACE_VIEW, CLASS_HTTP_PROXY, CLASS_CLOUD, CLASS_PLAY_CONNECT,
                CLASS_PLAY_ACHIEVEMENTS, CLASS_PLAY_LEADERBOARD, CLASS_NOTIFICATION};
            result.launch_ok = (uint8_t)call(disp, lo, cpu, result.entry, init_args, 9,
                                             &result.fault) != 0 && !result.fault;
            if (result.launch_ok) result.entry = 0;
            for (size_t n = STARTUP_NATIVE_COUNT; n < GUEST_NATIVE_COUNT; ++n)
                result.launch_natives_registered += startup.native_pc[n] != 0;
        }
    }

    for (size_t n = 0; n < HOOK_SITES_COUNT; ++n) {
        const unsigned long long replacement =
            *(const unsigned long long *)startup_host_ptr(cpu, kHookSlots[n]);
        if (replacement && startup_has_code(replacement)) ++result.hooks_installed;
        else if (!result.first_uninstalled_hook) result.first_uninstalled_hook = kHookSites[n];
    }
    result.ok = !result.entry && !result.fault && result.hooks_installed == HOOK_SITES_COUNT;
    startup_stop_workers();
    cpu_ptr(cpu, SNX_CPU_THREAD, NULL);
    for (unsigned i = 0; i < startup.pthread_key_count; ++i)
        TlsFree(startup.pthread_keys[i].index);
    if (startup.c_locale) _free_locale(startup.c_locale);
    if (startup.winsock_ready) {
        for (size_t i = 0; i < sizeof startup.sockets / sizeof *startup.sockets; ++i)
            if (startup.sockets[i] != INVALID_SOCKET) closesocket(startup.sockets[i]);
        WSACleanup();
    }
    HeapDestroy(startup.heap);
    memset(&startup, 0, sizeof startup);
    return result;
}

#endif /* SNX_GUEST_CTORS_BEFORE_JNI */
#endif /* GUEST_STARTUP_H */
