#include "zefite/process.h"
#include "zefite/mm/heap.h"
#include "zefite/kstring.h"
#include "zefite/timer.h"
#include "zefite/sched.h"
#include "zefite/serial.h"
#include "zefite/errno.h"
#include "zefite/service.h"

static process_t *process_table[PROCESS_MAX_COUNT];
static spinlock_t process_subsystem_lock = SPINLOCK_INIT;
static pid_t next_pid_counter = 1;
static process_t kernel_process;
static process_t *current_process = NULL;
static size_t active_process_count = 0;

int process_init_subsystem(void) {
    uint64_t flags = spinlock_irqsave(&process_subsystem_lock);

    for (size_t i = 0; i < PROCESS_MAX_COUNT; i++) {
        process_table[i] = NULL;
    }

    kmemset(&kernel_process, 0, sizeof(process_t));
    kernel_process.pid = PROCESS_KERNEL_PID;
    kstrlcpy(kernel_process.name, "kernel", PROCESS_NAME_MAX);
    kernel_process.state = PROCESS_STATE_RUNNING;
    kernel_process.exit_code = 0;
    spinlock_init(&kernel_process.lock);
    kernel_process.aspace = aspace_get_kernel();
    kernel_process.mmap_next_addr = ASPACE_USER_MMAP_BASE;
    kernel_process.parent = NULL;
    kernel_process.children = NULL;
    kernel_process.sibling_next = NULL;
    kernel_process.threads = thread_get_current();
    kernel_process.thread_count = (kernel_process.threads != NULL) ? 1 : 0;
    kernel_process.start_time_ms = 0;
    kernel_process.user_ticks = 0;
    handle_table_init_standard(&kernel_process.handles);

    process_table[0] = &kernel_process;
    active_process_count = 1;
    current_process = &kernel_process;
    next_pid_counter = 1;

    thread_t *curr = thread_get_current();
    if (curr != NULL) {
        curr->process = &kernel_process;
    }

    spinlock_irqrestore(&process_subsystem_lock, flags);

#if !defined(ZEFITE_HOST_TEST)
    serial_puts("[PROCESS] Subsystem initialized. Kernel PID 0 registered\n");
#endif
    return 0;
}

process_t *process_get_kernel_process(void) {
    if (kernel_process.handles.count == 0) {
        handle_table_init_standard(&kernel_process.handles);
    }
    return &kernel_process;
}

process_t *process_get_current(void) {
    thread_t *curr = thread_get_current();
    if (curr != NULL && curr->process != NULL) {
        return curr->process;
    }
    if (kernel_process.handles.count == 0) {
        handle_table_init_standard(&kernel_process.handles);
    }
    return current_process ? current_process : &kernel_process;
}

void process_set_current(process_t *proc) {
    uint64_t flags = spinlock_irqsave(&process_subsystem_lock);
    current_process = proc;
    spinlock_irqrestore(&process_subsystem_lock, flags);

    thread_t *curr = thread_get_current();
    if (curr != NULL) {
        curr->process = proc;
    }

    if (proc != NULL && proc->aspace != NULL) {
        aspace_switch(proc->aspace);
    }
}

