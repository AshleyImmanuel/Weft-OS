# Phase Report: DHCP Wire TX/RX Self-Test (AR04)

Date: 2026-12-18
Branch: `phase/e04-nt03-nt04-net-expiry` (fast-forwarded to `origin/main` before work)
Scope: Convert the "live QEMU wire TX/RX exchange remains deferred" clause of the networking known issue into QEMU-verified evidence, without changing production behavior.

## Objective

The H18 verification covered PCI probe, MAC readout, and link state, but no packet ever crossed the wire: the DHCP client could build DISCOVER/REQUEST packets, yet nothing transmitted them and nothing drained device RX queues into `eth_dispatch_frame`. A boot self-test driving a full DHCP exchange against QEMU user-mode networking closes that gap. Modern virtio MMIO (0x1041), MSI-X, and production DHCP enablement remain open and untouched.

## Investigation findings

- The L2/L3/L4 dispatch machinery exists and registers correctly at boot: `eth_register_handler` for ARP and IPv4, `ipv4_register_handler` for ICMP, TCP, and UDP.
- The missing wire glue was twofold: (1) `virtio_net_pci_poll_all()` pushes frames into `net_device_t.rx_queue`, but no live caller drained that queue into `eth_dispatch_frame`; (2) `dhcp_client_build_discover`/`build_request` only serialize packets and had zero wire callers.
- `ipv4_send_packet` requires a routing-table hit, which cannot exist before DHCP completes; the standard pre-configuration path is a link-scope broadcast built directly over the device.
- `udp_rx_handler` delivers datagrams to bound sockets with optional RX callbacks, so a kernel-side UDP socket on port 68 whose callback feeds `dhcp_client_process_packet` completes the RX leg without touching `udp.c`.

## Design

- New CMake option `ZEFITE_NET_SELFTEST` (default OFF), mirroring `ZEFITE_DISK_SELFTEST`. Production builds do not compile the module, and the compile definition is only added under the option, so the default `zefite_kernel.bin` and `BOOTX64.EFI` remain byte-identical to the recorded baselines.
- `kernel/net/net_wire_selftest.c`, compiled only under the define:
  - `net_wire_selftest_run()` (called from `kernel_main` after `[ZEFITE_KERNEL_BOOT_OK]`, before the halting SSP self-test) selects the first probed virtio-net NIC.
  - `net_wire_selftest_execute(dev)` re-attaches the default DHCP client to the device, opens a UDP socket bound to port 68 with a callback into `dhcp_client_process_packet`, and sends DISCOVER as a link-scope broadcast: `udp_build_packet` (0.0.0.0:68 to 255.255.255.255:67) over `ipv4_build_packet` over `eth_encapsulate` to `ff:ff:ff:ff:ff:ff`, transmitted through `dev->net_ops->transmit`.
  - The poll loop calls `virtio_net_pci_poll_all()` and pumps received frames through the production `eth_dispatch_frame` stack; on the first stored offer it builds and sends DHCPREQUEST, and exits EOK when the client reaches `DHCP_STATE_BOUND` (the ACK path applies the lease, subnet, gateway, and routes to the device). A 10 s deadline produces `[NET_SELFTEST_FAIL]` without halting.
  - Serial markers: `[NET_SELFTEST_TRIGGERED]`, `[NET_SELFTEST_OK] lease=a.b.c.d`, `[NET_SELFTEST_FAIL] <step>`.
- Host test `unit_tests_net_wire_selftest` compiles the module with `ZEFITE_HOST_TEST=1 ZEFITE_NET_SELFTEST=1` against the full kernel core, drives `net_wire_selftest_execute` with a mock NIC whose transmit output is captured and answered with synthesized OFFER/ACK frames (correct xid, broadcast MAC, computed IPv4 checksum, zero UDP checksum, which the stack accepts per RFC 768), and asserts the DISCOVER/REQUEST wire bytes (message types, option 50 requested IP, option 54 server id), BOUND state, lease fields, and device IPv4 configuration. A second test asserts fast failure with no transmit on a link-down or NULL device.
- `scripts/test_qemu_usb.ps1`: `-ExpectNetSelftest` attaches `-nic user,model=virtio-net-pci` (slirp DHCP server 10.0.2.2, deterministic guest lease 10.0.2.15), waits for the completion marker, and asserts `[NET_SELFTEST_OK] lease=10.0.2.15`. Failure paths dump the serial tail into the CI output.
- CI: the Live USB workflow builds the net self-test kernel (`build-netselftest`, explicit `-DZEFITE_COMPONENT_NET=ON`) and runs the QEMU variant after the disk self-test variants.

