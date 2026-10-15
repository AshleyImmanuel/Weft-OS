#include "zefite/syscall.h"
#include "zefite/uaccess.h"
#include "zefite/arch/x86_64/boundary.h"
#include "zefite/sched.h"
#include "zefite/thread.h"
#include "zefite/process.h"
#include "zefite/timer.h"

static int64_t sys_version_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                  uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    return (int64_t)SYS_ABI_VERSION;
}

static int64_t sys_exit_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                               uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    process_t *proc = process_get_current();
    if (proc != NULL) {
        process_exit(proc, (int)a0);
    }
    return 0;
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
    process_t *proc = process_get_current();
    if (proc != NULL && proc->pid > 0) {
        return (int64_t)proc->pid;
    }
    return 1; /* Default root user process */
}

static int64_t sys_gettid_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                 uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    thread_t *curr = thread_get_current();
    return curr ? (int64_t)curr->tid : 1;
}

static int64_t sys_waitpid_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                  uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a2; (void)a3; (void)a4; (void)a5;
    pid_t target_pid = (pid_t)a0;
    virt_addr_t status_uptr = (virt_addr_t)a1;

    process_t *parent = process_get_current();
    if (parent == NULL) {
        return -ECHILD;
    }

    int kernel_status = 0;
    pid_t reaped = process_wait(parent, target_pid, &kernel_status);
    if (reaped > 0 && status_uptr != 0) {
        if (copy_to_user((void *)status_uptr, &kernel_status, sizeof(kernel_status)) != 0) {
            return -EFAULT;
        }
    }
    return (int64_t)reaped;
}

static int64_t sys_time_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                               uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    return (int64_t)timer_get_uptime_ms();
}

/* Syscall Table */
static const struct syscall_entry syscall_table[SYS_MAX_SYSCALL] = {
    [SYS_version]        = { .fn = sys_version_handler, .nargs = 0, .name = "sys_version" },
    [SYS_exit]           = { .fn = sys_exit_handler,    .nargs = 1, .name = "sys_exit" },
    [SYS_yield]          = { .fn = sys_yield_handler,   .nargs = 0, .name = "sys_yield" },
    [SYS_sleep]          = { .fn = NULL,                .nargs = 1, .name = "sys_sleep" },
    [SYS_getpid]         = { .fn = sys_getpid_handler,  .nargs = 0, .name = "sys_getpid" },
    [SYS_gettid]         = { .fn = sys_gettid_handler,  .nargs = 0, .name = "sys_gettid" },
    [SYS_spawn]          = { .fn = NULL,                .nargs = 3, .name = "sys_spawn" },
    [SYS_waitpid]        = { .fn = sys_waitpid_handler, .nargs = 3, .name = "sys_waitpid" },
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

int syscall_validate_call(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2,
                          uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a3; (void)a4; (void)a5;

    if (nr >= SYS_MAX_SYSCALL) {
        return -ENOSYS;
    }

    const struct syscall_entry *entry = &syscall_table[nr];
    if (entry->name == NULL) {
        return -ENOSYS;
    }

    switch (nr) {
        case SYS_spawn:
        case SYS_open: {
            size_t str_len = 0;
            return validate_user_string((const char *)a0, 1024, &str_len);
        }

        case SYS_waitpid: {
            if (a1 != 0) {
                return validate_user_ptr((const void *)a1, sizeof(int), UACCESS_WRITE | UACCESS_ALIGNED_4);
            }
            break;
        }

        case SYS_mmap: {
            if (a1 == 0 || a1 > USER_SPACE_MAX_ADDR) {
                return -EINVAL;
            }
            break;
        }

        case SYS_munmap:
        case SYS_mprotect: {
            if (a1 == 0) {
                return -EINVAL;
            }
            if (!boundary_is_user_range(a0, (size_t)a1)) {
                return -EFAULT;
            }
            break;
        }

        case SYS_write: {
            if (a2 > 0) {
                return validate_user_ptr((const void *)a1, (size_t)a2, UACCESS_READ);
            }
            break;
        }

        case SYS_read: {
            if (a2 > 0) {
                return validate_user_ptr((void *)a1, (size_t)a2, UACCESS_WRITE);
            }
            break;
        }

        case SYS_futex: {
            return validate_user_ptr((const void *)a0, sizeof(uint32_t), UACCESS_READ | UACCESS_WRITE | UACCESS_ALIGNED_4);
        }

        case SYS_sysinfo: {
            return validate_user_ptr((void *)a0, 64, UACCESS_WRITE);
        }

        default:
            break;
    }

    return 0;
}

int64_t syscall_dispatch(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2,
                         uint64_t a3, uint64_t a4, uint64_t a5) {
    int val_rc = syscall_validate_call(nr, a0, a1, a2, a3, a4, a5);
    if (val_rc != 0) {
        return (int64_t)val_rc;
    }

    const struct syscall_entry *entry = &syscall_table[nr];
    if (entry->fn == NULL) {
        return -ENOSYS;
    }

    return entry->fn(a0, a1, a2, a3, a4, a5);
}

void syscall_dispatch_entry(struct syscall_regs *regs) {
    if (regs == NULL) {
        return;
    }

    uint64_t nr = regs->rax;
    uint64_t a0 = regs->rdi;
    uint64_t a1 = regs->rsi;
    uint64_t a2 = regs->rdx;
    uint64_t a3 = regs->r10;
    uint64_t a4 = regs->r8;
    uint64_t a5 = regs->r9;

    int64_t ret = syscall_dispatch(nr, a0, a1, a2, a3, a4, a5);
    regs->rax = (uint64_t)ret;
}