process_t *process_create(const char *name, process_t *parent, aspace_t *aspace) {
    process_t *proc = kmalloc(sizeof(process_t));
    if (proc == NULL) {
        return NULL;
    }
    kmemset(proc, 0, sizeof(process_t));

    uint64_t flags = spinlock_irqsave(&process_subsystem_lock);

    pid_t assigned_pid = PROCESS_INVALID_PID;
    for (size_t scan = 0; scan < PROCESS_MAX_COUNT; scan++) {
        pid_t candidate = next_pid_counter++;
        if (next_pid_counter >= PROCESS_MAX_COUNT) {
            next_pid_counter = 1;
        }
        if (candidate > 0 && candidate < PROCESS_MAX_COUNT && process_table[candidate] == NULL) {
            assigned_pid = candidate;
            break;
        }
    }

    if (assigned_pid == PROCESS_INVALID_PID) {
        spinlock_irqrestore(&process_subsystem_lock, flags);
        kfree(proc);
        return NULL;
    }

    proc->pid = assigned_pid;
    process_table[assigned_pid] = proc;
    active_process_count++;

    spinlock_irqrestore(&process_subsystem_lock, flags);

    kstrlcpy(proc->name, (name != NULL) ? name : "process", PROCESS_NAME_MAX);
    proc->state = PROCESS_STATE_READY;
    proc->exit_code = 0;
    spinlock_init(&proc->lock);
    proc->threads = NULL;
    proc->thread_count = 0;
    proc->start_time_ms = timer_get_uptime_ms();
    proc->user_ticks = 0;
    proc->mmap_next_addr = ASPACE_USER_MMAP_BASE;

    /* Initialize capability handle table: inherit transferable capabilities or setup standard console */
    if (parent != NULL) {
        handle_table_clone(&proc->handles, &parent->handles);
        proc->uid = parent->uid;
        proc->gid = parent->gid;
    } else {
        handle_table_init_standard(&proc->handles);
        proc->uid = 0;
        proc->gid = 0;
    }

    /* Manage address space */
    if (aspace != NULL) {
        proc->aspace = aspace;
        aspace_ref(aspace);
    } else {
        proc->aspace = aspace_create();
        if (proc->aspace == NULL) {
            handle_table_destroy(&proc->handles);
            uint64_t gflags = spinlock_irqsave(&process_subsystem_lock);
            process_table[assigned_pid] = NULL;
            active_process_count--;
            spinlock_irqrestore(&process_subsystem_lock, gflags);
            kfree(proc);
            return NULL;
        }
    }

    /* Hierarchy linkage */
    if (parent == NULL && proc->pid != PROCESS_KERNEL_PID) {
        parent = &kernel_process;
    }
    proc->parent = parent;
    proc->children = NULL;
    proc->sibling_next = NULL;

    if (parent != NULL) {
        uint64_t pflags = spinlock_irqsave(&parent->lock);
        proc->sibling_next = parent->children;
        parent->children = proc;
        spinlock_irqrestore(&parent->lock, pflags);
    }

    return proc;
}

process_t *process_lookup(pid_t pid) {
    if (pid >= PROCESS_MAX_COUNT) {
        return NULL;
    }
    uint64_t flags = spinlock_irqsave(&process_subsystem_lock);
    process_t *proc = process_table[pid];
    spinlock_irqrestore(&process_subsystem_lock, flags);
    return proc;
}

int process_add_thread(process_t *proc, thread_t *thread) {
    if (proc == NULL || thread == NULL) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&proc->lock);
    thread->process = proc;
    thread->proc_next = proc->threads;
    proc->threads = thread;
    proc->thread_count++;
    spinlock_irqrestore(&proc->lock, flags);

    return 0;
}

int process_remove_thread(process_t *proc, thread_t *thread) {
    if (proc == NULL || thread == NULL) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&proc->lock);
    thread_t *curr = proc->threads;
    thread_t *prev = NULL;
    int found = -ESRCH;

    while (curr != NULL) {
        if (curr == thread) {
            if (prev == NULL) {
                proc->threads = curr->proc_next;
            } else {
                prev->proc_next = curr->proc_next;
            }
            curr->proc_next = NULL;
            curr->process = NULL;
            if (proc->thread_count > 0) {
                proc->thread_count--;
            }
            found = 0;
            break;
        }
        prev = curr;
        curr = curr->proc_next;
    }

    spinlock_irqrestore(&proc->lock, flags);
    return found;
}

void process_exit(process_t *proc, int exit_code) {
    if (proc == NULL || proc->pid == PROCESS_KERNEL_PID) {
        return;
    }

    uint64_t flags = spinlock_irqsave(&proc->lock);
    proc->state = PROCESS_STATE_ZOMBIE;
    proc->exit_code = exit_code;

    /* Reparent children to init process or kernel process */
    process_t *reparent_target = (process_table[PROCESS_INIT_PID] != NULL && process_table[PROCESS_INIT_PID] != proc)
                                 ? process_table[PROCESS_INIT_PID]
                                 : &kernel_process;

    process_t *child = proc->children;
    proc->children = NULL;

    while (child != NULL) {
        process_t *next_child = child->sibling_next;
        child->parent = reparent_target;

        uint64_t rflags = spinlock_irqsave(&reparent_target->lock);
        child->sibling_next = reparent_target->children;
        reparent_target->children = child;
        spinlock_irqrestore(&reparent_target->lock, rflags);

        child = next_child;
    }

    /* Terminate associated threads */
    thread_t *t = proc->threads;
    while (t != NULL) {
        t->state = THREAD_STATE_TERMINATED;
        t = t->proc_next;
    }

    spinlock_irqrestore(&proc->lock, flags);

    /* Notify service supervisor if this process was a managed service */
    service_supervisor_on_process_exit(proc->pid, exit_code, exit_code < 0);

    thread_t *curr = thread_get_current();
    if (curr != NULL && curr->process == proc) {
        thread_exit();
    }
}

