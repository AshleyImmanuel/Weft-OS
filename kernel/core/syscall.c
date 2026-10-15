#include "zefite/syscall.h"
#include "zefite/sched.h"
#include "zefite/thread.h"
#include "zefite/timer.h"

static int64_t sys_version_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                  uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    return (int64_t)SYS_ABI_VERSION;
}

static int64_t sys_yield_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    sched_yield();
    return 0;
}

static int64_t sys_getpid_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                 uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    return 1; /* Default kernel root process */
}

static int64_t sys_gettid_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                 uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    thread_t *curr = thread_get_current();
    return curr ? (int64_t)curr->tid : 1;
}

static int64_t sys_time_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                               uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    return (int64_t)timer_get_uptime_ms();
}

/* Syscall Table */
static const struct syscall_entry syscall_table[SYS_MAX_SYSCALL] = {
    [SYS_version]        = { .fn = sys_version_handler, .nargs = 0, .name = "sys_version" },
    [SYS_exit]           = { .fn = NULL,                .nargs = 1, .name = "sys_exit" },
    [SYS_yield]          = { .fn = sys_yield_handler,   .nargs = 0, .name = "sys_yield" },
    [SYS_sleep]          = { .fn = NULL,                .nargs = 1, .name = "sys_sleep" },
    [SYS_getpid]         = { .fn = sys_getpid_handler,  .nargs = 0, .name = "sys_getpid" },
    [SYS_gettid]         = { .fn = sys_gettid_handler,  .nargs = 0, .name = "sys_gettid" },
    [SYS_spawn]          = { .fn = NULL,                .nargs = 3, .name = "sys_spawn" },
    [SYS_waitpid]        = { .fn = NULL,                .nargs = 3, .name = "sys_waitpid" },
    [SYS_mmap]           = { .fn = NULL,                .nargs = 4, .name = "sys_mmap" },
    [SYS_munmap]         = { .fn = NULL,                .nargs = 2, .name = "sys_munmap" },
    [SYS_mprotect]       = { .fn = NULL,                .nargs = 3, .name = "sys_mprotect" },
    [SYS_write]          = { .fn = NULL,                .nargs = 3, .name = "sys_write" },
    [SYS_read]           = { .fn = NULL,                .nargs = 3, .name = "sys_read" },
    [SYS_open]           = { .fn = NULL,                .nargs = 3, .name = "sys_open" },
    [SYS_close]          = { .fn = NULL,                .nargs = 1, .name = "sys_close" },
    [SYS_futex]          = { .fn = NULL,                .nargs = 4, .name = "sys_futex" },
    [SYS_channel_create] = { .fn = NULL,                .nargs = 0, .name = "sys_channel_create" },
    [SYS_channel_send]   = { .fn = NULL,                .nargs = 3, .name = "sys_channel_send" },
    [SYS_channel_recv]   = { .fn = NULL,                .nargs = 3, .name = "sys_channel_recv" },
    [SYS_sysinfo]        = { .fn = NULL,                .nargs = 1, .name = "sys_sysinfo" },
    [SYS_time]           = { .fn = sys_time_handler,    .nargs = 0, .name = "sys_time" },
};

const struct syscall_entry *syscall_lookup(uint64_t nr) {
    if (nr >= SYS_MAX_SYSCALL) {
        return NULL;
    }
    if (syscall_table[nr].name == NULL) {
        return NULL;
    }
    return &syscall_table[nr];
}

int64_t syscall_dispatch(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2,
                         uint64_t a3, uint64_t a4, uint64_t a5) {
    if (nr >= SYS_MAX_SYSCALL) {
        return -ENOSYS;
    }

    const struct syscall_entry *entry = &syscall_table[nr];
    if (entry->fn == NULL) {
        return -ENOSYS;
    }

    return entry->fn(a0, a1, a2, a3, a4, a5);
}
