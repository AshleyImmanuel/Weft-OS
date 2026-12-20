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
- **Register observation gate (revised 14 December 2026):** after the boot harness, CI runs [`audit/observe_boot.py`](../../audit/observe_boot.py), which samples guest CPU registers through QMP at a bounded delay after the boot marker and fails unless hardware CR3 equals the serial-advertised kernel root. This adds a time-separated, post-boot hardware observation to the Tier 3 gate instead of relying on serial markers alone (audit finding TE01, owner item 354).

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

## 3. Host-Stub Boundary and Evidence Hierarchy (revised 14 December 2026)

**Rule (owner item 354):** a passing host-suite result must never be presented as proof of bare-metal correctness. Host results establish algorithms and contracts only. Bare-metal claims require Tier 3 evidence against the production binary, and hardware claims require Tier 4 evidence.

Production sources carry 83 `ZEFITE_HOST_TEST` conditionals across 36 files (inventory checked 14 December 2026). The host build replaces real operations in these groups; each row lists the independent counter-evidence that covers the replaced operation outside the host build:

| Host-stub group (files) | What the host build replaces | Bare-metal counter-evidence |
|---|---|---|
| CPU state ([cpu.h](../../kernel/include/zefite/arch/x86_64/cpu.h), gdt.c, tss.c, idt.h, boundary.c) | `cli`/`sti`/`hlt`/`lgdt`/`ltr` and descriptor tables become no-ops | QEMU register samples (`if_enabled`, `hlted`, CR3); C01 switch probe; BT02 PIT-tick gate |
| Paging ([vmm.h](../../kernel/include/zefite/mm/vmm.h), vmm.c) | CR3/`vmm_phys_to_virt` assume a host direct map; mock "physical" addresses are native pointers (item 353) | `observe_boot.py` CR3 identity sample; B02 QEMU boots logging the active kernel root |
| Context switch ([sched.c](../../kernel/sched/sched.c), thread.h, process.c) | Aspace switch returns `ASPACE_OK` without a switch; stack switch is cooperative (item 352) | C01 QEMU switch/preemption probe (`[C01_QEMU_SWITCH_PASS]`: stack alignment, IF, `TSS.RSP0`, CR3 at resume) |
| User memory ([uaccess.c](../../kernel/syscall/uaccess.c), uaccess.h, syscall.c) | Real fixup recovery is compiled out; hosts use a strict-paging flag and simulated mid-copy faults | UA01 bare-metal Ring 3 #PF probe (`handled_faults=3/unhandled=0`) |
| Storage ports and DMA (ata.c, ahci.c, nvme.c, virtio_blk.c, dma_io.h) | Port I/O, BSY/DRQ polling and DMA descriptors run against mock buffers | FS05 multibus provenance test plus QEMU live-USB boots with disposable read-only disks |
| Device enumeration (pci.c, ps2.c, serial.c, virtio_net_pci.c) | PCI config cycles, i8042 and UART I/O are stubbed | QEMU boots enumerate real PCI functions; PS/2 input reaches the desktop session |
| Panic sink ([panic.c](../../kernel/core/panic.c), panic.h) | VGA text output and test hooks replace the fault path | BT01 QEMU heap-exhaustion fixture reaches `HLT=1` with the failure marker and no success marker |
| Power/probe and misc (hw_matrix.c, hw_power.c, image_builder.c, kstring) | Probes return canned results; image building and string helpers run natively | HW matrix honesty verified in every boot log; image determinism hashes per release |

**Residual gaps (tracked, not closed by this revision):** no repeatable QEMU test yet drives a full production Ring 3 syscall/sysretq round trip (the UA01 probe covers fault containment; production Ring 3 user-task bring-up is a separate phase); Tier 4 physical-media tests remain unavailable in this environment.

---

## 4. Contributor Testing Kit (revised 16 December 2026)

Entry points for each tier. Every command in this section was executed at this
revision (results in the [TK01 phase report](../phase-reports/PHASE_REPORT_AUDIT_TK01.md));
harness internals are documented in the fuzzing phase reports, not restated here.

### Tier 1 and 2: host suite

```text
cmake -B build -G Ninja -DZEFITE_BUILD_KERNEL=OFF
cmake --build build -j8
ctest --test-dir build --output-on-failure -j8
```

Host-only configure, 144 tests at this revision, full run about two minutes.
CI runs the same configure on Linux under both gcc and clang
([ci.yml](../../.github/workflows/ci.yml), job `host-tests-linux`); that job is
the gate a local run approximates. A configured tree without
`ZEFITE_BUILD_KERNEL=OFF` also builds the kernel image and its tools.

### Fuzzing

Deterministic fuzz targets are part of the 144-test CTest suite and need no
extra steps: `unit_tests_fuzz_net` (DNS/DHCP and the five header parsers),
`unit_tests_fuzz_dispatch` (ingress dispatch with transmit capture) and
`fuzz_dispatch_standalone` (the libFuzzer harness driven deterministically).
Failures print the failing seed, iteration and PRNG state for reproduction.

