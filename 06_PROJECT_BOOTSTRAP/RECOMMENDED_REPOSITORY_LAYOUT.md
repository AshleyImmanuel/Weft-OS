# Recommended Repository Layout

Create directories when needed; do not fill the repository with empty placeholder files.

```text
zefite/
  README.md
  LICENSE
  CONTRIBUTING.md
  SECURITY.md
  .gitignore
  .editorconfig
  docs/
    requirements/
    architecture/
    adr/
    plans/
    testing/
    research/
    phase-reports/
    security/
    known-issues.md
  boot/
  kernel/
  user/
  tools/
  tests/
  scripts/
  .github/
    workflows/
```

The exact source layout is a proposal until Z05 ADR approval. Do not create a custom bootloader merely because a `boot/` directory exists. Do not add source files before the current phase authorizes them.
