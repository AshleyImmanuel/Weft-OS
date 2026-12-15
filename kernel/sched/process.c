#include "zefite/process.h"
#include "zefite/identity.h"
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
    wait_queue_init(&kernel_process.children_wait);
    kernel_process.aspace = aspace_get_kernel();
    kernel_process.mmap_next_addr = ASPACE_USER_MMAP_BASE;
    kernel_process.parent = NULL;
    kernel_process.children = NULL;
    kernel_process.sibling_next = NULL;
    kernel_process.threads = thread_get_current();
    kernel_process.thread_count = (kernel_process.threads != NULL) ? 1 : 0;
    kernel_process.start_time_ms = 0;
    kernel_process.user_ticks = 0;
    kernel_process.uid = UID_ROOT;
    kernel_process.gid = GID_ROOT;
    kernel_process.ref_count = 1;
    kernel_process.published = true;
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

    uint64_t flags = spinlock_irqsave(&process_subsystem_lock);
    process_t *proc = current_process;
    spinlock_irqrestore(&process_subsystem_lock, flags);
    return proc;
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

static void process_reclaim_all_threads(process_t *proc) {
    uint64_t flags = spinlock_irqsave(&proc->lock);
    thread_t *list = proc->threads;
    proc->threads = NULL;
    proc->thread_count = 0;
    thread_t *t = list;
    while (t != NULL) {
        t->process = NULL;
        t->state = THREAD_STATE_TERMINATED;
        t = t->proc_next;
    }
    spinlock_irqrestore(&proc->lock, flags);

    while (list != NULL) {
        thread_t *next = list->proc_next;
        list->proc_next = NULL;
        sched_reclaim_thread(list);
        list = next;
    }
}

static void process_free_resources(process_t *proc) {
    process_reclaim_all_threads(proc);
    handle_table_destroy(&proc->handles);

    if (proc->aspace != NULL) {
        aspace_unref(proc->aspace);
        proc->aspace = NULL;
    }

    proc->state = PROCESS_STATE_DEAD;
    kfree(proc);
}

static process_t *process_create_internal(const char *name, process_t *parent,
                                          aspace_t *aspace, bool kernel_privileged) {
    if (parent != NULL && parent != &kernel_process &&
        (!parent->published || parent->state == PROCESS_STATE_EMBRYO ||
         parent->state == PROCESS_STATE_DEAD)) {
        return NULL;
    }

    process_t *proc = kmalloc(sizeof(process_t));
    if (proc == NULL) {
        return NULL;
    }
    kmemset(proc, 0, sizeof(process_t));

    kstrlcpy(proc->name, (name != NULL) ? name : "process", PROCESS_NAME_MAX);
    proc->state = PROCESS_STATE_EMBRYO;
    proc->exit_code = 0;
    spinlock_init(&proc->lock);
    wait_queue_init(&proc->children_wait);
    proc->threads = NULL;
    proc->thread_count = 0;
    proc->start_time_ms = timer_get_uptime_ms();
    proc->user_ticks = 0;
    proc->mmap_next_addr = ASPACE_USER_MMAP_BASE;
    proc->ref_count = 1;
    proc->published = false;

    /* Initialize capability handle table and credentials before publication */
    if (parent != NULL) {
        if (handle_table_clone(&proc->handles, &parent->handles) != 0) {
            kfree(proc);
            return NULL;
        }
        proc->uid = parent->uid;
        proc->gid = parent->gid;
    } else {
        handle_table_init_standard(&proc->handles);
        proc->uid = kernel_privileged ? UID_ROOT : UID_USER;
        proc->gid = kernel_privileged ? GID_ROOT : GID_USER;
    }

    /* Manage address space before publication */
    if (aspace != NULL) {
        proc->aspace = aspace;
        aspace_ref(aspace);
    } else {
        proc->aspace = aspace_create();
        if (proc->aspace == NULL) {
            handle_table_destroy(&proc->handles);
            kfree(proc);
            return NULL;
        }
    }

    process_t *link_parent = (parent != NULL) ? parent : &kernel_process;
    proc->parent = link_parent;
    proc->children = NULL;
    proc->sibling_next = NULL;

    /* Allocate PID, link into parent hierarchy, and publish only once fully initialized */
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
        process_free_resources(proc);
        return NULL;
    }

    proc->pid = assigned_pid;
    proc->state = PROCESS_STATE_READY;

    uint64_t pflags = spinlock_irqsave(&link_parent->lock);
    proc->sibling_next = link_parent->children;
    link_parent->children = proc;
    spinlock_irqrestore(&link_parent->lock, pflags);

    proc->published = true;
    process_table[assigned_pid] = proc;
    active_process_count++;

    spinlock_irqrestore(&process_subsystem_lock, flags);
    return proc;
}

