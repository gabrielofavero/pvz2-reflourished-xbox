/* Guest pthreads for the startup probe. Included by guest_startup.h.
 * SPDX-License-Identifier: MIT */

/* One translated thread runs at a time. A wait drops the execution lock so
 * another guest thread can change the condition it is waiting for. This also
 * keeps the existing startup services and the first-stop report serialized. */
static unsigned startup_wait_until(void *cpu, CONDITION_VARIABLE *changed, DWORD timeout)
{
    const int main_thread = startup_current_thread(cpu) == &startup.main_thread;
    if (startup.stopping || startup.worker_fault) startup_stop();
    const DWORD limit = main_thread && timeout > 10000 ? 10000 : timeout;
    if (!SleepConditionVariableCS(changed, &startup.execution, limit)) {
        const DWORD error = GetLastError();
        if (startup.stopping || startup.worker_fault) startup_stop();
        if (error == ERROR_TIMEOUT && limit == timeout) return 110; /* ETIMEDOUT */
        snprintf(startup.result->detail, sizeof startup.result->detail,
                 "guest thread wait failed (%lu), caller 0x%llx", error, cpu_x(cpu)[30]);
        startup_stop();
    }
    if (startup.stopping || startup.worker_fault) startup_stop();
    return 0;
}

static void startup_wait(void *cpu, CONDITION_VARIABLE *changed)
{
    startup_wait_until(cpu, changed, INFINITE);
}

static unsigned startup_mutex_lock(void *cpu, uint32_t *mutex)
{
    const unsigned owner = startup_current_thread(cpu)->id;
    while (mutex[1]) {
        if (mutex[2] == owner) {
            const unsigned type = (mutex[0] >> 14) & 3;
            if (type == 1) {
                ++mutex[1];
                return 0;
            }
            if (type == 2) return 35; /* EDEADLK */
        }
        startup_wait(cpu, &startup.thread_changed);
    }
    mutex[1] = 1;
    mutex[2] = owner;
    return 0;
}

static unsigned startup_mutex_unlock(void *cpu, uint32_t *mutex)
{
    if (!mutex[1] || mutex[2] != startup_current_thread(cpu)->id) return 1; /* EPERM */
    if (--mutex[1] == 0) {
        mutex[2] = 0;
        WakeAllConditionVariable(&startup.thread_changed);
    }
    return 0;
}

static int startup_condition_svc(void *cpu, const char *name, unsigned long long *x)
{
    const int timed = !strcmp(name, "pthread_cond_timedwait");
    const int wait = timed || !strcmp(name, "pthread_cond_wait");
    const int signal = !strcmp(name, "pthread_cond_signal");
    const int broadcast = !strcmp(name, "pthread_cond_broadcast");
    if (!wait && !signal && !broadcast) return 0;

    startup_condition *condition = startup.conditions;
    while (condition && condition->address != x[0]) condition = condition->next;
    if (wait) {
        DWORD timeout = INFINITE;
        if (timed) {
            const int64_t *deadline = (const int64_t *)startup_host_ptr(cpu, x[2]);
            if (deadline[1] < 0 || deadline[1] >= 1000000000) {
                x[0] = 22; /* EINVAL */
                return 1;
            }
            const uint64_t ticks = startup_unix_ticks();
            const int64_t seconds = (int64_t)(ticks / 10000000);
            if (deadline[0] < seconds) timeout = 0;
            else if (deadline[0] - seconds < (int64_t)INFINITE / 1000) {
                const int64_t ns = (deadline[0] - seconds) * INT64_C(1000000000) + deadline[1]
                                   - (int64_t)(ticks % 10000000) * 100;
                timeout = ns > 0 ? (DWORD)((ns + 999999) / 1000000) : 0;
            }
        }
        uint32_t *mutex = (uint32_t *)startup_host_ptr(cpu, x[1]);
        if (mutex[1] != 1 || mutex[2] != startup_current_thread(cpu)->id) {
            x[0] = 1; /* EPERM */
            return 1;
        }
        if (!condition) {
            condition = (startup_condition *)HeapAlloc(startup.heap, 0, sizeof *condition);
            if (!condition) {
                x[0] = 12; /* ENOMEM */
                return 1;
            }
            condition->address = x[0];
            InitializeConditionVariable(&condition->changed);
            condition->next = startup.conditions;
            startup.conditions = condition;
        }
        startup_mutex_unlock(cpu, mutex);
        const unsigned status = startup_wait_until(cpu, &condition->changed, timeout);
        const unsigned locked = startup_mutex_lock(cpu, mutex);
        x[0] = locked ? locked : status;
        return 1;
    }
    if (condition) {
        if (signal) WakeConditionVariable(&condition->changed);
        else WakeAllConditionVariable(&condition->changed);
    }
    x[0] = 0;
    return 1;
}

