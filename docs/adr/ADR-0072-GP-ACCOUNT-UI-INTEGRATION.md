# ADR-0072: General Purpose Account UI and Session Persistence Integration

- Status: Accepted (Stage H / Phase U02)
- Date: 2026-11-25
- Deciders: Zefite OS Architecture

## Context
Desktop onboarding and lockscreen flows require unified management over local user accounts (`identity.h`) and desktop lock/unlock state (`lockscreen.h`) without exposing unsupported features (e.g., biometrics or external directory SSO).

## Decision
Define `gp_account_ui.h` / `gp_account_ui.c` (`gp_account_ui_t`):
1. Wraps `identity_register_user`, `identity_authenticate`, `identity_lookup_username`, `identity_change_password`, and `lockscreen_t` roster registration.
2. Enforces supported policy bounds: rejects empty/short passwords (`< GP_ACCOUNT_MIN_PASS_LEN`), rejects unsupported feature flags (biometric/remote SSO -> `-EOPNOTSUPP`), assigns non-root standard `UID >= UID_USER` by default unless explicit admin elevation requested.
3. Supports simulated session lock, unlock authentication with brute-force failure propagation, password updates, and restart persistence verification against `identity` storage.

## Consequences
- Account creation, lockscreen authentication, and session persistence behave consistently without fake controls.
