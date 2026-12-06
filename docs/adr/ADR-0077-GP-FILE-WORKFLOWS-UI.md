# ADR-0077: General Purpose File Workflows and Permission Prompts

- Status: Accepted (Stage H / Phase U07)
- Date: 2026-11-25
- Deciders: Zefite OS Architecture

## Context
Everyday desktop file workflows (create, read, write, move/rename, delete, directory listing) must work end-to-end inside the active user's sandboxed profile (`/home/<user>`) integrated with `filemgr_app_t` and explicit permission prompts (`app_sandbox_ctx_t`), while blocking escapes to system directories (`/etc`, `/sbin`, `..`).

## Decision
Define `gp_files_ui.h` / `gp_files_ui.c` (`gp_files_ui_t`):
1. Integrates `filemgr_app_t` entry projections with an isolated profile file workspace and explicit `app_sandbox_ctx_t` path-mediation checks.
2. Enforces permission prompt confirmation (`prompt_confirmed`) before protected delete/overwrite operations and rejects ungranted/traversal paths (`-EPERM` / `-EACCES`).
3. Supports full create, read, update, move/rename, delete, and refresh into `filemgr_app_t`.

## Consequences
- GUI file manager actions execute real bounded operations within user profile boundaries.
