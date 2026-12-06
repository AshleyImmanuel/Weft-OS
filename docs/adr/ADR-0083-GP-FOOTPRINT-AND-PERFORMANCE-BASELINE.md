# ADR-0083: General Purpose Footprint and Performance Baseline

- Status: Accepted (Stage H / Phase U13)
- Date: 2026-11-25
- Deciders: Zefite OS Architecture

## Context
Stage H requires factual, reproducible footprint and startup/operation measurements verifying the clean GP `<= 10 GiB` target and `<= 30 GB` hard ceiling, plus machine configuration and measurement methodology without unsupported claims.

## Decision
Add `integration_tests_gp_baseline_metrics` (`tests/integration/test_gp_baseline_metrics.c`) measuring:
1. Clean GP base image + installed bytes via `pkg_accounting_measure` (`<= 10 GiB` Stage H target & `<= 30 GB` GP hard ceiling).
2. Deterministic subsystem initialization & render frame timings measured locally on host test runner with explicit hardware disclosure.

## Consequences
- Every footprint and timing metric reported at Stage H milestone is machine-verified from actual code execution.
