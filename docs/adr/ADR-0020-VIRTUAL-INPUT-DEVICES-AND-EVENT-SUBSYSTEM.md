# ADR-0020: Virtual Input Devices and Event Subsystem Architecture

## Status
Accepted

## Context
In Stage D of the Zefite OS kernel roadmap, previous micro-phases established block storage abstractions (S01, S02), block caching (S03), the ext2 filesystem (S05, S06), VFS and mount lifecycle management (S07, S08), and reboot/crash persistence verification (S09). Micro-phase S10 requires establishing the virtual input device subsystem (`DEV_CLASS_INPUT`) to provide a robust keyboard and mouse event path in virtualized (QEMU) and bare-metal environments, laying the necessary foundations for Stage G (Desktop Shell and GUI).

Without a unified input architecture:
1. Drivers for keyboards, mice, and touchscreens would expose disjoint, ad-hoc interfaces, forcing user-space compositors or window managers to link against hardware-specific implementations.
2. Concurrent event bursts could overwhelm kernel memory or drop events without telemetry.
3. Sudden hardware unplugging or hypervisor disconnects could trigger use-after-free, deadlocks, or undefined state in event loops.
4. Testing GUI and interactive applications in headless continuous integration would require complex virtual machine harnesses instead of deterministic, unit-testable event injection.

## Decision

### 1. Unified Canonical Input Event Format (`input_event_t`)
Every input event in Zefite OS is encoded in a fixed-size, 24-byte, 8-byte aligned structure (`kernel/include/zefite/input.h`):
- `timestamp_ms` (64-bit): Monotonic hardware or kernel millisecond timestamp.
- `type` (16-bit): Event category (`INPUT_EV_KEY`, `INPUT_EV_REL`, `INPUT_EV_ABS`, `INPUT_EV_STATUS`, `INPUT_EV_SYNC`).
- `code` (16-bit): Event-specific identifier:
  - For `INPUT_EV_KEY`: Canonical hardware-agnostic keycode (`KEY_A`, `KEY_ESC`, `KEY_ENTER`, `BTN_LEFT`, `BTN_RIGHT`, etc.).
  - For `INPUT_EV_REL`: Axis identifier (`REL_X`, `REL_Y`, `REL_WHEEL`).
  - For `INPUT_EV_ABS`: Axis identifier (`ABS_X`, `ABS_Y`, `ABS_PRESSURE`).
  - For `INPUT_EV_STATUS`: Lifecycle status (`STATUS_DISCONNECT`, `STATUS_RECONNECT`, `STATUS_OVERFLOW`).
- `value` (signed 32-bit): Key press state (`KEY_STATE_RELEASE = 0`, `KEY_STATE_PRESS = 1`, `KEY_STATE_REPEAT = 2`), relative displacement (`dx`, `dy`, `wheel`), or absolute coordinate.
- `flags` (32-bit): Modifier bitmask (`MOD_FLAG_SHIFT`, `MOD_FLAG_CTRL`, `MOD_FLAG_ALT`, `MOD_FLAG_META`, etc.).

### 2. Bounded Interrupt-Safe FIFO Ring Buffer (`input_queue_t`)
Each input device embeds a statically bounded FIFO ring buffer (`INPUT_QUEUE_CAPACITY = 64` events):
- Guarded by a dedicated `spinlock_t`.
- When capacity is reached, new events are rejected with `-ENOSPC`, setting `overflow_flag = true` and incrementing `dropped_count`.
- No dynamic memory allocation occurs in the event pipeline, guaranteeing bounded latency and deterministic interrupt-safe execution.
- Query APIs (`input_queue_count()`, `input_queue_dropped()`, `input_queue_is_full()`) provide full telemetry.

### 3. Virtual Input Driver Framework (`vinput_device_t`)
The virtual input driver (`kernel/drivers/vinput.c`):
- Specializes `device_t` with `dev_class = DEV_CLASS_INPUT` and `DEV_FLAG_VIRTUAL | DEV_FLAG_READONLY`.
- Supports three device types:
  - `VINPUT_TYPE_KEYBOARD`: Alphanumeric and modifier key streaming.
  - `VINPUT_TYPE_MOUSE`: Relative displacement, scroll wheel, and mouse buttons with batch `INPUT_EV_SYNC` delimitation.
  - `VINPUT_TYPE_TABLET`: Absolute 2D positioning.
- Exposes standard `device_ops_t` operations:
  - `read()`: Dequeues pending `input_event_t` records up to the caller buffer size.
  - `write()`: Denied with `-EROFS`.
  - `ioctl()`: Commands for querying device type, queue depth, dropped count, clearing queues, and fault injection.

### 4. Hardware Emulation & Protocol Decoders
To support virtual machine hypervisors (QEMU) without proprietary driver dependencies:
- **PS/2 Set 1 Keyboard Scancode Decoder**:
  - Translates standard 1-byte make/break scan codes into canonical `KEY_*` events.
  - Decodes multi-byte extended `0xE0` prefixes for cursor arrows, navigation cluster keys, and GUI/Meta keys.
  - Rejects unassigned or corrupted scan codes with `-EINVAL`.
- **PS/2 Standard 3-Byte Mouse Packet Decoder**:
  - Enforces bit 3 sync invariant (`(packet[0] & 0x08) != 0`), returning `-EILSEQ` on out-of-sync packets.
  - Detects hardware overflow bits, returning `-EOVERFLOW`.
  - Parses 9-bit signed X and Y deltas with proper sign extension.
  - Emits `REL_X`, `REL_Y`, button press/release, and trailing `INPUT_EV_SYNC` events.

### 5. Disconnect, Error, and Recovery Lifecycle
- Simulating device removal (`vinput_disconnect()`) transitions status to `DEV_STATUS_OFFLINE` and sets `VINPUT_FAULT_DISCONNECT`.
- In disconnected state, subsequent `device_read()` or event injection attempts fail closed with `-ENODEV`.
- Queued events are safely preserved during disconnects and remain readable once the device is reconnected via `vinput_reconnect()`.
- Fault injection modes support simulating `VINPUT_FAULT_IO_ERROR` (-EIO), `VINPUT_FAULT_CORRUPT` (checksum/payload corruption), and `VINPUT_FAULT_OVERFLOW` (-ENOSPC).

## Consequences
- **Positive**: Clean abstraction decoupling human interface hardware from window managers and input services.
- **Positive**: Zero-allocation, interrupt-safe bounded queueing guarantees deterministic real-time latency.
- **Positive**: Native compatibility with standard QEMU PS/2 and VirtIO-Input event conventions.
- **Positive**: Comprehensive fault injection and disconnect verification ensures crash-proof resilience.
