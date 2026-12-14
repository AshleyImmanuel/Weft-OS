#include "zefite/video/app_launch.h"
#include "zefite/kstring.h"

int app_launcher_init(app_launcher_t *launcher, compositor_service_t *comp_svc) {
    if (!launcher) {
        return -EINVAL;
    }

    spinlock_init(&launcher->lock);
    spinlock_acquire(&launcher->lock);

    launcher->comp_svc = comp_svc;
    launcher->active_count = 0;
    launcher->next_instance_id = 0;

    for (size_t i = 0; i < APP_LAUNCHER_MAX_INSTANCES; i++) {
        launcher->instances[i].active = false;
        launcher->instances[i].instance_id = 0;
        launcher->instances[i].app_id[0] = '\0';
        launcher->instances[i].state = APP_STATE_STOPPED;
        launcher->instances[i].pid = 0;
        launcher->instances[i].client_id = 0;
        launcher->instances[i].client_ep = NULL;
        launcher->instances[i].compositor_ep = NULL;
        launcher->instances[i].exit_code = 0;
        launcher->instances[i].launch_time_ms = 0;
        launcher->instances[i].exit_time_ms = 0;
        launcher->instances[i].proc = NULL;
    }

    spinlock_release(&launcher->lock);
    return 0;
}

void app_launcher_destroy(app_launcher_t *launcher) {
    if (!launcher) {
        return;
    }

    spinlock_acquire(&launcher->lock);

    for (size_t i = 0; i < APP_LAUNCHER_MAX_INSTANCES; i++) {
        app_instance_t *inst = &launcher->instances[i];
        if (inst->active) {
            inst->state = APP_STATE_KILLED;
            inst->exit_code = -1;
            inst->active = false;

            if (inst->client_ep) {
                channel_endpoint_close(inst->client_ep);
                inst->client_ep = NULL;
            }

            if (launcher->comp_svc && inst->client_id != 0) {
                compositor_service_unregister_client(launcher->comp_svc, inst->client_id);
                inst->client_id = 0;
                inst->compositor_ep = NULL;
            }
        }
    }

    launcher->active_count = 0;
    spinlock_release(&launcher->lock);
}

int app_launcher_spawn(app_launcher_t *launcher, const char *app_id, uint32_t *out_instance_id) {
    if (!launcher || !app_id) {
        return -EINVAL;
    }

    const app_manifest_t *manifest = app_registry_lookup_by_id(app_id);
    if (!manifest) {
        return -ENOENT;
    }

    int rc = app_manifest_validate(manifest);
    if (rc != 0) {
        return rc;
    }

    spinlock_acquire(&launcher->lock);

    /* Check single instance requirement */
    if ((manifest->window_flags & APP_WINDOW_FLAG_SINGLE_INSTANCE) != 0) {
        for (size_t i = 0; i < APP_LAUNCHER_MAX_INSTANCES; i++) {
            app_instance_t *inst = &launcher->instances[i];
            if (inst->active && (inst->state == APP_STATE_STARTING || inst->state == APP_STATE_RUNNING)) {
                if (kstrcmp(inst->app_id, app_id) == 0) {
                    if (out_instance_id) {
                        *out_instance_id = inst->instance_id;
                    }
                    spinlock_release(&launcher->lock);
                    return -EEXIST;
                }
            }
        }
    }

    /* Locate free instance slot */
    app_instance_t *slot = NULL;
    for (size_t i = 0; i < APP_LAUNCHER_MAX_INSTANCES; i++) {
        if (!launcher->instances[i].active) {
            slot = &launcher->instances[i];
            break;
        }
    }

    if (!slot) {
        spinlock_release(&launcher->lock);
        return -ENOSPC;
    }

    /* Create IPC channel pair for Application Surface Protocol */
    channel_endpoint_t *comp_ep = NULL;
    channel_endpoint_t *cli_ep = NULL;
    rc = channel_create_pair(&comp_ep, &cli_ep);
    if (rc != 0) {
        spinlock_release(&launcher->lock);
        return rc;
    }

    /* Register compositor endpoint with compositor service if present */
    uint32_t client_id = 0;
    if (launcher->comp_svc) {
        rc = compositor_service_register_client(launcher->comp_svc, comp_ep, &client_id);
        if (rc != 0) {
            channel_endpoint_close(comp_ep);
            channel_endpoint_close(cli_ep);
            spinlock_release(&launcher->lock);
            return rc;
        }
    }

    /* Initialize instance */
    slot->instance_id = ++launcher->next_instance_id;
    kstrlcpy(slot->app_id, app_id, APP_ID_MAX);
    slot->state = APP_STATE_STARTING;
    slot->active = true;
    slot->client_id = client_id;
    slot->compositor_ep = comp_ep;
    slot->client_ep = cli_ep;
    slot->exit_code = 0;
    slot->launch_time_ms = 0;
    slot->exit_time_ms = 0;

    /* Initialize client runtime helper */
    winclient_init(&slot->client, cli_ep);

    /* Process association */
    process_t *proc = process_create(manifest->name, NULL, NULL);
    if (proc) {
        slot->proc = proc;
        slot->pid = proc->pid;

        capability_t cap;
        cap.type = CAP_TYPE_CHANNEL;
        cap.rights = CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_TRANSFER | CAP_RIGHT_INSPECT;
        cap.object = cli_ep;
        if (channel_endpoint_ref(cli_ep) == 0) {
            if (handle_allocate(&proc->handles, cap) < 0) {
                channel_endpoint_close(cli_ep);
            }
        }
    } else {
        /* Synthetic PID assignment for freestanding / in-kernel execution */
        slot->proc = NULL;
        slot->pid = 1000 + slot->instance_id;
    }

    slot->state = APP_STATE_RUNNING;
    launcher->active_count++;

    if (out_instance_id) {
        *out_instance_id = slot->instance_id;
    }

    spinlock_release(&launcher->lock);
    return 0;
}

