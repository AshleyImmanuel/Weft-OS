#ifndef ZEFITE_SCHED_SERVICE_H
#define ZEFITE_SCHED_SERVICE_H

#include "zefite/types.h"
#include "zefite/sync.h"
#include "zefite/process.h"
#include "zefite/ipc.h"

#define SERVICE_NAME_MAX                  32
#define SERVICE_PATH_MAX                  64
#define SERVICE_MAX_COUNT                 32
#define SERVICE_INVALID_ID                0

#define SERVICE_DEFAULT_MAX_RESTARTS      3
#define SERVICE_DEFAULT_RESTART_WINDOW_MS 5000
#define SERVICE_DEFAULT_RESTART_DELAY_MS  50

#define HANDLE_SERVICE_CONTROL            3

typedef uint32_t service_id_t;

typedef enum service_state {
    SERVICE_STATE_STOPPED = 0,
    SERVICE_STATE_STARTING,
    SERVICE_STATE_RUNNING,
    SERVICE_STATE_STOPPING,
    SERVICE_STATE_CRASHED,
    SERVICE_STATE_FAILED
} service_state_t;

typedef enum service_restart_policy {
    SERVICE_RESTART_NEVER = 0,
    SERVICE_RESTART_ON_FAILURE,
    SERVICE_RESTART_ALWAYS
} service_restart_policy_t;

typedef struct service_config {
    char name[SERVICE_NAME_MAX];
    char binary_path[SERVICE_PATH_MAX];
    void (*entry_fn)(void *arg);
    void *entry_arg;
    service_restart_policy_t restart_policy;
    uint32_t max_restarts;
    uint64_t restart_window_ms;
    uint64_t restart_delay_ms;
} service_config_t;

typedef struct service_status {
    service_id_t id;
    service_state_t state;
    pid_t pid;
    handle_t supervisor_channel;
    handle_t service_channel;
    uint32_t restart_count;
    uint32_t total_restarts;
    uint64_t last_start_ms;
    uint64_t last_exit_ms;
    int last_exit_code;
    bool is_flapping;
    char name[SERVICE_NAME_MAX];
} service_status_t;

/* Supervisor Subsystem Initialization */
int service_supervisor_init(void);

/* Registration and Lookup */
int service_register(const service_config_t *config, service_id_t *out_id);
int service_unregister(service_id_t id);

int service_lookup_by_name(const char *name, service_id_t *out_id);
int service_lookup_by_pid(pid_t pid, service_id_t *out_id);

/* Lifecycle Control */
int service_start(service_id_t id);
int service_stop(service_id_t id, int exit_code);
int service_restart(service_id_t id);
int service_get_status(service_id_t id, service_status_t *out_status);

/* Process Exit Notification Hook */
void service_supervisor_on_process_exit(pid_t pid, int exit_code, bool is_crash);

/* Watchdog / Maintenance Tick */
int service_supervisor_tick(uint64_t current_ms);

/* Metrics */
size_t service_get_active_count(void);
size_t service_get_registered_count(void);

#if defined(ZEFITE_HOST_TEST)
void service_set_host_fail_next_worker_create(bool fail);
#endif

#endif /* ZEFITE_SCHED_SERVICE_H */
