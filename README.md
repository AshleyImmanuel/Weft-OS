# Weft (Kernel: Zefite) — Complete Engineering Workspace

Version 1.0 | 15 October 2026

The specific operating system being developed in this repository is **Weft** (or **Weft OS**), an original general-purpose operating system powered by its own freestanding microkernel named **Zefite**. The Zefite kernel is also maintained and released independently for embedded and system developers.

## Start here
1. Read `00_START_HERE/START_HERE.md`.
2. Read `03_ANTIGRAVITY_RULES/AGENTS.md` and install the rules in the persistent instruction mechanism supported by your installed Google Antigravity version.
3. Put the project in a dedicated Git repository.
4. Authorize **Z00 only**: read-only workspace inventory.
5. Review the report and explicitly authorize Z01 only after Z00 is accepted.

## Pack contents
- Product requirements, technology decisions and mode/capability architecture documents.
- The complete micro-phase master plan, from empty workspace to release acceptance.
- Phase 0 Antigravity starter kit.
- Persistent agent rules, documentation/comment standards, testing and safety gates.
- Research policy for studying existing open-source kernels (including Linux) without copying/adapting their code.
- Templates for phase reports, ADRs, research notes, test plans, and change reviews.
- Provisional phase-by-phase size budgets, optimization rules, hardcoded-value audit, dead-code/dependency cleanup, and contributor test-file policy.
- Suggested initial repository layout and phase authorization prompt.

## Important status distinction
The master plan describes intended work. It is not evidence that code exists, builds, boots or passes tests. Antigravity must report verified results only.

## Product constraints carried into this pack
- Original kernel is mandatory; do not replace it with Linux/BSD or another existing OS kernel.
- Initial target is x86-64 with QEMU first.
- General Purpose mode is the default; optional features are delivered as removable capability packs.
- AI is optional, removable and provider-independent, with permission-checked actions and no silent cloud fallback in local-only mode.
- Clean standard installation target: at most 30 GB, measured using a documented reference installation. Optional packs, models, games and user data are outside that base measurement.
- Progression: VM → bootable USB → dual boot. Real-disk writes and firmware/destructive actions require explicit owner approval and disposable-target testing first.
- The 12-month ambition is an aggressive prototype target, not a guarantee of production-grade quality or universal hardware/app/game compatibility.
- Proprietary & Confidential: All source code, build scripts, architecture documents, and test harnesses are private intellectual property governed by [LICENSE](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/LICENSE). Reverse engineering, decompilation, and unauthorized disclosure are strictly prohibited per [ADR-0003](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0003-PRIVATE-PROPRIETARY-LICENSING-AND-BINARY-HARDENING.md).
