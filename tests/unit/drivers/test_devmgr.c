#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "zefite/device.h"
#include "zefite/devmgr.h"
#include "zefite/errno.h"

/* Mock Character Device Driver */
static int mock_char_read(device_t* dev, uint64_t offset, void* buf, size_t count, size_t* bytes_read) {
    (void)dev;
    (void)offset;
    if (buf && count > 0) {
        ((char*)buf)[0] = 'X';
        *bytes_read = 1;
        return EOK;
    }
    *bytes_read = 0;
    return EOK;
}

static const device_ops_t g_mock_ops = {
    .open = NULL,
    .close = NULL,
    .read = mock_char_read,
    .write = NULL,
    .ioctl = NULL,
    .flush = NULL
};

static void init_mock_dev(device_t* dev, const char* name, device_class_t cls) {
    memset(dev, 0, sizeof(*dev));
    strncpy(dev->name, name, DEVICE_NAME_MAX_LEN - 1);
    dev->dev_class = cls;
    dev->flags = DEV_FLAG_VIRTUAL;
    dev->ops = &g_mock_ops;
    dev->parent_id = DEVICE_ID_INVALID;
}

/* Event tracking fixture */
static size_t g_event_log_count = 0;
static device_event_t g_last_event = DEV_EVENT_NONE;
static device_id_t g_last_event_dev_id = DEVICE_ID_INVALID;

static void mock_event_listener(device_t* dev, device_event_t event, void* user_ctx) {
    (void)user_ctx;
    g_event_log_count++;
    g_last_event = event;
    if (dev) {
        g_last_event_dev_id = dev->dev_id;
    }
}

/* ========================================================================= */
/* Test 1: Event Listener Subscription and State Transitions                 */
/* ========================================================================= */
static void test_devmgr_lifecycle_listeners(void) {
    printf("  [TEST] Device manager lifecycle event listener and state transitions...\n");

    device_subsystem_init();
    g_event_log_count = 0;
    g_last_event = DEV_EVENT_NONE;

    int err = devmgr_register_listener(mock_event_listener, NULL);
    assert(err == EOK);

    device_t dev;
    init_mock_dev(&dev, "test_listener_dev", DEV_CLASS_CHAR);

    /* Registration dispatches REGISTERED and ONLINE */
    err = device_register(&dev);
    assert(err == EOK);
    assert(g_event_log_count >= 2);
    assert(g_last_event == DEV_EVENT_ONLINE);
    assert(g_last_event_dev_id == dev.dev_id);

    /* Test status transitions */
    err = device_set_status(&dev, DEV_STATUS_BUSY);
    assert(err == EOK);
    assert(dev.status == DEV_STATUS_BUSY);
    assert(g_last_event == DEV_EVENT_BUSY);

    err = device_set_status(&dev, DEV_STATUS_ERROR);
    assert(err == EOK);
    assert(dev.status == DEV_STATUS_ERROR);
    assert(g_last_event == DEV_EVENT_ERROR);

    err = device_set_status(&dev, DEV_STATUS_OFFLINE);
    assert(err == EOK);
    assert(dev.status == DEV_STATUS_OFFLINE);
    assert(g_last_event == DEV_EVENT_OFFLINE);

    err = device_set_status(&dev, DEV_STATUS_ONLINE);
    assert(err == EOK);
    assert(dev.status == DEV_STATUS_ONLINE);
    assert(g_last_event == DEV_EVENT_ONLINE);

    /* Unregistration dispatches REMOVED */
    err = device_unregister(&dev);
    assert(err == EOK);
    assert(g_last_event == DEV_EVENT_REMOVED);

    /* Unregister listener */
    err = devmgr_unregister_listener(mock_event_listener);
    assert(err == EOK);

    /* Unregistering again fails with -ENOENT */
    err = devmgr_unregister_listener(mock_event_listener);
    assert(err == -ENOENT);

    printf("    -> Listener and state transition tests passed.\n");
}

