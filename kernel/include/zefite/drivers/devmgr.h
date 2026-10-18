#ifndef ZEFITE_DRIVERS_DEVMGR_H
#define ZEFITE_DRIVERS_DEVMGR_H

#include "zefite/drivers/device.h"
#include "zefite/sync.h"

#define DEVMGR_MAX_LISTENERS 16
#define DEVMGR_MAX_SCANNERS  8

/* Device Manager Lifecycle Event Types */
typedef enum device_event {
    DEV_EVENT_NONE        = 0,
    DEV_EVENT_REGISTERED  = 1, /* Discovered and registered into device table */
    DEV_EVENT_ONLINE      = 2, /* Ready and available for I/O operations */
    DEV_EVENT_BUSY        = 3, /* Exclusively locked or under heavy I/O */
    DEV_EVENT_ERROR       = 4, /* Hardware fault or unrecoverable error */
    DEV_EVENT_OFFLINE     = 5, /* Suspended, unmounted, or soft-disconnected */
    DEV_EVENT_REMOVED     = 6  /* Physically removed or unregistered */
} device_event_t;

/* Device Event Listener Callback Contract */
typedef void (*device_event_listener_t)(device_t* dev, device_event_t event, void* user_ctx);

/* Bus Scanner Callback Contract */
typedef int (*bus_scanner_fn)(device_t* bus_dev);

/* Device Manager Telemetry and Statistics */
typedef struct devmgr_stats {
    size_t total_registered;
    size_t devices_online;
    size_t devices_offline;
    size_t devices_error;
    size_t devices_busy;
    size_t class_counts[DEV_CLASS_DISPLAY + 1];
    uint64_t events_dispatched;
} devmgr_stats_t;

/* Device Manager Subsystem Lifecycle */
int devmgr_init(void);

/* Listener Subscription Framework */
int devmgr_register_listener(device_event_listener_t listener, void* user_ctx);
int devmgr_unregister_listener(device_event_listener_t listener);
int devmgr_dispatch_event(device_t* dev, device_event_t event);

/* State Transitions */
int devmgr_set_device_status(device_t* dev, device_status_t new_status);

/* Hierarchical Topology (Bus & Parent-Child) */
int devmgr_attach_child(device_t* parent, device_t* child);
int devmgr_detach_child(device_t* child);
int devmgr_find_children(device_id_t parent_id, device_t** out_devs, size_t max_count, size_t* out_count);

/* Disconnect and Hot-Unplug Orchestration */
int devmgr_disconnect_device(device_t* dev);
int devmgr_reconnect_device(device_t* dev);

/* Bus Scanning and Discovery */
int devmgr_register_bus_scanner(device_class_t bus_class, bus_scanner_fn scanner);
int devmgr_rescan_bus(device_t* bus_dev);

/* Class and Topology Queries */
int devmgr_find_by_class(device_class_t dev_class, device_t** out_devs, size_t max_count, size_t* out_count);
int devmgr_get_stats(devmgr_stats_t* stats);

#endif /* ZEFITE_DRIVERS_DEVMGR_H */
