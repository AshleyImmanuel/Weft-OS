# Size Budgets — Quick Rules

- Read `03_ANTIGRAVITY_RULES/SIZE_BUDGETS_AND_CODE_HYGIENE.md` before implementation.
- The clean standard General Purpose installation has a binding maximum of 30 GB; the provisional target is <= 10 GiB.
- Provisional cumulative installed-image targets: Z07–Z08 256 MiB; kernel 512 MiB; processes/IPC 512 MiB; storage 1 GiB; networking 1.5 GiB; desktop 4 GiB; package/update system 5 GiB; GP prototype target 10 GiB.
- Optional AI target <= 2 GiB excluding model weights; optional Cybersecurity target <= 5 GiB. Measure them separately.
- Measure real bytes. Never invent precision or silently hide files from the accounting.
- Remove genuine dead code, unused dependencies and obsolete temporary files only after checking indirect uses.
- Avoid hardcoded runtime values; classify legitimate constants and use runtime discovery/configuration/manifests where appropriate.
- Keep meaningful contributor tests and minimal fixtures; exclude generated artifacts, caches and disposable VM images from source control by default.
- Use only necessary comments; no comment spam, decorative banners or emojis.