The coverage-guided engine run lives in CI ([FZ04 report](../phase-reports/PHASE_REPORT_AUDIT_FZ04.md)):
clang with libFuzzer+ASan+UBSan, `-runs=200000`, in the
[Sanitizers workflow](../../.github/workflows/sanitizers-and-static-analysis.yml).
To reproduce locally where clang is available:

```text
cmake -B build-libfuzzer -G Ninja -DZEFITE_BUILD_KERNEL=OFF \
  -DZEFITE_ENABLE_LIBFUZZER=ON -DCMAKE_C_COMPILER=clang \
  -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -g -O1"
cmake --build build-libfuzzer --target fuzz_dispatch_libfuzzer
ctest --test-dir build-libfuzzer -R "^fuzz_dispatch_libfuzzer$" --output-on-failure
```

A crashing input saved by libFuzzer replays through the same binary, and the
standalone deterministic driver covers the harness invariants on a gcc host.

A weekly sustained campaign runs the same harness for 900 seconds (the FZ04
smoke budget is a smoke test, not a campaign) in the [Sustained Fuzzing
workflow](../../.github/workflows/fuzz-scheduled.yml), which also accepts a
manual dispatch budget and uploads crash artifacts on failure.

### Tier 3: QEMU boot gate

- Full kernel image build: `powershell -ExecutionPolicy Bypass -File scripts/build.ps1`
  (wraps `cmake -B build -G Ninja` and `cmake --build build`; produces
  `build/zefite_kernel.exe` and `build/zefite_kernel.bin`).
- Headless boot smoke: `powershell -ExecutionPolicy Bypass -File scripts/test_qemu.ps1`.
  Requires `qemu-system-x86_64` on PATH; without it the script exits 2 with
  `[STATUS: BLOCKED]` (verified behavior). It builds first if the kernel
  binary is missing.
- CI boots the live USB image on every push that touches `kernel/**`,
  `cmake/**` or the root `CMakeLists.txt`
  ([Live USB Reproducibility & E2E](../../.github/workflows/live-usb-and-e2e.yml)),
  then runs [`audit/observe_boot.py`](../../audit/observe_boot.py) as the QMP
  register-observation gate. A host-suite pass never substitutes for this tier
  (Section 3).
- The boot disk write+flush self-test (`ZEFITE_DISK_SELFTEST`, AR03) runs in
  the same workflow: CI builds a self-test kernel and boots three QEMU
  variants (virtio on i440FX, AHCI and NVMe on q35), each attaching a
  disposable 16 MiB writable scratch disk. The kernel writes, flushes,
  verifies and restores the scratch disk's last sector and prints
  `[DISK_SELFTEST_OK]`; production builds do not compile the self-test or the
  scratch exemption.
- The boot network wire self-test (`ZEFITE_NET_SELFTEST`, AR04/AR05) runs in the same
  workflow: CI builds a net self-test kernel and boots QEMU with
  `-nic user,model=virtio-net-pci`, where slirp answers DHCP and ICMP on 10.0.2.2
  and DNS on 10.0.2.3.
  The kernel sends DISCOVER and REQUEST as link-scope broadcasts, drains
  received frames through the production eth/ARP/IPv4/ICMP/UDP dispatch stack via
  port-68 and port-40000 UDP listeners, resolves ARP and exchanges an ICMP echo
  with 10.0.2.2, resolves `localhost` to 127.0.0.1 via a DNS A query to 10.0.2.3,
  and prints `[NET_SELFTEST_OK] lease=10.0.2.15 icmp=ok dns=ok`; production builds
  do not compile the self-test. A host unit test (`unit_tests_net_wire_selftest`)
  replays the same DHCP, ARP, ICMP, and DNS exchanges against a mock NIC.

### What each workflow proves

| Workflow | Evidence |
|---|---|
| [Zefite OS CI](../../.github/workflows/ci.yml) | Full CTest suite on Linux (gcc and clang); kernel and UEFI `BOOTX64.EFI` cross-build with a QEMU OVMF boot |
| [Sanitizers & Static Analysis](../../.github/workflows/sanitizers-and-static-analysis.yml) | Whole CTest suite under ASan+UBSan; coverage-guided libFuzzer dispatch run; freestanding C17 syntax/warning audit and cppcheck |
| [CodeQL SAST Analysis](../../.github/workflows/codeql.yml) | Static security analysis of the kernel sources |
| [Security Boundaries & Hygiene](../../.github/workflows/security-and-hygiene.yml) | Boundary and hygiene policy gates |
| [Reproducibility, Docs & Policy Gates](../../.github/workflows/reproducibility-and-docs.yml) | Documentation and reproducibility policy gates |
| [Live USB Reproducibility & E2E](../../.github/workflows/live-usb-and-e2e.yml) | Live USB image build determinism and boot E2E on kernel-touching pushes |
