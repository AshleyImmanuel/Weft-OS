# ADR-0021: Device Manager Lifecycle, Topology, and Event Subsystem

## Status
Accepted

## Context
In Stage D (Storage and Devices), Zefite OS previously introduced the foundational device table and reference-counted I/O abstractions (ADR-0011, S01), virtual block and ATA storage drivers (S02), caching (S03), filesystem layers (S04–S09), and virtual input streaming (S10). As hardware peripherals, storage buses, and input interfaces diversify, managing device lifecycles requires more than a flat lookup table.

A production-grade microkernel device manager must address several architectural requirements:
1. **Hierarchical Topology**: Real-world hardware exists in buses and parent-child relationships (e.g., PCI root -> SATA/NVMe controller -> block device; USB controller -> hub -> keyboard/mouse). The device model must track parent-child relationships so that unplugging a bus controller correctly tears down or suspends child devices.
2. **Lifecycle Events and Asynchronous Telemetry**: Higher-level subsystems (filesystems, network managers, input dispatchers, and user-space service supervisors) require notification when devices are discovered, brought online, set busy, encounter hardware faults, or are unplugged.
3. **Duplicate and Boundary Defense**: Concurrently registering drivers or malicious/buggy drivers must not cause namespace collisions, memory leaks, or double-registration corruption.
4. **Cascading Disconnect and Hot-Unplug Safety**: Unplugging or disconnecting a parent bus must immediately transition all child peripherals to `DEV_STATUS_OFFLINE` to prevent illegal I/O, while safely deferring memory freeing until active reference holders drop their handles.

## Decision

We implement a modular Device Manager subsystem in `kernel/include/zefite/devmgr.h` and `kernel/core/devmgr.c`, seamlessly integrated with `kernel/core/device.c`:

### 1. Hierarchical Topology (Parent-Child Tracking)
- Every `device_t` embeds a 32-bit `parent_id` (defaulting to `DEVICE_ID_INVALID` for root controllers).
- `devmgr_attach_child(parent, child)` and `devmgr_detach_child(child)` establish and dissolve parent-child relationships.
- Self-attachment and attaching invalid devices fail closed with `-EINVAL`.
- `devmgr_find_children(parent_id, out_devs, max, out_count)` allows enumerating child devices belonging to any bus controller.

### 2. Device Lifecycle Events and Listener Subscription
- Defined discrete lifecycle events (`device_event_t`):
  - `DEV_EVENT_REGISTERED`: Discovered and added to registry.
  - `DEV_EVENT_ONLINE`: Operational and ready for I/O.
  - `DEV_EVENT_BUSY`: Marked busy under exclusive lock.
  - `DEV_EVENT_ERROR`: Hardware or communication failure detected.
  - `DEV_EVENT_OFFLINE`: Suspended, unmounted, or soft-disconnected.
  - `DEV_EVENT_REMOVED`: Deregistered and removed from system.
- Subsystems subscribe via `devmgr_register_listener(listener, user_ctx)`.
- Event dispatch (`devmgr_dispatch_event`) creates an atomic snapshot of active listener callbacks under spinlock and invokes callbacks outside the lock to prevent deadlocks and re-entrant lock contention.

### 3. Duplicate and Missing Device Boundary Defenses
- **Duplicate Pointer Detection**: `device_register()` inspects existing entries; if the device pointer is already registered, it returns `-EALREADY`.
- **Duplicate Name Detection**: Uniqueness of canonical device names is enforced across the entire table; colliding names return `-EEXIST`.
- **Missing Device Defenses**: Lookup and acquisition routines return `NULL` when devices do not exist. Unregistering unlisted devices returns `-ENODEV`. All public APIs validate pointers and reject invalid parameters with `-EINVAL`.

### 4. Cascading Disconnect and Hot-Unplug Orchestration
- `devmgr_disconnect_device(dev)` sets the target device to `DEV_STATUS_OFFLINE` and recursively traverses and disconnects all child devices.
- Disconnected devices immediately reject subsequent `device_read()`, `device_write()`, and `device_ioctl()` calls with `-ENODEV`.
- In-flight operations holding reference counts safely complete; physical deallocation only occurs once `refcount` reaches zero via `device_release()`.
- `devmgr_reconnect_device(dev)` cascades online transitions back down the tree, restoring peripheral access.

### 5. Bus Scanning and Dynamic Discovery Framework
- Bus drivers register discovery scanners via `devmgr_register_bus_scanner(bus_class, scanner_fn)`.
- Triggering `devmgr_rescan_bus(bus_dev)` executes the registered bus scanner to discover, probe, and register child devices automatically.

### 6. Subsystem Telemetry
- `devmgr_get_stats(stats)` collects system-wide device counts, status breakdown (online, offline, busy, error), class counts, and total lifecycle events dispatched.

## Consequences
- **Positive**: Complete decoupling between physical bus scanning and high-level device management.
- **Positive**: Fail-safe hot-unplug handling preventing use-after-free and dangling hardware state.
- **Positive**: Strict duplicate detection and comprehensive boundary validation.
- **Positive**: Re-entrancy-safe listener event broadcasting.
