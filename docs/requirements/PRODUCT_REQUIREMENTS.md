# Weft OS — Consolidated Product Requirements (Kernel: Zefite)

Version 1.0 | 15 October 2026

## 1. Executive Summary and Principles
Weft OS is a private, proprietary, general-purpose operating system built around the original Zefite microkernel, user sovereignty, modular capability packs, a familiar and customizable graphical desktop, optional AI assistance, and an optional hardened Cybersecurity mode. The underlying Zefite kernel is also maintained and released independently for embedded, server, appliance, and system developers.

### Binding Invariants
1. **Original Kernel (Zefite)**: Weft OS is powered by its own original, freestanding kernel called Zefite. It is not a Linux distribution, BSD fork, or derivative of existing OS kernels.
2. **Target Platform**: x86-64 PC, tested in QEMU first.
3. **Isolation-First Architecture**: Privileged core is kept minimal; filesystems, drivers, network stack, and GUI run in user space by default.
4. **Two Modes, One Operating System**: General Purpose is the default. Cybersecurity is an optional installable capability pack, not a separate OS or kernel.
5. **AI is Optional & Governed**: AI is provider-independent, removable, permission-gated, and must never silently fall back to cloud services in local-only mode.
6. **GUI-First with Full Terminal Retention**: Ordinary system tasks must have clear graphical workflows. Terminal, scripting, and shell access remain fully available for developers and power users.
7. **30 GB Storage Ceiling**: Clean standard General Purpose install must be measured and remain <= 30 GB (provisional target <= 10 GiB). Optional capability packs, AI model weights, games, and user files are measured separately.
8. **Staged Safety Progression**: VM (QEMU) -> bootable live USB -> dual-boot installer. Destructive operations on physical disks require explicit owner approval and verified safety gates.
9. **Honest Compatibility**: No false promises of universal Windows application, anti-cheat, DRM, or proprietary driver support. Compatibility is tracked by an evidence-based matrix.
10. **Evidence-Led Invention**: Reuse mature open standards and tools where legally and technically suitable. Invent custom components only to fill a documented gap with measurable acceptance criteria.
11. **Security & Recovery by Design**: Rollback, transaction recovery, accessibility, diagnostics, and permission checks are core architectural requirements, not post-release polish.
12. **Year-One Target**: The 12-month timeline is an aggressive prototype target, not a reason to bypass testing or safety gates.
13. **Standalone Kernel Distribution ("Zefite Core")**: The freestanding kernel with its public header kit (KDK), boot contract, and ABI specifications is independently buildable, testable, and releasable as a standalone package for developers and appliance builders who do not require the full desktop OS.
14. **Private Proprietary Licensing & Binary Hardening (ADR-0003)**: Weft OS and Zefite Kernel source code, build configurations, and internal architectures are private and confidential intellectual property. All distributed production binaries are stripped, obfuscated, and hardened against static decompilation (Ghidra, IDA Pro), dynamic tracing, and unauthorized reverse engineering.

---

## 2. Target Personas
- **Everyday Users**: Require a familiar, stable desktop, web browsing, media playback, accessible graphical settings, and reliable updates.
- **Developers & Students**: Require native compilers, language runtimes, build tools, POSIX-compatible utilities, and scriptable workflows.
- **Cybersecurity Learners**: Require sandboxed training labs, defensive auditing tools, network inspection, and digital forensics capabilities.
- **Privacy-Conscious Users**: Require transparent network routing, local-first computing, explicit permission prompts, and auditable data flows.
- **Power Users**: Require customizable shortcut profiles, tiling/dock flexibility, dotfile configuration, and complete system inspectability.

---

## 3. Product Modes & Capabilities

### 3.1 General Purpose (Default Baseline)
- Included in the standard clean installer.
- Contains the base kernel, user-space service supervisor, graphical compositor, desktop shell, settings manager, package manager, and core utilities.
- Clean installation ceiling <= 30 GB (target <= 10 GiB).

### 3.2 Cybersecurity Mode (Optional Pack)
- Installed or removed directly via Settings -> Modes & Capabilities -> Cybersecurity.
- Does not replace the kernel or repartition the drive.
- Introduces hardened policy profiles, defensive monitoring, network analysis tools, and isolated forensic/learning labs.
- Measured and accounted separately (provisional target <= 5 GiB excluding downloaded training datasets).

### 3.3 AI Capability Platform (Optional Pack)
- Modular service providing typed action brokers and local/cloud model adapters.
- Complete absence of AI must leave 100% of the OS fully functional.
- Zero privileged kernel access: AI agents execute actions through the exact same permission-gated APIs used by the GUI and shell.
- Measured separately from the base OS (provisional runtime target <= 2 GiB excluding model weights).

### 3.4 Standalone Kernel Distribution ("Zefite Core")
- Packaged and released independently for embedded, server, appliance, and third-party OS developers.
- Contains freestanding kernel binary, Kernel Development Kit (KDK) public headers, linker script, and boot specifications.
- Complete absence of desktop environment, graphical compositor, and optional capability packs.
- Measured and verified independently (installed payload <= 500 KiB binary, <= 2 MiB package archive).

---

## 4. Usability and UX Customization Requirements
- **Familiar Defaults**: Default desktop layout adheres to familiar Windows desktop conventions (bottom taskbar, start menu, top-right window controls).
- **Usability Presets**: Users can switch between Windows-familiar, macOS-inspired (top menu bar, dock, top-left window controls, `Cmd`-centric shortcuts), and Ubuntu/GNOME-inspired (workspace overview, `Super`-centric shortcuts) interaction presets.
- **Hardware Keyboard Remapping**: Automatic and manual modifier mapping (`Ctrl`, `Win/Super`, `Alt/Option`, `Cmd`) for standard PC and Apple hardware layouts.
- **Universal Customization**: All shortcuts and layout elements remain individually customizable across all presets.
- **Accessibility**: Screen-reader semantics, high contrast, text scaling, visible focus indicators, and reduced-motion settings built in from the first UI prototype.

---

## 5. Non-Functional Requirements
- **Reliability**: Interrupted updates or capability package installations must roll back to a consistent state.
- **Auditability**: Hardcoded values must be classified (`INVARIANT`, `CONFIG`, `DISCOVERY`, `MANIFEST`, `TEST_FIXTURE`).
- **Cleanliness**: Zero dead code, unused dependencies, or unverified binary bloat.
