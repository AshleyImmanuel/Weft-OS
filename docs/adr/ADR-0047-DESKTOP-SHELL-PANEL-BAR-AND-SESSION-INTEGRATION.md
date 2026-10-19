# ADR-0047: Desktop Shell Baseline, Panel Bar, and Session Integration

## Status
ACCEPTED

## Context
With the completion of Phases G01 through G07, Zefite OS possesses:
1. Low-level display devices, pixel formats, and 2D software surface rasterization (G01–G03).
2. Hardware input event normalization, mouse cursor tracking, and focus dispatch (G04).
3. Window surfaces, server-side decorations, Z-order stacking, and compositor engine (G05).
4. Application Surface Protocol (ASP) and asynchronous window IPC messaging (G06).
5. Application Manifest Schema, App Registry, and Process Lifecycle integration (G07).

To transition from raw window compositing into a coherent, productive desktop operating environment, Zefite OS requires a unified **Desktop Shell Subsystem**:
1. **Persistent System Panel (Taskbar)**: A standard, non-occluded panel along the screen edge (bottom or top) presenting the Application Start Menu trigger, running window list, and system status indicators (clock, network, power).
2. **Interactive Window Management**: Users need a visual mechanism to identify open windows, view titles, switch focus with a single click, and restore minimized surfaces.
3. **Application Drawer / Menu**: Users need a discoverable menu displaying installed applications categorized logically, initiating application launch upon selection.
4. **Fault Recovery and Session Resilience**: Unlike traditional monolithic window managers where a shell crash kills all running applications, Zefite OS's desktop shell must be cleanly decoupled from compositor surfaces. If the shell encounters a fault or undergoes a restart, running client applications and their windows must persist without interruption or data loss.

## Decision

### 1. Desktop Shell Architecture (`desktop_shell_t`)
The desktop shell is implemented as an ergonomic, bounded subsystem coordinating the compositor, input pipeline, and application launcher:

```c
#define SHELL_PANEL_HEIGHT            32
#define SHELL_PANEL_BUTTON_MAX_WIDTH  140
#define SHELL_MENU_MAX_ITEMS          16
#define SHELL_CLOCK_STR_MAX           16

typedef enum shell_panel_position {
    SHELL_PANEL_BOTTOM = 0,
    SHELL_PANEL_TOP
} shell_panel_position_t;

typedef enum shell_menu_state {
    SHELL_MENU_CLOSED = 0,
    SHELL_MENU_OPEN
} shell_menu_state_t;

typedef struct shell_theme {
    color_t panel_bg;
    color_t panel_border;
    color_t button_bg;
    color_t button_hover;
    color_t button_active;
    color_t text_color;
    color_t text_muted;
    color_t menu_bg;
    color_t menu_border;
    color_t menu_item_hover;
} shell_theme_t;

typedef struct desktop_shell {
    compositor_t     *comp;
    app_launcher_t   *launcher;
    shell_panel_position_t panel_pos;
    rect_t           panel_rect;
    rect_t           menu_rect;
    shell_menu_state_t menu_state;
    shell_theme_t    theme;

    /* Interactive state */
    bool             start_button_hover;
    int32_t          hover_task_index;
    int32_t          hover_menu_index;

    /* Clock & Status state */
    char             clock_str[SHELL_CLOCK_STR_MAX];
    uint32_t         network_status;
    uint32_t         battery_level;

    /* Fault Recovery & Metrics */
    uint32_t         recovery_count;
    bool             active;
    spinlock_t       lock;
} desktop_shell_t;
```

### 2. Panel Bar Component Layout
The system panel bar spans the entire display width with fixed height (32 px):
1. **Application Menu Button (Left)**:
   - Position: `(x = 4, y = panel_y + 4, width = 72, height = 24)`.
   - Labeled `"Zefite"` using the built-in 8x16 bitmap font.
   - Clicking toggles the Application Menu drawer.
2. **Taskbar Window List (Center-Left)**:
   - Evaluates active windows in `comp->windows`.
   - Each window receives a button: `(start_x, panel_y + 4, width = 120, height = 24)`.
   - Highlights the active (focused) window with `button_active` and distinct border color.
   - Clicking a taskbar button invokes `compositor_focus_window()` and `compositor_raise_to_top()`.
3. **System Tray / Clock (Right)**:
   - Status indicators: Network connectivity (`"NET"`, green if online), Power/battery indicator (`"BAT"` / `"AC"`).
   - Clock string: Digital time display formatted in 24h format (`HH:MM`).

### 3. Application Menu / Drawer
When `menu_state == SHELL_MENU_OPEN`:
- The menu drawer renders adjacent to the Start button (`width = 200, height = (count * 24) + 28`).
- Bounded to `SHELL_MENU_MAX_ITEMS = 16`.
- Iterates over `app_registry_lookup_by_index()` to display registered application titles.
- Clicking an application item:
  1. Closes the menu (`SHELL_MENU_CLOSED`).
  2. Calls `app_launcher_spawn(launcher, app->app_id, &inst_id)`.
- Clicking anywhere outside the menu and panel automatically dismisses the menu.

### 4. Hit-Testing and Input Coordination
The desktop shell sits directly above the compositor in the input hierarchy:
- If a click occurs within `panel_rect` or `menu_rect`, `shell_handle_pointer_event()` consumes the event and executes the appropriate shell action.
- If the click occurs outside the shell areas, the event passes down to `compositor_handle_ui_event()` to interact with window surfaces or background.
- If the menu is open and a click occurs outside, the menu closes and the click is consumed.

### 5. Fault Isolation & Crash Recovery (`shell_recover`)
If the shell state becomes desynchronized or encounters an unexpected exception:
- `shell_recover()` resets transient UI state (closing menu, clearing hover indicators).
- Re-aligns panel coordinates against current target surface dimensions.
- Re-queries the compositor's window table.
- Increments `recovery_count`.
- Critically, all running application processes, IPC channels, and compositor windows remain active and unaffected.

## Consequences
- Establishes a complete, intuitive desktop shell experience for Zefite OS.
- Provides immediate visual access to running tasks and installed applications.
- Retains clean separation between window composition (kernel/service) and shell presentation (desktop).
- Delivers resilient crash recovery without killing running user tasks.
