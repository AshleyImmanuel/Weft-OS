# NT03 / NT04 — DNS name parsing, DHCP lease expiry, timer-driven ARP ageing

14 December 2026. Baseline `1ef8c9f` on `phase/b02-vmm-activation`. This micro-phase resolves [NT03](../../audit/FINDINGS.md#nt03--confirmed-defect--medium) (owner items 280-281) for `dns_decode_qname` and the DHCP lease getters, and [NT04](../../audit/FINDINGS.md#nt04--architectural-gap--medium) (owner item 279) by connecting `arp_table_age` to a live clock.

## Change

- `dns_decode_qname` in [dns.c](../../kernel/net/dns.c) now tracks whether the label chain completed. Reaching end of packet without the root `0x00` octet returns `-EINVAL`. Label type bits `01`/`10` return `-EINVAL`. A compression-pointer cycle still terminates through the existing jump-depth guard and returns `-ELOOP` (`DNS_MAX_COMPRESSION_DEPTH` 8), which is the contract the committed `test_net_services.c:356` already asserts.
- DNS cache operations (`dns_cache_insert`, `dns_cache_lookup`, `dns_cache_flush`) and the maintenance sweep use `spinlock_irqsave`/`spinlock_irqrestore`. The two resolver-lock sites (`dns_resolver_set_servers`, the server/XID selection in `dns_resolver_lookup`) keep plain acquire: both run in thread context only, a resolver lookup in interrupt context would be a defect regardless, and the inner cache lock is irqsave.
- `dhcp_client_get_state` and `dhcp_client_get_lease` in [dhcp.c](../../kernel/net/dhcp.c) expire the lease lazily through `dhcp_expire_if_needed_locked` on the live monotonic clock. A lease past `acquired_timestamp_ms + lease_time_secs * 1000` becomes invalid and returns `DHCP_STATE_BOUND`/`DHCP_STATE_RENEWING` to `DHCP_STATE_INIT`. The comparison treats a clock reading before the acquisition timestamp as expired, so a backwards jump cannot resurrect a lease. New `dhcp_client_check_expiry` ([dhcp.h](../../kernel/include/zefite/net/dhcp.h)) exposes the same transition for the maintenance path without reading state.
- `netd_init` in [netcli.c](../../kernel/net/netcli.c) cancels any prior event and registers a repeating one-second `timer_event_t` whose callback runs `netd_periodic_maintenance`. Maintenance converts elapsed monotonic milliseconds into whole seconds, capped at `UINT32_MAX`, and advances the last-aged marker by exactly the applied delta (no drift, no lost ageing), then calls `arp_table_age` on the default table alongside DHCP lease expiry and the DNS cache expired sweep. `g_netd_status` is protected by a new spinlock; counters computed outside the lock are published in a second short critical section, so the netd lock is never held across the ARP, DNS or DHCP locks.
- The ARP table, DHCP client and netd status locks use irqsave variants because maintenance now runs in timer context. The only nested order created is DHCP client lock then resolver lock inside `dhcp_client_process_ack`; no reverse order exists, so no cycle.
- The initial NT03 regression draft asserted `-EINVAL` for the pointer-cycle packet `{3,'a','p','i',0xC0,0x00}`. Tracing shows the pointer targets offset 0 and the chain re-encounters the pointer, which is a cycle under the established `-ELOOP` contract, not an unterminated tail. The committed test now expects `-ELOOP` for that packet and adds a genuine unterminated case (`{0xC0,0x02,2,'w','w'}`, pointer target runs labels to end of packet) that returns `-EINVAL`. No implementation behavior was changed to satisfy a test.

## Verification

| Check | Result |
|---|---|
| DNS qname malformed-input matrix | PASS. Truncated slice `{3}` (offset 1), unterminated `{3,'w','w','w',6,'z','e','f','i','t','e'}`, pointer cycle `{3,'a','p','i',0xC0,0x00}` (offset 4) returning `-ELOOP`, unterminated pointer target `{0xC0,0x02,2,'w','w'}` and invalid label bits `{0x41,'a',0x00}` returning `-EINVAL`, root `{0x00}` decoding to the empty string with `offset == 1`. |
| DHCP lease expiry boundary | PASS. Crafted DISCOVER/ACK with a 2-second lease reaches `DHCP_STATE_BOUND` with `lease_time_secs == 2`; 199 ticks (1990 ms) keep the lease valid; the 200th tick returns `DHCP_STATE_INIT` and `-ENODATA` through both the state and lease getters. |
| Timer-driven ARP ageing (NT04) | PASS. `test_nt04_timer_driven_arp_and_dhcp_expiry` inserts a dynamic entry (2-second TTL) and a static entry, drives `timer_on_tick()` only, and asserts `maintenance_cycles >= 2`, `arp_evictions >= 1`, dynamic lookup `-ENOENT`, static lookup intact. The ageing helper is never called directly by the test. |
| Host build and CTest | PASS. Full rebuild of `build/b02` exited 0; 139/139 registered CTest targets passed. One assertion failure was found and fixed during review (`unit_tests_net_services` expected `-EINVAL` for the pointer cycle); the re-run passed with no warnings. |
| Production build determinism | PASS. Clean tests-off build (`build/nt03-clean`, `-DZEFITE_BUILD_TESTS=OFF`) produced artifacts byte-identical to the tests-on build: `zefite_kernel.bin` SHA-256 `60166A440B5CD05017949B711B50F5E3489192FA0AB8D3AD1FAADBF272EF0601`, `BOOTX64.EFI` SHA-256 `F211CB05B0370E3E841062A57B8076DA6C09B8255189239C9CFAE2333055BBCD`. Two USB image builds both produced SHA-256 `52F7D3522F356967D1CE4FB79BF379D5F100C5BAD5511ED3B5D29EA243AE43D3`. |
| QEMU live USB boot | PASS. Headless and VGA guests booted the deterministic image: firmware handoff accepted, `/etc/version` read from the read-only live root, 32-bpp framebuffer initialized on emulated VGA, disposable read-only disk digest preserved. The maintenance timer was active during both boots. |

Tests exercised host protocol units and QEMU live USB boot. Full packet-parser fuzzing remains open. Sibling NT01 items (initial sequence numbers, retransmission coverage) and the remaining OPEN findings were outside this micro-phase.

## Reproduction

Windows x86-64, GCC 16.2.0 (MinGW-w64 UCRT), CMake/CTest 4.4.2, Ninja 1.13.2, QEMU 11.2.0-rc3, Python 3 (driver). All listed commands exited 0. Run from the checkout root with the QEMU runner directory on `PATH` and the matching OVMF firmware paths in `$code` and `$vars`.

```powershell
cmake --build build/b02 -j 4
ctest --test-dir build/b02 -j 4 --output-on-failure
pwsh -NoProfile -File scripts/build_usb_image.ps1 -KernelPath build/b02/zefite_kernel.bin -EfiPath build/b02/BOOTX64.EFI -MkUsbPath build/b02/mkzefite_usb.exe -SkipBuild
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -SkipBuild -MkUsbPath build/b02/mkzefite_usb.exe -OvmfCode $code -OvmfVars $vars -TimeoutSeconds 120
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -Graphics -SkipBuild -MkUsbPath build/b02/mkzefite_usb.exe -OvmfCode $code -OvmfVars $vars -TimeoutSeconds 120

cmake -S . -B build/nt03-clean -G Ninja -DZEFITE_BUILD_TESTS=OFF
cmake --build build/nt03-clean -j 4
```

Focused suites: `ctest --test-dir build/b02 -R "unit_tests_net_(services|cli)" --output-on-failure`.
