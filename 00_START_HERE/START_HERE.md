# Start Here

## The operating rule
**One authorized micro-phase at a time. Tests and evidence must pass before the next phase is authorized.** A roadmap is not permission to implement the whole roadmap.

## First action
Open the Zefite project workspace in Google Antigravity and send the prompt below. Do not ask it to write kernel code yet.

> You are working on Zefite OS. Read the project rules and the micro-phase master plan. For now, execute Z00 only: read-only workspace inventory. Inspect actual files, Git status and branch, existing specification documents, host OS and architecture, available toolchain/build/debug/emulation tools, and virtualization availability where safely observable. Use harmless read-only commands only. Do not install software, change global settings or PATH, modify files, create kernel code, access credentials, touch disks, or run elevated/destructive commands. Separate verified facts, unknowns, assumptions and recommendations. List conflicts or missing specifications. Return the Z00 report using the required template and stop. Do not start Z01.

## How to advance
1. Review the report and its evidence.
2. Mark each acceptance item PASS, FAIL, BLOCKED or NOT RUN.
3. If a required item fails or is unverified, keep the phase open.
4. When accepted, explicitly authorize the next single phase by ID.
5. Keep the phase report, test evidence and decisions in Git.

## Do not
- Allow Antigravity to batch many phases because it estimates that it can finish faster.
- Accept “it should work” as a test result.
- Let an agent mark unrun tests as passed.
- Let agents weaken/delete tests to get a green result.
- Let agents copy or adapt existing kernel code into Zefite.
- Let agents use emojis in technical documentation, code comments, commit messages or status reports.
- Let agents write to real disks or alter firmware/boot settings without a reviewed plan and explicit approval.
