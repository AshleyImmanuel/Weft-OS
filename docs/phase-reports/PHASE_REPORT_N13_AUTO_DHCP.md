# Phase Report: Non-Blocking Production Auto-DHCP & NIC Ingress Pump (N13)

Date: 2026-12-22
Branch: `phase/n13-auto-dhcp` (based on `phase/h19-e1000-mmio`)
Scope: Wire non-blocking automatic DHCP lease acquisition (`dhcp_auto`) and a bounded Ethernet ingress pump (`eth_dispatch_frame`) into production boot under `ZEFITE_COMPONENT_NET`, while keeping `ZEFITE_NET_SELFTEST` exclusive when enabled and `ZEFITE_COMPONENT_NET=OFF` unchanged.

## Objective

Previously, `eth_dispatch_frame` was called only from `net_wire_selftest.c` and loopback CLI paths, and DHCP ran only when `ZEFITE_NET_SELFTEST` was enabled. Production boots neither pumped received PCI NIC frames into the protocol stack nor acquired a DHCP lease automatically.

## Changes

- `kernel/include/zefite/net/dhcp_auto.h` and `kernel/net/dhcp_auto.c`:
  - `dhcp_auto_start(net_device_t *dev)`: validates non-NULL, non-loopback, `NET_FLAG_UP`, and TX/RX ops; stops any prior session; opens UDP port 68; sends an initial link-scope broadcast `DHCPDISCOVER` (`0.0.0.0:68 -> 255.255.255.255:67`, Ethernet broadcast).
  - `dhcp_auto_tick(uint64_t now_ms)`: pumps up to `DHCP_AUTO_MAX_FRAMES_PER_TICK` (`16`) inbound frames from `dev->net_ops->receive` into `eth_dispatch_frame`; advances `OFFER -> REQUEST -> ACK -> BOUND`; closes UDP port 68 on `BOUND` or failure; retries with exponential backoff (`1s`, `2s`, `4s`, max `3` retries); retries `DISCOVER` on `DHCPNAK` within the retry budget; and automatically re-arms discovery when a `BOUND` lease expires back to `DHCP_STATE_INIT`.
  - `dhcp_auto_stop()`, `dhcp_auto_get_state()`, and `dhcp_auto_get_device()` for clean teardown and testing.
- `kernel/include/zefite/net/net.h`: included `zefite/net/dhcp_auto.h`.
- `CMakeLists.txt`: added `kernel/net/dhcp_auto.c` to `ZEFITE_NET_SOURCES` (excluded automatically when `ZEFITE_COMPONENT_NET=OFF`).
- `kernel/kernel_main.c`:
  - Captures `hw_net_dev` from `virtio_net_pci_get_nic(0U)` or `e1000_pci_get_nic(0U)` (never software fallback).
  - Calls `dhcp_auto_start(hw_net_dev)` after `net_subsystem_init()` when `!defined(ZEFITE_NET_SELFTEST)` and the link is up.
  - Calls `dhcp_auto_tick(timer_get_uptime_ms())` in the idle loop under `#if ZEFITE_COMPONENT_NET` (thread context, never timer IRQ context).
- `tests/unit/net/CMakeLists.txt` and `tests/unit/net/test_dhcp_auto.c`:
  - Registered `unit_tests_dhcp_auto` with `-Wall -Wextra`, covering invalid/loopback/down rejection, happy-path DORA + device/DNS configuration + UDP 68 release, bounded exponential retry exhaustion, `DHCPNAK` retry + lease-expiry re-acquisition, and RX pump batch capping.

## Verification

| Command | Exit | Result |
|---|---:|---|
| `cmake --build build/b02 --target unit_tests_dhcp_auto && ctest --test-dir build/b02 -R unit_tests_dhcp_auto --output-on-failure` | 0 | PASS (1/1, 0.25 s, zero warnings) |
| `ctest --test-dir build/b02 --output-on-failure -j8` | 0 | PASS (149/149, 21.43 s) |
| `cmake --build build/kdef --target zefite_kernel zefite_efi -j8` | 0 | PASS (`zefite_kernel.bin` 14,050,720 B SHA-256 `FA7952C174EBC2C91F6B89D4F8D80C8A3AB63FF5E415633D368E69E5A5AC253B`; `BOOTX64.EFI` 688,128 B SHA-256 `32AE42E23B5E3610A1F3FF055B8EAC139AC5F496AD863CF1454B83203CE10D0C`; zero warnings) |
| `cmake --build build/kexcl --target zefite_kernel zefite_efi -j8` | 0 | PASS (`zefite_kernel.bin` 13,855,104 B; zero warnings) |
| `cmake --build build/knonet --target zefite_kernel zefite_efi -j8` | 0 | PASS (`zefite_kernel.bin` 2,214,624 B, exact ADR-0137 Stage 1 baseline; zero `dhcp_auto` symbols via `nm`) |
| `objdump -d build/kdef/kernel/CMakeFiles/zefite_kernel_objects.dir/net/dhcp_auto.c.obj` | 0 | PASS (zero XMM/YMM/SSE instructions) |
| QEMU live-USB boot with `-nic user,model=virtio-net-pci` (production auto-DHCP) | 0 | PASS in GitHub Actions `live-usb-and-e2e.yml` run `51136507193` (PR #7) and `main` run `51137111501` (`[PASS] Production boot acquired DHCP lease 10.0.2.15 gw=10.0.2.2 over virtio-net-pci.` and over `e1000`); local run remains `BLOCKED` (`qemu-system-x86_64` absent) |

## Limits

- Tier 3 QEMU verification of production auto-DHCP (`[NET] DHCP lease acquired: 10.0.2.15 gw=10.0.2.2`) passed in CI over both `virtio-net-pci` and `e1000` (`51136507193`, `51137111501`); local QEMU remains `BLOCKED` (`qemu-system-x86_64` absent).
- Single managed hardware NIC (`net0`); does not renew leases proactively at T1/T2 (re-acquires after expiry returns `dhcp_client` to `DHCP_STATE_INIT`).
- RX frame pumping runs only while `dhcp_auto` has an active hardware NIC attached.

## Next Step

Run Tier 3 QEMU boots for both `virtio-net-pci` (production auto-DHCP) and `e1000` (H19) in CI or on a host with QEMU, or authorize the next single micro-phase (e.g., TCP wire self-test, closing `VM02`/`PM01`/`SC04` test-coverage limits, or `ADR-0138` P1–P4 / `ADR-0137` Stage 2).
