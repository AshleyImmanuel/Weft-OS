# ADR-0002: Standalone Kernel Distribution ("Zefite Core") and Kernel Development Kit

- Status: ACCEPTED
- Date: 15 October 2026
- Deciders: Project Owner, Antigravity Engineering Agent
- Relevant phase: Architecture & Release Packaging

## Context and Problem Statement
Weft OS is the complete operating system featuring a graphical desktop environment, compositor, settings manager, and optional capability packs (Cybersecurity, AI Platform). The core engine powering Weft OS is the freestanding microkernel named **Zefite**. Developers, academic researchers, and system appliance builders require the ability to consume, boot, and develop on the freestanding Zefite kernel independently, without installing or distributing the full Weft desktop operating system.

## Decision Drivers
- **Microkernel / Modular Architecture**: Kernel core remains strictly freestanding with zero coupling to higher-level desktop packages.
- **Developer Sovereignty**: Third parties should be able to build custom userland environments, appliances, or alternative desktops on top of the standalone Zefite kernel.
- **Clean Distribution**: Kernel binary, public ABI headers, linker script, and boot specifications must be bundleable into a self-contained release artifact with cryptographic checksums.
- **Zero Bloat**: Standalone kernel package must maintain an ultra-compact footprint (tens of kilobytes for the binary, sub-megabyte total including full headers).

## Considered Alternatives
1. **Alternative 1: Monolithic OS Release Only**:
   - Only release full ISO images containing the kernel, desktop shell, compositor, and system daemons.
   - *Drawback*: Forces downstream developers and embedded/server users to download unwanted desktop packages and prevents independent kernel reuse.
2. **Alternative 2: Source-Tree-Only Distribution**:
   - Require users to check out the entire Zefite git monorepo and compile manually.
   - *Drawback*: Inconvenient for developers wanting binary releases, pre-verified boot payloads, and versioned headers for building external userland software.
3. **Alternative 3: Decoupled Standalone Kernel Release ("Zefite Core") + KDK (Chosen)**:
   - Provide an automated build and release packaging target (`scripts/package-kernel.ps1`) that bundles:
     - Bootable kernel binaries (`zefite_kernel.bin`, `zefite_kernel.exe`/ELF)
     - Kernel Development Kit (KDK) headers (`include/zefite/`) exposing public ABI, syscall constants, capability tokens, and boot contract
     - Linker script (`linker.ld`)
     - Boot protocol specifications and architecture documentation
     - SHA-256 checksum manifest

## Decision Outcome
Adopt **Alternative 3**:
1. **Distribution Artifact**: Packaged as `dist/zefite-kernel-<version>-x86_64.zip` (and `.tar.gz`).
2. **Packaging Pipeline**: Implemented via `scripts/package-kernel.ps1` with automated clean build, test verification, artifact assembly, and checksum generation.
3. **Public ABI Surface**: All public kernel interfaces are consolidated under `kernel/include/zefite/` and exported in the KDK package. Internal kernel implementation details remain private to kernel build objects.
4. **Independent Versioning**: Kernel releases follow semantic versioning independent of user-space desktop releases.

### Positive Consequences
- Developers can use Zefite kernel as an independent, modern 64-bit microkernel for custom systems.
- Packaging size remains strictly within size budget hygiene standards.
- Clear boundary established between public kernel ABI and private implementation details.

### Negative Consequences or Trade-Offs
- Requires ongoing maintenance of public ABI backward-compatibility for external consumers.
- Build system must maintain clean export rules so internal private headers are not leaked into public KDK.

## Test and Acceptance Plan
1. `scripts/package-kernel.ps1` compiles kernel from clean checkout, verifies all unit tests pass, and packages binaries and headers into `dist/`.
2. Package archive contents verified for completeness: kernel binary, symbols, `include/zefite/`, `linker.ld`, and `SHA256SUMS.txt`.
3. Verify that the standalone package contains zero host-specific temporary artifacts or third-party binary bloat.
