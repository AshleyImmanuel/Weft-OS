#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "zefite/service.h"
#include "zefite/sync.h"
#include "zefite/errno.h"
#include "zefite/kstring.h"
#include "zefite/timer.h"
#include "zefite/process.h"
#include "zefite/thread.h"
#include "zefite/capability.h"
#include "zefite/ipc.h"
#include "zefite/mm/aspace.h"
#include "zefite/mm/heap.h"
#include "zefite/sched.h"

typedef struct service_descriptor {
    service_id_t id;
    bool in_use;
    service_config_t config;
    service_state_t state;
    pid_t pid;
    handle_t supervisor_channel;
    handle_t service_channel;
    channel_endpoint_t *supervisor_endpoint;
    channel_endpoint_t *service_endpoint;

    uint32_t restart_count;
    uint32_t total_restarts;
    uint64_t window_start_ms;
    uint64_t last_start_ms;
    uint64_t last_exit_ms;
    int last_exit_code;
    bool is_flapping;
    bool restart_pending;
    uint64_t restart_due_ms;
} service_descriptor_t;

static service_descriptor_t service_table[SERVICE_MAX_COUNT];
static spinlock_t supervisor_lock;
static bool supervisor_initialized = false;
static size_t active_service_count = 0;

#if defined(ZEFITE_HOST_TEST)
static bool host_fail_next_worker_create = false;

void service_set_host_fail_next_worker_create(bool fail) {
    host_fail_next_worker_create = fail;
}
#endif

static void service_release_supervisor_channel_locked(service_descriptor_t *desc) {
    process_t *kproc = process_get_kernel_process();
    if (kproc != NULL && desc->supervisor_channel != INVALID_HANDLE) {
        (void)handle_close(&kproc->handles, desc->supervisor_channel);
    }
    desc->supervisor_channel = INVALID_HANDLE;

    if (desc->supervisor_endpoint != NULL) {
        channel_endpoint_close(desc->supervisor_endpoint);
        desc->supervisor_endpoint = NULL;
    }
    desc->service_endpoint = NULL;
    desc->service_channel = INVALID_HANDLE;
}

static int service_launch_locked(service_descriptor_t *desc, bool is_restart) {
    desc->state = SERVICE_STATE_STARTING;
    desc->pid = PROCESS_INVALID_PID;
    if (!is_restart) {
        desc->restart_count = 0;
        desc->is_flapping = false;
    }

    service_release_supervisor_channel_locked(desc);

    process_t *proc = process_create_kernel(desc->config.name, NULL);
    if (proc == NULL) {
        desc->state = SERVICE_STATE_FAILED;
        return -ENOMEM;
    }

    channel_endpoint_t *sup_ep = NULL;
    channel_endpoint_t *srv_ep = NULL;
    int rc = channel_create_pair(&sup_ep, &srv_ep);
    if (rc != 0) {
        process_destroy(proc);
        desc->state = SERVICE_STATE_FAILED;
        return rc;
    }

    capability_t srv_cap;
    srv_cap.type = CAP_TYPE_CHANNEL;
    srv_cap.rights = CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_TRANSFER | CAP_RIGHT_INSPECT;
    srv_cap.object = srv_ep;

    handle_t srv_h = handle_allocate_exact(&proc->handles, HANDLE_SERVICE_CONTROL, srv_cap);
    if (srv_h == INVALID_HANDLE) {
        srv_h = handle_allocate(&proc->handles, srv_cap);
    }
    if (srv_h == INVALID_HANDLE) {
        channel_endpoint_close(srv_ep);
        channel_endpoint_close(sup_ep);
        process_destroy(proc);
        desc->state = SERVICE_STATE_FAILED;
        return -ENOMEM;
    }

    process_t *kproc = process_get_kernel_process();
    if (kproc == NULL || channel_endpoint_ref(sup_ep) != 0) {
        channel_endpoint_close(sup_ep);
        process_destroy(proc);
        desc->state = SERVICE_STATE_FAILED;
        return -ENOMEM;
    }

    capability_t sup_cap;
    sup_cap.type = CAP_TYPE_CHANNEL;
    sup_cap.rights = CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_TRANSFER | CAP_RIGHT_INSPECT;
    sup_cap.object = sup_ep;

    handle_t sup_h = handle_allocate(&kproc->handles, sup_cap);
    if (sup_h == INVALID_HANDLE) {
        channel_endpoint_close(sup_ep);
        channel_endpoint_close(sup_ep);
        process_destroy(proc);
        desc->state = SERVICE_STATE_FAILED;
        return -ENOMEM;
    }

    desc->supervisor_endpoint = sup_ep;
    desc->service_endpoint = srv_ep;
    desc->supervisor_channel = sup_h;
    desc->service_channel = srv_h;

    if (desc->config.entry_fn != NULL) {
        thread_t *t = NULL;
#if defined(ZEFITE_HOST_TEST)
        if (host_fail_next_worker_create) {
            host_fail_next_worker_create = false;
        } else {
            t = thread_create(desc->config.name, desc->config.entry_fn, desc->config.entry_arg, 0);
        }
#else
        t = thread_create(desc->config.name, desc->config.entry_fn, desc->config.entry_arg, 0);
#endif
        if (t == NULL) {
            service_release_supervisor_channel_locked(desc);
            process_destroy(proc);
            desc->state = SERVICE_STATE_FAILED;
            return -ENOMEM;
        }
        if (process_add_thread(proc, t) != 0) {
            thread_destroy(t);
            service_release_supervisor_channel_locked(desc);
            process_destroy(proc);
            desc->state = SERVICE_STATE_FAILED;
            return -EINVAL;
        }
        sched_add_thread(t);
    }

    desc->pid = proc->pid;
    uint64_t now = timer_get_uptime_ms();
    desc->last_start_ms = now;
    if (desc->window_start_ms == 0) {
        desc->window_start_ms = now;
    }

    desc->state = SERVICE_STATE_RUNNING;
    proc->state = PROCESS_STATE_RUNNING;
    active_service_count++;
    return 0;
}

