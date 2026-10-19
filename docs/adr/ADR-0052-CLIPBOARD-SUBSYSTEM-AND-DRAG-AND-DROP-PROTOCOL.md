# ADR-0052: Clipboard Subsystem, Primary Selection, and Drag-and-Drop IPC Protocol

## Status
Accepted

## Context
With the completion of Phases G01 through G12, Zefite OS features:
1. Double-buffered linear framebuffer rasterization and presentation sync ([ADR-0040](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0040-FRAMEBUFFER-ARCHITECTURE-AND-SURFACE-ABSTRACTION.md), [ADR-0041](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0041-DOUBLE-BUFFER-PRESENTATION-SYNC-AND-DAMAGE-TRACKING.md)).
2. Bitmap font engine and text layout ([ADR-0042](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0042-BITMAP-FONT-SUBSYSTEM-GLYPH-ENGINE-AND-TEXT-LAYOUT.md)).
3. Input event normalization, pointer tracking, and focus dispatch ([ADR-0043](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0043-INPUT-EVENT-NORMALIZATION-AND-DISPATCH-PIPELINE.md)).
4. Window surfaces, compositor engine, and Z-stacking ([ADR-0044](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0044-WINDOW-SURFACES-AND-COMPOSITOR-ARCHITECTURE.md)).
5. Application Surface Protocol and Window IPC ([ADR-0045](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0045-APPLICATION-SURFACE-PROTOCOL-AND-WINDOW-IPC.md)).
6. Application launch contract, manifests, and registry ([ADR-0046](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0046-APPLICATION-LAUNCH-CONTRACT-AND-MANIFEST-SCHEMA.md)).
7. Desktop Shell, Panel Bar, Taskbar, and Start Menu launcher ([ADR-0047](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0047-DESKTOP-SHELL-PANEL-BAR-AND-SESSION-INTEGRATION.md)).
8. Standard Desktop Accessory Suite ([ADR-0048](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0048-STANDARD-DESKTOP-ACCESSORY-SUITE.md)).
9. Graphical Settings Manager and Theme Customizer ([ADR-0049](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0049-GRAPHICAL-SETTINGS-MANAGER-AND-THEME-CUSTOMIZATION.md)).
10. System Notification Daemon and Toast Overlay Protocol ([ADR-0050](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0050-NOTIFICATION-DAEMON-AND-TOAST-OVERLAY-PROTOCOL.md)).
11. System Lock Screen, Screen Saver, and Multi-User Session Authentication ([ADR-0051](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0051-SYSTEM-LOCK-SCREEN-AND-SESSION-AUTHENTICATION.md)).

Inter-process data exchange is a fundamental requirement of graphical desktop environments. Users expect seamless text copying and pasting across terminal emulators, text editors, and applications (Ctrl+C / Ctrl+V), fast mouse selection pasting (X11-style primary selection), and visual Drag-and-Drop (DnD) file/object transfers across window boundaries.

In accordance with Zefite OS principles, the data exchange subsystem must operate with zero dynamic heap allocations, enforce strict buffer bounds, support MIME type negotiation, track selection owners, and synchronize drag badges with the compositor rendering pipeline.

## Decision

We adopt the **Clipboard Subsystem, Primary Selection, and Drag-and-Drop IPC Protocol (`clipboard_t`)** with the following technical design:

### 1. Dual-Selection Model
The clipboard manager tracks two distinct independent selection stores:
- `CLIPBOARD_TYPE_REGULAR` (0): The standard clipboard populated via explicit user actions (Ctrl+C, Ctrl+X) and pasted via Ctrl+V.
- `CLIPBOARD_TYPE_PRIMARY` (1): The primary selection populated implicitly when text is highlighted by a mouse drag and pasted via middle mouse button click.

### 2. Entry Schema & Zero-Allocation Storage
Each selection slot is represented by a preallocated `clipboard_entry_t`:
- `buffer`: Static bounded byte array `CLIPBOARD_BUFFER_MAX = 4096` bytes (4 KiB).
- `data_len`: Exact byte length of the stored payload.
- `mime_type`: Content format identifier string (max 64 characters, e.g., `text/plain`, `text/uri-list`, `application/octet-stream`).
- `owner_win_id`: Window ID of the originating client.
- `sequence`: Sequential monotonic 32-bit counter incremented on every write, allowing client caches to validate freshness.
- `timestamp_ticks`: System tick count when selection was set.

### 3. Drag-and-Drop (DnD) Session Protocol
The Drag-and-Drop engine tracks interactive drag state via `dnd_session_t`:
- State Machine: `DND_STATE_IDLE`, `DND_STATE_DRAGGING`, `DND_STATE_DROPPED`, `DND_STATE_CANCELLED`.
- Actions: `DND_ACTION_COPY`, `DND_ACTION_MOVE`, `DND_ACTION_LINK`.
- Session Lifecycle:
  1. `dnd_start_session`: Initiated by source window with payload, MIME type, starting coordinates, and action.
  2. `dnd_update_position`: As pointer moves, compositor hit-tests the underlying window, updating `target_win_id` and coordinates.
  3. `dnd_set_target_accepted`: Target window acknowledges compatibility with the dragged MIME type.
  4. `dnd_perform_drop`: On pointer button release, if target accepts, transfers data to target and transitions to `DND_STATE_DROPPED`.
  5. `dnd_cancel_session`: On Escape key or drop outside valid targets, cleanly clears the session.
- Floating Drag Badge: While in `DND_STATE_DRAGGING`, `dnd_render_drag_badge` renders a compact floating card badge near the mouse cursor displaying action type and payload summary.

### 4. MIME Negotiation
- `clipboard_get` accepts an optional `requested_mime` filter. If specified, the retrieval succeeds only if the clipboard's MIME type matches or if `requested_mime` is wildcard `*/*`.
- Helper functions `clipboard_set_text` and `clipboard_get_text` automate standard `text/plain` transfers with automatic null-termination safety.

### 5. Compositor Integration & Damage Tracking
- Visual drag badge rendering automatically emits dirty damage rectangles to `compositor_damage_screen` to maintain smooth 60 FPS cursor dragging without leaving trails.

## Consequences

### Positive
- Robust, standardized data interchange across all native applications and accessories.
- Dual-selection model provides both modern desktop clipboard and X11-style primary highlight paste.
- Visual drag-and-drop protocol with live badge rendering and target negotiation.
- Zero heap allocation guarantees memory safety, deterministic execution, and zero fragmentation.

### Negative / Tradeoffs
- 4 KiB clipboard payload capacity and 2 KiB DnD payload capacity limit large multi-megabyte transfers (adequate for text, URIs, and metadata; bulk files transfer by URI reference).
