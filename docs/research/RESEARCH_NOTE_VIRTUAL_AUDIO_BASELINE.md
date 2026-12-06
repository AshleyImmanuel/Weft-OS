# Research Note: Virtual Audio Baseline Options (Phase U05)

- Date: 2026-11-25
- Scope: Stage H (General Purpose Mode) — Phase U05 Audio Baseline
- Implementation Basis: Clean-room Zefite design; zero third-party kernel driver code copied.

## Surveyed Candidates
1. **PCI AC'97 / Intel HDA Hardware Emulation**: High MMIO/DMA descriptor ring complexity and PCI IRQ routing dependencies; fits Stage K (`H01–H12`) hardware matrix expansion.
2. **VirtIO-Sound (`virtio-snd`)**: Clean virtqueue PCM transport, requires PCI virtio-modern transport extensions deferred until hardware stage.
3. **Kernel Virtual PCM Loopback Sink (`VIRT_PCM_SINK`)**: Fixed `48000 Hz / 16-bit stereo` deterministic integer PCM sink + explicit absence state when detached. Directly testable without external audio hardware while keeping the driver abstraction cleanly extensible for `virtio-snd` / HDA in Stage K.

## Decision
Adopt Option 3 (`VIRT_PCM_SINK`) for Stage H baseline, document `AC97`, `Intel HDA`, and `virtio-snd` as explicitly deferred in `gp_audio_support_matrix_t`, and validate both attached playback and detached `-ENODEV` absence paths.
