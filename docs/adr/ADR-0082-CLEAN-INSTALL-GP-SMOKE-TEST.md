# ADR-0082: Clean Install General Purpose Smoke Test

- Status: Accepted (Stage H / Phase U12)
- Date: 2026-11-25
- Deciders: Zefite OS Architecture

## Context
Freshly built clean images must boot cleanly into default General Purpose mode, allow initial account setup, launch desktop shell/apps, manage user files, adjust Settings, verify journal consistency on shutdown, and confirm no silent optional packs are present.

## Decision
Add `integration_tests_gp_clean_install` (`tests/integration/test_gp_clean_install.c`) validating MBR+ext2 image creation/verification, `gp_mode_verify_clean_install`, account creation/unlock, file workflow, app launch, and clean journal consistency before shutdown.

## Consequences
- Guarantees clean-install image integrity and zero silent optional AI pack leakage.
