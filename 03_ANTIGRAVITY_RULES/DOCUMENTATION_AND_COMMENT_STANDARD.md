# Documentation and Comment Standard

## Documentation to maintain
Keep only documents that serve a clear engineering purpose:
- `README.md`: what the repository is, current status, and quick links.
- `docs/requirements/`: product constraints and verifiable requirements.
- `docs/architecture/`: architecture overview and stable interface contracts.
- `docs/adr/`: decisions with meaningful alternatives and consequences.
- `docs/plans/`: master roadmap and the currently authorized phase.
- `docs/testing/`: test strategy, supported environments and test instructions.
- `docs/research/`: research notes, sources, licensing observations and design conclusions.
- `docs/phase-reports/`: one report per completed, blocked or failed phase.
- `docs/known-issues.md`: reproducible defects, limitations and workarounds.
- `docs/security/`: threat model, disclosure policy and security-sensitive procedures.

Do not create all folders with empty filler. Add a document when the relevant phase needs it. Keep the plan's source of truth clear.

## Update rules
- Requirement changed: update the requirement source and cross-reference dependent acceptance criteria.
- Architecture or interface changed: create/update an ADR and affected interface documentation.
- Build/test command changed: update the clean-checkout instructions.
- Bug fixed: add a regression test and update known issues if needed.
- Dependency added/removed: record version, purpose, license, provenance and security considerations.
- Phase ended: save a phase report with actual test evidence.
- Feature incomplete: document the limitation; do not label it complete.

## Comment rules
Write a comment only if it explains something non-obvious and important, such as:
- an invariant that must remain true;
- a hardware, CPU, boot ABI or calling-convention requirement;
- a security boundary or permission assumption;
- concurrency, ownership, lifetime or memory-ordering constraints;
- a non-obvious algorithmic choice and why simpler options do not work.

Avoid:
- comments that repeat code;
- comments on every line;
- generic section banners and decorative separators;
- TODO comments without an issue or clear follow-up;
- emojis, emoticons and decorative symbols;
- long comments used instead of clear names, functions or tests.

Before finishing a phase, remove stale or misleading comments and ensure comments still match the implementation.
