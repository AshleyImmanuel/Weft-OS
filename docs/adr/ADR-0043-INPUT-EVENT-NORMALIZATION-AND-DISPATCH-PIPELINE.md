# ADR-0043: Input Event Normalization, Pointer State Tracking, and Focus Dispatch Pipeline

## Status
ACCEPTED

## Context
With the completion of Phase G01 (Framebuffer & Software Surface), Phase G02 (Damage Tracking & Double-Buffering Sync), and Phase G03 (Font Subsystem & Text Layout), Zefite OS possesses complete display rendering and typography capabilities.

To interact with graphical user interfaces, window frames, text entry fields, dialog buttons, and desktop shell elements, the system requires an integrated **Input Event Normalization, Pointer State Tracking, and Focus Dispatch Subsystem**:
1. **Low-Level vs High-Level Events**: Hardware devices (PS/2, USB HID, virtio-input) emit low-level `input_event_t` records containing relative mouse deltas (`REL_X`, `REL_Y`), button bitmasks, or raw hardware keycodes (`KEY_A`, `KEY_LEFTSHIFT`). The GUI layer requires high-level normalized events: absolute screen cursor coordinates `(x, y)`, character translation (`'A'` vs `'a'`), button press/release transitions, and hit-tested target window identification.
2. **Bounds Clamping & Motion Smoothing**: Raw relative mouse deltas must be integrated into absolute screen coordinates clamped strictly to the active display dimensions `[0..width-1, 0..height-1]` so the cursor can never wander offscreen.
3. **Hardware Modifier Tracking**: Shifts, Controls, Alts, and Meta (Windows/Command) keys along with CapsLock and NumLock toggles must be tracked globally and reflected in character generation and shortcut routing.
4. **Hit-Testing & Window Focus Routing**: Keyboard events must be routed directly to the active focused surface, while pointer motion and clicks must be hit-tested against top-most surface bounding boxes (with support for pointer grabbing during window drag and resize operations).
5. **Zero-Allocation Invariant**: In accordance with Zefite OS kernel and compositor discipline, input normalization, hit-testing, and event dispatching must operate using bounded static structures without dynamic heap memory allocation ($O(1)$ memory).

## Decision

### 1. High-Level UI Event Model (`ui_event_t`)
The system defines normalized UI events dispatched to surfaces and window handles:
```c
typedef enum ui_event_type {
    UI_EV_NONE         = 0,
    UI_EV_KEY_DOWN     = 1,
    UI_EV_KEY_UP       = 2,
    UI_EV_CHAR         = 3,  /* Translated Unicode / ASCII character */
    UI_EV_MOUSE_MOVE   = 4,  /* Absolute cursor motion */
    UI_EV_MOUSE_DOWN   = 5,  /* Button pressed */
    UI_EV_MOUSE_UP     = 6,  /* Button released */
    UI_EV_MOUSE_WHEEL  = 7,  /* Scroll wheel delta */
    UI_EV_FOCUS_GAINED = 8,
    UI_EV_FOCUS_LOST   = 9
} ui_event_type_t;

typedef struct ui_event {
    ui_event_type_t type;
    uint32_t target_surface_id;
    uint64_t timestamp_ms;
    union {
        struct {
            uint16_t keycode;
            uint32_t codepoint;
            uint32_t modifiers;
            bool is_repeat;
        } key;
        struct {
            int32_t x;
            int32_t y;
            int32_t dx;
            int32_t dy;
            uint32_t buttons;     /* Bit 0: Left, Bit 1: Right, Bit 2: Middle */
            int32_t wheel_delta;
            uint32_t modifiers;
        } mouse;
    };
} ui_event_t;
```

### 2. Pointer Cursor State Management
The input pipeline tracks the physical cursor:
- Screen coordinates `(cursor_x, cursor_y)` initialized to display center `(width / 2, height / 2)`.
- Updates clamped strictly within `[0, width - 1]` and `[0, height - 1]`.
- Mouse buttons tracked as bitmask:
  - `MOUSE_BTN_LEFT   = 0x01`
  - `MOUSE_BTN_RIGHT  = 0x02`
  - `MOUSE_BTN_MIDDLE = 0x04`
- Wheel scroll accumulated as integer deltas.

### 3. Keyboard Mapping & Character Translation
The pipeline maintains active modifier bitmasks (`MOD_FLAG_SHIFT`, `CTRL`, `ALT`, `META`, `CAPS`, `NUM`):
- `input_pipeline_translate_key`:
  - Maps `KEY_A`..`KEY_Z` to lowercase `'a'`..`'z'`, or uppercase `'A'`..`'Z'` if Shift or CapsLock is active.
  - Maps number keys `KEY_1`..`KEY_0` to digits, or punctuation (`!`, `@`, `#`, `$`, `%`, `^`, `&`, `*`, `(`, `)`) if Shift is active.
  - Maps special keys: `KEY_ENTER` -> `'\n'`, `KEY_BACKSPACE` -> `'\b'`, `KEY_TAB` -> `'\t'`, `KEY_SPACE` -> `' '`.
  - Emits both `UI_EV_KEY_DOWN`/`UI_EV_KEY_UP` and translated `UI_EV_CHAR` events.

### 4. Surface Hit-Testing & Focus Management
To decouple hardware drivers from application surfaces:
- Bounded surface registry: supports up to `INPUT_MAX_SURFACES = 32` registered surfaces with bounding boxes `rect_t` and integer Z-orders.
- Hit-testing: `input_pipeline_hit_test(x, y)` evaluates registered surface rectangles in descending Z-order, returning the top-most surface ID.
- Focus dispatch:
  - Active keyboard focus ID receives all keyboard events.
  - Pointer hover ID receives motion events; pointer clicks update focus or trigger grab.
  - Pointer grab: allows a surface (e.g., window titlebar during move, scrollbar thumb during drag) to capture all mouse events until button release.

### 5. Ring Buffer Queue Safety
Normalized UI events are buffered in thread-safe bounded ring buffers (`INPUT_PIPELINE_QUEUE_CAPACITY = 64`):
- On queue saturation, oldest unread events are dropped with explicit telemetry counter increment (`dropped_events`).
- Resilient recovery on hardware device disconnect/reconnect.

## Consequences

### Positive
- **Hardware Decoupling**: Compositor and GUI windows never interact directly with raw PS/2 or USB ports; they receive clean, normalized `ui_event_t` streams.
- **Strict Bounds Safety**: Screen cursor coordinates are clamped to active display dimensions, preventing out-of-bounds GUI interaction bugs.
- **Accurate Text Input**: Unified modifier and character mapping handles shifted keys, caps lock, and navigation keys reliably across desktop apps.
- **Zero Heap Allocations**: All queues, hit-testing tables, and translation maps use bounded static arrays ($O(1)$ memory).
- **Smooth Window Dragging**: Pointer grab functionality guarantees uninterrupted motion reporting during drag operations.

### Negative / Trade-offs
- Static surface capacity of 32 surfaces suffices for prototype shell and widgets; dynamic surface trees can be introduced later in userspace during Stage A.
- Advanced international keyboard layout switching (e.g., non-QWERTY or IME) will be implemented in user space above this canonical scancode layer.