/* ========================================================================= */
/* Test 2: Duplicate Registration Scenarios                                  */
/* ========================================================================= */
static void test_devmgr_duplicate_registration_scenarios(void) {
    printf("  [TEST] Duplicate device registration detection (-EEXIST, -EALREADY)...\n");

    device_subsystem_init();

    device_t dev1;
    init_mock_dev(&dev1, "dup_dev0", DEV_CLASS_CHAR);
    int err = device_register(&dev1);
    assert(err == EOK);

    /* Attempt 1: Register same pointer again -> -EALREADY */
    err = device_register(&dev1);
    assert(err == -EALREADY);

    /* Attempt 2: Register distinct struct with duplicate name -> -EEXIST */
    device_t dev2;
    init_mock_dev(&dev2, "dup_dev0", DEV_CLASS_BLOCK);
    dev2.block_info.sector_size = 512;
    dev2.block_info.total_sectors = 100;
    dev2.block_info.block_size = 512;

    err = device_register(&dev2);
    assert(err == -EEXIST);

    /* Cleanup dev1 */
    err = device_unregister(&dev1);
    assert(err == EOK);

    /* Attempt 3: Once dev1 is unregistered, registering with "dup_dev0" succeeds */
    err = device_register(&dev2);
    assert(err == EOK);

    err = device_unregister(&dev2);
    assert(err == EOK);

    printf("    -> Duplicate registration scenarios passed.\n");
}

/* ========================================================================= */
/* Test 3: Missing Device and Fail-Closed Query Scenarios                    */
/* ========================================================================= */
static void test_devmgr_missing_device_scenarios(void) {
    printf("  [TEST] Missing device queries and boundary validations...\n");

    device_subsystem_init();

    /* Lookup non-existent name returns NULL */
    device_t* dev = device_lookup_by_name("non_existent_dev");
    assert(dev == NULL);

    /* Lookup non-existent ID returns NULL */
    dev = device_lookup_by_id(9999);
    assert(dev == NULL);

    /* Acquire non-existent device returns NULL */
    dev = device_acquire_by_name("ghost_dev");
    assert(dev == NULL);

    dev = device_acquire_by_id(8888);
    assert(dev == NULL);

    /* Unregistering a non-registered device returns -ENODEV */
    device_t unregistered_dev;
    init_mock_dev(&unregistered_dev, "unregistered", DEV_CLASS_CHAR);
    int err = device_unregister(&unregistered_dev);
    assert(err == -ENODEV);

    /* Invalid device registration parameters */
    err = device_register(NULL);
    assert(err == -EINVAL);

    device_t empty_name_dev;
    init_mock_dev(&empty_name_dev, "", DEV_CLASS_CHAR);
    err = device_register(&empty_name_dev);
    assert(err == -EINVAL);

    /* Invalid device class */
    device_t bad_class_dev;
    init_mock_dev(&bad_class_dev, "bad_class", (device_class_t)99);
    err = device_register(&bad_class_dev);
    assert(err == -EINVAL);

    printf("    -> Missing device and fail-closed validation tests passed.\n");
}

/* ========================================================================= */
/* Test 4: Hierarchical Parent-Child Device Topology                         */
/* ========================================================================= */
static void test_devmgr_parent_child_topology(void) {
    printf("  [TEST] Hierarchical bus and child device topology tracking...\n");

    device_subsystem_init();

    device_t bus;
    init_mock_dev(&bus, "pci0", DEV_CLASS_BUS);
    assert(device_register(&bus) == EOK);

    device_t child1;
    init_mock_dev(&child1, "nic0", DEV_CLASS_NET);
    assert(device_register(&child1) == EOK);

    device_t child2;
    init_mock_dev(&child2, "storage0", DEV_CLASS_CHAR);
    assert(device_register(&child2) == EOK);

    /* Attach children to bus */
    int err = devmgr_attach_child(&bus, &child1);
    assert(err == EOK);
    assert(child1.parent_id == bus.dev_id);

    err = devmgr_attach_child(&bus, &child2);
    assert(err == EOK);
    assert(child2.parent_id == bus.dev_id);

    /* Attaching device to itself returns -EINVAL */
    assert(devmgr_attach_child(&bus, &bus) == -EINVAL);

    /* Query children under bus */
    device_t* children[8];
    size_t count = 0;
    err = devmgr_find_children(bus.dev_id, children, 8, &count);
    assert(err == EOK);
    assert(count == 2);
    assert((children[0] == &child1 && children[1] == &child2) ||
           (children[0] == &child2 && children[1] == &child1));

    /* Detach child1 */
    err = devmgr_detach_child(&child1);
    assert(err == EOK);
    assert(child1.parent_id == DEVICE_ID_INVALID);

    /* Query children again */
    count = 0;
    err = devmgr_find_children(bus.dev_id, children, 8, &count);
    assert(err == EOK);
    assert(count == 1);
    assert(children[0] == &child2);

    /* Cleanup */
    assert(device_unregister(&child1) == EOK);
    assert(device_unregister(&child2) == EOK);
    assert(device_unregister(&bus) == EOK);

    printf("    -> Parent-child topology tracking tests passed.\n");
}