int service_supervisor_init(void) {
    spinlock_init(&supervisor_lock);
    kmemset(service_table, 0, sizeof(service_table));
    supervisor_initialized = true;
    active_service_count = 0;
    return 0;
}

int service_register(const service_config_t *config, service_id_t *out_id) {
    if (!supervisor_initialized) {
        service_supervisor_init();
    }
    if (config == NULL || out_id == NULL) {
        return -EINVAL;
    }
    if (config->name[0] == '\0' || kstrlen(config->name) >= SERVICE_NAME_MAX) {
        return -EINVAL;
    }
    if ((int)config->restart_policy < 0 || (int)config->restart_policy > 2) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&supervisor_lock);

    for (size_t i = 0; i < SERVICE_MAX_COUNT; i++) {
        if (service_table[i].in_use && kstrcmp(service_table[i].config.name, config->name) == 0) {
            spinlock_irqrestore(&supervisor_lock, flags);
            return -EEXIST;
        }
    }

    int free_slot = -1;
    for (size_t i = 0; i < SERVICE_MAX_COUNT; i++) {
        if (!service_table[i].in_use) {
            free_slot = (int)i;
            break;
        }
    }

    if (free_slot < 0) {
        spinlock_irqrestore(&supervisor_lock, flags);
        return -ENOSPC;
    }

    service_descriptor_t *desc = &service_table[free_slot];
    kmemset(desc, 0, sizeof(*desc));
    desc->id = (service_id_t)(free_slot + 1);
    desc->in_use = true;
    kmemcpy(&desc->config, config, sizeof(service_config_t));

    if (desc->config.max_restarts == 0) {
        desc->config.max_restarts = SERVICE_DEFAULT_MAX_RESTARTS;
    }
    if (desc->config.restart_window_ms == 0) {
        desc->config.restart_window_ms = SERVICE_DEFAULT_RESTART_WINDOW_MS;
    }

    desc->state = SERVICE_STATE_STOPPED;
    desc->pid = PROCESS_INVALID_PID;
    desc->supervisor_channel = INVALID_HANDLE;
    desc->service_channel = INVALID_HANDLE;

    *out_id = desc->id;
    spinlock_irqrestore(&supervisor_lock, flags);
    return 0;
}

int service_unregister(service_id_t id) {
    if (!supervisor_initialized || id == SERVICE_INVALID_ID || id > SERVICE_MAX_COUNT) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&supervisor_lock);
    service_descriptor_t *desc = &service_table[id - 1];
    if (!desc->in_use) {
        spinlock_irqrestore(&supervisor_lock, flags);
        return -ENOENT;
    }

    if (desc->state == SERVICE_STATE_RUNNING || desc->state == SERVICE_STATE_STARTING) {
        spinlock_irqrestore(&supervisor_lock, flags);
        return -EBUSY;
    }

    service_release_supervisor_channel_locked(desc);
    kmemset(desc, 0, sizeof(*desc));
    spinlock_irqrestore(&supervisor_lock, flags);
    return 0;
}

