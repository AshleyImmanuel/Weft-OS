# Zefite OS — Phase-by-Phase Storage Budgets and Code Hygiene

Version 1.0 | 15 October 2026

## 1. Purpose and precision rule

These are **provisional engineering budgets**, not claims about measured output. The team must measure actual disk usage after each phase and update the budget using evidence. Do not invent decimal precision or optimize for a number that has not been measured. Report bytes and MiB/GiB consistently; distinguish decimal GB (1 GB = 1,000,000,000 bytes) from binary GiB (1 GiB = 1,073,741,824 bytes).

Every phase report must separately report:
1. **Clean installed footprint** of the bootable OS image, where meaningful.
2. **Optional capability footprint** separately from the General Purpose base.
3. **Repository/source size** excluding generated files.
4. **Build/cache/artifact size** separately.
5. **Disposable VM disk allocation and actual used space** separately.
6. **Largest contributors** by path, using a reproducible measurement command/tool.

Do not add source, compiler outputs, debug symbols, logs, VM images, test fixtures or caches to the installed OS unless they are required at runtime. Do not count a sparse VM disk's maximum virtual capacity as actual used space; report both.

## 2. Provisional cumulative footprint budget by stage

The figures below are **budget ceilings/targets for planning**. They must be validated against a measured reference image. They are not guaranteed achievable values. The 30 GB standard-install ceiling is binding; earlier stage budgets are internal engineering guardrails.

| Stage / phase group | Cumulative clean installed footprint target | Per-stage growth allowance | What may be included |
|---|---:|---:|---|
| Z00–Z05: inventory, specs, research and ADRs | No installed OS yet | Not applicable | Docs/research only; no kernel binary required |
| Z06: build-system skeleton | No installed OS yet | Build artifacts tracked separately | Toolchain metadata and scripts, not a shipped OS |
| Z07–Z08: first boot and CI | <= 256 MiB boot/test image target | <= 256 MiB | Minimal kernel, boot files and test image only |
| K01–K15: kernel baseline | <= 512 MiB | <= 256 MiB additional | Kernel, boot assets, diagnostics; no GUI or general-purpose apps |
| P01–P12: processes, isolation and IPC | <= 512 MiB | <= 128 MiB additional | Minimal execution platform and required test runtime |
| S01–S14: storage/device baseline | <= 1 GiB | <= 512 MiB additional | Filesystem, storage service and minimum required support files |
| N01–N12: networking/core services | <= 1.5 GiB | <= 512 MiB additional | Network stack/services and minimum dependencies |
| G01–G16: graphics and desktop prototype | <= 4 GiB | <= 2.5 GiB additional | Graphics stack, fonts, shell, settings and file manager prototype |
| A01–A15: package/app/update infrastructure | <= 5 GiB | <= 1 GiB additional | Package infrastructure, recovery/update support and test app |
| U01–U14: General Purpose prototype | Target <= 10 GiB; hard ceiling <= 30 GB | <= 5 GiB additional target | Clean default GP experience and included essentials |
| I01–I12: optional AI platform | GP base remains <= 30 GB; AI pack target <= 2 GiB excluding model weights | Separately accounted optional pack | Broker, adapters and required runtime only; model weights/cache excluded and separately measured |
| C01–C12: optional Cybersecurity pack | GP base unchanged; Cybersecurity pack target <= 5 GiB initially | Separately accounted optional pack | Selected tools only; lab images and downloaded datasets excluded and separately measured |
| H01–H12: USB/hardware testing | USB image should fit the measured GP image budget | No unexplained growth | Boot image, drivers/components actually required for target matrix |
| R01–R14: dual boot/release | Standard GP install <= 30 GB | No unexplained growth | Release image and installer components; optional packs separately listed |

### Interpretation
- The early targets are deliberately small because they should not contain a full desktop, broad driver collection, large test data or optional capability packs.
- If a phase exceeds its budget, the agent must report the measured delta and largest contributors, explain why they are required, and propose a smaller alternative. It must not silently delete functionality or tests to hit the number.
- An owner-approved ADR may revise a provisional stage target when evidence justifies it. The **30 GB clean standard General Purpose installed-footprint maximum is not automatically relaxed** by a stage-target exception.
- The optional AI and Cybersecurity targets are planning goals, not binding product promises. Report model weights, lab images, datasets and caches separately.

## 3. Workspace disk budget (host development environment)

The host workspace has a different budget from the installed OS. Initial planning guardrails:
- Source/docs/tests (excluding generated artifacts): aim for <= 500 MiB initially; investigate large assets and accidental binaries.
- One clean build output: aim for <= 1 GiB during early kernel phases; measure actual artifacts and keep debug symbols separately where possible.
- QEMU disk images: use small disposable images for each test; initial boot image target <= 256 MiB. Grow only when storage tests require it.
- Logs: rotate or cap routine logs; preserve failure evidence needed by the phase report.
- Dependency caches/toolchains: outside the source tree where practical; do not commit them.
- Parallel worktrees/build directories: create only when the phase genuinely needs them; record total disk use.
- Never delete the only copy of evidence or user data just to reclaim space. Generated artifacts must be reproducible before removal.

These are host-workspace guardrails, not a promise that all compilers/toolchains fit inside those numbers.

## 4. Optimization policy: measure, then improve

