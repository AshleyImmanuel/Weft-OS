# ADR-0051: System Lock Screen, Screen Saver, and Multi-User Session Authentication

## Status
Accepted

## Context
With the completion of Phases G01 through G11, Zefite OS features:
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

Operating system desktop environments require session security, privacy, and power management. When the user leaves the terminal or requests a session lock, all desktop window contents and running processes must be obscured, keyboard and pointer input must be intercepted by the security boundary, and entry must require re-authentication against the in-kernel user database ([identity.h](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/kernel/include/zefite/identity.h)). Additionally, multi-user environments require user switching, and display hardware requires screen blanking/screen saver modes after inactivity.

## Decision

We adopt the **System Lock Screen and Session Authentication Subsystem (`lockscreen_t`)** with the following technical design:

### 1. State Machine and Transition Rules
The lock screen subsystem implements an explicit deterministic state machine:
- `LOCKSCREEN_STATE_UNLOCKED` (0): Session is active. Input events pass through to desktop shell and windows.
- `LOCKSCREEN_STATE_LOCKED` (1): Session is locked. Screen is obscured by login modal; input is captured.
- `LOCKSCREEN_STATE_SCREENSAVER` (2): Display is blanked or showing floating digital clock; any key/mouse event transitions to `LOCKSCREEN_STATE_LOCKED`.
- `LOCKSCREEN_STATE_LOCKOUT` (3): Temporary lockout enforced after reaching `LOCKSCREEN_MAX_FAILED_ATTEMPTS` (3 failures = 30 second delay) to mitigate brute-force attempts.

### 2. Multi-User Authentication Integration
- The subsystem directly queries [identity.h](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/kernel/include/zefite/identity.h) (`identity_authenticate`, `identity_lookup_username`) to verify credentials against salted SHA-256 password hashes.
- Preallocated user roster (`max_users = 8`) allowing quick user switching via UI button or Tab key.
- Upon successful authentication:
  - Input password buffer is immediately wiped with `kmemset` to prevent credential retention in RAM.
  - Active session UID is updated to the authenticated user.
  - State transitions to `LOCKSCREEN_STATE_UNLOCKED`.
  - Registered `on_unlock` callback is invoked.

### 3. Password Masking and Input Security
- Zero heap allocation: Input buffer is a fixed-size `char password[LOCKSCREEN_PASS_MAX]` (32 bytes).
- Masked rendering: Cleartext characters are never rendered on the surface; bullets (`*`) are drawn in the input field.
- Visual feedback: Failed attempts display an alert banner ("Invalid password", "Account locked").

### 4. Screen Saver and Idle Timeout Engine
- Idle tracking: `idle_ms` accumulated via periodic timer ticks (`lockscreen_tick`).
- Configurable thresholds:
  - `screensaver_timeout_ms` (default 300,000 ms / 5 minutes).
  - `auto_lock_timeout_ms` (default 600,000 ms / 10 minutes).
- Any keyboard stroke or pointer displacement resets `idle_ms = 0` via `lockscreen_reset_idle`.

### 5. Power & Session Management Controls
- System action triggers:
  - `LOCKSCREEN_ACTION_UNLOCK`: Validate password and unlock.
  - `LOCKSCREEN_ACTION_SWITCH_USER`: Cycle to next registered user account.
  - `LOCKSCREEN_ACTION_REBOOT`: Trigger system reboot.
  - `LOCKSCREEN_ACTION_SHUTDOWN`: Trigger system power off.

### 6. Compositor Focus Interception
- While `lockscreen_is_locked(ls)` is true, the compositor bypasses all window focus and dispatch routing, funneling 100% of input events exclusively into `lockscreen_handle_key` and `lockscreen_handle_pointer`.

## Consequences

### Positive
- Enforces strict security boundary around the graphical session.
- Seamless cryptographic authentication against kernel identity accounts.
- Zero memory allocations prevent heap fragmentation during long-lived uptime.
- Provides screen saver idle management and quick power actions.

### Negative / Tradeoffs
- 32-byte password limit (standard for microkernel embedded environment).
- Fixed capacity of 8 user accounts in the switch roster.
