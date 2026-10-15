# Contributing to Weft OS (Kernel: Zefite)

Welcome to Weft OS. All human contributors and AI agents must follow these engineering and governance rules.

## 1. Single Micro-Phase Authority
- Work only on the single micro-phase explicitly authorized by the project owner.
- A roadmap item or master plan does not constitute authorization to write premature code for future phases.
- State the phase objective, acceptance criteria, expected files, risks, and test commands before implementation.
- Stop at the phase boundary and produce the required phase report. Do not advance autonomously.

## 2. Research Policy & Clean-Room Implementation
- **Zero code copying**: Do not copy, paste, translate, mechanically port, or adapt source code from Linux, BSD, or any other existing operating system kernel.
- Learn from official standards, hardware manuals, architecture papers, and design documentation.
- When researching concepts from open-source systems, take conceptual notes only in `docs/research/` and implement independently from written specifications.
- If an independent implementation cannot be created with full confidence, escalate the blocker to the project owner.

## 3. Engineering Discipline & Verification
- Treat all AI-generated code as untrusted until verified by automated tests and inspection.
- Add or update tests with all behavior changes, including failure-path and boundary condition tests.
- Never weaken, skip, or delete tests to obtain a green result.
- Accurately label all acceptance criteria: `PASS`, `FAIL`, `BLOCKED`, or `NOT RUN`. Never claim a test ran when it did not.
- Maximum of three repair cycles: if an issue is not resolved after 3 cycles, stop, document the root cause, and ask for owner direction.

## 4. Size Budgets & Code Hygiene
- Keep the codebase lean and free of unnecessary dependencies or packages.
- Measure actual byte sizes. Never invent precision.
- Remove dead code, unreachable branches, and obsolete test fixtures after confirming no indirect usage.
- Avoid scattered magic values: classify constants as `INVARIANT`, `CONFIG`, `DISCOVERY`, `MANIFEST`, or `TEST_FIXTURE`.

## 5. Comments & Style Guidelines
- Comments should explain non-obvious invariants, hardware constraints, security assumptions, concurrency rules, or algorithmic rationale.
- Do not add comments that merely narrate self-explanatory code.
- **Strictly no emojis** in code comments, commit messages, documentation, or technical logs.
- Use plain, precise language without marketing hype.
