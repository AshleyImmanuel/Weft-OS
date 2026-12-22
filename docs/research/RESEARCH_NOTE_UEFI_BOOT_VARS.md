# Research Note: UEFI Global Boot Variables and `EFI_LOAD_OPTION` Format (R15)

- Date: 2026-12-22
- Phase: R15 (`bootmgr_efi_var` codec and Runtime Services bridge)
- Sources:
  - UEFI Specification 2.10, Section 3.1.3 ("Load Options" — `EFI_LOAD_OPTION`, `LOAD_OPTION_ACTIVE`, `LOAD_OPTION_HIDDEN`, `Boot####`, `BootOrder`)
  - UEFI Specification 2.10, Section 8.2 ("Variable Services" — `GetVariable`, `SetVariable`, attribute flags `NV|BS|RT`)
  - UEFI Specification 2.10, Section 10.3.1 & 10.3.6 ("Generic Device Path Structures" — `MEDIA_DEVICE_PATH` type `0x04`, `MEDIA_FILEPATH_DP` subtype `0x04`, `END_DEVICE_PATH_TYPE` `0x7F`, `END_ENTIRE_DEVICE_PATH_SUBTYPE` `0xFF`)
  - UEFI Global Variable GUID: `8BE4DF61-93CA-11D2-AA0D-00E098032B8C`

## Concepts Used

1. **`EFI_LOAD_OPTION` wire layout (little-endian)**:
   - `uint32_t Attributes` (`0x00000001` = `LOAD_OPTION_ACTIVE`).
   - `uint16_t FilePathListLength` (byte length of the following packed device path list).
   - Null-terminated UTF-16LE `Description` string.
   - `FilePathList`: packed sequence of device path nodes ending with End-of-Hardware-Device-Path node (`type=0x7F, subtype=0xFF, length=0x0004`). For an EFI application path on an ESP, the file path node has `type=0x04, subtype=0x04, length=4 + path_utf16_bytes`, followed by null-terminated UTF-16LE path.
2. **`BootOrder` wire layout**: contiguous array of little-endian `uint16_t` boot option numbers matching `Boot####` (uppercase 4-digit hex).
3. **Variable attributes**: `EFI_VARIABLE_NON_VOLATILE (0x01) | EFI_VARIABLE_BOOTSERVICE_ACCESS (0x02) | EFI_VARIABLE_RUNTIME_ACCESS (0x04) = 0x07`.

## Independent Design Decision for Zefite

Implement an original, freestanding codec (`bootmgr_efi_var.h` / `bootmgr_efi_var.c`) using strictly bounds-checked little-endian encoding/decoding for ASCII labels/paths (rejecting non-ASCII octets `>= 0x80` rather than guessing surrogate/UTF-8 decoding) and an injectable `bootmgr_efi_var_ops_t` interface (`get_variable`, `set_variable`, `delete_variable`). `bootmgr_efi_sync_store` refuses read-only or integrity-failed stores, never overwrites `protected_external` entries, and rolls back newly written `Boot####` slots and `BootOrder` on partial failure. No code copied from EDK2, Linux, or any external firmware/kernel source.
