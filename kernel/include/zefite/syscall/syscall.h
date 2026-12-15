#ifndef ZEFITE_SYSCALL_SYSCALL_H
#define ZEFITE_SYSCALL_SYSCALL_H

#include "zefite/types.h"
#include "zefite/errno.h"

/* Zefite OS Syscall ABI Versioning */
#define SYS_ABI_VERSION_MAJOR 1
#define SYS_ABI_VERSION_MINOR 0
#define SYS_ABI_VERSION       (((uint32_t)SYS_ABI_VERSION_MAJOR << 16) | (uint32_t)SYS_ABI_VERSION_MINOR)

/* Syscall Identifiers */
#define SYS_version           0
#define SYS_exit              1
#define SYS_yield             2
#define SYS_sleep             3
#define SYS_getpid            4
#define SYS_gettid            5
#define SYS_spawn             6
#define SYS_waitpid           7

#define SYS_mmap              10
#define SYS_munmap            11
#define SYS_mprotect          12

#define SYS_write             20
#define SYS_read              21
#define SYS_open              22
#define SYS_close             23
#define SYS_mount             24
#define SYS_umount            25

#define SYS_futex             30

#define SYS_channel_create    40
#define SYS_channel_send      41
#define SYS_channel_recv      42
#define SYS_service_ctrl      45

#define SERVICE_CTRL_START    1
#define SERVICE_CTRL_STOP     2
#define SERVICE_CTRL_RESTART  3
#define SERVICE_CTRL_STATUS   4

#define SYS_sysinfo           50
#define SYS_time              51

/* Network Socket System Calls (Phase N09) */
#define SYS_socket            60
#define SYS_bind              61
#define SYS_connect           62
#define SYS_listen            63
#define SYS_accept            64
#define SYS_sendto            65
#define SYS_recvfrom          66
#define SYS_send              67
#define SYS_recv              68
#define SYS_poll              69
#define SYS_setsockopt        70
#define SYS_getsockopt        71
#define SYS_shutdown          72

#ifdef ZEFITE_RING3_SELFTEST
#define SYS_selftest_ping     90
#define SYS_selftest_exit     91
#endif

#define SYS_MAX_SYSCALL       96

/* Maximum Arguments supported by Syscall ABI */
#define SYS_MAX_ARGS          6

#define SYS_MAX_PATH_LEN      1024
#define SYS_MAX_STRING_LEN    1024

/* Memory protection flags for SYS_mmap and SYS_mprotect (W^X enforced) */
#define SYS_PROT_NONE         0x0U
#define SYS_PROT_READ         0x1U
#define SYS_PROT_WRITE        0x2U
#define SYS_PROT_EXEC         0x4U
#define SYS_PROT_MASK         (SYS_PROT_READ | SYS_PROT_WRITE | SYS_PROT_EXEC)

/* Structured System Information Block */
struct zefite_sysinfo {
    uint64_t uptime_ms;
    uint64_t total_ram_bytes;
    uint64_t free_ram_bytes;
    uint32_t process_count;
    uint32_t thread_count;
    uint64_t reserved[3];
};

/* Register Context Frame passed to/from low-level entry */
struct syscall_regs {
    uint64_t r15;
    uint64_t r14;
    uint64_t r13;
    uint64_t r12;
    uint64_t r11; /* Saved user RFLAGS */
    uint64_t r10; /* 4th argument */
    uint64_t r9;  /* 6th argument */
    uint64_t r8;  /* 5th argument */
    uint64_t rbp;
    uint64_t rdi; /* 1st argument */
    uint64_t rsi; /* 2nd argument */
    uint64_t rdx; /* 3rd argument */
    uint64_t rcx; /* Saved user RIP */
    uint64_t rbx;
    uint64_t rax; /* Syscall number / return code */
    uint64_t rsp; /* User stack pointer */
} __attribute__((packed));

/* Syscall Handler Function Pointer Type */
typedef int64_t (*syscall_fn_t)(uint64_t arg0, uint64_t arg1, uint64_t arg2,
                                uint64_t arg3, uint64_t arg4, uint64_t arg5);

/* Syscall Table Descriptor */
struct syscall_entry {
    syscall_fn_t fn;
    uint8_t      nargs;
    const char  *name;
};

/* Core Syscall Dispatcher */
int64_t syscall_dispatch(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2,
                         uint64_t a3, uint64_t a4, uint64_t a5);

/* Low-level Entry Bridge from Assembly Frame */
void syscall_dispatch_entry(struct syscall_regs *regs);

/* Low-level Assembly Syscall Entry Stub */
void syscall_entry_stub(void);

/* Pre-dispatch Argument Validator */
int syscall_validate_call(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2,
                          uint64_t a3, uint64_t a4, uint64_t a5);

/* Protection-flag translator enforcing W^X */
int syscall_prot_to_vmm_flags(uint64_t prot, uint64_t *out_vmm_flags);

/* Ring 3 SYSRET frame validation and unsafe-target abort hook */
bool syscall_validate_sysret_frame(const struct syscall_regs *regs);
void syscall_invalid_return_abort(uint64_t user_rip, uint64_t user_rsp);

/* Query Syscall Metadata */
const struct syscall_entry *syscall_lookup(uint64_t nr);

#endif /* ZEFITE_SYSCALL_SYSCALL_H */
