# Research Note — Boot Protocol and Toolchain Strategy

- Date: 15 October 2026
- Phase ID: Z04
- Problem/question: Determine the optimal boot protocol, binary format, and toolchain pipeline for an original x86-64 Zefite kernel built on a Windows development host and tested in QEMU.
- Sources consulted:
  - Unified Extensible Firmware Interface (UEFI) Specification v2.10 (UEFI Forum, accessed Oct 2026).
  - Multiboot2 Specification version 2.0 (Free Software Foundation, accessed Oct 2026).
  - AMD64 Architecture Programmer's Manual Volume 2: System Programming (AMD, rev 3.33, accessed Oct 2026).
  - Intel 64 and IA-32 Architectures Software Developer's Manual Volume 3A: System Programming Guide (Intel, June 2026).
  - License/provenance note: Conceptual standards and hardware documentation only. Zero source code inspected or copied.

## Concepts Learned
1. **Firmware Handoff & Environment**:
   - Legacy BIOS enters in 16-bit real mode with archaic segmentation, requiring an elaborate trampoline through 32-bit protected mode into 64-bit long mode with identity-mapped page tables.
   - UEFI firmware initializes modern 64-bit hardware natively, establishes flat 64-bit memory addressing, configures the linear Graphics Output Protocol (GOP) framebuffer, and provides runtime tables (ACPI, SMBIOS) through standard architectural interfaces before `ExitBootServices()`.
2. **Target Binary Formats on Windows**:
   - The native host toolchain (MinGW-W64 GCC and GNU Binutils) natively generates PE/COFF objects and PE32+ executable images (`pei-x86-64`).
   - UEFI applications (including bootloaders and direct-boot kernels) use the exact PE32+ format specified by Microsoft PE/COFF, meaning the host toolchain can produce bootable UEFI artifacts without foreign cross-compilation layers.
3. **Handoff Contract Invariants**:
   - Regardless of bootloader, the kernel entry contract requires:
     1. 64-bit long mode active with paging enabled.
     2. GDT with flat 64-bit code and data descriptors.
     3. A pointer in `RDI` (System V AMD64 ABI convention) or `RCX` (Microsoft x64 convention) to a contiguous, validated `BootInfo` structure containing memory map entries, framebuffer physical base/dimensions/pitch, and ACPI RSDP pointer.

## Comparison of Approaches

| Option | Strengths | Weaknesses | Complexity | Fit for Zefite |
|---|---|---|---|---|
| **Option A: Pure UEFI Boot Application (PE32+)** | Native to modern PCs; direct 64-bit entry; GOP framebuffer; native fit with MinGW host toolchain. | Requires OVMF firmware image in QEMU. | Low-Medium | **High (Recommended)** |
| **Option B: Multiboot2 (GRUB-oriented)** | Traditional OSdev standard; broad historic documentation. | Enters in 32-bit protected mode; requires custom 16/32-to-64 bit trampoline; complex GRUB image generation on Windows host. | High | Medium |
| **Option C: Limine Protocol** | Modern, clean 64-bit entry; higher-half mapping out of the box. | External protocol dependency; requires integrating Limine deploy tool. | Medium | Good alternative |

## Independent Design Recommendation
Adopt **UEFI / PE32+ handoff** as the primary architectural boot path for Zefite OS:
1. Boot protocol utilizes standard UEFI initialization or a minimal UEFI-compliant loader producing a unified, clean `ZefiteBootInfo` structure passed into `kernel_main`.
2. Toolchain leverages the verified host tools: GCC 16.2 (`-ffreestanding -mno-red-zone -fno-stack-protector -fno-pie -m64`), NASM 3.01 (`-f win64`), and CMake/Ninja.
3. QEMU invocation uses standard OVMF firmware (`-bios ovmf.fd` or standard OVMF edk2 image) with headless serial output redirected to stdio for automated smoke tests.

## Test and Acceptance Criteria
1. Minimal assembly bootloader enters long mode cleanly.
2. Kernel receives valid memory map descriptor table and linear framebuffer base.
3. Serial console outputs deterministic character marker (`ZEFITE_OK`).

## Independence Statement
No source code copied or adapted into Zefite.

## Implemented x86-64 firmware handoff, 6 December 2026

The freestanding kernel and its firmware entry share compiled objects. The PE loader supplies relocation and zero-initialization. The entry uses the x64 calling convention and the published boot-services table slots. It preserves runtime and loader-owned pages, respects the firmware's descriptor stride, and retries a stale map key before transferring control. The project owns the type declarations and translation code. The UEFI Forum specifications provide the interface contract under their published documentation terms. [System table](https://uefi.org/specs/UEFI/2.10/04_EFI_System_Table.html) · [Boot services](https://uefi.org/specs/UEFI/2.11/07_Services_Boot_Services.html)

The display handoff reads the current GOP mode while boot services are available. It uses the firmware's pixels-per-scanline value for stride and checks the accessible framebuffer extent before exposing the existing BGR-format boot ABI. The implementation uses the UEFI Forum's published mode and pixel-format definitions. [UEFI 2.10, Graphics Output Protocol](https://uefi.org/specs/UEFI/2.10/12_Protocols_Console_Support.html)

On 10 December 2026, B02 cross-checked the UEFI Loaded Image Protocol's field types and order against the public EDK II protocol declaration (BSD-2-Clause-Patent). Zefite reads the relocated base and byte count while boot services are active. It checks them against RIP-relative linker bounds and passes the two addresses to its own allocator handoff. The raw loader retains its link-time extent. The x64 field offsets are checked at compile time. [UEFI Loaded Image Protocol](https://uefi.org/specs/UEFI/2.10/09_Protocols_EFI_Loaded_Image.html) · [EDK II interface declaration](https://github.com/tianocore/edk2/blob/master/MdePkg/Include/Protocol/LoadedImage.h)

On 10 December 2026, B03 checked the loader-code and loader-data memory types in the EDK II public enumeration (BSD-2-Clause-Patent). Zefite checks the raw descriptors for continuous coverage of its EFI application image before translating them into its boot ABI. Translation combines several firmware types into a single reserved type and loses the distinction needed for this check. [UEFI memory allocation services](https://uefi.org/specs/UEFI/2.10/07_Services_Boot_Services.html) · [EDK II memory types](https://github.com/tianocore/edk2/blob/master/MdePkg/Include/Uefi/UefiMultiPhase.h)
