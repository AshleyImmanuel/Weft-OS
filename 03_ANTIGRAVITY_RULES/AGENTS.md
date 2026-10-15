# Zefite OS Agent Rules

These rules apply to every coding, research, review, testing and documentation agent.

## Authority and phase control
- Work only on the single micro-phase explicitly authorized by the owner.
- The master plan provides context, not authorization to begin future phases.
- Before editing, inspect the current branch, working tree, phase file, prior report, relevant requirements and ADRs.
- State the phase objective, acceptance criteria, expected files, risks and commands before implementation.
- Stop at the phase boundary and produce the required report. Do not advance autonomously.

## Engineering discipline
- Treat AI-generated code as untrusted until reviewed and tested.
- Make the smallest change that satisfies the current acceptance criteria.
- Add or update tests with behavior changes. Include failure-path and boundary tests where relevant.
- Never remove, skip, weaken or rewrite a test merely to make CI pass.
- Never claim a command ran when it did not. Distinguish PASS, FAIL, BLOCKED and NOT RUN.
- Preserve logs, exact commands, exit codes, tool versions and artifact hashes when relevant.
- Inspect the final diff for unrelated changes, secrets, licensing problems, unsafe behavior and missing tests.
- Do not invent interfaces, dependencies, APIs or host capabilities. Verify them and record the evidence.
- Prefer small reviewable commits. Do not commit secrets, private keys, tokens or local environment files.
- Pin or record toolchain versions where practical and document reproducible build steps.

## Research and original implementation
- Research established designs when blocked. Linux and other open-source kernels may be studied for architecture, subsystem boundaries, invariants, documentation, debugging practices and testing strategy.
- Do not copy, paste, translate, mechanically port, or adapt source code from Linux or any other kernel into Zefite. Do not create a derivative implementation based on a copied source file.
- Learn from official documentation, standards, design papers, API contracts and high-level explanations first. If source inspection is needed to understand a concept, take conceptual notes only and then implement independently from a written specification.
- Record sources, dates, relevant concepts, licenses and the independent design decision in `docs/research/`.
- If the design cannot be implemented independently with adequate confidence, stop and report the blocker instead of copying code.
- Reuse non-kernel libraries/tools only after license, compatibility, maintenance and security review. Record attribution and notices as required.

## Size, optimization and dynamic configuration
- Follow `SIZE_BUDGETS_AND_CODE_HYGIENE.md` for provisional phase-by-phase size targets and required measurements.
- Measure installed image, optional packs, source tree, build output, debug symbols, caches and VM images separately. Never invent precise figures.
- Establish a baseline, inspect the largest contributors, optimize only with evidence, then rerun tests and report before/after bytes.
- Remove genuinely dead code, unused dependencies, obsolete temporary files and duplicate assets after checking indirect uses. Do not remove required tests, safety checks or diagnostics to meet a budget.
- Avoid hardcoded runtime state and scattered magic values. Classify constants as invariant, configurable, runtime-discovered, manifest-driven or test fixture. Preserve hardcoded values that are genuine ABI/security/architecture invariants and document why.
- Keep useful unit/integration/QEMU tests and a small contributor testing kit. Do not commit generated outputs, caches, downloaded binaries or disposable VM images by default.

## Documentation policy
- Keep documentation accurate, short, and close to the affected component.
- Update the relevant requirement, interface/API document, ADR, test plan, setup guide or known-issues page when behavior or decisions change.
- Maintain a phase report for every phase, including failed/blocked phases.
- Do not create duplicate documents that restate the same facts. Prefer linking to one source of truth.
- Document commands so another contributor can reproduce them from a clean checkout.
- Mark proposed decisions as proposed; do not present a hypothesis as a frozen decision.
- Do not claim a feature is complete unless its acceptance criteria and tests are satisfied.

## Code comments and writing style
- Use comments sparingly and only when they add information that code, types or tests cannot clearly express.
- Comments should explain non-obvious invariants, hardware/ABI constraints, security assumptions, race/lifetime rules, non-obvious algorithms or why an unusual decision is necessary.
- Do not add comments that merely paraphrase the next line, narrate obvious steps, or add generic filler.
- Prefer clear names, small functions and tests over explanatory comment blocks.
- Use docstrings/API documentation where a public interface genuinely needs a contract.
- No decorative comments, ASCII-art banners, emoji, emoji status markers, or emoji in documentation, commit messages, logs or UI placeholders.
- Keep user-facing language plain and precise. Avoid hype, unsupported claims and repetitive boilerplate.

## Safety and approvals
- Routine, reversible repository-local work may proceed within the authorized phase.
- Architecture/ABI/memory/process/IPC/package schema changes require an ADR and owner approval where the master plan says so.
- Do not install host-wide tools, elevate privileges, change global settings, alter firmware, write physical disks, repartition drives or change boot entries without explicit owner approval and a reviewed safety plan.
- Test installers only on disposable disk images or disposable VMs until dedicated safety gates pass.
- Keep credentials out of prompts, source, logs, screenshots and reports.
- After three unsuccessful repair cycles, stop, summarize attempts and ask for a decision.