static void startup_wake_workers(void)
{
    WakeAllConditionVariable(&startup.thread_changed);
    for (startup_condition *condition = startup.conditions; condition; condition = condition->next)
        WakeAllConditionVariable(&condition->changed);
}

static int startup_once(void *cpu, unsigned long long *x)
{
    if (!x[0] || !startup_has_code(x[1])) return 0;
    uint32_t *state = (uint32_t *)startup_host_ptr(cpu, x[0]);
    while (*state == 1) startup_wait(cpu, &startup.thread_changed);
    if (*state == 0) {
        const unsigned long long entry = x[1];
        __declspec(align(16)) unsigned char callback_cpu[SNX_CPU_SIZE];
        memcpy(callback_cpu, cpu, sizeof callback_cpu);
        cpu_x(callback_cpu)[30] = 0xDEADBEEF0ull;
        cpu_u64(callback_cpu, SNX_CPU_PC, entry);
        *state = 1;
        const int fault = call_guest(startup.dispatch[(entry - startup.code_lo) >> 2], callback_cpu, entry);
        *state = fault ? 0 : 2;
        WakeAllConditionVariable(&startup.thread_changed);
        if (fault) startup_stop();
    }
    x[0] = 0;
    return 1;
}

static int startup_semaphore_svc(void *cpu, const char *name, unsigned long long *x)
{
    if (strncmp(name, "sem_", 4)) return 0;
    const char *op = name + 4;
    uint32_t *count = (uint32_t *)startup_host_ptr(cpu, x[0]);
    int error = 0;
    if (!strcmp(op, "init")) {
        if ((uint32_t)x[1]) error = 38; /* ENOSYS: process-shared semaphores */
        else if ((uint32_t)x[2] > INT32_MAX) error = 22; /* EINVAL */
        else {
            memset(count, 0, 16); /* Bionic LP64 sem_t */
            *count = (uint32_t)x[2];
        }
    } else if (!strcmp(op, "wait")) {
        while (!*count) startup_wait(cpu, &startup.thread_changed);
        --*count;
    } else if (!strcmp(op, "trywait")) {
        if (!*count) error = 11; /* EAGAIN */
        else --*count;
    } else if (!strcmp(op, "post")) {
        if (*count == INT32_MAX) error = 75; /* EOVERFLOW */
        else {
            ++*count;
            WakeAllConditionVariable(&startup.thread_changed);
        }
    } else {
        return 0;
    }
    if (error) startup_set_errno(cpu, error);
    x[0] = error ? (uint32_t)-1 : 0;
    return 1;
}

static int startup_rwlock_svc(void *cpu, const char *name, unsigned long long *x)
{
    static const char prefix[] = "pthread_rwlock_";
    if (strncmp(name, prefix, sizeof prefix - 1)) return 0;
    const char *op = name + sizeof prefix - 1;
    uint32_t *lock = (uint32_t *)startup_host_ptr(cpu, x[0]);
    uint32_t *readers = lock;
    uint32_t *writer = lock + 1;
    const unsigned owner = startup_current_thread(cpu)->id;
    if (!strcmp(op, "init") && !x[1]) {
        memset(lock, 0, 56); /* Bionic LP64 pthread_rwlock_t */
    } else if (!strcmp(op, "rdlock")) {
        while (*writer) startup_wait(cpu, &startup.thread_changed);
        ++*readers;
    } else if (!strcmp(op, "wrlock")) {
        while (*writer || *readers) startup_wait(cpu, &startup.thread_changed);
        *writer = owner;
    } else if (!strcmp(op, "unlock")) {
        if (*writer == owner) {
            *writer = 0;
        } else if (*readers) {
            --*readers;
        } else {
            x[0] = 1; /* EPERM */
            return 1;
        }
        if (!*writer && !*readers) WakeAllConditionVariable(&startup.thread_changed);
    } else if (!strcmp(op, "destroy")) {
        if (*writer || *readers) {
            x[0] = 16; /* EBUSY */
            return 1;
        }
    } else {
        return 0;
    }
    x[0] = 0;
    return 1;
}