/* ========================================================================= */
/* Test 5: Cascading Disconnect and Hot-Unplug Scenarios                     */
/* ========================================================================= */
static void test_devmgr_cascading_disconnect_and_reconnect(void) {
    printf("  [TEST] Cascading disconnect and device offline propagation...\n");

    device_subsystem_init();

    device_t bus;
    init_mock_dev(&bus, "usb_bus0", DEV_CLASS_BUS);
    assert(device_register(&bus) == EOK);

    device_t kbd;
    init_mock_dev(&kbd, "usb_kbd", DEV_CLASS_INPUT);
    assert(device_register(&kbd) == EOK);

    device_t mouse;
    init_mock_dev(&mouse, "usb_mouse", DEV_CLASS_INPUT);
    assert(device_register(&mouse) == EOK);

    assert(devmgr_attach_child(&bus, &kbd) == EOK);
    assert(devmgr_attach_child(&bus, &mouse) == EOK);

    /* Verify all online initially */
    assert(bus.status == DEV_STATUS_ONLINE);
    assert(kbd.status == DEV_STATUS_ONLINE);
    assert(mouse.status == DEV_STATUS_ONLINE);

    /* Disconnecting the bus must cascade to all children */
    int err = devmgr_disconnect_device(&bus);
    assert(err == EOK);
    assert(bus.status == DEV_STATUS_OFFLINE);
    assert(kbd.status == DEV_STATUS_OFFLINE);
    assert(mouse.status == DEV_STATUS_OFFLINE);

    /* Subsequent I/O on child device fails closed with -ENODEV */
    char buf[16];
    size_t bytes_read = 0;
    err = device_read(&kbd, 0, buf, sizeof(buf), &bytes_read);
    assert(err == -ENODEV);

    /* Reconnecting the bus cascades online transition to all children */
    err = devmgr_reconnect_device(&bus);
    assert(err == EOK);
    assert(bus.status == DEV_STATUS_ONLINE);
    assert(kbd.status == DEV_STATUS_ONLINE);
    assert(mouse.status == DEV_STATUS_ONLINE);

    /* Subsequent I/O now succeeds */
    err = device_read(&kbd, 0, buf, sizeof(buf), &bytes_read);
    assert(err == EOK);
    assert(bytes_read == 1);
    assert(buf[0] == 'X');

    /* Cleanup */
    assert(device_unregister(&kbd) == EOK);
    assert(device_unregister(&mouse) == EOK);
    assert(device_unregister(&bus) == EOK);

    printf("    -> Cascading disconnect tests passed.\n");
}

/* ========================================================================= */
/* Test 6: Bus Scanning and Discovery Framework                              */
/* ========================================================================= */
static device_t g_scanned_child;
static bool g_scanner_invoked = false;

static int mock_bus_scanner(device_t* bus_dev) {
    (void)bus_dev;
    g_scanner_invoked = true;
    init_mock_dev(&g_scanned_child, "discovered_disk", DEV_CLASS_CHAR);
    int err = device_register(&g_scanned_child);
    if (err == EOK) {
        devmgr_attach_child(bus_dev, &g_scanned_child);
    }
    return err;
}

