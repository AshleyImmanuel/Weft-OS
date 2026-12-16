# CI01 — Live USB E2E trigger coverage for image-feeding sources

The Live USB Reproducibility & E2E workflow is the only CI job that boots the
assembled image under OVMF and runs the guest E2E suite. Its push path filter
listed five kernel subtrees (`kernel/live/**`, `kernel/hw/**`,
`kernel/installer/**`, `kernel/bootmgr/**`, `kernel/arch/x86_64/**`) while the
kernel image is compiled from eighteen (`apps`, `arch`, `bootmgr`, `core`,
`drivers`, `fs`, `gp`, `hw`, `include`, `installer`, `lib`, `live`, `mm`,
`net`, `policy`, `sched`, `syscall`, `video`, all wired in the root
`CMakeLists.txt`). Any change to the other thirteen trees — or to the root
build definition that carries kernel compile flags (the BL01 canary flags are a
concrete example) or to `cmake/toolchain-mingw64.cmake` — could alter the
shipped image without ever booting it in CI. The gap was recorded in the IR05
result notes as "noted for the CI owner".

## Change

`.github/workflows/live-usb-and-e2e.yml` push paths replaced with:

- `kernel/**` — every kernel source, header and selftest tree, now and for any
  future subtree (the enumerated filter was rotting exactly the way this gap
  showed);
- `cmake/**` — the cross toolchain and flag modules;
- `CMakeLists.txt` — the root build definition carrying kernel compile flags;
- the retained entries: `tools/mkusb/**`, `scripts/**`, `tests/e2e/**`, and
  the workflow file itself.

Deliberately not added: `tests/unit/**` and `tests/stress/**` (host-only, do
not feed the image), `.github/actions/**` (shared installer used by every
workflow equally).

Over-triggering is accepted by design: a verification gate that runs too often
is safe, one that runs too rarely hides boot regressions. `concurrency:
cancel-in-progress` keeps repeated pushes on the same ref cheap.

## Verification

- YAML parses and the resolved push path list matches the intent
  (`python -c "import yaml; ..."`).
- The push of this commit itself triggered the workflow through the workflow-file
  path entry, exercising the edited definition end to end: Live USB
  Reproducibility & E2E completed successfully on `2dad783` (cross-build,
  deterministic image, SHA-256 parity, OVMF boot, guest E2E suites).
- No kernel or host code changed; the host suite was not re-run locally (no
  behavior change outside CI definition).

## Outcome

All six CI workflows green on `2dad783` (Zefite OS CI, Live USB Reproducibility
& E2E, Sanitizers & Static Analysis, Security Boundaries & Hygiene,
Reproducibility Docs & Policy Gates, CodeQL SAST Analysis), confirmed via
`gh run list`. Future kernel-only pushes now start the boot gate.