int service_lookup_by_name(const char *name, service_id_t *out_id) {
    if (!supervisor_initialized || name == NULL || out_id == NULL) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&supervisor_lock);
    for (size_t i = 0; i < SERVICE_MAX_COUNT; i++) {
        if (service_table[i].in_use && kstrcmp(service_table[i].config.name, name) == 0) {
            *out_id = service_table[i].id;
            spinlock_irqrestore(&supervisor_lock, flags);
            return 0;
        }
    }
    spinlock_irqrestore(&supervisor_lock, flags);
    return -ENOENT;
}

int service_lookup_by_pid(pid_t pid, service_id_t *out_id) {
    if (!supervisor_initialized || pid == PROCESS_INVALID_PID || out_id == NULL) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&supervisor_lock);
    for (size_t i = 0; i < SERVICE_MAX_COUNT; i++) {
        if (service_table[i].in_use && service_table[i].pid == pid) {
            *out_id = service_table[i].id;
            spinlock_irqrestore(&supervisor_lock, flags);
            return 0;
        }
    }
    spinlock_irqrestore(&supervisor_lock, flags);
    return -ENOENT;
}

int service_start(service_id_t id) {
    if (!supervisor_initialized || id == SERVICE_INVALID_ID || id > SERVICE_MAX_COUNT) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&supervisor_lock);
    service_descriptor_t *desc = &service_table[id - 1];
    if (!desc->in_use) {
        spinlock_irqrestore(&supervisor_lock, flags);
        return -ENOENT;
    }

    if (desc->state == SERVICE_STATE_RUNNING || desc->state == SERVICE_STATE_STARTING) {
        spinlock_irqrestore(&supervisor_lock, flags);
        return -EALREADY;
    }

    int rc = service_launch_locked(desc, false);
    spinlock_irqrestore(&supervisor_lock, flags);
    return rc;
}

int service_stop(service_id_t id, int exit_code) {
    if (!supervisor_initialized || id == SERVICE_INVALID_ID || id > SERVICE_MAX_COUNT) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&supervisor_lock);
    service_descriptor_t *desc = &service_table[id - 1];
    if (!desc->in_use) {
        spinlock_irqrestore(&supervisor_lock, flags);
        return -ENOENT;
    }

    if (desc->state == SERVICE_STATE_STOPPED) {
        spinlock_irqrestore(&supervisor_lock, flags);
        return 0;
    }

    desc->state = SERVICE_STATE_STOPPING;
    desc->restart_pending = false;
    pid_t target_pid = desc->pid;
    spinlock_irqrestore(&supervisor_lock, flags);

    if (target_pid != PROCESS_INVALID_PID) {
        process_t *proc = process_lookup_ref(target_pid);
        if (proc != NULL) {
            process_exit(proc, exit_code);
            process_unref(proc);
        }
    }

    flags = spinlock_irqsave(&supervisor_lock);
    service_release_supervisor_channel_locked(desc);
    desc->state = SERVICE_STATE_STOPPED;
    desc->pid = PROCESS_INVALID_PID;
    spinlock_irqrestore(&supervisor_lock, flags);

    return 0;
}

int service_restart(service_id_t id) {
    if (!supervisor_initialized || id == SERVICE_INVALID_ID || id > SERVICE_MAX_COUNT) {
        return -EINVAL;
    }

    service_stop(id, 0);

    uint64_t flags = spinlock_irqsave(&supervisor_lock);
    service_descriptor_t *desc = &service_table[id - 1];
    if (!desc->in_use) {
        spinlock_irqrestore(&supervisor_lock, flags);
        return -ENOENT;
    }

    desc->is_flapping = false;
    desc->restart_count = 0;
    desc->window_start_ms = timer_get_uptime_ms();

    int rc = service_launch_locked(desc, false);
    spinlock_irqrestore(&supervisor_lock, flags);
    return rc;
}

