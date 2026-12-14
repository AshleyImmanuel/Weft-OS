# AR01 — privileged-boundary inventory and staged isolation proposal

14 December 2026. Baseline `f7734a5` on `phase/e04-nt03-nt04-net-expiry`. This micro-phase executes the measurement half of the [AR01](../../audit/FINDINGS.md#ar01--architectural-gap--high) regression check and produces the boundary proposal the finding's own prerequisite line calls for. No code or image changed.

## What was done

- **Link inventory measured** from the actual build tree (`build/b02/kernel/CMakeFiles/zefite_kernel_objects.dir`): 146 objects, 4,690,088 object-code bytes in the privileged image. Per-subsystem table in [ADR-0137](../../docs/adr/ADR-0137-KERNEL-PRIVILEGED-BOUNDARY.md). Largest contributors: `mm/vmm.c` (110,441 B), `syscall/syscall.c` (104,807 B), `bootmgr/bootmgr.c` (89,220 B), `apps/cap_manifest.c` (89,120 B), `net/tcp.c` (85,449 B).
- **AI-platform retirement verified**: zero AI objects remain in the privileged image, consistent with [ADR-0136](../../docs/adr/ADR-0136-RETIRE-AI-PLATFORM.md) (accepted 12 December 2026). The finding's "AI" observation is therefore already partially stale.
- **Service liveness re-verified through SV01's remediation**: `service_launch_locked` publishes `SERVICE_STATE_RUNNING` only after a worker exists (fail-closed rollback, `unit_tests_service_supervisor` 11/11). The finding's "execution acknowledgement before publishing running state" requirement is already met; what does not exist is any production service registered through the subsystem — boot-time subsystems are direct C calls from `kernel_main`.
- **Component granularity verified absent**: the only CMake options are `ZEFITE_BUILD_KERNEL` and `ZEFITE_BUILD_TESTS`; `KERNEL_SOURCES` unconditionally bundles `ZEFITE_DRIVERS_SOURCES`, `ZEFITE_NET_SOURCES`, `ZEFITE_LIVE_SOURCES`, `ZEFITE_HW_SOURCES`, `ZEFITE_INSTALLER_SOURCES`, `ZEFITE_BOOTMGR_SOURCES` ([kernel/CMakeLists.txt:5-16](../../kernel/CMakeLists.txt)).
- **[ADR-0137](../../docs/adr/ADR-0137-KERNEL-PRIVILEGED-BOUNDARY.md) written and marked PROPOSED**: measured inventory, a three-stage isolation proposal (Stage 1 severable build components; Stage 2 installer/desktop/bootmgr as Ring 3 services; Stage 3 driver isolation behind a kernel DMA/IRQ shim), the target minimal privileged set, supervision/crash-isolation policy on top of the SV01 lifecycle, and per-stage acceptance criteria matching the AR01 regression check.

## Verification

| Check | Result |
|---|---|
| Link inventory inspection | PASS. 146 objects enumerated from the compiled object tree; subsystem classification and byte totals recorded in ADR-0137. |
| Service liveness | PASS (carried). SV01 remediation: `SERVICE_STATE_RUNNING` only after successful worker creation; rollback on `-ENOMEM` verified by `test_worker_creation_failure_rollback_and_handle_cleanup`. |
| Optional services absent | NOT RUN. Not executable today: no component switches exist. Stage 1 of ADR-0137 defines the acceptance (links, boots to `[ZEFITE_KERNEL_BOOT_OK]`, read-only root mounted, host suite green, default image byte-identical). |
| CPL | Documented. All privileged-image code executes Ring 0; Ring 3 exists for user tasks only (ADR-0004, UA01 probe `handled_faults=3/unhandled=0`). |

## Decision requested from the owner

Approve, amend, or reject ADR-0137's staged boundary. Stage 1 (build-system severability with a byte-identical default image) is the smallest first step and is fully reversible. Implementation begins only on approval, per the repository's architecture gate.

## Reproduction

```bash
python - <<'EOF'   # or the session scratchpad link_inventory.py
# walk build/b02/kernel/CMakeFiles/zefite_kernel_objects.dir, sum .obj sizes per subsystem
EOF
grep -n "SERVICE_STATE_RUNNING" kernel/sched/service.c   # post-rollback publication (SV01)
grep -n "option(" CMakeLists.txt                          # component granularity check
```

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2. No build or QEMU run was required; the inventory is read from the existing verified `build/b02` tree (139/139 CTest on the same tree, December 14 session).
