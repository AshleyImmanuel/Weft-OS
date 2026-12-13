# NT02 — IPv4 and TCP packet bounds and fragment rejection

13 December 2026. Baseline `c3ebb73` on `main`. This micro-phase resolves [NT02](../../audit/FINDINGS.md#nt02--confirmed-defect--high) for `ipv4_build_packet`, `tcp_build_segment`, `ipv4_parse_header`, and `ipv4_dispatch_packet`.

## Change

- `ipv4_build_packet` now rejects `payload == NULL && payload_len > 0` with `-EINVAL` before mutating `pkt`, and checks `payload_len > NET_PKT_BUFFER_SIZE - IPV4_MIN_HEADER_LEN` before adding `IPV4_MIN_HEADER_LEN + payload_len` (`-EMSGSIZE`). Empty payloads (`payload == NULL, payload_len == 0`) remain valid.
- `tcp_build_segment` now rejects `payload == NULL && payload_len > 0` with `-EINVAL` before mutating `pkt`, alongside its existing capacity-minus-header (`NET_PKT_BUFFER_SIZE - TCP_HEADER_MIN_LEN`) check. Empty control-segment payloads remain valid.
- `ipv4_is_fragment` identifies fragmented datagrams (`IPV4_FLAG_MF` or nonzero fragment offset). `ipv4_dispatch_packet` drops fragmented datagrams (`reg->dropped_packets++`, returning `-EOPNOTSUPP`) before destination filtering and L4 handler lookup because IPv4 reassembly is unsupported. [IPv4 contract](../adr/ADR-0032-IPV4-PROTOCOL-STACK-AND-ROUTING-ENGINE.md#5-ingress-demultiplexing--l4-registry)

## Verification

| Check | Result |
|---|---|
| IPv4 builder & fragments | PASS. Empty `NULL` payload succeeded (`20` bytes); `NULL` with length `16` returned `-EINVAL` without mutating `pkt`. Exact max payload (`NET_PKT_BUFFER_SIZE - 20`) succeeded; `max + 1` and `SIZE_MAX` returned `-EMSGSIZE` without mutating `pkt`. Fragments (`MF` alone, `offset = 1`, `MF \| 4`) returned `-EOPNOTSUPP`, incremented `dropped_packets`, and never invoked the registered L4 handler. Non-fragmented `flags_frag = 0` dispatched normally. |
| TCP builder bounds | PASS. Empty `NULL` payload succeeded (`20` bytes); `NULL` with length `8` returned `-EINVAL` without mutating `pkt`. Exact max payload (`NET_PKT_BUFFER_SIZE - 20`) succeeded; `max + 1` and `SIZE_MAX` returned `-EMSGSIZE` without mutating `pkt`. |
| Host build & CTest | PASS. Focused `unit_tests_ipv4` and `unit_tests_tcp` passed (`0.18` s). All `138` registered CTest targets passed (`100%`), with zero compiler warnings. |
| Production build & boot | PASS. Incremental and clean (`build/nt02-clean`, `-DZEFITE_BUILD_TESTS=OFF`) `BOOTX64.EFI` and `zefite_kernel.bin` matched by SHA-256. Two deterministic USB builds matched (`D74601F303123FA7DDF1B2F64B1F000C7E88BC29272E77476EE7A2CB0C207235`). Headless and VGA QEMU guests read `/etc/version` from the read-only live root and preserved the disposable disk digest; VGA initialized a 32-bpp framebuffer. |

Tests exercised host protocol units and QEMU live USB boot. Sibling L4 builders (`udp_build_packet`, `icmp_build_echo_*`) and remaining `NT01` items (retransmission, handshake recovery, initial sequence numbers) were outside this micro-phase. [IPv4 tests](../../tests/unit/net/test_ipv4.c) · [TCP tests](../../tests/unit/net/test_tcp.c)

## Reproduction

Windows x86-64, GCC 16.2.0, CMake/CTest 4.4.2, Ninja 1.13.2, NASM 3.01. All listed commands exited `0`.

```powershell
cmake -S . -B build/verify-commit -G Ninja
cmake --build build/verify-commit --target unit_tests_ipv4 unit_tests_tcp -j 8
ctest --test-dir build/verify-commit -R '^unit_tests_(ipv4|tcp)$' --output-on-failure
cmake --build build/verify-commit -j 8
ctest --test-dir build/verify-commit -j 4 --output-on-failure
cmake -S . -B build/nt02-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF
cmake --build build/nt02-clean --target zefite_efi zefite_kernel mkzefite_usb -j 8
pwsh -NoProfile -File scripts/build_usb_image.ps1 -SkipBuild -EfiPath build/nt02-clean/BOOTX64.EFI -KernelPath build/nt02-clean/zefite_kernel.bin -MkUsbPath build/nt02-clean/mkzefite_usb.exe
$env:Path = (Resolve-Path 'build/qemu-runner').Path + ';' + $env:Path
$code = (Resolve-Path 'build/qemu-firmware/edk2-x86_64-code.fd').Path
$vars = (Resolve-Path 'build/qemu-firmware/edk2-i386-vars.fd').Path
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 60 -SkipBuild -MkUsbPath build/nt02-clean/mkzefite_usb.exe -OvmfCode $code -OvmfVars $vars
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -TimeoutSeconds 60 -SkipBuild -Graphics -MkUsbPath build/nt02-clean/mkzefite_usb.exe -OvmfCode $code -OvmfVars $vars
```

## Footprint

| Artifact | Bytes | SHA-256 |
|---|---:|---|
| `BOOTX64.EFI` | 605,696 | `C5BBE4C2F655DB25E2E9A89F20FB540722EF51E6B3E42D2A2A1DEA0C9AA9E24F` |
| `zefite_kernel.bin` | 13,308,700 | `E0A5459D1F9ACCA2DC14500319003AAE27F45FD03AEC0B5BC42E62B6BB44EABE` |
| `zefite_live_usb.img` | 67,108,864 | `D74601F303123FA7DDF1B2F64B1F000C7E88BC29272E77476EE7A2CB0C207235` |

Before adding this report, tracked working-tree files totaled `5,891,088` logical bytes (`git ls-files`) and `build/nt02-clean` totaled `16,874,024` logical bytes.
