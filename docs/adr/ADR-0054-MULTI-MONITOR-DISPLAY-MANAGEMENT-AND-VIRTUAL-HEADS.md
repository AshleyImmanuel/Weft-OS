# ADR-0054: Multi-Monitor Display Management and Virtual Head Emulation

## Status
Accepted

## Context
As Zefite OS advances toward commercial desktop workstation and developer environments, single-display assumptions limit productivity. Users expect multi-monitor configurations (e.g. laptop internal display plus external HDMI/DisplayPort monitors) arranged either side-by-side or stacked, with mouse pointers moving smoothly across screen boundaries and windows positioned across distinct monitors.

Furthermore, in headless server environments, automated continuous integration (CI) pipelines, virtual machine testing, and remote desktop sessions, physical graphical output (UEFI GOP / VESA) may not be available. A flexible virtual display head emulation subsystem is required to instantiate software-backed display heads on demand without requiring physical GPU hardware.

To satisfy Zefite OS principles, the multi-monitor subsystem must:
- Support up to 4 simultaneous display heads (`DISPLAY_MAX_HEADS = 4`).
- Maintain zero dynamic memory allocation in coordinate transformation, pointer hit-testing, and topology calculation loops.
- Define a unified global virtual desktop coordinate space while isolating per-head surface memory.
- Provide smooth pointer traversal across adjacent monitor borders while preventing the cursor from escaping into invalid dead space.
- Enable headless virtual head creation with synthetic hotplug and unplug notifications.

## Decision

We establish the **Multi-Monitor Display Management and Virtual Head Subsystem** (`display_mgr_t`):

### 1. Data Model and Display Head Structure (`display_head_t`)
Each display head represents a physical or virtual video sink:
- `head_id`: Unique 1-based head identifier (1..4).
- `name`: Human-readable identifier (e.g., `"HDMI-1"`, `"eDP-1"`, `"VIRT-1"`).
- `width`, `height`, `refresh_rate_hz`: Native resolution and vertical scan rate.
- `bounds`: Position `(x, y)` and extent `(width, height)` in the unified global desktop space.
- `flags`:
  - `DISPLAY_HEAD_CONNECTED`: Monitor physically or virtually plugged in.
  - `DISPLAY_HEAD_ENABLED`: Active and participating in composition.
  - `DISPLAY_HEAD_PRIMARY`: Designates the primary desktop containing the panel bar and primary system notifications.
  - `DISPLAY_HEAD_VIRTUAL`: Emulated software display head without physical video hardware.
- `surface_t framebuffer`: Local backing store surface.

### 2. Topology Modes (`display_topology_mode_t`)
- `DISPLAY_TOPOLOGY_SINGLE`: Only the primary display head is active.
- `DISPLAY_TOPOLOGY_EXTENDED`: Displays are arranged adjacent to each other in unified desktop coordinates (e.g. Head 2 immediately to the right of Head 1).
- `DISPLAY_TOPOLOGY_CLONE`: Non-primary displays duplicate (mirror) the presentation of the primary display.

### 3. Unified Desktop Space and Coordinate Transformation
- **Unified Desktop Bounding Box (`unified_bounds`)**:
  - Dynamically computed as the bounding union of all enabled display heads.
- **Coordinate Translation**:
  - `display_mgr_global_to_local()`: Takes global desktop coordinates `(gx, gy)`, finds the containing display head, and translates to `(lx, ly) = (gx - head.bounds.x, gy - head.bounds.y)`.
  - `display_mgr_local_to_global()`: Converts head-relative coordinates `(lx, ly)` on a given head to global desktop coordinates `(gx, gy)`.
- **Pointer Boundary Traversal and Clamping**:
  - As the cursor moves in global coordinates, `display_mgr_clamp_pointer()` ensures that the cursor remains inside valid display surfaces. If a movement vector enters dead space between misaligned monitors, the pointer is projected onto the nearest valid display edge.

### 4. Virtual Head Emulation & Synthetic Hotplug
- Virtual heads can be created dynamically via `display_mgr_create_virtual_head()`.
- Synthetic hotplug/unplug events (`display_mgr_hotplug_head()`, `display_mgr_unplug_head()`) update head status and trigger registered callbacks (`display_change_cb`).
- Automatic topology recalculation re-positions heads and re-evaluates primary head arbitration if the primary monitor is unplugged.

## Consequences

### Positive
- Enables workstation-grade multi-monitor setups (dual-screen and triple-screen extended desktops).
- Allows headless and automated CI environments to run complete graphical and compositor test suites using virtual heads.
- Deterministic, zero-allocation coordinate mapping and pointer boundary traversal.
- Seamless compatibility with existing single-surface compositor configurations.

### Negative
- Multi-display compositing across independent physical framebuffers requires copying damage rects to distinct display surfaces, requiring efficient memory bandwidth utilization.

### Invariants
1. At least one display head must be designated as primary whenever any display head is enabled.
2. If the active primary head is unplugged or disabled, primary designation must automatically failover to the lowest-indexed enabled head.
3. Coordinate transformation functions must never allocate heap memory and must execute in constant time $O(H)$ where $H \le 4$.
