#ifndef ZEFITE_SCHED_PROCESS_H
#define ZEFITE_SCHED_PROCESS_H

#include "zefite/types.h"
#include "zefite/sync.h"
#include "zefite/mm/aspace.h"
#include "zefite/thread.h"
#include "zefite/sched/waitq.h"
#include "zefite/capability.h"

typedef uint32_t pid_t;

#define PROCESS_INVALID_PID 0
#define PROCESS_KERNEL_PID  0
#define PROCESS_INIT_PID    1

#define PROCESS_NAME_MAX    32
#define PROCESS_MAX_COUNT   1024

typedef enum process_state {
    PROCESS_STATE_EMBRYO = 0,
    PROCESS_STATE_READY,
    PROCESS_STATE_RUNNING,
    PROCESS_STATE_BLOCKED,
    PROCESS_STATE_ZOMBIE,
    PROCESS_STATE_DEAD
} process_state_t;

typedef struct process {
    pid_t pid;
    char name[PROCESS_NAME_MAX];
    process_state_t state;
    int exit_code;

    spinlock_t lock;

    aspace_t *aspace;             /* Virtual address space */
    uint64_t mmap_next_addr;      /* Per-process hint for hintless SYS_mmap allocations */
    handle_table_t handles;       /* Per-process Capability Handle Table */

    struct process *parent;       /* Parent process */
    struct process *children;     /* Head of child processes list */
    struct process *sibling_next; /* Sibling in parent's children list */
    wait_queue_t children_wait;   /* Threads blocked waiting for a child to exit */

    thread_t *threads;            /* List of threads belonging to this process */
    size_t thread_count;          /* Number of active threads */

    uint64_t start_time_ms;       /* Uptime timestamp when process was created */
    uint64_t user_ticks;          /* Total CPU ticks consumed */

    uid_t uid;                    /* User ID owner */
    gid_t gid;                    /* Primary group ID owner */

    uint32_t ref_count;           /* Lifetime references (1 for live table entry + active lookups) */
    bool published;               /* True once fully initialized and published in process_table */
} process_t;

/* Subsystem initialization */
int process_init_subsystem(void);

/* Process creation and lookup */
process_t *process_create(const char *name, process_t *parent, aspace_t *aspace);
process_t *process_create_kernel(const char *name, aspace_t *aspace);
process_t *process_lookup(pid_t pid);
process_t *process_lookup_ref(pid_t pid);
void process_ref(process_t *proc);
void process_unref(process_t *proc);
uint32_t process_get_ref_count(const process_t *proc);
process_t *process_get_kernel_process(void);
process_t *process_get_current(void);
void process_set_current(process_t *proc);

/* Thread association */
int process_add_thread(process_t *proc, thread_t *thread);
int process_remove_thread(process_t *proc, thread_t *thread);

/* Termination and reaping */
void process_exit(process_t *proc, int exit_code);
/* Non-blocking observation of a zombie child without reaping it. */
pid_t process_wait_peek(process_t *parent, pid_t target_pid, int *status_out);
/* Reap a zombie child; blocks until one is available (thread context on
   the kernel scheduler). Returns 0 with live children only when blocking
   is impossible (host builds). */
pid_t process_wait(process_t *parent, pid_t target_pid, int *status_out);
/* Block until a matching child is a zombie without reaping it. Returns 0
   when a zombie is available, -ECHILD when no matching child exists, or
   -EWOULDBLOCK when the context cannot block. */
pid_t process_wait_block(process_t *parent, pid_t target_pid);
void process_destroy(process_t *proc);

/* Metrics */
size_t process_get_count(void);

/* Process Credentials */
uid_t process_get_uid(const process_t *proc);
gid_t process_get_gid(const process_t *proc);
int process_set_credentials(process_t *proc, uid_t uid, gid_t gid);

#endif /* ZEFITE_SCHED_PROCESS_H */
