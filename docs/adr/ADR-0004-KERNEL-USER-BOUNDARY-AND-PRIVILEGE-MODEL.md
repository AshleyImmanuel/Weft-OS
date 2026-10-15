# ADR-0004: Kernel/User Boundary, Hardware Privilege Model, and Fast Syscall Architecture

- Status: ACCEPTED
- Date: 15 October 2026
- Deciders: Project Owner, Antigravity Engineering Agent
- Relevant phase: P01

## Context and Problem Statement

Zefite OS is progressing from the Phase K kernel baseline into Phase P (Processes, User-Mode Isolation, Syscall ABI, and Capability IPC). The kernel must execute unprivileged user processes in Ring 3 while preserving complete kernel integrity in Ring 0.

We must establish the architectural specification for:
1. Hardware privilege levels (Ring 0 supervisor vs Ring 3 user mode).
2. Fast privilege transition mechanism (`SYSCALL`/`SYSRET` instruction pair vs legacy `INT 0x80`/`SYSENTER`).
3. Hardware Task State Segment (TSS64) and stack-switching invariants on privilege elevation.
4. GDT descriptor ordering required by x86-64 long mode hardware for `SYSRET`.
5. Canonical 48-bit virtual address space partition and boundary validation invariants.
6. Register sanitation rules on kernel-to-user return to eliminate information disclosure.

## Decision Drivers

- **Security & Fault Isolation**: Ring 3 must have zero direct access to kernel memory, I/O ports, or control registers (`CR0`, `CR3`, `CR4`, MSRs).
- **Architectural Determinism**: Adhere strictly to the official AMD64 and Intel 64 architecture specifications for long mode segmentation and system calls.
- **Performance**: Minimize privilege crossing latency. Avoid slow software interrupt gates (`INT n`) on fast paths.
- **Zero Information Leakage**: Prevent kernel heap, stack, or code pointers from lingering in CPU registers across ring transitions.
- **Clean-Room Standard**: Original implementation written from specification principles without copying from existing kernels.

## Considered Alternatives

1. **Alternative 1: Software Interrupts (`INT 0x80`)**:
   - Historical standard in legacy x86 operating systems.
   - *Drawback*: Requires multiple memory bus cycles to consult the IDT gate descriptor, perform privilege checks, push 5 quadwords (`SS`, `RSP`, `RFLAGS`, `CS`, `RIP`), and return via `IRETQ`. Extremely high cycle overhead (~150+ cycles on modern CPUs).
2. **Alternative 2: `SYSENTER`/`SYSEXIT`**:
   - Intel-introduced fast system call mechanism.
   - *Drawback*: Historically asymmetric on x86-64 long mode between AMD and Intel CPUs; deprecated or non-standard in 64-bit mode compared to `SYSCALL`/`SYSRET`.
3. **Alternative 3: `SYSCALL`/`SYSRET` with TSS64 and `IRETQ` fallback (Chosen)**:
   - Universal 64-bit standard across AMD64 and Intel 64.
   - Operates in ~30-40 CPU cycles.
   - Hardware automatically saves `RIP` to `RCX` and `RFLAGS` to `R11`.
   - Hardware masks dangerous flags (e.g., interrupts, direction flag) through `IA32_FMASK`.
   - Interrupts and exceptions occurring while in Ring 3 utilize the hardware TSS64 `RSP0` pointer for safe stack elevation, returning via `IRETQ`.

## Decision Outcome

Adopt **Alternative 3: Hardware `SYSCALL`/`SYSRET` Architecture with TSS64 and Canonical Virtual Address Partitioning**.

### 1. Global Descriptor Table (GDT) Layout for Fast Syscalls
The x86-64 long mode hardware mandates specific descriptor ordering for `SYSRET` execution:
- `STAR[47:32]` loads target `KERNEL_CS` on `SYSCALL`. The hardware automatically sets `KERNEL_SS = KERNEL_CS + 8`.
- `STAR[63:48]` specifies the base selector `B` for `SYSRET`. For 64-bit `SYSRETQ` (`REX.W SYSRET`):
  - User SS is loaded from `(B + 8) | 3`.
  - User CS is loaded from `(B + 16) | 3`.

