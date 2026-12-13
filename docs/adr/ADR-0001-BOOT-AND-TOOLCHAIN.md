# ADR-0001: Boot Protocol, Binary Format, and Toolchain Pipeline

- Status: ACCEPTED
- Date: 15 October 2026
- Deciders: Project Owner, Antigravity Engineering Agent
- Relevant phase: Z05

## Context and Problem Statement
Zefite OS requires an original kernel implementation targeting x86-64 PC architecture. The development host is a Windows 11 machine equipped with native MinGW-W64 GCC (16.2), NASM (3.01), GDB (17.2), and CMake/Ninja. We must establish a deterministic boot protocol, executable binary format, and build pipeline that boots in QEMU without requiring external cross-compiler installations or copying third-party code.

## Decision Drivers
- **Originality Invariant**: Kernel code must be clean-room and completely original.
- **Toolchain Determinism**: Must build cleanly on the verified host toolchain with zero unnecessary external runtime packages.
- **Modern Hardware Standard**: Favor modern 64-bit UEFI firmware over legacy 16-bit BIOS MBR code.
- **Diagnostic Visibility**: Must provide early serial console output (COM1 port `0x3F8`) for headless automated testing.

## Considered Alternatives
1. **Alternative 1: Multiboot2 with GRUB**:
   - Traditional standard; drops CPU into 32-bit protected mode.
   - *Drawback*: Requires an elaborate 32-to-64 bit assembly trampoline and complex GRUB ISO authoring tools on Windows.
2. **Alternative 2: Custom Legacy BIOS MBR Bootloader**:
   - Custom 16-bit real mode stage 1 and stage 2 loaders.
   - *Drawback*: Massive architectural effort spent on obsolete 16-bit BIOS quirks that does not contribute to modern 64-bit kernel development.
3. **Alternative 3: UEFI PE32+ Boot Handoff (Chosen)**:
   - Kernel entry adheres to standard 64-bit calling conventions with a direct `ZefiteBootInfo` handoff containing the memory map and linear framebuffer.
   - Leverages MinGW GCC's native PE/COFF generation and standard UEFI specification interfaces.

## Decision Outcome
Adopt **Alternative 3 (UEFI PE32+ Boot Handoff)** with a dual flat-binary fallback path:
1. **Compilation Flags**: GCC compiles freestanding C with `-ffreestanding -mgeneral-regs-only -mno-red-zone -fno-stack-protector -fno-pie -m64 -O2 -fno-asynchronous-unwind-tables -fno-exceptions`. Compiling kernel C with `-mgeneral-regs-only` ensures interrupt and exception stubs only need to save/restore the 15 general-purpose registers (`struct interrupt_frame`, 176 bytes); explicit extended-state save/restore (`FXSAVE`/`XSAVE`) belongs to the user-space Ring 3 context-switch boundary.
2. **Assembly**: NASM assembles 64-bit startup and interrupt routines with `-f win64`; `isr_common_stub` and `irq_common_stub` enforce 16-byte pre-call `RSP` alignment (`and rsp, -16`), reserve 32-byte Microsoft x64 shadow space (`sub rsp, 32`), clear Direction Flag (`cld`), and restore the interrupted frame pointer from callee-saved `rbx` (`mov rsp, rbx`).
3. **Linker**: GNU `ld` links with custom linker script `linker.ld` with explicit base mapping (`--image-base 0x100000`).
4. **Early Diagnostics**: Architecture code writes immediate diagnostic ASCII characters to standard x86 serial port COM1 (`0x3F8`) and video memory (`0xb8000`).
5. **Boot Info Protocol**: Kernel entry point receives a pointer to `ZefiteBootInfo` specifying physical memory regions, GOP framebuffer address, dimensions, and ACPI pointers.

### Positive Consequences
- Zero external package dependencies required on host.
- Direct entry into 64-bit long mode; no 16-bit legacy baggage.
- Rapid headless testing in QEMU via redirected serial port (`-serial stdio`).

### Negative Consequences or Trade-Offs
- Running under QEMU requires pointing to an OVMF UEFI firmware image or running with a direct kernel loader.

## Security and Failure Implications
- Memory map validation: Kernel validates memory descriptor bounds before allocating page tables.
- Early fault handler: Unhandled early CPU exceptions emit diagnostic halt codes over COM1 rather than silently rebooting (triple fault).

## Test and Acceptance Plan
1. Phase Z06: CMake/Ninja build system compiles and links the minimal kernel without warnings.
2. Phase Z07: Kernel entry point `_start` sets up stack, executes `kernel_main`, and writes `ZEFITE_OK` to COM1.
3. Phase Z08: Automated smoke test runs QEMU headlessly, captures `ZEFITE_OK` over serial, and enforces a 10-second timeout.

## Rollback or Migration Plan
If UEFI PE32+ handoff encounters firmware compatibility hurdles during early testing, the build pipeline can output flat binary or ELF64 images via `objcopy -O binary` or `objcopy -O elf64-x86-64` and switch to a minimal Multiboot/Limine wrapper without modifying kernel C code.
