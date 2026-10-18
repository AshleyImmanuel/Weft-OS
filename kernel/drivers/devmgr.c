#include "zefite/devmgr.h"
#include "zefite/kstring.h"

typedef struct devmgr_listener_entry {
    device_event_listener_t fn;
    void* user_ctx;
    bool active;
} devmgr_listener_entry_t;

typedef struct devmgr_scanner_entry {
    device_class_t bus_class;
    bus_scanner_fn scanner;
    bool active;
} devmgr_scanner_entry_t;

static spinlock_t g_devmgr_lock;
static devmgr_listener_entry_t g_listeners[DEVMGR_MAX_LISTENERS];
static devmgr_scanner_entry_t g_scanners[DEVMGR_MAX_SCANNERS];
static uint64_t g_events_dispatched_count = 0;
static bool g_devmgr_initialized = false;

int devmgr_init(void) {
    spinlock_init(&g_devmgr_lock);

    spinlock_acquire(&g_devmgr_lock);
    kmemset(g_listeners, 0, sizeof(g_listeners));
    kmemset(g_scanners, 0, sizeof(g_scanners));
    g_events_dispatched_count = 0;
    g_devmgr_initialized = true;
    spinlock_release(&g_devmgr_lock);

    return EOK;
}

static void ensure_devmgr_init(void) {
    if (!g_devmgr_initialized) {
        devmgr_init();
    }
}

int devmgr_register_listener(device_event_listener_t listener, void* user_ctx) {
    if (!listener) {
        return -EINVAL;
    }
    ensure_devmgr_init();

    spinlock_acquire(&g_devmgr_lock);

    /* Check for duplicate registration */
    for (size_t i = 0; i < DEVMGR_MAX_LISTENERS; i++) {
        if (g_listeners[i].active && g_listeners[i].fn == listener) {
            g_listeners[i].user_ctx = user_ctx; /* Update context */
            spinlock_release(&g_devmgr_lock);
            return EOK;
        }
    }

    /* Locate available listener slot */
    for (size_t i = 0; i < DEVMGR_MAX_LISTENERS; i++) {
        if (!g_listeners[i].active) {
            g_listeners[i].fn = listener;
            g_listeners[i].user_ctx = user_ctx;
            g_listeners[i].active = true;
            spinlock_release(&g_devmgr_lock);
            return EOK;
        }
    }

    spinlock_release(&g_devmgr_lock);
    return -ENOSPC;
}

int devmgr_unregister_listener(device_event_listener_t listener) {
    if (!listener) {
        return -EINVAL;
    }
    ensure_devmgr_init();

    spinlock_acquire(&g_devmgr_lock);

    for (size_t i = 0; i < DEVMGR_MAX_LISTENERS; i++) {
        if (g_listeners[i].active && g_listeners[i].fn == listener) {
            g_listeners[i].active = false;
            g_listeners[i].fn = NULL;
            g_listeners[i].user_ctx = NULL;
            spinlock_release(&g_devmgr_lock);
            return EOK;
        }
    }

    spinlock_release(&g_devmgr_lock);
    return -ENOENT;
}

int devmgr_dispatch_event(device_t* dev, device_event_t event) {
    if (!dev || event == DEV_EVENT_NONE) {
        return -EINVAL;
    }
    ensure_devmgr_init();

    /* Snapshot active listeners under lock to prevent holding lock during callbacks */
    devmgr_listener_entry_t snapshot[DEVMGR_MAX_LISTENERS];
    size_t active_count = 0;

    spinlock_acquire(&g_devmgr_lock);
    g_events_dispatched_count++;

    for (size_t i = 0; i < DEVMGR_MAX_LISTENERS; i++) {
        if (g_listeners[i].active && g_listeners[i].fn) {
            snapshot[active_count++] = g_listeners[i];
        }
    }
    spinlock_release(&g_devmgr_lock);

    /* Invoke listeners outside lock */
    for (size_t i = 0; i < active_count; i++) {
        snapshot[i].fn(dev, event, snapshot[i].user_ctx);
    }

    return EOK;
}

int devmgr_set_device_status(device_t* dev, device_status_t new_status) {
    if (!dev) {
        return -EINVAL;
    }

    device_status_t old_status = dev->status;
    if (old_status == new_status) {
        return EOK;
    }

    dev->status = new_status;

    device_event_t ev = DEV_EVENT_NONE;
    switch (new_status) {
        case DEV_STATUS_ONLINE:  ev = DEV_EVENT_ONLINE; break;
        case DEV_STATUS_BUSY:    ev = DEV_EVENT_BUSY; break;
        case DEV_STATUS_ERROR:   ev = DEV_EVENT_ERROR; break;
        case DEV_STATUS_OFFLINE: ev = DEV_EVENT_OFFLINE; break;
        default:                 ev = DEV_EVENT_NONE; break;
    }

    if (ev != DEV_EVENT_NONE) {
        devmgr_dispatch_event(dev, ev);
    }

    return EOK;
}

int devmgr_attach_child(device_t* parent, device_t* child) {
    if (!parent || !child || parent == child) {
        return -EINVAL;
    }
    if (parent->dev_id == DEVICE_ID_INVALID || child->dev_id == DEVICE_ID_INVALID) {
        return -EINVAL;
    }

    child->parent_id = parent->dev_id;
    return EOK;
}

int devmgr_detach_child(device_t* child) {
    if (!child) {
        return -EINVAL;
    }
    child->parent_id = DEVICE_ID_INVALID;
    return EOK;
}

typedef struct child_collector {
    device_id_t parent_id;
    device_t** out_devs;
    size_t max_count;
    size_t matched_count;
} child_collector_t;

