# Weft OS (Kernel: Zefite) — Micro-Phase Roadmap Overview

This document summarizes the 11 staged phase groups governing Weft OS and Zefite kernel development. Antigravity agents may only execute the single phase explicitly authorized by the project owner.

## Phase Groups Summary

| Group | Phase Range | Title / Purpose | Installed Target | Status |
|---|---|---|---|---|
| **Phase 0** | Z00–Z08 | Bootstrap, Inventory, ADR, Build System, QEMU Smoke Test | <= 256 MiB | Integrated |
| **Phase K** | K01–K15 | Kernel Baseline (PMM, VMM, Threads, Scheduler, Interrupts) | <= 512 MiB | Integrated |
| **Phase P** | P01–P12 | Processes, Isolation, Syscall ABI, Capability IPC | <= 512 MiB | Integrated |
| **Phase S** | S01–S14 | Storage, Block Cache, Filesystem Drivers, VFS | <= 1 GiB | Integrated |
| **Phase N** | N01–N12 | Networking Stack, Sockets, Core Services | <= 1.5 GiB | Integrated |
| **Phase G** | G01–G16 | Framebuffer, Compositor, Input Pipeline, Desktop Shell | <= 4 GiB | Integrated |
| **Phase A** | A01–A15 | Native Application Contract, Capability Sandbox, Package Manager | <= 5 GiB | Integrated |
| **Phase U** | U01–U14 | General Purpose Usability, Account/Settings UI, Clean Footprint | <= 30 GB (Target <= 10 GiB) | Integrated |
| **Phase I** | I01–I12 | Optional AI Platform (Broker, Permission Engine, Adapters) | Separately measured (Target <= 2 GiB) | Integrated |
| **Phase H** | H01–H12 | USB Live Boot, Hardware Matrix, Non-Destructive Media | Fits measured GP budget | Implemented and Integrated (Host-Verified; QEMU/Physical Pending) |
| **Phase R** | R01–R14 | Dual-Boot Installer, Partition Simulator, Release Candidate | Standard install <= 30 GB | Implemented and Integrated (Host-Verified; QEMU/Physical Pending) |

## Universal Advancement Rule
1. State objective, acceptance criteria, risks, and commands before touching code.
2. Implement smallest testable unit and record evidence.
3. Stop at the phase boundary and produce the formal phase report.
4. Advance to the next phase only upon explicit owner authorization.
