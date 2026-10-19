# ADR-0055: Stage G Graphics and Desktop Subsystem Milestone Certification

## Status
Accepted

## Context
Stage G represents the entire Graphics, Window Management, and Desktop User Environment of Zefite OS. Across phases G01 through G15, all individual components were designed, researched, implemented freestanding, and verified:
1. **G01**: Framebuffer Architecture and Surface Abstraction (`surface_t`, `fb_device_t`).
2. **G02**: Double-Buffer Presentation Sync and Damage Tracking (`damage_region_t`).
3. **G03**: Bitmap Font Subsystem, Glyph Engine, and Text Layout (`font_t`).
4. **G04**: Input Event Normalization and Dispatch Pipeline (`input_pipeline_t`, `ui_event_t`).
5. **G05**: Window Surfaces and Compositor Architecture (`compositor_t`, `window_t`).
6. **G06**: Application Surface Protocol and Window IPC (`winclient_t`, `winproto`).
7. **G07**: Application Launch Contract and Manifest Schema (`app_manifest_t`, `app_launcher_t`).
8. **G08**: Desktop Shell, Panel Bar, and Taskbar Integration (`desktop_shell_t`).
9. **G09**: Standard Desktop Accessory Suite (`accessories_suite_t`).
10. **G10**: Graphical Settings Manager and Theme Customizer (`settings_mgr_t`).
11. **G11**: System Notification Daemon and Toast Overlay Protocol (`notification_daemon_t`).
12. **G12**: System Lock Screen and Session Authentication (`lockscreen_t`).
13. **G13**: Clipboard Subsystem, Primary Selection, and Drag-and-Drop IPC Protocol (`clipboard_t`, `dnd_session_t`).
14. **G14**: Window Snapping, Tiling Grid, and Virtual Workspaces (`workspace_mgr_t`).
15. **G15**: Multi-Monitor Display Management and Virtual Head Emulation (`display_mgr_t`).

To certify the Stage G milestone before proceeding to Stage A (Application Ecosystem), a comprehensive integration harness must prove that all 15 components function together in a cohesive, deterministic desktop session.

## Decision

We formally certify **Stage G: Graphics & Desktop Subsystem** as complete and frozen under the following criteria:

### 1. Unified Desktop Stack Architecture
- **Display & Composition Pipeline**:
  - Multi-monitor display heads (`display_mgr_t`) provide physical and virtual video output.
  - Software drawing surfaces (`surface_t`) backing both hardware scanouts and isolated window client stores.
  - Damage region tracking (`damage_region_t`) restricts redrawing strictly to dirty bounding rectangles.
  - Compositor (`compositor_t`) composites window decorations, client surfaces, and cursor overlays into display outputs.
- **Desktop Shell & Session Framework**:
  - Desktop shell (`desktop_shell_t`) anchors taskbars, application menus, clock, and system tray status.
  - Virtual workspace manager (`workspace_mgr_t`) organizes windows across 4 virtual desktops with automatic snapping and tiling grid layouts.
  - Inter-application communication: Clipboard daemon (`clipboard_t`) coordinates dual selections (`REGULAR` and `PRIMARY`) and interactive Drag-and-Drop sessions.
  - Notification daemon (`notification_daemon_t`) overlays transient toast popups and persists alerts in the Notification Center.
  - Security boundary: Lock screen (`lockscreen_t`) enforces cryptographic authentication, idle screen savers, and brute-force lockout protection.
  - Settings manager (`settings_mgr_t`) propagates dynamic visual themes, fonts, and layout presets across all active GUI components.

### 2. End-to-End Composite Integration Harness
A dedicated composite test binary `integration_tests_stage_g` validates the complete graphical desktop lifecycle:
- Bootstrapping multi-monitor display topology.
- Initializing compositor and launching desktop shell.
- Spawning standard desktop accessories (Terminal, File Manager, Sysmon, Editor).
- Exercising window manipulation: move, resize, minimize, maximize, and focus raising.
- Snapping windows to screen margins and applying master-stack / grid tiling.
- Switching between virtual workspaces with window visibility isolation and sticky window preservation.
- Moving the mouse cursor smoothly across multi-monitor borders.
- Copying and pasting text between client windows and performing drag-and-drop transfers.
- Customizing themes dynamically and dispatching system notifications.
- Locking the session, verifying input capture, and unlocking via credential authentication.

### 3. Engineering & Footprint Certification
- **Compiler Hygiene**: Zero compiler warnings or errors under `-Wall -Wextra -Werror` with freestanding C.
- **Memory Discipline**: Zero dynamic memory allocations in all composition loops, coordinate translations, input dispatch paths, and rendering operations.
- **Budget Compliance**:
  - Raw Kernel Binary: ~12.1 MiB (strict limit <= 32 MiB).
  - Standalone Distribution Package: ~0.43 MiB (strict limit <= 64 MiB).
  - Deterministic Boot Disk Image: Exact 32 MiB.
- **Zero-Emoji Discipline**: 100% compliance across all source code, comments, documentation, and test outputs.

## Consequences

### Positive
- Stage G is fully verified, self-contained, and architecturally certified.
- Desktop UI subsystem provides a robust, responsive foundation for native graphical applications.
- Ready for Stage A: Native Application Contract, Capability Sandbox, and Package Manager.

### Invariants
1. All window surface interactions must respect compositor damage regions and isolated client surface memory.
2. Inactive workspaces must never bleed input events or surface updates into active workspaces.
3. System lock screen must maintain exclusive focus when active.
