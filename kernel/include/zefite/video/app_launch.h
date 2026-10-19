#ifndef ZEFITE_VIDEO_APP_LAUNCH_H
#define ZEFITE_VIDEO_APP_LAUNCH_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/sched/process.h"
#include "zefite/ipc.h"
#include "zefite/video/compositor_service.h"
#include "zefite/video/winclient.h"
#include "zefite/video/app_manifest.h"

#define APP_LAUNCHER_MAX_INSTANCES 16

/* Application Lifecycle States */
typedef enum app_state {
    APP_STATE_STOPPED = 0,
    APP_STATE_STARTING,
    APP_STATE_RUNNING,
    APP_STATE_EXITED,
    APP_STATE_CRASHED,
    APP_STATE_KILLED
} app_state_t;

/* Active Application Instance Descriptor */
typedef struct app_instance {
    uint32_t instance_id;
    char app_id[APP_ID_MAX];
    app_state_t state;
    pid_t pid;
    uint32_t client_id;                 /* Client ID registered with compositor_service */
    channel_endpoint_t *client_ep;      /* Application's endpoint */
    channel_endpoint_t *compositor_ep;  /* Compositor's endpoint */
    int exit_code;
    uint64_t launch_time_ms;
    uint64_t exit_time_ms;
    process_t *proc;
    winclient_t client;                 /* Client library instance for in-kernel execution */
    bool active;
} app_instance_t;

/* Application Launcher Subsystem */
typedef struct app_launcher {
    app_instance_t instances[APP_LAUNCHER_MAX_INSTANCES];
    size_t active_count;
    uint32_t next_instance_id;
    compositor_service_t *comp_svc;
    spinlock_t lock;
} app_launcher_t;

/* Launcher Lifecycle */
int  app_launcher_init(app_launcher_t *launcher, compositor_service_t *comp_svc);
void app_launcher_destroy(app_launcher_t *launcher);

/* Application Lifecycle Operations */
int  app_launcher_spawn(app_launcher_t *launcher, const char *app_id, uint32_t *out_instance_id);
int  app_launcher_terminate(app_launcher_t *launcher, uint32_t instance_id, int exit_code);
int  app_launcher_kill(app_launcher_t *launcher, uint32_t instance_id);
int  app_launcher_on_process_exit(app_launcher_t *launcher, pid_t pid, int exit_code, bool is_crash);

/* Instance Queries */
app_instance_t *app_launcher_get_instance(app_launcher_t *launcher, uint32_t instance_id);
app_instance_t *app_launcher_get_instance_by_pid(app_launcher_t *launcher, pid_t pid);
app_instance_t *app_launcher_get_instance_by_app_id(app_launcher_t *launcher, const char *app_id);
size_t app_launcher_get_active_count(const app_launcher_t *launcher);

#endif /* ZEFITE_VIDEO_APP_LAUNCH_H */
