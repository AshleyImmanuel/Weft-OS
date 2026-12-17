# AR01 Stage 1 — Severable kernel-image build components (ADR-0137)

Stage 1 of the ADR-0137 privileged-boundary proposal was approved by the
owner for this phase. Stage 1 is build-system-only: per-subsystem component
switches make the composition of the privileged image explicit and
excludable, with no image change when every component stays ON. Stages 2
(Ring 3 services) and 3 (driver isolation) remain owner-gated proposals.

## Change

- `CMakeLists.txt`: four new options, all default ON —
  `ZEFITE_COMPONENT_INSTALLER`, `ZEFITE_COMPONENT_DESKTOP`,
  `ZEFITE_COMPONENT_BOOTMGR`, `ZEFITE_COMPONENT_NET`. Host test builds pin
  the components ON (`add_compile_definitions` under `ZEFITE_BUILD_TESTS`)
  so guarded behavior in tests matches the default image.
- `kernel/CMakeLists.txt`: after deduplication of the merged image source
  list, component exclusion filters the list (`kernel/installer/`,
  `kernel/bootmgr/`, the desktop UI closure, `kernel/net/`), and the four
  component values are passed as compile definitions to
  `zefite_kernel_objects`. Both `zefite_kernel` and `zefite_efi` consume the
  filtered object set.
- `kernel/kernel_main.c`: the network init function and call site, the
  `virtio_net` poll, the desktop session object/init/poll and their
  includes are guarded with the component macros.
- `kernel/syscall/syscall.c`: the socket syscall handler block, its twelve
  dispatch-table entries, and the `CAP_TYPE_SOCKET` branches of the shared
  read/write handlers are guarded. `kernel/syscall/capability.c`: the
  socket retain/release cases are guarded.
- `.github/workflows/ci.yml`: new steps in the cross-build job that build
  the kernel with installer, desktop and bootmgr excluded, image it, and
  boot it in QEMU with the standard boot + live-root assertions.
- `.github/workflows/sanitizers-and-static-analysis.yml`: the freestanding
  syntax check now passes the four component definitions, keeping the
  audited source view identical to the default image.

The desktop component's exclusion set is the closure of objects unreachable
when the desktop session leaves: 13 video files (session, compositor,
compositor service, shell, settings, notification, lockscreen, winclient,
accessories, clipboard, workspace, multimon, app launch), 6 GP UI files
(display, account, files, launcher, recovery, storage) and
`apps/cap_ui.c`. Installer (5 objects) and bootmgr (4 objects) had no
callers outside their own directories.

## Verification

- PASS: default composition byte-identical. Fresh baseline build at the
  parent commit versus the final tree with all components ON:
  `zefite_kernel.bin` SHA-256 `5e53f18d42b203732697614990b8e0fc83896d0789eb77aeb68d65b98e0d0f24`
  and `BOOTX64.EFI` `132fbb9f06f6400ecd7adf211bdfd366a19c2f1bc5cdf6267c1957ac52019602`
  in both, re-verified after the last source edit (ninja: no work to do).
- PASS: excluded build (installer, desktop, bootmgr OFF) links both images.
  Object inventory 150 to 121 (29 objects removed); `zefite_kernel.bin`
  13,644,480 to 13,448,864 bytes (-195,616); `BOOTX64.EFI` 679,936 to
  515,584 bytes (-164,352).
- PASS: `ZEFITE_COMPONENT_NET=OFF` also links (16 socket symbols guarded in
  the syscall layer and capability retain/release); the component closure
  also removes the `kernel/drivers/net/` devices (netdev, loopback,
  virtio_net) and the `gp_net_ui` settings surface, which nothing else
  references; kernel image drops to 2,214,624 bytes (-84%). The network
  acceptance criteria of the ADR cover only the three non-network
  components; the NET switch is verified linkable, and its QEMU boot is not
  a CI gate at this stage.
- PASS: 145/145 CTest after reconfiguration (the run that surfaced a hang
  was an output-pipe wedge in the local harness, not the suite; the ctest
  log records 145 start entries, zero failure markers, zero nonzero exits,
  and reached end-of-testing).
- NOT RUN locally: QEMU boot of the component-excluded image (no local
  QEMU). The new CI job executes it on push with the standard assertions:
  `[ZEFITE_KERNEL_BOOT_OK]`, boot info validated, live root mounted
  read-only, `/etc/version` readable.
- NOT RUN: Ring 3 / CPL verification of the reduced image; Stage 1 changes
  composition, not privilege placement — every remaining object still runs
  in Ring 0.

## Limits

- The NET exclusion set was corrected during verification: an initial
  per-file regex for the `drivers/net` devices silently failed to match
  their actual `kernel/drivers/net/` path and left 813 KB of unreferenced
  objects in the image; the directory-level filter removed them. The
  corrected set is `/kernel/net/`, `/kernel/drivers/net/` and
  `kernel/gp/gp_net_ui.c`.
- The desktop exclusion set is measured from the current link closure; new
  references into the excluded files from retained code will fail the link
  of an excluded build, which is the intended Stage 1 property (composition
  drift is caught by CI).
- Local builds used the host mingw-w64 gcc 16.2.0; CI cross-builds with the
  same compiler family. Binary sizes above are local-build figures.
- The AR01 finding remains OPEN: the privilege boundary itself (Ring 3
  services, driver isolation, minimal privileged set) is Stages 2-3 and
  requires separate owner authorization per the ADR's stage gates.
