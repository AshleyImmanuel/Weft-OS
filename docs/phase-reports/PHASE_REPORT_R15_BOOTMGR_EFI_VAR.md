# Phase Report: UEFI `Boot####` / `BootOrder` Codec & Variable Bridge (R15)

Date: 2026-12-22
Branch: `phase/r15-bootmgr-efi-var` (based on `phase/nt05-tcp-wire-selftest`)
Scope: Add a clean-room UEFI 2.10 `EFI_LOAD_OPTION` encoder/decoder (`Boot####`), `BootOrder` serializer/parser, and injectable `bootmgr_efi_var_ops_t` bridge in `kernel/bootmgr/`, without calling live UEFI Runtime Services directly.

## Objective

`kernel/bootmgr/` previously stopped at an in-memory `ZBMR`/`ZBMJ` catalog with no wire-format codec for UEFI boot variables. R15 supplies the bounds-checked `Boot####` / `BootOrder` codec and rollback-safe variable sync bridge ready for future Runtime Services `GetVariable`/`SetVariable` wiring.

## Changes

- `kernel/include/zefite/bootmgr/bootmgr_efi_var.h` and `kernel/bootmgr/bootmgr_efi_var.c`:
  - `bootmgr_efi_format_boot_name`: formats `BootXXXX` (uppercase 4-digit hex), rejecting IDs `> 0xFFFFU` or short buffers.
  - `bootmgr_efi_encode_load_option` / `bootmgr_efi_decode_load_option`: little-endian `EFI_LOAD_OPTION` (`Attributes`, `FilePathListLength`, null-terminated UTF-16LE ASCII `Description`, `MEDIA_DEVICE_PATH`/`FILE_PATH` node + `END_ENTIRE` node); rejects truncated, unterminated, malformed, non-ASCII (`>= 0x80`), and short-buffer inputs.
  - `bootmgr_efi_encode_boot_order` / `bootmgr_efi_decode_boot_order`: little-endian `uint16_t` array codec rejecting odd lengths, `> BOOTMGR_MAX_ENTRIES`, and IDs `> 0xFFFFU`.
  - `bootmgr_efi_sync_store`: verifies store integrity, refuses `esp_readonly` (`-EROFS`), skips `protected_external` entries, writes Zefite `Boot####` entries plus `BootOrder` with `NV|BS|RT` attributes, and rolls back newly written variables and prior `BootOrder` on partial failure.
- `CMakeLists.txt`: added `kernel/bootmgr/bootmgr_efi_var.c` to `ZEFITE_BOOTMGR_SOURCES` (automatically excluded by `kernel/CMakeLists.txt` when `ZEFITE_COMPONENT_BOOTMGR=OFF`).
- `tests/unit/bootmgr/CMakeLists.txt` and `tests/unit/bootmgr/test_bootmgr_efi_var.c`: registered `unit_tests_bootmgr_efi_var` (`-Wall -Wextra`) covering naming, `EFI_LOAD_OPTION` round trip/errors, `BootOrder` round trip/errors, external-entry protection, read-only refusal, and mid-sync rollback.
- `docs/research/RESEARCH_NOTE_UEFI_BOOT_VARS.md`: recorded UEFI 2.10 spec references and independent design decision.
- `docs/known-issues.md`: updated item 5 to note R15 codec/bridge is host-verified while live Runtime Services `SetVariable` remains pending.

## Verification

| Command | Exit | Result |
|---|---:|---|
| `cmake --build build/b02 --target unit_tests_bootmgr_efi_var -j8 && ctest --test-dir build/b02 -R unit_tests_bootmgr_efi_var --output-on-failure` | 0 | PASS (1/1, 0.11 s, zero warnings) |
| `ctest --test-dir build/b02 --output-on-failure -j8` | 0 | PASS (150/150, 22.86 s) |
| `cmake --build build/kdef --target zefite_kernel zefite_efi -j8` | 0 | PASS (`zefite_kernel.bin` 14,054,816 B SHA-256 `3F4A122F4670775BB3AF1D2C22DEA5EBC92C4ACD0E8D784532706DD993530537`; `BOOTX64.EFI` 692,224 B SHA-256 `AD6B395318532E0389A15DA931470A30CDA8E604F0873FFD79375257ACF0CA4C`; zero warnings in `bootmgr_efi_var.c`) |
| `cmake --build build/kexcl --target zefite_kernel zefite_efi -j8` + `nm` | 0 | PASS (zero `bootmgr_efi` symbols when `ZEFITE_COMPONENT_BOOTMGR=OFF`) |
| Live UEFI Runtime Services `SetVariable` on OVMF / bare metal | N/A | NOT RUN (out of scope until Runtime Services handoff wiring is authorized) |

## Limits

- ASCII labels and paths only (non-ASCII octets `>= 0x80` rejected explicitly with `-EINVAL`).
- `EFI_LOAD_OPTION` emits a `FILE_PATH` media node + `END_ENTIRE` node; hard-drive GUID partition prefix nodes (`HD(...)`) are left for live firmware integration.
- No live firmware variable writes occur.

## Next Step

Push the branch stack (`H19 -> N13 -> AU01 -> CI02 -> NT05 -> R15`) to verify QEMU CI gates, or explicitly authorize an owner-gated phase (`ADR-0138` P1–P4 or `ADR-0137` Stage 2).
