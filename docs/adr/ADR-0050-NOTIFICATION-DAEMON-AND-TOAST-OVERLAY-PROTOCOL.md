# ADR-0050: System Notification Daemon and Toast Overlay Protocol

## Status
Accepted

## Context
With the completion of Phases G01 through G10, Zefite OS possesses:
1. Double-buffered linear framebuffer rasterization and presentation sync ([ADR-0040](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0040-FRAMEBUFFER-ARCHITECTURE-AND-SURFACE-ABSTRACTION.md), [ADR-0041](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0041-DOUBLE-BUFFER-PRESENTATION-SYNC-AND-DAMAGE-TRACKING.md)).
2. Bitmap font layout and glyph rendering engine ([ADR-0042](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0042-BITMAP-FONT-SUBSYSTEM-GLYPH-ENGINE-AND-TEXT-LAYOUT.md)).
3. Input event normalization, cursor tracking, and focus dispatch ([ADR-0043](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0043-INPUT-EVENT-NORMALIZATION-AND-DISPATCH-PIPELINE.md)).
4. Window surfaces and multi-surface compositor pipeline ([ADR-0044](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0044-WINDOW-SURFACES-AND-COMPOSITOR-ARCHITECTURE.md)).
5. Application Surface Protocol and Window IPC messaging ([ADR-0045](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0045-APPLICATION-SURFACE-PROTOCOL-AND-WINDOW-IPC.md)).
6. Application launch contract, manifests, and registry ([ADR-0046](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0046-APPLICATION-LAUNCH-CONTRACT-AND-MANIFEST-SCHEMA.md)).
7. Desktop Shell, Panel Bar, Taskbar, and Start Menu launcher ([ADR-0047](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0047-DESKTOP-SHELL-PANEL-BAR-AND-SESSION-INTEGRATION.md)).
8. Standard Desktop Accessory Suite ([ADR-0048](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0048-STANDARD-DESKTOP-ACCESSORY-SUITE.md)).
9. Graphical Settings Manager and Theme Customizer ([ADR-0049](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0049-GRAPHICAL-SETTINGS-MANAGER-AND-THEME-CUSTOMIZATION.md)).

Modern desktop environments require asynchronous event awareness across subsystems (kernel alerts, background processes, network connectivity changes, battery warnings, and application events). Users must be alerted non-intrusively via temporary on-screen toast overlays while also being able to review unread notifications in a centralized Notification Center drawer.

In accordance with Zefite OS principles, the notification subsystem must operate with zero dynamic heap allocations in inner rendering and timer tick loops, enforce bounded memory queues, handle priority levels, provide user interaction (dismiss buttons and action callbacks), and synchronize damage rectangles with the compositor.

## Decision

We adopt the **System Notification Daemon and Toast Overlay Protocol (`notification_daemon_t`)** with the following design:

### 1. Notification Model & Severity Levels
Notifications possess an immutable schema defined in `notification_t`:
- `id`: Unique 32-bit sequential identifier.
- `sender`: Originating process or subsystem identifier (max 32 characters, e.g., `kernel.net`, `org.zefite.terminal`).
- `title`: Primary headline summary (max 48 characters).
- `message`: Descriptive message body (max 128 characters).
- `level`: Severity classification (`notif_level_t`):
  - `NOTIF_LEVEL_INFO`: Informational event (sapphire/blue accent).
  - `NOTIF_LEVEL_WARNING`: Non-fatal warning or caution (amber/orange accent).
  - `NOTIF_LEVEL_CRITICAL`: Urgent error or safety event (crimson/red accent).
- `flags`: Bitmask representing states:
  - `NOTIF_FLAG_ACTIVE`: Currently eligible for toast presentation.
  - `NOTIF_FLAG_READ`: Marked read in notification history.
  - `NOTIF_FLAG_STICKY`: Persistent until explicitly dismissed by user.
  - `NOTIF_FLAG_DISMISSED`: Dismissed by user or timeout.
  - `NOTIF_FLAG_HAS_ACTION`: Contains an interactive action callback.
- `timeout_ms` / `remaining_ms`: Milliseconds remaining before toast overlay auto-dismissal (`0` represents sticky).
- `action_label`: Label for action button (e.g., "View", "Retry", max 24 chars).
- `action_cb` / `user_data`: Function pointer invoked when user clicks the action button.

### 2. Bounded Queue & Ring Buffer Eviction
- Queue capacity is fixed at `NOTIF_QUEUE_CAPACITY` = 16.
- Zero dynamic allocations: All notification slots are preallocated within `notification_daemon_t`.
- When the queue is full and a new notification arrives:
  1. Oldest dismissed or read notifications are reclaimed first.
  2. If all slots are unread and active, the oldest `NOTIF_LEVEL_INFO` notification is evicted.
  3. Under strict memory safety, critical notifications are never evicted by lower-priority posts.

### 3. Toast Overlay Stacking & Geometry
- Up to `NOTIF_MAX_VISIBLE_TOASTS` = 3 toasts may be presented simultaneously.
- Toast dimensions:
  - Width: `NOTIF_TOAST_WIDTH` = 280 pixels.
  - Height: `NOTIF_TOAST_HEIGHT` = 68 pixels.
  - Margin: `NOTIF_TOAST_MARGIN` = 12 pixels.
- Placement: Bottom-right corner of the display surface, anchored above the desktop panel (`target_height - panel_height - margin - (index * (height + margin))`).
- Visual layout per toast:
  - 4px vertical priority color bar on the left edge.
  - Dark glassmorphism card background (`#161E2E` with 1px border).
  - Bold title string with sender tag.
  - Truncated message body with font renderer.
  - Dismiss `[X]` button at top-right.
  - Optional action button `[Label]` at bottom-right.

### 4. Notification Center Drawer
- A toggleable drawer panel anchored at the bottom-right of the display above the system tray.
- Dimensions: Width 300 pixels, Height 360 pixels.
- Displays list of recent notifications with priority badges, titles, and body text.
- Includes a top header bar with unread count and a `[Clear All]` button.
- Toggleable via `notification_toggle_drawer` or by clicking the notification tray icon.

### 5. Desktop Shell & Compositor Integration
- Shell Panel Tray Indicator: Desktop shell renders a notification bell glyph or count badge `[! 3]` in the system tray area when unread notifications exist.
- Damage Tracking: Posting, dismissing, or updating toasts automatically registers damaged rectangles with the compositor to trigger selective screen rasterization.
- Pointer Hit-Testing: `notification_handle_click` checks coordinates against active toast dismiss buttons, action buttons, and drawer elements.

## Consequences

### Positive
- Unified, non-intrusive asynchronous messaging across all kernel subsystems and user applications.
- Zero heap allocation guarantees consistent deterministic real-time performance without fragmentation.
- Comprehensive user interaction support with actions, timeouts, and notification history.
- Seamless integration with the existing desktop shell and compositor pipeline.

### Negative / Tradeoffs
- Fixed queue capacity of 16 entries caps notification history length (mitigated by bounded desktop memory footprint).
- Software-rendered toast overlays require dirty-rectangle compositor updates during dismiss animations.