int service_get_status(service_id_t id, service_status_t *out_status) {
    if (!supervisor_initialized || id == SERVICE_INVALID_ID || id > SERVICE_MAX_COUNT || out_status == NULL) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&supervisor_lock);
    service_descriptor_t *desc = &service_table[id - 1];
    if (!desc->in_use) {
        spinlock_irqrestore(&supervisor_lock, flags);
        return -ENOENT;
    }

    out_status->id = desc->id;
    out_status->state = desc->state;
    out_status->pid = desc->pid;
    out_status->supervisor_channel = desc->supervisor_channel;
    out_status->service_channel = desc->service_channel;
    out_status->restart_count = desc->restart_count;
    out_status->total_restarts = desc->total_restarts;
    out_status->last_start_ms = desc->last_start_ms;
    out_status->last_exit_ms = desc->last_exit_ms;
    out_status->last_exit_code = desc->last_exit_code;
    out_status->is_flapping = desc->is_flapping;
    kstrncpy(out_status->name, desc->config.name, SERVICE_NAME_MAX);

    spinlock_irqrestore(&supervisor_lock, flags);
    return 0;
}

void service_supervisor_on_process_exit(pid_t pid, int exit_code, bool is_crash) {
    if (!supervisor_initialized || pid == PROCESS_KERNEL_PID || pid == PROCESS_INVALID_PID) {
        return;
    }

    uint64_t flags = spinlock_irqsave(&supervisor_lock);

    service_descriptor_t *desc = NULL;
    for (size_t i = 0; i < SERVICE_MAX_COUNT; i++) {
        if (service_table[i].in_use && service_table[i].pid == pid) {
            desc = &service_table[i];
            break;
        }
    }

    if (desc == NULL) {
        spinlock_irqrestore(&supervisor_lock, flags);
        return;
    }

    if (active_service_count > 0) {
        active_service_count--;
    }

    if (desc->state == SERVICE_STATE_STOPPING || desc->state == SERVICE_STATE_STOPPED) {
        desc->state = SERVICE_STATE_STOPPED;
        desc->pid = PROCESS_INVALID_PID;
        desc->restart_pending = false;
        spinlock_irqrestore(&supervisor_lock, flags);
        return;
    }

    uint64_t now = timer_get_uptime_ms();
    desc->last_exit_ms = now;
    desc->last_exit_code = exit_code;
    desc->pid = PROCESS_INVALID_PID;

    bool should_restart = false;
    if (desc->config.restart_policy == SERVICE_RESTART_ALWAYS) {
        should_restart = true;
    } else if (desc->config.restart_policy == SERVICE_RESTART_ON_FAILURE) {
        if (exit_code != 0 || is_crash) {
            should_restart = true;
        }
    }

    if (!should_restart) {
        service_release_supervisor_channel_locked(desc);
        desc->state = SERVICE_STATE_STOPPED;
        desc->restart_pending = false;
        spinlock_irqrestore(&supervisor_lock, flags);
        return;
    }

    if (now - desc->window_start_ms > desc->config.restart_window_ms) {
        desc->window_start_ms = now;
        desc->restart_count = 0;
    }

    desc->restart_count++;
    desc->total_restarts++;

    if (desc->restart_count > desc->config.max_restarts) {
        service_release_supervisor_channel_locked(desc);
        desc->state = SERVICE_STATE_FAILED;
        desc->is_flapping = true;
        desc->restart_pending = false;
        spinlock_irqrestore(&supervisor_lock, flags);
        return;
    }

    desc->state = SERVICE_STATE_CRASHED;
    if (desc->config.restart_delay_ms == 0) {
        service_launch_locked(desc, true);
    } else {
        desc->restart_pending = true;
        desc->restart_due_ms = now + desc->config.restart_delay_ms;
    }

    spinlock_irqrestore(&supervisor_lock, flags);
}

int service_supervisor_tick(uint64_t current_ms) {
    if (!supervisor_initialized) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&supervisor_lock);

    for (size_t i = 0; i < SERVICE_MAX_COUNT; i++) {
        service_descriptor_t *desc = &service_table[i];
        if (desc->in_use && desc->restart_pending && current_ms >= desc->restart_due_ms) {
            desc->restart_pending = false;
            service_launch_locked(desc, true);
        }
    }

    spinlock_irqrestore(&supervisor_lock, flags);
    return 0;
}

size_t service_get_active_count(void) {
    uint64_t flags = spinlock_irqsave(&supervisor_lock);
    size_t count = active_service_count;
    spinlock_irqrestore(&supervisor_lock, flags);
    return count;
}

size_t service_get_registered_count(void) {
    uint64_t flags = spinlock_irqsave(&supervisor_lock);
    size_t count = 0;
    for (size_t i = 0; i < SERVICE_MAX_COUNT; i++) {
        if (service_table[i].in_use) {
            count++;
        }
    }
    spinlock_irqrestore(&supervisor_lock, flags);
    return count;
}