process_t *process_create(const char *name, process_t *parent, aspace_t *aspace) {
    return process_create_internal(name, parent, aspace, false);
}

process_t *process_create_kernel(const char *name, aspace_t *aspace) {
    return process_create_internal(name, NULL, aspace, true);
}

static bool process_is_discoverable_locked(const process_t *proc) {
    if (proc == NULL || !proc->published) {
        return false;
    }
    if (proc->state == PROCESS_STATE_EMBRYO || proc->state == PROCESS_STATE_DEAD) {
        return false;
    }
    return true;
}

process_t *process_lookup(pid_t pid) {
    if (pid >= PROCESS_MAX_COUNT) {
        return NULL;
    }
    uint64_t flags = spinlock_irqsave(&process_subsystem_lock);
    process_t *proc = process_table[pid];
    if (!process_is_discoverable_locked(proc)) {
        proc = NULL;
    }
    spinlock_irqrestore(&process_subsystem_lock, flags);
    return proc;
}

process_t *process_lookup_ref(pid_t pid) {
    if (pid >= PROCESS_MAX_COUNT) {
        return NULL;
    }
    uint64_t flags = spinlock_irqsave(&process_subsystem_lock);
    process_t *proc = process_table[pid];
    if (!process_is_discoverable_locked(proc)) {
        spinlock_irqrestore(&process_subsystem_lock, flags);
        return NULL;
    }
    if (proc->pid != PROCESS_KERNEL_PID) {
        proc->ref_count++;
    }
    spinlock_irqrestore(&process_subsystem_lock, flags);
    return proc;
}

void process_ref(process_t *proc) {
    if (proc == NULL || proc->pid == PROCESS_KERNEL_PID) {
        return;
    }
    uint64_t flags = spinlock_irqsave(&process_subsystem_lock);
    if (proc->ref_count > 0 && proc->state != PROCESS_STATE_DEAD) {
        proc->ref_count++;
    }
    spinlock_irqrestore(&process_subsystem_lock, flags);
}

void process_unref(process_t *proc) {
    if (proc == NULL || proc->pid == PROCESS_KERNEL_PID) {
        return;
    }
    uint64_t flags = spinlock_irqsave(&process_subsystem_lock);
    if (proc->ref_count > 0) {
        proc->ref_count--;
    }
    bool free_now = (proc->ref_count == 0 && !proc->published);
    spinlock_irqrestore(&process_subsystem_lock, flags);

    if (free_now) {
        process_free_resources(proc);
    } else {
        process_reclaim_all_threads(proc);
    }
}

uint32_t process_get_ref_count(const process_t *proc) {
    if (proc == NULL) {
        return 0;
    }
    if (proc->pid == PROCESS_KERNEL_PID) {
        return 1;
    }
    uint64_t flags = spinlock_irqsave(&process_subsystem_lock);
    uint32_t count = proc->ref_count;
    spinlock_irqrestore(&process_subsystem_lock, flags);
    return count;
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

    /* Terminate associated threads and detach them from the ready queue (SC02). */
    thread_t *t = proc->threads;
    while (t != NULL) {
        t->state = THREAD_STATE_TERMINATED;
        sched_remove_thread(t);
        t = t->proc_next;
    }

    spinlock_irqrestore(&proc->lock, flags);

    /* Wake waiters under parent->lock so their check-and-prepare cannot
       race this zombie transition (SC04). */
    process_t *wait_parent = proc->parent;
    if (wait_parent != NULL && wait_parent != proc) {
        uint64_t wflags = spinlock_irqsave(&wait_parent->lock);
        wait_queue_wake_all(&wait_parent->children_wait);
        spinlock_irqrestore(&wait_parent->lock, wflags);
    }

    /* Notify service supervisor if this process was a managed service */
    service_supervisor_on_process_exit(proc->pid, exit_code, exit_code < 0);

    thread_t *curr = thread_get_current();
    if (curr != NULL && curr->process == proc) {
        thread_exit();
    }
}