static int startup_thread_key_svc(void *cpu, const char *name, unsigned long long *x)
{
    if (!strcmp(name, "pthread_key_create")) {
        if (!x[0] || (x[1] && !startup_has_code(x[1]))) return 0;
        if (startup.pthread_key_count == sizeof startup.pthread_keys / sizeof *startup.pthread_keys) {
            x[0] = 11; /* EAGAIN */
            return 1;
        }
        const DWORD index = TlsAlloc();
        if (index == TLS_OUT_OF_INDEXES) {
            x[0] = 11; /* EAGAIN */
            return 1;
        }
        startup_pthread_key *key = &startup.pthread_keys[startup.pthread_key_count++];
        key->index = index;
        key->destructor = x[1];
        *(uint32_t *)startup_host_ptr(cpu, x[0]) = index;
        x[0] = 0;
        return 1;
    }

    const int get = !strcmp(name, "pthread_getspecific");
    const int set = !strcmp(name, "pthread_setspecific");
    const int del = !strcmp(name, "pthread_key_delete");
    if (!get && !set && !del) return 0;
    for (unsigned i = 0; i < startup.pthread_key_count; ++i) {
        const DWORD index = startup.pthread_keys[i].index;
        if (index != (uint32_t)x[0]) continue;
        if (get) {
            x[0] = (uintptr_t)TlsGetValue(index);
        } else if (set) {
            x[0] = TlsSetValue(index, (void *)(uintptr_t)x[1]) ? 0 : 22;
        } else {
            TlsFree(index);
            startup.pthread_keys[i] = startup.pthread_keys[--startup.pthread_key_count];
            x[0] = 0;
        }
        return 1;
    }
    x[0] = get ? 0 : 22; /* EINVAL */
    return 1;
}

static int startup_thread_destructors(startup_thread *thread)
{
    unsigned long long *x = cpu_x(thread->cpu);
    for (unsigned pass = 0; pass < 4; ++pass) {
        int called = 0;
        for (unsigned i = 0; i < startup.pthread_key_count; ++i) {
            const startup_pthread_key key = startup.pthread_keys[i];
            if (!key.destructor) continue;
            void *value = TlsGetValue(key.index);
            if (!value) continue;
            TlsSetValue(key.index, NULL);
            x[0] = (uintptr_t)value;
            x[30] = 0xDEADBEEF0ull;
            x[31] = thread->stack_top;
            cpu_u64(thread->cpu, SNX_CPU_PC, key.destructor);
            void *fn = startup.dispatch[(key.destructor - startup.code_lo) >> 2];
            if (call_guest(fn, thread->cpu, key.destructor)) return 0;
            called = 1;
        }
        if (!called) break;
    }
    return 1;
}

static DWORD WINAPI startup_worker(void *argument)
{
    startup_thread *thread = (startup_thread *)argument;
    EnterCriticalSection(&startup.execution);
    if (!startup.stopping && !startup.worker_fault) {
        thread->started = 1;
        ++startup.result->threads_started;
        WakeAllConditionVariable(&startup.thread_changed);

        unsigned long long *x = cpu_x(thread->cpu);
        x[0] = thread->argument;
        x[30] = 0xDEADBEEF0ull;
        x[31] = thread->stack_top;
        cpu_u64(thread->cpu, SNX_CPU_PC, thread->entry);
        void *fn = startup.dispatch[(thread->entry - startup.code_lo) >> 2];
        const int fault = call_guest(fn, thread->cpu, thread->entry);
        const int normal_exit = !fault || thread->exiting;
        if (!fault) thread->exit_value = x[0];
        if (normal_exit && startup_thread_destructors(thread)) {
            ++startup.result->threads_exited;
        } else if (!startup.stopping && !startup.worker_fault) {
            startup.worker_fault = 1;
            startup.result->worker_entry = thread->entry;
        }
        thread->finished = 1;
        startup_wake_workers();
    }
    LeaveCriticalSection(&startup.execution);
    return 0;
}