Therefore, the GDT table is structured as follows:
| Index | Selector | Description | DPL | Attributes |
|---|---|---|---|---|
| 0 | `0x00` | Null Descriptor | 0 | Unused |
| 1 | `0x08` | Kernel 64-bit Code Segment (`KERNEL_CS`) | 0 | Executable, Readable, 64-bit Long Mode |
| 2 | `0x10` | Kernel 64-bit Data Segment (`KERNEL_DS`) | 0 | Writable, Expand-Down=0 |
| 3 | `0x18` | User 32-bit Code Segment / Compat Base (`USER_CS32`) | 3 | DPL 3 Compatibility Stub |
| 4 | `0x20` | User 64-bit Data Segment (`USER_DS`) | 3 | DPL 3 Writable Data (RPL 3: `0x23`) |
| 5 | `0x28` | User 64-bit Code Segment (`USER_CS64`) | 3 | DPL 3 64-bit Long Mode Code (RPL 3: `0x2B`) |
| 6 & 7 | `0x30` | 64-bit Task State Segment (`TSS_SELECTOR`) | 0 | 16-byte System Segment (Type 0x9: Available 64-bit TSS) |

### 2. Task State Segment (TSS64)
- A 104-byte TSS structure is allocated per core.
- `RSP0` holds the kernel stack pointer assigned to the active thread. When an interrupt, exception, or page fault occurs while CPL=3, the CPU automatically switches `RSP` to `RSP0` before pushing the user interrupt frame.
- `IOPB` (I/O Permission Bitmap) offset is initialized to `sizeof(struct tss64)` or greater, ensuring Ring 3 user tasks cannot execute `IN`, `OUT`, `CLI`, or `STI` instructions.
- The TSS is loaded into the CPU Task Register using the `LTR` instruction during initialization.

### 3. Model-Specific Registers (MSRs) Configuration
On kernel boot, `boundary_init()` programs the following MSRs:
- `MSR_IA32_EFER` (`0xC0000080`): Bit 0 (`SCE` - System Call Extensions) is enabled.
- `MSR_IA32_STAR` (`0xC0000081`): Bits [47:32] set to `0x08` (`KERNEL_CS`); Bits [63:48] set to `0x18` (`USER_CS32`).
- `MSR_IA32_LSTAR` (`0xC0000082`): Target 64-bit address of the kernel syscall assembly entry point.
- `MSR_IA32_FMASK` (`0xC0000084`): Mask of RFLAGS cleared on entry: `IF` (0x200), `DF` (0x400), `TF` (0x100), `IOPL` (0x3000), `NT` (0x4000), `AC` (0x40000).

### 4. Canonical 48-bit Virtual Address Partition
The virtual address space is strictly divided into two 128 TiB canonical halves separated by an unaddressable non-canonical gap:
- **User Address Space**: `0x0000_0000_0000_0000` to `0x0000_7FFF_FFFF_FFFF` (PML4 slots 0..255).
  - The first 4 KiB page (`0x0` to `0xFFF`) is permanently unmapped as a null-pointer guard.
  - Valid user range: `0x0000_0000_0000_1000` through `0x0000_7FFF_FFFF_FFFF`.
- **Non-Canonical Hole**: `0x0000_8000_0000_0000` to `0xFFFF_7FFF_FFFF_FFFF` (Hardware GP fault if dereferenced).
- **Kernel Address Space**: `0xFFFF_8000_0000_0000` to `0xFFFF_FFFF_FFFF_FFFF` (PML4 slots 256..511).
  - Kernel direct physical map base: `0xFFFF_8000_0000_0000`.

### 5. Boundary Invariants and Sanitation Rules
1. **User Buffer Validation**: Every pointer and memory buffer passed into the kernel from user space must be validated by `boundary_is_user_range(ptr, size)`. Any buffer crossing into the canonical gap or kernel space, or suffering 64-bit integer wrap-around, is rejected immediately with `-EFAULT`.
2. **Register Scrubbing**: When returning to user space via `SYSRET` or `IRETQ`, general-purpose registers (`RBX`, `RCX`, `RDX`, `RSI`, `RDI`, `RBP`, `R8`–`R15`) not holding explicit return values must be cleared to zero to prevent leaking kernel addresses or stack data.
3. **Supervisor Execution Prevention**: The kernel shall enable `CR4.SMEP` (Supervisor Mode Execution Prevention) to ensure kernel mode cannot execute code residing in user pages, and `CR4.SMAP` (Supervisor Mode Access Prevention) to prevent accidental direct user dereferences.

## Test and Acceptance Plan

1. **Unit Test Target (`unit_tests_boundary`)**:
   - Verify `sizeof(struct tss64) == 104`.
   - Verify offsets of `rsp0`, `ist1`, and `iopb_offset`.
   - Verify 16-byte TSS descriptor bitfield packing in GDT.
   - Verify `BOUNDARY_BUILD_STAR` macro arithmetic and selector offsets.
   - Verify canonical user address validation, boundary rejection, non-canonical gap rejection, and wrap-around detection.
   - Verify register sanitation bitmasks.
2. **Integration Verification**:
   - Kernel compiles with zero warnings.
   - CTest passes all test suites.
   - Phase report generated.