static pid_t process_wait_impl(process_t *parent, pid_t target_pid, int *status_out,
                               bool consume, bool do_block) {
    if (parent == NULL) {
        return -EINVAL;
    }
    if (target_pid == 0) {
        return -EINVAL; /* Process-group waits are not supported */
    }

    for (;;) {
        uint64_t flags = spinlock_irqsave(&parent->lock);

        if (parent->children == NULL) {
            spinlock_irqrestore(&parent->lock, flags);
            return -ECHILD;
        }

        bool match_exists = false;
        process_t *found = NULL;
        process_t *found_prev = NULL;

        process_t *curr = parent->children;
        process_t *prev = NULL;
        while (curr != NULL) {
            if (target_pid == (pid_t)-1 || curr->pid == target_pid) {
                match_exists = true;
                if (curr->state == PROCESS_STATE_ZOMBIE) {
                    found = curr;
                    found_prev = prev;
                    break;
                }
            }
            prev = curr;
            curr = curr->sibling_next;
        }

        if (found != NULL) {
            pid_t found_pid = found->pid;
            int exit_code = found->exit_code;

            if (consume) {
                if (found_prev == NULL) {
                    parent->children = found->sibling_next;
                } else {
                    found_prev->sibling_next = found->sibling_next;
                }
                found->sibling_next = NULL;
            }
            spinlock_irqrestore(&parent->lock, flags);

            if (status_out != NULL) {
                *status_out = exit_code;
            }
            if (consume) {
                process_destroy(found);
            }
            return found_pid;
        }

        if (!match_exists) {
            spinlock_irqrestore(&parent->lock, flags);
            return -ECHILD;
        }

        if (!do_block) {
            spinlock_irqrestore(&parent->lock, flags);
            return 0; /* Children still running, none ready to reap */
        }

        /* The wake in process_exit serializes with this prepare through
           parent->lock, so a child exiting now cannot be missed (SC04). */
        int prc = wait_queue_prepare_to_wait(&parent->children_wait);
        spinlock_irqrestore(&parent->lock, flags);
        if (prc != 0) {
            return (prc == -EWOULDBLOCK) ? 0 : prc;
        }
        sched_block_current();
    }
}

pid_t process_wait_peek(process_t *parent, pid_t target_pid, int *status_out) {
    return process_wait_impl(parent, target_pid, status_out, false, false);
}

pid_t process_wait(process_t *parent, pid_t target_pid, int *status_out) {
    return process_wait_impl(parent, target_pid, status_out, true, true);
}

pid_t process_wait_block(process_t *parent, pid_t target_pid) {
    pid_t rc = process_wait_impl(parent, target_pid, NULL, false, true);
    return (rc > 0) ? 0 : rc;
}

void process_destroy(process_t *proc) {
    if (proc == NULL || proc->pid == PROCESS_KERNEL_PID) {
        return;
    }

    uint64_t gflags = spinlock_irqsave(&process_subsystem_lock);
    if (!proc->published) {
        spinlock_irqrestore(&process_subsystem_lock, gflags);
        return;
    }

    proc->published = false;
    proc->state = PROCESS_STATE_DEAD;
    if (proc->pid < PROCESS_MAX_COUNT && process_table[proc->pid] == proc) {
        process_table[proc->pid] = NULL;
    }
    if (current_process == proc) {
        current_process = NULL;
    }
    thread_t *curr_t = thread_get_current();
    if (curr_t != NULL && curr_t->process == proc) {
        curr_t->process = NULL;
    }
    if (active_process_count > 0) {
        active_process_count--;
    }
    if (proc->ref_count > 0) {
        proc->ref_count--;
    }
    bool free_now = (proc->ref_count == 0);
    process_t *unlink_parent = (proc->parent == &kernel_process) ? &kernel_process : NULL;
    spinlock_irqrestore(&process_subsystem_lock, gflags);

    if (unlink_parent != NULL) {
        uint64_t pflags = spinlock_irqsave(&unlink_parent->lock);
        process_t *c = unlink_parent->children;
        process_t *p = NULL;
        while (c != NULL) {
            if (c == proc) {
                if (p == NULL) {
                    unlink_parent->children = c->sibling_next;
                } else {
                    p->sibling_next = c->sibling_next;
                }
                c->sibling_next = NULL;
                break;
            }
            p = c;
            c = c->sibling_next;
        }
        spinlock_irqrestore(&unlink_parent->lock, pflags);
    }

    if (free_now) {
        process_free_resources(proc);
    } else {
        process_reclaim_all_threads(proc);
    }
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
    if (curr == NULL || curr->uid != UID_ROOT) {
        return -EPERM;
    }
    uint64_t flags = spinlock_irqsave(&proc->lock);
    proc->uid = uid;
    proc->gid = gid;
    spinlock_irqrestore(&proc->lock, flags);
    return 0;
}
