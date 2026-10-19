# ADR-0053: Window Snapping, Tiling Grid Engine, and Virtual Workspaces

## Status
Accepted

## Context
In the Zefite OS graphical desktop environment (established in ADR-0040 through ADR-0052), windows are managed as independent surface buffers composited in a 2.5D Z-stack. As multi-tasking workflows grow in complexity, relying purely on manual window dragging and resizing causes visual clutter, inefficient desktop screen utilization, and cognitive overhead.

Modern productivity workflows require three tightly coordinated capabilities:
1. **Window Edge and Corner Snapping**: Interactive dragging near display boundaries or corners instantly suggests half-screen, full-screen, or quadrant-screen layouts.
2. **Automated Tiling Layout Engine**: Algorithmic rearrangement of active windows into structured grids, side-by-side splits, or master-stack configurations without manual per-window resizing.
3. **Virtual Workspaces**: Multi-desktop organization allowing users to group windows by activity (e.g., Development, Web, System, Communication), switching contexts cleanly while keeping sticky utility windows (such as music players or calculators) accessible across all desktops.

To adhere to Zefite OS principles, this subsystem must:
- Zero dynamic memory allocation in layout calculations, snapping evaluations, or workspace switching loops.
- Respect desktop work areas (subtracting desktop shell panel bars at the top or bottom of the screen).
- Preserve pre-snapped window geometries so users can un-snap a window back to its floating dimensions seamlessly.
- Provide responsive visual feedback (snap preview overlay) before committing an interactive layout change.

## Decision

We establish the unified **Workspace and Window Layout Subsystem** (`workspace_mgr_t`):

### 1. Work Area and Display Geometry Geometry
- `work_area`: A bounding rectangle `rect_t` representing the usable desktop area, derived from the display surface dimensions minus any reserved panel bars (such as `desktop_shell_t`).
  ```c
  rect_t work_area = rect_make(0, panel_top ? 32 : 0, screen_w, screen_h - 32);
  ```

### 2. Window Snapping Engine
- **Snapping Threshold**:
  - `SNAP_THRESHOLD_PIXELS = 16` pixels along screen boundaries and corners.
- **Snap Targets (`snap_target_t`)**:
  - `SNAP_TARGET_NONE = 0`: Regular floating drag.
  - `SNAP_TARGET_LEFT_HALF = 1`: Left 50% of the work area: `[0, work_y, work_w / 2, work_h]`.
  - `SNAP_TARGET_RIGHT_HALF = 2`: Right 50% of the work area: `[work_w / 2, work_y, work_w / 2, work_h]`.
  - `SNAP_TARGET_TOP_MAX = 3`: Maximized across the full work area: `[0, work_y, work_w, work_h]`.
  - `SNAP_TARGET_TOP_LEFT = 4`: Top-left quadrant: `[0, work_y, work_w / 2, work_h / 2]`.
  - `SNAP_TARGET_TOP_RIGHT = 5`: Top-right quadrant: `[work_w / 2, work_y, work_w / 2, work_h / 2]`.
  - `SNAP_TARGET_BOTTOM_LEFT = 6`: Bottom-left quadrant: `[0, work_y + work_h / 2, work_w / 2, work_h / 2]`.
  - `SNAP_TARGET_BOTTOM_RIGHT = 7`: Bottom-right quadrant: `[work_w / 2, work_y + work_h / 2, work_w / 2, work_h / 2]`.
- **Pre-Snap Geometry Preservation**:
  - Prior to applying a snap geometry, the window's current floating bounds are saved in `win->saved_bounds`.
  - If a snapped window is moved away from the edge, it restores its cached floating bounds.
- **Snap Preview Visual Feedback**:
  - A prospective snap outline is rendered on the damage region overlay before the pointer button is released, providing immediate visual feedback.

### 3. Automated Tiling Grid Engine
- **Tiling Modes (`tiling_mode_t`)**:
  - `TILING_MODE_FLOAT = 0`: Standard floating window behavior.
  - `TILING_MODE_SPLIT_VERTICAL = 1`: Windows divided into side-by-side vertical columns.
  - `TILING_MODE_SPLIT_HORIZONTAL = 2`: Windows divided into top-and-bottom horizontal rows.
  - `TILING_MODE_GRID = 3`: Windows tiled into an even NxM grid (2x2 for 3-4 windows, 2x1 for 2 windows).
  - `TILING_MODE_MASTER_STACK = 4`: Left pane occupies a prominent master window (55% width), right pane stacks remaining secondary windows evenly.
- **Configurable Spacing**:
  - Inner and outer padding gap (`TILING_DEFAULT_GAP = 4` pixels).
- **Instant Snap Actions (`workspace_snap_window`)**:
  - Direct API and keyboard shortcuts (`Super+Left`, `Super+Right`, `Super+Up`, `Super+Down`) immediately snap the focused window.

### 4. Virtual Workspaces Engine
- **Workspace Bounds**:
  - `WORKSPACE_MAX = 4` virtual workspaces (indexed 0 to 3).
  - Special identifier `WORKSPACE_ALL = 0xFF` for sticky windows visible across all workspaces.
- **Window Assignment**:
  - Stored inside `workspace_mgr_t` mapping `win_id` to workspace index.
  - Newly created windows are assigned to the currently active workspace.
- **Workspace Switching (`workspace_switch`)**:
  - When switching from workspace A to workspace B:
    - All non-sticky windows on workspace A are hidden in the compositor (`WINDOW_FLAG_VISIBLE` cleared).
    - All windows belonging to workspace B are restored (`WINDOW_FLAG_VISIBLE` set).
    - Sticky windows remain visible throughout.
    - Active focus is transferred to the top-most visible window of workspace B.
- **Shell / Taskbar Indicators**:
  - A workspace indicator strip rendering 4 desktop buttons (`1`, `2`, `3`, `4`) with clear active highlighting.
  - Supports hit testing to switch workspaces via mouse clicks.

## Consequences

### Positive
- Substantially improves multitasking usability on desktop screen resolutions (e.g. 800x600, 1024x768, 1280x720).
- Fully deterministic layout arithmetic with zero heap allocations.
- Clear separation between window surface management (compositor) and layout policy (workspace manager).
- Seamless backward compatibility with existing floating window applications.

### Negative
- Applications that enforce strict non-resizable aspect ratios or minimum size constraints larger than a quadrant may render with internal clipping or requires layout clamping.

### Invariants
1. `work_area` must never exceed target screen surface dimensions.
2. Snapping evaluations must operate with bounded threshold checks and zero runtime dynamic allocations.
3. Hidden windows on inactive workspaces must not receive input events or participate in active damage compositions.
4. Window geometries saved prior to snap actions must be preserved to ensure reliable restoration.
