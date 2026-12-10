# ADR-0003: Private Proprietary Licensing and Anti-Reverse-Engineering Hardening

- Status: SUPERSEDED (Open-source transition to Apache-2.0 on 2026-12-10; see [LICENSE](../../LICENSE) and [NOTICE](../../NOTICE))
- Date: 15 October 2026
- Deciders: Project Owner, Antigravity Engineering Agent
- Relevant phase: Architecture, Security, and Release Distribution

> **Superseded Note**: As of 2026-12-10, Weft OS and the Zefite kernel are open-source software licensed under the **Apache License, Version 2.0** (`LICENSE`). All proprietary confidentiality and anti-reverse-engineering restrictions in this ADR are superseded. Defensive runtime hardening measures (KASLR, stack protection, CFI, and cryptographic binary signing) remain applicable as optional security practices.

## Context and Problem Statement
Weft OS and the Zefite Microkernel represent original, clean-room systems engineering assets. To safeguard commercial viability, proprietary innovations, nad security architectures, the project owner has decided to maintain the operating system, kernel source, and internal documentation as private intellectual property. Furthermore, compiled binaries distributed to end users, appliance builders, and developers must be resilient against static and dynamic reverse engineering (decompilation, disassembly, instrumentation, and tampering).

## Decision Drivers
- **Intellectual Property Protection**: Prevent unauthorized duplication, commercial extraction, and code cloning by third parties or competitors.
- **Tamper Resistance & Anti-Cracking**: Protect kernel integrity, licensing mechanisms, and security policies from binary modification.
- **Static Analysis Mitigation**: Prevent linear decompilation and semantic symbol recovery in tools such as Ghidra, IDA Pro, and Binary Ninja.
- **Dynamic Analysis Mitigation**: Thwart interactive debugging, hypervisor tracing, and single-step analysis in reverse engineering environments.
- **Clean Distribution Boundary**: Provide clean, verified binaries without exposing internal compiler metadata, debug structures, or source line numbers.

## Considered Alternatives
1. **Alternative 1: Open Source (GPL / MIT / Apache 2.0)**:
   - *Drawback*: Eliminates intellectual property exclusivity, permits commercial competitors to take the codebase without restriction, and makes reverse engineering trivial since source is already public.
2. **Alternative 2: Private Source with Standard Unstripped Binaries**:
   - *Drawback*: Standard compilation leaves full symbols, function names, and verbose string tables intact in `.rodata` and ELF/PE headers, allowing decompilers to reconstruct near-source code in minutes.
3. **Alternative 3: Private Proprietary License with Multi-Layered Binary Hardening (Chosen)**:
   - Private, confidential repository status.
   - Comprehensive multi-layer hardening across compilation, linking, packaging, and runtime.

## Decision Outcome
Adopt **Alternative 3**:

### 1. Proprietary Licensing and Distribution Policy
- All source code, build scripts, architecture documents, and test harnesses are private and confidential intellectual property under `LICENSE`.
- Public releases are strictly pre-compiled binaries (e.g., Weft OS ISO/USB installer images, Zefite Kernel standalone binaries).
- Public development kits (KDK) expose only public C-ABI function prototypes and structure definitions; internal implementation details remain private compiled objects.

### 2. Multi-Layer Anti-Reverse-Engineering Architecture

#### Layer 1: Symbol Stripping and Private Symbol Stores
- **Complete Stripping**: All distributed release binaries (`zefite_kernel.bin`, `zefite_kernel.elf`, userland daemons) are stripped of all symbols, line tables, local variable names, and relocations using `strip --strip-all`.
- **Private Symbol Server**: Debug symbols (`.sym` / `.pdb`) are extracted during the CI build and stored securely in a private symbol repository solely for internal crash dump triage. They are never packaged into consumer or developer distributions.

#### Layer 2: Section Scrubbing & Metadata Elimination
- Compiler-generated metadata sections (`.comment`, `.note.GNU-stack`, `.note.gnu.build-id`, and compiler toolchain identification strings) are stripped via linker scripts and `objcopy --remove-section`.
- Prevents automated scanners from fingerprinting compiler version, optimization level, and build host environment.

#### Layer 3: String Table Obfuscation & Error Hiding
- In release configurations, verbose panic strings, internal function names, and security assertion descriptions in `.rodata` are replaced with compact numeric diagnostic codes or obfuscated using compile-time string hashing (e.g., FNV-1a or XOR masks).
- Static string extraction tools (e.g., `strings`) will yield no readable semantic references to kernel internals.

#### Layer 4: Kernel Address Space Layout Randomization (KASLR)
- The kernel bootloader and early initialization subsystem dynamically randomize the virtual base offset of the kernel image and physical memory direct maps on each boot.
- Eliminates fixed memory addresses, preventing static offset calculation, hardcoded ROP gadget chains, and static hooking.

#### Layer 5: Anti-Debugging & Timing Verification
- **Hardware Breakpoint Detection**: Runtime routines periodically inspect x86-64 debug registers (`DR0`, `DR1`, `DR2`, `DR3`, `DR7`) to detect hardware execution and data watchpoints.
- **Cycle Delta Checks**: Timing-sensitive code blocks employ `RDTSC` / `RDTSCP` cycle delta measurements; execution latency spikes caused by interactive debugger single-stepping (GDB/Bochs/QEMU monitor) trigger immediate security defensive actions or kernel termination.
- **Trap Integrity**: Interrupt Descriptor Table (IDT) entries for `INT 1` (Debug Exception) and `INT 3` (Breakpoint) are locked and continuously verified against unauthorized ring 0 hooking.

#### Layer 6: Control Flow Integrity & Stack Hardening
- Compile-time stack protection (`-fstack-protector-strong`) with dynamic per-thread stack canaries.
- Control Flow Integrity (CFI / Intel CET) ensuring indirect branches and calls target valid function landing pads (`ENDBR64`).

#### Layer 7: Cryptographic Binary Signing & Integrity
- All bootable images and driver modules must carry valid cryptographic digital signatures (Ed25519 / SHA-256 Authenticode).
- The boot loader verifies signature validity before executing ring 0 code, preventing binary patching, unauthorized modification, or crackme patching.

---

## Positive Consequences
- Intellectual property remains fully protected under commercial law.
- Significant technical barrier to entry for unauthorized reverse engineers, crackers, and clone creators.
- Clean separation between internal implementation secrets and public KDK interfaces.

## Negative Consequences and Mitigations
- *Debugging production crash dumps*: Without public symbols, customer crash reports must provide register and stack dumps that are decoded offline using the internal private symbol store.
- *Build pipeline overhead*: Packaging requires extra steps for symbol extraction, stripping, and binary verification. Automated scripts (`scripts/package-kernel.ps1`) handle this seamlessly.

---

## Test and Acceptance Plan
1. **Stripping Verification**: Verify with `objdump -t` and `readelf -s` that release binaries contain 0 local function symbols.
2. **Metadata Verification**: Verify that `.comment` and `.note` sections are absent from release binaries.
3. **String Table Verification**: Verify that release binaries contain no internal function names or sensitive pathnames.
4. **Package Audit**: Verify that the release packager produces both a stripped distribution package (`dist/`) and an isolated, unreleased internal symbol artifact (`build/symbols/`).