Optimization must be evidence-led and applied to the required decimal/byte-level precision where the measurement supports it. Do not chase arbitrary decimal figures or trade correctness/security for smaller output.

For every phase:
1. Establish a baseline from a clean build/install.
2. Measure total size and identify the largest contributors.
3. Classify each contributor: required runtime, optional runtime, debug/test-only, generated cache, duplicated resource, or unexplained.
4. Remove only genuinely unnecessary content; move optional content into an optional pack where architecturally appropriate.
5. Rebuild and rerun the full relevant test suite.
6. Compare before/after measurements and report bytes saved and any behavior/performance/security impact.
7. Keep a reproducible measurement command or script.

Prefer, when safe and evidence-supported:
- stripping unneeded symbols from release artifacts while retaining separate debug symbols;
- excluding test fixtures, test executables, compilers and build caches from release images;
- deduplicating packaged resources and avoiding duplicate bundled dependencies;
- reducing unnecessary runtime dependencies;
- bounded logs/caches with clear cleanup behavior;
- size profiling and link maps for large binaries;
- release builds with documented compiler flags and reproducible outputs.

Never:
- remove required error handling, security checks, diagnostics, accessibility or recovery just to reduce size;
- use unsafe compiler flags or disable tests without an approved, measured justification;
- report a theoretical size as an observed measurement;
- hide files from the size report or count optional packs as part of the base without explaining the accounting;
- optimize a component before it has correctness tests and a baseline.

## 5. Dynamic behavior and hardcoded-value policy

Avoid hardcoding values that should be configuration, metadata, runtime-discovered state or shared constants. Examples include device IDs, paths, screen dimensions, timeouts, retry counts, package names, supported feature lists, permission scopes, provider names, service endpoints, limits, and UI labels.

Required approach:
- Use typed configuration, a central constant where a value is truly invariant, or runtime discovery through a documented interface.
- Validate configuration and use safe defaults only when the default is well-defined.
- Make limits explicit and configurable where changing them is a supported user/admin operation.
- Use manifests or registries for capabilities/providers/features rather than scattering lists through the code.
- Query actual device/service state rather than showing hardcoded UI status.
- Keep build-time constants for genuine architecture/ABI invariants, protocol constants, compile-time memory layout and security-critical bounds where appropriate; explain them in documentation/tests.
- Do not turn every constant into a configuration knob. Dynamic behavior must not undermine safety, determinism, ABI stability or test reproducibility.
- Tests should inject configuration, mock devices/services and use fixtures to cover multiple cases.

A review must identify hardcoded values and classify each as:
- `INVARIANT` — correct to remain constant, with rationale;
- `CONFIG` — should be configurable;
- `DISCOVERY` — should be obtained from runtime state;
- `MANIFEST` — belongs in metadata/registry;
- `TEST_FIXTURE` — deliberately fixed test data.

No unexplained `magic numbers`, duplicated configuration or fake dynamic behavior should pass review.

## 6. Dead code and dependency hygiene

At each phase, the agent must:
- remove unused functions, unreachable branches, abandoned prototypes, duplicate helpers and obsolete assets introduced by the current work;
- use compiler/linker warnings, static analysis, symbol/map inspection and dependency reports where available;
- check that public APIs and extension points are intentionally used or documented before removing them;
- identify unused dependencies and remove them only after confirming no runtime/build/test consumer needs them;
- run the complete relevant test suite after cleanup;
- document any intentional placeholder, reserved ABI element or temporarily unused interface in an issue/ADR instead of leaving unexplained dead code.

Do not delete code simply because a search finds no direct call; callbacks, registration tables, linker sections, reflection, generated code and external interfaces can be indirect. Investigate before removal.

## 7. Test and contribution file policy

Keep a clean separation:
- `tests/unit/`: small repeatable tests for algorithms/contracts.
- `tests/integration/`: service and subsystem integration tests.
- `tests/qemu/`: boot/runtime scenarios and expected serial markers.
- `tests/fixtures/`: minimal, named test inputs with provenance and licensing notes.
- `tests/fault-injection/`: bounded failure simulations where supported.
- `contrib/testing/`: concise contributor guide, reproducible test scripts, minimal fixtures and a sample test for new contributors.
- `tools/` or `scripts/`: reusable test/build/measurement tools that are actually needed.
- generated outputs, temporary files, downloaded binaries, VM disk images and caches: outside source control or explicitly ignored.

Retain useful tests and a minimal contributor-friendly testing kit. Remove redundant copies, stale temporary files, ad hoc debug programs, generated outputs and abandoned test fixtures after confirming they are not the only regression coverage. Do not remove a test merely because it is inconvenient or currently failing.

Every retained test/fixture must have a purpose, owner or component association, reproducible invocation and license/provenance note when relevant. Large datasets and VM images should be generated on demand or downloaded through documented, verified steps instead of committed by default.

## 8. Required phase report additions

Every phase report must include:
- Clean installed footprint: actual bytes and display units, or `NOT APPLICABLE`.
- Optional pack footprint, if changed.
- Source/repository size excluding generated artifacts.
- Build output, debug-symbol and cache sizes separately.
- VM image virtual capacity and actual used space separately.
- Largest five paths/files by size.
- Hardcoded-value audit summary by category.
- Dead-code/dependency cleanup summary.
- Test files kept, removed or moved, with rationale.
- Before/after optimization measurements and test results.
- Any budget breach, reason, mitigation and owner decision required.