static void test_devmgr_bus_scanner_discovery(void) {
    printf("  [TEST] Bus scanning and dynamic device discovery...\n");

    device_subsystem_init();
    g_scanner_invoked = false;

    /* Register scanner for DEV_CLASS_BUS */
    int err = devmgr_register_bus_scanner(DEV_CLASS_BUS, mock_bus_scanner);
    assert(err == EOK);

    device_t bus;
    init_mock_dev(&bus, "pci_root", DEV_CLASS_BUS);
    assert(device_register(&bus) == EOK);

    /* Trigger rescan */
    err = devmgr_rescan_bus(&bus);
    assert(err == EOK);
    assert(g_scanner_invoked == true);
    assert(g_scanned_child.parent_id == bus.dev_id);

    /* Verify discovered child is present in device table */
    device_t* found = device_lookup_by_name("discovered_disk");
    assert(found == &g_scanned_child);

    /* Rescanning a non-bus device without a scanner returns -ENOSYS */
    err = devmgr_rescan_bus(&g_scanned_child);
    assert(err == -ENOSYS);

    /* Cleanup */
    assert(device_unregister(&g_scanned_child) == EOK);
    assert(device_unregister(&bus) == EOK);

    printf("    -> Bus scanning and dynamic discovery tests passed.\n");
}

/* ========================================================================= */
/* Test 7: Device Classification and Subsystem Statistics Telemetry          */
/* ========================================================================= */
static void test_devmgr_class_filtering_and_statistics(void) {
    printf("  [TEST] Device class filtering and telemetry statistics...\n");

    device_subsystem_init();

    device_t d1, d2, d3, d4;
    init_mock_dev(&d1, "net_eth0", DEV_CLASS_NET);
    init_mock_dev(&d2, "net_wlan0", DEV_CLASS_NET);
    init_mock_dev(&d3, "tty_uart0", DEV_CLASS_CHAR);
    init_mock_dev(&d4, "input_kbd", DEV_CLASS_INPUT);

    assert(device_register(&d1) == EOK);
    assert(device_register(&d2) == EOK);
    assert(device_register(&d3) == EOK);
    assert(device_register(&d4) == EOK);

    /* Filter by class: DEV_CLASS_NET should return 2 devices */
    device_t* net_devs[4];
    size_t net_count = 0;
    int err = devmgr_find_by_class(DEV_CLASS_NET, net_devs, 4, &net_count);
    assert(err == EOK);
    assert(net_count == 2);

    /* Filter by class: DEV_CLASS_INPUT should return 1 device */
    device_t* in_devs[4];
    size_t in_count = 0;
    err = devmgr_find_by_class(DEV_CLASS_INPUT, in_devs, 4, &in_count);
    assert(err == EOK);
    assert(in_count == 1);
    assert(in_devs[0] == &d4);

    /* Query system-wide statistics */
    devmgr_stats_t stats;
    err = devmgr_get_stats(&stats);
    assert(err == EOK);
    assert(stats.total_registered == 4);
    assert(stats.devices_online == 4);
    assert(stats.devices_offline == 0);
    assert(stats.class_counts[DEV_CLASS_NET] == 2);
    assert(stats.class_counts[DEV_CLASS_CHAR] == 1);
    assert(stats.class_counts[DEV_CLASS_INPUT] == 1);

    /* Mark one offline and check stats */
    device_set_status(&d3, DEV_STATUS_OFFLINE);
    err = devmgr_get_stats(&stats);
    assert(err == EOK);
    assert(stats.devices_online == 3);
    assert(stats.devices_offline == 1);

    /* Cleanup */
    assert(device_unregister(&d1) == EOK);
    assert(device_unregister(&d2) == EOK);
    assert(device_unregister(&d3) == EOK);
    assert(device_unregister(&d4) == EOK);

    printf("    -> Class filtering and statistics tests passed.\n");
}

/* ========================================================================= */
/* Main Test Runner                                                          */
/* ========================================================================= */
int main(void) {
    printf("=== Zefite OS Unit Test Suite: Device Manager Prototype (Phase S11) ===\n");

    test_devmgr_lifecycle_listeners();
    test_devmgr_duplicate_registration_scenarios();
    test_devmgr_missing_device_scenarios();
    test_devmgr_parent_child_topology();
    test_devmgr_cascading_disconnect_and_reconnect();
    test_devmgr_bus_scanner_discovery();
    test_devmgr_class_filtering_and_statistics();

    printf("=== All Device Manager (Phase S11) Tests PASSED ===\n");
    return 0;
}
