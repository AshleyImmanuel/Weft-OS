# ADR-0115: Single-Path Network Policy and Failure Recovery (H07)

- Status: Accepted (Host-Verified; Wi-Fi Unsupported)
- Date: 2026-12-06
- Owner: Zefite OS Networking
- Related phase and requirements: Phase H07, `kernel/include/zefite/hw/hw_net_path.h`, `kernel/hw/hw_net_path.c`

## Context
Hardware matrix validation requires predictable network bring-up, disconnect, link-drop, and error recovery behavior without overclaiming multi-homed routing or unsupported Wi-Fi chipset support.

## Decision drivers
- Support strictly one active NIC or Wi-Fi path at a time to eliminate multi-interface routing ambiguity.
- Refuse unsupported adapters (such as `wifi-generic` lacking firmware/802.11 stack) cleanly.
- Ensure optional Wi-Fi credentials (`psk_opt`) are never written to diagnostic logs.

## Options considered
1. **Multi-interface concurrent activation**: Rejected; adds routing/DNS conflict surface before single-path reliability is proven.
2. **Single-active-path `hw_net_path` state machine backed by `hw_matrix` (Chosen)**: Enforces mutual exclusion (`-EBUSY`), explicit unsupported refusal (`-ENOTSUP`), and deterministic link-drop recovery.

## Decision
Implement `hw_net_path` (`kernel/hw/hw_net_path.c`):
- Maintains up to `HW_NET_MAX_ADAPTERS` (`4`) registered adapters (`virtio_net`, etc.) with `active_index == -1` when idle.
- `hw_net_path_connect()` checks `hw_matrix` support (`-ENOTSUP` on `HW_SUPPORT_UNSUPPORTED`), blocks concurrent second connections (`-EBUSY`), transitions through `CONNECTING` to `CONNECTED`, and never emits `psk_opt` to `hw_diag_log`.
- `hw_net_path_handle_link_drop()`, `hw_net_path_inject_error()`, `hw_net_path_recover()`, and `hw_net_path_check_health()` provide deterministic disconnect and fault recovery (`-ENETDOWN` on drop).

## Consequences
- Positive: Predictable single-path lifecycle and verifiable error/recovery behavior for `qemu-virtio-net`.
- Negative: Concurrent Ethernet + Wi-Fi or 802.11 hardware requires future phase authorization and firmware loader design.

## Security and failure behavior
- Unsupported NICs return `-ENOTSUP`; second active path attempts return `-EBUSY`; credentials remain scrubbed from `hw_diag_log`.

## Validation plan
- `unit_tests_hw_net_path` (`tests/unit/hw/test_hw_net_path.c`) covering connect, `-EBUSY` concurrent block, `-ENOTSUP` Wi-Fi refusal, link drop, error injection, and recovery.

## Rollback or reconsideration trigger
- Revisit when adding 802.11 stack/firmware support or multi-interface policy routing.

## Sources and provenance
- `kernel/include/zefite/net/netdev.h`; `docs/testing/HARDWARE_MATRIX.md` (accessed 2026-12-06).