static int startup_create_thread(void *cpu, unsigned long long *x)
{
    const startup_thread_attr *attr = x[1] ?
        (const startup_thread_attr *)startup_host_ptr(cpu, x[1]) : NULL;
    const uint64_t requested = attr ? attr->stack_size : 1024 * 1024;
    const uint64_t requested_guard = attr ? attr->guard_size : 4096;
    if (!x[0] || !startup_has_code(x[2]) || (attr && attr->stack_base)) return 0;
    if (startup.worker_count >= 32 || requested < 16384 || requested > 16 * 1024 * 1024 ||
        requested_guard > 16 * 1024 * 1024) {
        x[0] = 11; /* EAGAIN */
        return 1;
    }

    startup_thread *thread = (startup_thread *)HeapAlloc(startup.heap, HEAP_ZERO_MEMORY,
                                                         sizeof *thread + 15 + SNX_CPU_SIZE);
    if (!thread) {
        x[0] = 11; /* EAGAIN */
        return 1;
    }
    SYSTEM_INFO system;
    GetSystemInfo(&system);
    const size_t page = system.dwPageSize;
    const size_t stack_size = ((size_t)requested + page - 1) & ~(page - 1);
    const size_t guard = ((size_t)requested_guard + page - 1) & ~(page - 1);
    unsigned char *memory = (unsigned char *)VirtualAlloc(NULL, guard + stack_size + page,
                                                          MEM_RESERVE, PAGE_NOACCESS);
    if (!memory || !VirtualAlloc(memory + guard, stack_size + page, MEM_COMMIT, PAGE_READWRITE)) {
        if (memory) VirtualFree(memory, 0, MEM_RELEASE);
        HeapFree(startup.heap, 0, thread);
        x[0] = 11; /* EAGAIN */
        return 1;
    }

    unsigned char *tls = memory + guard + stack_size;
    thread->stack_memory = memory;
    thread->cpu = (void *)(((uintptr_t)(thread + 1) + 15) & ~(uintptr_t)15);
    thread->entry = x[2];
    thread->argument = x[3];
    thread->stack_top = startup_guest_ptr(cpu, tls);
    thread->guest_errno = startup_guest_ptr(cpu, tls + 0x100);
    thread->locale = UINT64_MAX; /* LC_GLOBAL_LOCALE */
    thread->id = startup.worker_count + 2;
    thread->detached = attr && (attr->flags & 1);
    cpu_ptr(thread->cpu, SNX_CPU_MEM, startup_host_ptr(cpu, 0));
    cpu_ptr(thread->cpu, SNX_CPU_DISP, startup.dispatch);
    cpu_u64(thread->cpu, SNX_CPU_CODE_LO, startup.code_lo);
    cpu_u64(thread->cpu, SNX_CPU_CODE_HI, startup.code_hi);
    cpu_ptr(thread->cpu, SNX_CPU_RT, *(void **)((char *)cpu + SNX_CPU_RT));
    cpu_ptr(thread->cpu, SNX_CPU_THREAD, thread);
    cpu_u64(thread->cpu, SNX_CPU_TPIDR, startup_guest_ptr(cpu, tls));
    const unsigned long long tpidr = *(unsigned long long *)((char *)cpu + SNX_CPU_TPIDR);
    memcpy(tls + 0x28, startup_host_ptr(cpu, tpidr + 0x28), sizeof(uint64_t)); /* stack canary */

    thread->handle = CreateThread(NULL, 0, startup_worker, thread, 0, NULL);
    if (!thread->handle) {
        VirtualFree(memory, 0, MEM_RELEASE);
        HeapFree(startup.heap, 0, thread);
        x[0] = 11; /* EAGAIN */
        return 1;
    }
    thread->next = startup.workers;
    startup.workers = thread;
    ++startup.worker_count;
    *(unsigned long long *)startup_host_ptr(cpu, x[0]) = thread->id;
    x[0] = 0;
    /* Hand off once so the startup check observes what the new thread needs. */
    while (!thread->started) startup_wait(cpu, &startup.thread_changed);
    return 1;
}

static startup_thread *startup_find_worker(unsigned long long id)
{
    startup_thread *thread = startup.workers;
    while (thread && thread->id != id) thread = thread->next;
    return thread && !thread->joined && !(thread->detached && thread->finished) ? thread : NULL;
}

static int startup_thread_lifecycle_svc(void *cpu, const char *name, unsigned long long *x)
{
    const int join = !strcmp(name, "pthread_join");
    if (!join && strcmp(name, "pthread_detach")) return 0;
    startup_thread *thread = startup_find_worker(x[0]);
    if (join && x[0] == startup_current_thread(cpu)->id) {
        x[0] = 35; /* EDEADLK */
    } else if (!thread) {
        x[0] = 3; /* ESRCH */
    } else if (thread->detached || thread->joining) {
        x[0] = 22; /* EINVAL */
    } else {
        if (join) {
            thread->joining = 1;
            while (!thread->finished) startup_wait(cpu, &startup.thread_changed);
            if (x[1]) *(unsigned long long *)startup_host_ptr(cpu, x[1]) = thread->exit_value;
            thread->joined = 1;
        } else {
            thread->detached = 1;
        }
        x[0] = 0;
    }
    return 1;
}

static void startup_stop_workers(void)
{
    startup.stopping = 1;
    startup_wake_workers();
    LeaveCriticalSection(&startup.execution);
    for (startup_thread *thread = startup.workers; thread; thread = thread->next) {
        WaitForSingleObject(thread->handle, INFINITE);
        CloseHandle(thread->handle);
        VirtualFree(thread->stack_memory, 0, MEM_RELEASE);
    }
    DeleteCriticalSection(&startup.execution);
}
