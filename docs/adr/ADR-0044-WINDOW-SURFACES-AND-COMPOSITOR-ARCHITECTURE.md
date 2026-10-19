# ADR-0044: Window Surfaces, Compositor Engine, Z-Order Stacking, and Multi-Surface Composition Architecture

## Status
Accepted

## Context
With the completion of Phases G01 through G04, Zefite OS possesses:
1. Linear framebuffer and hardware display abstraction ([ADR-0040](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0040-FRAMEBUFFER-ARCHITECTURE-AND-SURFACE-ABSTRACTION.md)).
2. Double-buffering presentation sync and bounded damage tracking ([ADR-0041](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0041-DOUBLE-BUFFER-PRESENTATION-SYNC-AND-DAMAGE-TRACKING.md)).
3. Clean-room monospaced bitmap font engine and bounded text layout ([ADR-0042](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0042-BITMAP-FONT-SUBSYSTEM-GLYPH-ENGINE-AND-TEXT-LAYOUT.md)).
4. Normalized UI event pipeline, pointer coordinate tracking, and focus dispatch ([ADR-0043](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0043-INPUT-EVENT-NORMALIZATION-AND-DISPATCH-PIPELINE.md)).

To complete the foundational graphical layer of Stage F and support native applications and the desktop shell, the system requires a multi-surface window compositor. Without an explicit window and compositor architecture:
- Applications would write directly to the screen or presentation buffer, resulting in visual collisions, torn content, and security breaches where one process reads another process's display output.
- Window management operations (dragging, minimizing, maximizing, layering, focusing) would lack centralized coordination and uniform window decoration standards.
- Redrawing the entire display on every frame would saturate CPU bus bandwidth, whereas damage-driven compositing preserves performance.

## Decision
We implement a zero-allocation-kernel / isolated-client-backing-store Window Compositor Subsystem (`compositor_t`) based on the following architectural invariants:

1. **Window Surface Model & Backing Store Isolation**:
   - Every window is represented by a descriptor (`window_t`) containing a unique integer ID, window title, frame bounds (`rect_t bounds`), client interior bounds (`rect_t client_bounds`), flags (`WINDOW_FLAG_VISIBLE`, `WINDOW_FLAG_FOCUSED`, `WINDOW_FLAG_DECORATED`, `WINDOW_FLAG_MINIMIZED`, `WINDOW_FLAG_MAXIMIZED`), and an isolated offscreen pixel surface (`surface_t client_surface`).
   - Applications render strictly into their isolated client backing store surface. Direct hardware framebuffer access by client applications is prohibited.

2. **Server-Side Window Frame Decorations**:
   - Windows marked with `WINDOW_FLAG_DECORATED` feature a standard titlebar, exterior borders, and window control buttons (such as a close button).
   - Window decorations are rendered by the compositor using the built-in system bitmap font and standard theme palettes (`window_theme_t`).
   - Titlebars reflect focus state: active windows render distinct titlebar and border colors, while inactive windows render muted colors.

3. **Z-Order Stacking and Dynamic Restacking**:
   - The compositor maintains a dense array of window IDs (`window_ids_z`) representing bottom-to-top stacking order.
   - Window index 0 represents the bottom-most window; index `window_count - 1` represents the top-most (active) window.
   - Operations `compositor_raise_to_top` and `compositor_lower_to_bottom` update the stacking array while preserving relative ordering among intermediate windows.

4. **Hierarchical Hit-Testing & Interactive Window Dragging**:
   - `compositor_hit_test` evaluates points against the top-to-bottom window hierarchy and classifies hits into `WINDOW_HIT_NONE`, `WINDOW_HIT_CLIENT`, `WINDOW_HIT_TITLEBAR`, `WINDOW_HIT_CLOSE`, `WINDOW_HIT_MINIMIZE`, `WINDOW_HIT_MAXIMIZE`.
   - Clicking on a titlebar initiates interactive window dragging: the compositor acquires a pointer grab via `input_pipeline_grab_pointer` and tracks relative mouse motion (`dx`, `dy`) to update window position. Releasing the mouse button releases the grab.
   - Clicking on a window's client or decoration area automatically raises the window to the top of the Z-stack and assigns keyboard focus.

5. **Damage-Driven Multi-Surface Composition Pipeline**:
   - The compositor accepts damage reports from individual windows (`compositor_damage_window`) and translates client damage coordinates into global screen damage.
   - During `compositor_compose`, the compositor iterates through active damaged rectangles (or full screen if saturated) and blits the desktop background, followed by each visible window intersecting the clip region in Z-order, and finally renders the software pointer cursor overlay.
   - Window clipping strictly prevents pixel writes outside the target framebuffer boundaries or outside individual window frames.

6. **Software Cursor Overlay**:
   - In environments without hardware cursor planes, the compositor renders an arrow cursor sprite directly onto the target surface after all window layers are composited, ensuring the mouse cursor is always visible and never obscured by window contents.

7. **Zero Dynamic Allocation in Compositor Core Loops**:
   - Window descriptors and Z-order tables use bounded static capacities (`COMPOSITOR_MAX_WINDOWS = 16`).
   - Hit-testing, Z-order reordering, event handling, and composition loops operate with $O(1)$ memory overhead.

## Consequences
- **Positive**: Strict isolation of application surfaces; secure window isolation prevents unauthorized screen scraping; smooth window dragging and layering; integration with damage tracking minimizes memory bus bandwidth; clean separation between window client logic and compositor decoration rendering.
- **Negative**: Software composition requires blitting pixel buffers for overlapping surfaces; CPU-based alpha blending and decoration drawing consume cycles if many transparent windows overlap simultaneously.
- **Mitigation**: Bounded window table capacity, aggressive damage rectangle clipping, and integer geometry math ensure composition remains fast and predictable even in purely CPU-rendered environments.