int app_launcher_terminate(app_launcher_t *launcher, uint32_t instance_id, int exit_code) {
    if (!launcher || instance_id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&launcher->lock);

    app_instance_t *inst = NULL;
    for (size_t i = 0; i < APP_LAUNCHER_MAX_INSTANCES; i++) {
        if (launcher->instances[i].instance_id == instance_id) {
            inst = &launcher->instances[i];
            break;
        }
    }

    if (!inst) {
        spinlock_release(&launcher->lock);
        return -ENOENT;
    }

    if (!inst->active) {
        spinlock_release(&launcher->lock);
        return 0;
    }

    inst->state = APP_STATE_EXITED;
    inst->exit_code = exit_code;
    inst->active = false;
    launcher->active_count--;

    if (inst->client_ep) {
        channel_endpoint_close(inst->client_ep);
        inst->client_ep = NULL;
    }

    if (launcher->comp_svc && inst->client_id != 0) {
        compositor_service_unregister_client(launcher->comp_svc, inst->client_id);
        inst->client_id = 0;
        inst->compositor_ep = NULL;
    }

    spinlock_release(&launcher->lock);
    return 0;
}

int app_launcher_kill(app_launcher_t *launcher, uint32_t instance_id) {
    if (!launcher || instance_id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&launcher->lock);

    app_instance_t *inst = NULL;
    for (size_t i = 0; i < APP_LAUNCHER_MAX_INSTANCES; i++) {
        if (launcher->instances[i].instance_id == instance_id) {
            inst = &launcher->instances[i];
            break;
        }
    }

    if (!inst) {
        spinlock_release(&launcher->lock);
        return -ENOENT;
    }

    if (!inst->active) {
        spinlock_release(&launcher->lock);
        return 0;
    }

    inst->state = APP_STATE_KILLED;
    inst->exit_code = -1;
    inst->active = false;
    launcher->active_count--;

    if (inst->client_ep) {
        channel_endpoint_close(inst->client_ep);
        inst->client_ep = NULL;
    }

    if (launcher->comp_svc && inst->client_id != 0) {
        compositor_service_unregister_client(launcher->comp_svc, inst->client_id);
        inst->client_id = 0;
        inst->compositor_ep = NULL;
    }

    spinlock_release(&launcher->lock);
    return 0;
}

int app_launcher_on_process_exit(app_launcher_t *launcher, pid_t pid, int exit_code, bool is_crash) {
    if (!launcher || pid == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&launcher->lock);

    app_instance_t *inst = NULL;
    for (size_t i = 0; i < APP_LAUNCHER_MAX_INSTANCES; i++) {
        if (launcher->instances[i].pid == pid) {
            inst = &launcher->instances[i];
            break;
        }
    }

    if (!inst) {
        spinlock_release(&launcher->lock);
        return -ENOENT;
    }

    if (!inst->active) {
        spinlock_release(&launcher->lock);
        return 0;
    }

    inst->state = is_crash ? APP_STATE_CRASHED : APP_STATE_EXITED;
    inst->exit_code = exit_code;
    inst->active = false;
    launcher->active_count--;

    if (inst->client_ep) {
        channel_endpoint_close(inst->client_ep);
        inst->client_ep = NULL;
    }

    if (launcher->comp_svc && inst->client_id != 0) {
        compositor_service_unregister_client(launcher->comp_svc, inst->client_id);
        inst->client_id = 0;
        inst->compositor_ep = NULL;
    }

    spinlock_release(&launcher->lock);
    return 0;
}

app_instance_t *app_launcher_get_instance(app_launcher_t *launcher, uint32_t instance_id) {
    if (!launcher || instance_id == 0) {
        return NULL;
    }

    spinlock_acquire(&launcher->lock);
    for (size_t i = 0; i < APP_LAUNCHER_MAX_INSTANCES; i++) {
        if (launcher->instances[i].instance_id == instance_id) {
            app_instance_t *ptr = &launcher->instances[i];
            spinlock_release(&launcher->lock);
            return ptr;
        }
    }
    spinlock_release(&launcher->lock);
    return NULL;
}

app_instance_t *app_launcher_get_instance_by_pid(app_launcher_t *launcher, pid_t pid) {
    if (!launcher || pid == 0) {
        return NULL;
    }

    spinlock_acquire(&launcher->lock);
    for (size_t i = 0; i < APP_LAUNCHER_MAX_INSTANCES; i++) {
        if (launcher->instances[i].pid == pid) {
            app_instance_t *ptr = &launcher->instances[i];
            spinlock_release(&launcher->lock);
            return ptr;
        }
    }
    spinlock_release(&launcher->lock);
    return NULL;
}

app_instance_t *app_launcher_get_instance_by_app_id(app_launcher_t *launcher, const char *app_id) {
    if (!launcher || !app_id) {
        return NULL;
    }

    spinlock_acquire(&launcher->lock);
    for (size_t i = 0; i < APP_LAUNCHER_MAX_INSTANCES; i++) {
        if (launcher->instances[i].active &&
            kstrcmp(launcher->instances[i].app_id, app_id) == 0) {
            app_instance_t *ptr = &launcher->instances[i];
            spinlock_release(&launcher->lock);
            return ptr;
        }
    }
    spinlock_release(&launcher->lock);
    return NULL;
}

size_t app_launcher_get_active_count(const app_launcher_t *launcher) {
    if (!launcher) {
        return 0;
    }
    return launcher->active_count;
}