static bool child_collector_iter(device_t* dev, void* ctx) {
    child_collector_t* col = (child_collector_t*)ctx;
    if (dev->parent_id == col->parent_id) {
        if (col->matched_count < col->max_count) {
            col->out_devs[col->matched_count] = dev;
        }
        col->matched_count++;
    }
    return true;
}

int devmgr_find_children(device_id_t parent_id, device_t** out_devs, size_t max_count, size_t* out_count) {
    if (parent_id == DEVICE_ID_INVALID || !out_devs || !out_count) {
        return -EINVAL;
    }

    child_collector_t col;
    col.parent_id = parent_id;
    col.out_devs = out_devs;
    col.max_count = max_count;
    col.matched_count = 0;

    device_iterate(child_collector_iter, &col);

    *out_count = (col.matched_count < max_count) ? col.matched_count : max_count;
    return EOK;
}

int devmgr_disconnect_device(device_t* dev) {
    if (!dev) {
        return -EINVAL;
    }

    /* Transition parent device offline */
    devmgr_set_device_status(dev, DEV_STATUS_OFFLINE);

    /* Cascade disconnect to all child devices */
    device_t* children[DEVICE_MAX_COUNT];
    size_t child_count = 0;
    int err = devmgr_find_children(dev->dev_id, children, DEVICE_MAX_COUNT, &child_count);
    if (err == EOK) {
        for (size_t i = 0; i < child_count; i++) {
            devmgr_disconnect_device(children[i]);
        }
    }

    return EOK;
}

int devmgr_reconnect_device(device_t* dev) {
    if (!dev) {
        return -EINVAL;
    }

    /* Transition parent device online */
    devmgr_set_device_status(dev, DEV_STATUS_ONLINE);

    /* Cascade reconnect to children */
    device_t* children[DEVICE_MAX_COUNT];
    size_t child_count = 0;
    int err = devmgr_find_children(dev->dev_id, children, DEVICE_MAX_COUNT, &child_count);
    if (err == EOK) {
        for (size_t i = 0; i < child_count; i++) {
            devmgr_reconnect_device(children[i]);
        }
    }

    return EOK;
}

int devmgr_register_bus_scanner(device_class_t bus_class, bus_scanner_fn scanner) {
    if (!scanner) {
        return -EINVAL;
    }
    ensure_devmgr_init();

    spinlock_acquire(&g_devmgr_lock);

    for (size_t i = 0; i < DEVMGR_MAX_SCANNERS; i++) {
        if (!g_scanners[i].active) {
            g_scanners[i].bus_class = bus_class;
            g_scanners[i].scanner = scanner;
            g_scanners[i].active = true;
            spinlock_release(&g_devmgr_lock);
            return EOK;
        }
    }

    spinlock_release(&g_devmgr_lock);
    return -ENOSPC;
}

int devmgr_rescan_bus(device_t* bus_dev) {
    if (!bus_dev) {
        return -EINVAL;
    }
    ensure_devmgr_init();

    bus_scanner_fn scanner = NULL;

    spinlock_acquire(&g_devmgr_lock);
    for (size_t i = 0; i < DEVMGR_MAX_SCANNERS; i++) {
        if (g_scanners[i].active && g_scanners[i].bus_class == bus_dev->dev_class) {
            scanner = g_scanners[i].scanner;
            break;
        }
    }
    spinlock_release(&g_devmgr_lock);

    if (!scanner) {
        return -ENOSYS;
    }

    return scanner(bus_dev);
}

typedef struct class_collector {
    device_class_t dev_class;
    device_t** out_devs;
    size_t max_count;
    size_t matched_count;
} class_collector_t;

static bool class_collector_iter(device_t* dev, void* ctx) {
    class_collector_t* col = (class_collector_t*)ctx;
    if (dev->dev_class == col->dev_class) {
        if (col->matched_count < col->max_count) {
            col->out_devs[col->matched_count] = dev;
        }
        col->matched_count++;
    }
    return true;
}

int devmgr_find_by_class(device_class_t dev_class, device_t** out_devs, size_t max_count, size_t* out_count) {
    if (!out_devs || !out_count) {
        return -EINVAL;
    }

    class_collector_t col;
    col.dev_class = dev_class;
    col.out_devs = out_devs;
    col.max_count = max_count;
    col.matched_count = 0;

    device_iterate(class_collector_iter, &col);

    *out_count = (col.matched_count < max_count) ? col.matched_count : max_count;
    return EOK;
}

typedef struct stats_collector {
    devmgr_stats_t* stats;
} stats_collector_t;

static bool stats_collector_iter(device_t* dev, void* ctx) {
    stats_collector_t* sc = (stats_collector_t*)ctx;
    sc->stats->total_registered++;

    switch (dev->status) {
        case DEV_STATUS_ONLINE:  sc->stats->devices_online++; break;
        case DEV_STATUS_OFFLINE: sc->stats->devices_offline++; break;
        case DEV_STATUS_BUSY:    sc->stats->devices_busy++; break;
        case DEV_STATUS_ERROR:   sc->stats->devices_error++; break;
        default: break;
    }

    if (dev->dev_class <= DEV_CLASS_DISPLAY) {
        sc->stats->class_counts[dev->dev_class]++;
    }

    return true;
}

int devmgr_get_stats(devmgr_stats_t* stats) {
    if (!stats) {
        return -EINVAL;
    }
    ensure_devmgr_init();

    kmemset(stats, 0, sizeof(*stats));

    spinlock_acquire(&g_devmgr_lock);
    stats->events_dispatched = g_events_dispatched_count;
    spinlock_release(&g_devmgr_lock);

    stats_collector_t sc;
    sc.stats = stats;
    device_iterate(stats_collector_iter, &sc);

    return EOK;
}
