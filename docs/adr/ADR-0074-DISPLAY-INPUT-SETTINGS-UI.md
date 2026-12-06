# ADR-0074: Display and Input Settings Controls and Persistence

- Status: Accepted (Stage H / Phase U04)
- Date: 2026-11-25
- Deciders: Zefite OS Architecture

## Context
Desktop Settings must expose supported VM display resolutions, DPI scale factors, mouse sensitivity, and keyboard repeat tuning while strictly avoiding fake controls for unsupported hardware capabilities (HDR, VRR, multi-GPU, touchscreen).

## Decision
Define `gp_display_ui.h` / `gp_display_ui.c` (`gp_display_ui_t`):
1. Restricts resolution choices to the verified VM mode list (`640x480`..`1920x1080`), integer UI scale presets (`100`, `125`, `150`, `200`), mouse acceleration (`1..10`), and key repeat interval (`20..100` ms).
2. Exposes `gp_display_ui_probe_unsupported` / feature-gate checks returning `-EOPNOTSUPP` for unimplemented hardware features (`HDR`, `VRR`, `MULTI_GPU`, `TOUCHSCREEN`).
3. Serializes and restores validated configuration records across simulated session restarts, rejecting out-of-range or malformed payloads.

## Consequences
- UI settings persist deterministically and apply cleanly to `settings_app_t` and `compositor_t`.
