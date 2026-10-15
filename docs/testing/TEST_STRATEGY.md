# Zefite OS — Testing Strategy & Quality Gates

Version 1.0 | 15 October 2026

## 1. Test Levels & Execution Tiers
Zefite OS enforces a four-tiered test strategy to verify correctness before advancing across micro-phases:

```text
[ Tier 4: Hardware Matrix & Live USB ]  (Physical machines, disposable USB media)
       ^
[ Tier 3: QEMU Emulation Tests ]       (Automated headless boots, serial markers, timeouts)
       ^
[ Tier 2: Subsystem Integration ]      (IPC loopback, virtual block caching, VFS operations)
       ^
[ Tier 1: Host-Side Unit Tests ]       (Data structures, allocators, parsers, cryptographic hashing)
```

### Tier 1: Host-Side Unit Tests
- Fast, deterministic tests running on the development host.
- Targets standalone algorithmic logic: memory bitmap math, page table structures, list manipulation, capability token validation, message serialization.
- Executed via standard build scripts without emulator overhead.

### Tier 2: Subsystem Integration Tests
- Validates interfaces between kernel subsystems or user-mode daemons.
- Tests service supervisor crash/restart behavior, message queue overflow handling, block cache flush mechanics.

### Tier 3: QEMU Headless Emulation Tests
- The primary automated gate for OS runtime execution (starting in Phase Z08).
- Launches `qemu-system-x86_64` headlessly (`-nographic -serial stdio -display none`).
- Captures serial output, asserts expected milestone markers, and enforces an automatic timeout to prevent hangs.
- Returns explicit exit codes (0 for PASS, non-zero for failure).

### Tier 4: Hardware & Live USB Tests
- Late-stage physical media tests (H-series and R-series).
- Strictly tested on disposable media and virtualized test disks before any dual-boot installer experiments.

---

## 2. Test Evidence Standards
Every phase report must present verifiable test records:
- **Exact command lines** and **process exit codes**.
- **Tool versions** and execution context.
- **Captured logs** (including serial console output for boot tests).
- Explicit labeling: `PASS`, `FAIL`, `BLOCKED`, or `NOT RUN`.
- Any unrun test is strictly recorded as `NOT RUN` and cannot satisfy a phase gate.
