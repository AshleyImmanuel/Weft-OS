# ADR-0065: App Isolation Sandbox and Handle-Backed Capability Broker

- Status: Accepted (Stage A / Phase A10)
- Date: 2026-11-25
- Deciders: Zefite OS Architecture

## Context
Installed applications and optional capability packs declare allowed scopes (`CAP_PERM_*`) and explicit filesystem read/write paths in signed `cap_manifest_t` records (ADR-0057). At runtime, sandboxed applications must not exercise ambient authority over arbitrary filesystem paths, hardware device nodes, network endpoints, IPC endpoints, or raw kernel addresses.

## Decision
Define `app_sandbox.h` / `app_sandbox.c` implementing an explicit-grant, default-deny sandbox broker (`app_sandbox_ctx_t`) backed directly by kernel capability handle tables (`handle_table_t`, `handle_allocate`, `handle_lookup`, `handle_revoke`, `handle_close`):

1. **Manifest-derived initial grants**: Creating a sandbox binds `cap_id`, `allowed_scopes`, `cap_rights_mask`, and populates handle-backed FS grants only for explicit paths listed in `manifest->permissions.fs_read_paths` and `manifest->permissions.fs_write_paths`.
2. **Canonical boundary & traversal defense**: Every path grant and broker request rejects relative paths, `..` traversal components, `//`, backslashes, drive prefixes, tilde/shell expansion markers (`~`, `$`), and control characters. Matching enforces directory component boundaries so granting `/var/lib/app` never permits `/var/lib/app_evil`.
3. **Rights attenuation & immediate revocation**: Explicit grants cannot exceed `manifest->permissions.cap_rights_mask` or absent `CAP_PERM_*` scopes. Stripping rights (`handle_revoke`) or revoking a handle (`handle_close`) takes effect immediately on subsequent broker lookups.
4. **Raw address escape rejection**: Any attempt to broker raw physical/kernel addresses through the sandbox API immediately fails (`-EPERM`) and increments `escape_attempt_count`.

## Current Stage A Limits
- Enforcement operates at the kernel handle-table and broker-gate level for VFS/device/socket descriptors; user-space per-process namespace virtual mounts and seccomp-style syscall-number filters will bind user-mode ELF processes to `app_sandbox_ctx_t` during Stage U hardening.
- Cross-capability hardware/network mode switching requiring reboot isolation remains gated by `manifest->permissions.requires_reboot_for_boundary`.

## Consequences
- Every filesystem, device, network, and IPC broker check is auditable via explicit grant counts, denial counts, and escape-attempt counters.
- Revoked or attenuated handles fail immediately without requiring process restart.