static pid_t process_wait_impl(process_t *parent, pid_t target_pid, int *status_out, bool consume) {
    if (parent == NULL) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&parent->lock);

    if (parent->children == NULL) {
        spinlock_irqrestore(&parent->lock, flags);
        return -ECHILD;
    }

    if (target_pid == (pid_t)-1) {
        process_t *curr = parent->children;
        process_t *prev = NULL;

        while (curr != NULL) {
            if (curr->state == PROCESS_STATE_ZOMBIE) {
                pid_t found_pid = curr->pid;
                int exit_code = curr->exit_code;

                if (consume) {
                    if (prev == NULL) {
                        parent->children = curr->sibling_next;
                    } else {
                        prev->sibling_next = curr->sibling_next;
                    }
                    curr->sibling_next = NULL;
                }
                spinlock_irqrestore(&parent->lock, flags);

                if (status_out != NULL) {
                    *status_out = exit_code;
                }
                if (consume) {
                    process_destroy(curr);
                }
                return found_pid;
            }
            prev = curr;
            curr = curr->sibling_next;
        }

        spinlock_irqrestore(&parent->lock, flags);
        return 0; /* Children still running, none ready to reap */
    }

    if (target_pid > 0) {
        process_t *curr = parent->children;
        process_t *prev = NULL;

        while (curr != NULL) {
            if (curr->pid == target_pid) {
                if (curr->state == PROCESS_STATE_ZOMBIE) {
                    int exit_code = curr->exit_code;
                    if (consume) {
                        if (prev == NULL) {
                            parent->children = curr->sibling_next;
                        } else {
                            prev->sibling_next = curr->sibling_next;
                        }
                        curr->sibling_next = NULL;
                    }
                    spinlock_irqrestore(&parent->lock, flags);

                    if (status_out != NULL) {
                        *status_out = exit_code;
                    }
                    if (consume) {
                        process_destroy(curr);
                    }
                    return target_pid;
                }
                spinlock_irqrestore(&parent->lock, flags);
                return 0; /* Child still active */
            }
            prev = curr;
            curr = curr->sibling_next;
        }

        spinlock_irqrestore(&parent->lock, flags);
        return -ECHILD;
    }

    spinlock_irqrestore(&parent->lock, flags);
    return -EINVAL;
}

pid_t process_wait_peek(process_t *parent, pid_t target_pid, int *status_out) {
    return process_wait_impl(parent, target_pid, status_out, false);
}

pid_t process_wait(process_t *parent, pid_t target_pid, int *status_out) {
    return process_wait_impl(parent, target_pid, status_out, true);
}

void process_destroy(process_t *proc) {
    if (proc == NULL || proc->pid == PROCESS_KERNEL_PID) {
        return;
    }

    uint64_t gflags = spinlock_irqsave(&process_subsystem_lock);
    if (proc->pid < PROCESS_MAX_COUNT) {
        process_table[proc->pid] = NULL;
    }
    if (active_process_count > 0) {
        active_process_count--;
    }
    spinlock_irqrestore(&process_subsystem_lock, gflags);

    handle_table_destroy(&proc->handles);

    if (proc->aspace != NULL) {
        aspace_unref(proc->aspace);
        proc->aspace = NULL;
    }

    proc->state = PROCESS_STATE_DEAD;
    kfree(proc);
}

size_t process_get_count(void) {
    uint64_t flags = spinlock_irqsave(&process_subsystem_lock);
    size_t count = active_process_count;
    spinlock_irqrestore(&process_subsystem_lock, flags);
    return count;
}

uid_t process_get_uid(const process_t *proc) {
    if (proc == NULL) {
        return 0;
    }
    return proc->uid;
}

gid_t process_get_gid(const process_t *proc) {
    if (proc == NULL) {
        return 0;
    }
    return proc->gid;
}

int process_set_credentials(process_t *proc, uid_t uid, gid_t gid) {
    if (proc == NULL) {
        return -EINVAL;
    }
    process_t *curr = process_get_current();
    if (curr != NULL && curr->uid != 0) {
        return -EPERM;
    }
    uint64_t flags = spinlock_irqsave(&proc->lock);
    proc->uid = uid;
    proc->gid = gid;
    spinlock_irqrestore(&proc->lock, flags);
    return 0;
}
