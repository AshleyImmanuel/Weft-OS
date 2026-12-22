#ifndef ZEFITE_SCHED_THREAD_H
#define ZEFITE_SCHED_THREAD_H

#include "zefite/types.h"
#include "zefite/sync.h"
#include "zefite/core/timer.h"

struct process;
struct wait_queue;

typedef uint32_t tid_t;
#define THREAD_INVALID_TID 0
#define THREAD_MIN_STACK_SIZE 4096U
#define THREAD_DEFAULT_STACK_SIZE (16 * 1024) /* 16 KiB */
#define THREAD_NAME_MAX 32

#define THREAD_DEFAULT_PRIORITY 5
#define THREAD_KERNEL_PRIORITY  10

typedef enum thread_state {
    THREAD_STATE_EMBRYO = 0,
    THREAD_STATE_READY,
    THREAD_STATE_RUNNING,
    THREAD_STATE_BLOCKED,
    THREAD_STATE_TERMINATED
} thread_state_t;

typedef void (*thread_entry_fn)(void *arg);

/* Saved callee registers on stack during voluntary context switch.
   Kernel C compiles with -mgeneral-regs-only, so XMM/SSE state is absent
   inside kernel threads; Ring 3 user transitions save extended state separately. */
typedef struct thread_context {
    uint64_t rsi;
    uint64_t rdi;
    uint64_t r15;
    uint64_t r14;
    uint64_t r13;
    uint64_t r12;
    uint64_t rbx;
    uint64_t rbp;
    uint64_t rip;
    uint64_t caller_ret;     /* Dummy return slot so entry RSP is 8 mod 16 */
    uint64_t shadow_space[4];/* 32-byte Microsoft x64 home space */
} thread_context_t;

typedef struct thread {
    tid_t tid;
    char name[THREAD_NAME_MAX];
    thread_state_t state;
    uint64_t *rsp;            /* Current stack pointer */
    uint64_t kernel_stack_top;/* Initial 16-byte aligned top of kernel stack for TSS/SYSCALL RSP0 */
    void *stack_base;         /* Base pointer of allocated stack buffer */
    size_t stack_size;        /* Total allocated stack size in bytes */
    thread_entry_fn entry;    /* Thread entry function */
    void *arg;                /* Argument passed to entry function */
    uint32_t priority;            /* Scheduling priority */
    uint32_t time_slice_remaining;/* Remaining ticks in scheduling quantum */
    uint64_t runtime_ticks;       /* Monotonic ticks consumed */
    bool in_ready_queue;          /* Explicit ready-queue membership guard */
    bool in_reap_queue;           /* Deferred reclamation membership guard */
    struct process *process;      /* Owning process */
    struct thread *next;          /* Scheduler list linkage */
    struct thread *proc_next;     /* Process-local thread list linkage */
    struct wait_queue *wait_queue;/* Wait queue this thread is linked in, NULL if none (guarded by that queue's lock) */
    struct thread *wait_next;     /* Wait-queue list linkage */
    timer_event_t wait_timer;     /* One-shot wake timer while blocked with a deadline */
    uint64_t uaccess_fault_rip;   /* Active fault-recovery RIP for copy_from/to_user */
} thread_t;

int thread_init_subsystem(void);
thread_t *thread_create(const char *name, thread_entry_fn entry, void *arg, size_t stack_size);
void thread_destroy(thread_t *thread);
thread_t *thread_get_current(void);
void thread_set_current(thread_t *thread);
void thread_exit(void);
void thread_trampoline(void);

#if defined(ZEFITE_HOST_TEST)
/* AU01/SC04 host test hook to exercise 32-bit TID wrap exhaustion. */
void thread_set_next_tid_for_test(tid_t tid);
#endif

#if !defined(ZEFITE_HOST_TEST)
extern void thread_switch_asm(uint64_t **old_rsp, uint64_t *new_rsp);
#endif

#endif /* ZEFITE_SCHED_THREAD_H */
