# Open-Source Kernel Research Policy: Learn, Do Not Copy

## Purpose
When Zefite's agents get stuck, they should investigate proven systems—including Linux, BSD kernels, seL4, MINIX 3 and other relevant projects—to understand the engineering problem. Zefite still requires an independently implemented original kernel.

## Allowed research activities
- Read official architecture and subsystem documentation.
- Read standards and hardware/boot specifications.
- Study design papers, talks, bug reports and postmortems.
- Compare high-level architecture, trust boundaries, invariants, trade-offs and failure handling.
- Inspect source code only when necessary to clarify a concept, while keeping notes conceptual rather than reproducing implementation.
- Build a comparison table of approaches and explain why Zefite chooses one.
- Implement a small experiment independently from a written specification and validate it with tests.

## Prohibited for Zefite kernel implementation
- Copying/pasting source code, snippets, algorithms expressed as source, or tests copied from another kernel into Zefite.
- Renaming identifiers, translating languages, reformatting, or mechanically rewriting copied code.
- Porting/adapting a kernel source file or patch into Zefite and describing it as original.
- Asking another AI agent to paraphrase a source file into a functionally equivalent code translation.
- Omitting provenance or license information for third-party material.
- Treating “open source” as “no license obligations.”

## Recommended stuck-workflow
1. **State the problem:** exact failure, expected behavior, logs, environment and acceptance criterion.
2. **Search documentation first:** boot/CPU/architecture manuals, standards and official project documentation.
3. **Compare designs:** write at least two approaches where meaningful, including complexity, security, performance, testability and limitations.
4. **Record conceptual notes:** describe the idea in plain language; do not paste source code into the design note.
5. **Write an independent specification:** inputs, outputs, invariants, error cases, resource limits and tests.
6. **Implement independently:** begin with a small host-side model or test harness when possible.
7. **Test and review:** add positive, negative, boundary and failure-path tests.
8. **Record provenance:** cite the documentation/research that influenced the decision, with access date and license notes where relevant.
9. **Escalate if uncertain:** stop if independence or licensing is unclear; ask for human review instead of copying.

## Research log requirements
Each research note should include:
- Question/problem and current phase ID.
- Exact observed failure and reproduction steps.
- Sources, URLs or document titles, access date, and relevant license information if source repositories were inspected.
- Concepts learned, written in original explanatory language.
- Alternatives considered and trade-offs.
- Zefite-specific independent design decision or open question.
- Test plan and acceptance criterion.
- Explicit statement: “No source code copied or adapted into Zefite.”

## Important distinction
Studying a project's ideas and documentation is different from reusing its implementation. Licenses vary and can impose conditions even when code is publicly available. This policy is intentionally stricter than the minimum a license may allow because the project owner has asked for an independently written kernel. Reuse of non-kernel libraries or tools must be reviewed separately.
