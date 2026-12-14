# BL02 — warning-free build baseline restored and the formatter interface fixed

14 December 2026. Baseline `ff96979` on `phase/e04-nt03-nt04-net-expiry`. This micro-phase resolves [BL02](../../audit/FINDINGS.md#bl02--confirmed-defect--low) and executes its own regression check: rebuild from an empty directory and compare diagnostics per unique source site.

## Census first

The entry recorded a fresh build emitting 43 unused-parameter warnings plus one fixed-length-initializer warning. Before changing anything, the current tree was measured: a fresh configure-and-build from an empty directory (`build/bl02-warn`, default configuration, 7512 steps, 1.82 MB of captured build output) produced **zero warnings and zero errors**. The two cited diagnostic sites had already been touched upstream — the GP storage fixture now initializes its four payload bytes explicitly, and `image_builder_format_ext2` carried a `(void)deterministic;` suppression. The warning-free baseline was therefore already reproducible; what remained was the proposed interface cleanup, implemented here so the warning is gone because the dead parameter is gone, not because it is silenced.

## Change

- `bool deterministic` removed from `image_builder_format_ext2` ([image_builder.h](../../kernel/include/zefite/image_builder.h), [image_builder.c](../../kernel/lib/image_builder.c)). The function never read it; the timestamp argument already expresses the caller's choice — the live-USB path resolves wall-clock versus fixed versus deferred-zero semantics before calling. The interface now says who chooses the timestamp by carrying only the timestamp.
- Kernel callers updated: the full-disk path in `image_builder.c` and the live-root path in [live_boot.c](../../kernel/live/live_boot.c) pass the resolved timestamp directly.
- Test call sites updated (5): `test_live_usb.c`, `test_image_builder.c` (2), `test_part.c`, `test_live_policy_and_recovery.c` — each payload unchanged.

## Verification

| Check | Result |
|---|---|
| Pre-change census (empty dir) | PASS. `build/bl02-warn` fresh configure + full build, 7512 steps: 0 warnings, 0 errors. The 43+1 diagnostics no longer reproduce. |
| Interface change compile | PASS. Full incremental rebuild after the signature change exited 0; the compiler verified every call site (a missed site would be a prototype mismatch error). |
| Empty-dir census after change | PASS. `build/bl02-warn` incremental rebuild: 0 warnings. |
| Host suite | PASS. 139/139 CTest targets. |
| Image determinism | PASS. Two USB image builds both SHA-256 `AAD7F02A6028D7B97B169E12A53BEF481E68291F9B91AB64E75A51EAA27756AF` (the hash moved from `52F7D352…` because `live_boot.c` is in the boot path; both post-change builds match each other). |
| QEMU live USB | PASS. Headless and VGA guests boot the changed image: firmware handoff accepted, `/etc/version` read from the read-only live root, 32-bpp framebuffer on VGA, disposable disk digest preserved. |

## Reproduction

Windows x86-64, GCC 16.2.0 (MinGW-w64 UCRT), CMake/CTest 4.4.2, Ninja 1.13.2.

```powershell
cmake -S . -B build/bl02-warn -G Ninja
cmake --build build/bl02-warn -j 4 2>&1 | Select-String warning   # expect none
cmake --build build/b02 -j 4
ctest --test-dir build/b02 -j 4 --output-on-failure
pwsh -NoProfile -File scripts/build_usb_image.ps1 -KernelPath build/b02/zefite_kernel.bin -EfiPath build/b02/BOOTX64.EFI -MkUsbPath build/b02/mkzefite_usb.exe -SkipBuild
pwsh -NoProfile -File scripts/test_qemu_usb.ps1 -SkipBuild -MkUsbPath build/b02/mkzefite_usb.exe -OvmfCode $code -OvmfVars $vars -TimeoutSeconds 120
```