## Verification

| Command | Exit | Result |
|---|---:|---|
| `ctest --test-dir build/b02` | 0 | PASS: 147/147 including the new `unit_tests_net_wire_selftest` |
| `cmake --build build/kdef --target zefite_kernel zefite_efi` + `sha256sum` | 0 | PASS: `5e53f18d...` / `132fbb9f...` byte-identical to the recorded production baselines |
| Local cross-build of the net self-test kernel (mingw, `build/knet`) | 0 | PASS: kernel and `BOOTX64.EFI` link; `[NET_SELFTEST_TRIGGERED]`/`[NET_SELFTEST_OK]`/`[NET_SELFTEST_FAIL]` markers verified present by byte-offset grep |
| CI run 50266193978 (Live USB & E2E), DHCP wire self-test QEMU step | 0 | PASS: `[PASS] The kernel completed a DHCP DISCOVER..BOUND exchange over the emulated virtio-net NIC and leased 10.0.2.15.` (first attempt; the step asserts the `[NET_SELFTEST_*]` serial markers and the exact slirp lease before printing it) |
| CI full workflow set on `7dee8e1` | 0 | PASS: Zefite OS CI (50266194088), Sanitizers & Static Analysis (50266194136), CodeQL (50266194111), Reproducibility/Docs (50266194160), Security Boundaries (50266193992), Live USB & E2E (50266193978) all success |

## Debug iterations (recorded honestly)

1. Local: the first net self-test kernel build used the stale `build/knet` directory left from ADR-0137 Stage 1 severability testing, whose cache held `ZEFITE_COMPONENT_NET=OFF`; the build silently produced a kernel with no networking at all. Diagnosed by checking for `[NET_SELFTEST_*]` markers in the flat binary, fixed by reconfiguring with `-DZEFITE_COMPONENT_NET=ON` (also passed explicitly in CI).
2. Local: the option compiled the new source but did not define `ZEFITE_NET_SELFTEST` for the kernel object target, so `kernel_main` compiled without the call site and the markers stayed absent from the binary. Fixed by adding the `target_compile_definitions` block in `kernel/CMakeLists.txt` next to the disk and SSP self-test definitions.

## Limits

- The wire path is proven in the self-test build; the production image still boots with DHCP disabled (no automatic acquisition, `netd` continues lease maintenance only). Enabling automatic DHCP in production boots changes default-boot behavior and remains a separate decision for the owner.
- Modern virtio-net MMIO transport (0x1041), MSI-X, checksum/ring scaling, and the software `virtio_net` fallback wire path remain deferred (unchanged known issues).
- The DNS servers learned from the lease are applied by the ACK path but DNS resolution over the wire is not exercised by this phase.
- Physical hardware wire evidence remains owner-gated (Tier 4).

## Files changed

- Added: `kernel/net/net_wire_selftest.c`, `kernel/include/zefite/net/net_wire_selftest.h`, `tests/unit/net/test_net_wire_selftest.c`, `docs/phase-reports/PHASE_REPORT_AUDIT_AR04_NET_WIRE.md`
- Modified: `CMakeLists.txt`, `kernel/CMakeLists.txt`, `kernel/kernel_main.c`, `scripts/test_qemu_usb.ps1`, `tests/unit/net/CMakeLists.txt`, `.github/workflows/live-usb-and-e2e.yml`, `docs/known-issues.md`, `docs/testing/TEST_STRATEGY.md`
