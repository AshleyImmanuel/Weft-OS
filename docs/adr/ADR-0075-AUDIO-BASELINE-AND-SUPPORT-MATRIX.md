# ADR-0075: Audio Baseline Support Matrix and Virtual PCM Sink

- Status: Accepted (Stage H / Phase U05)
- Date: 2026-11-25
- Deciders: Zefite OS Architecture

## Context
Zefite OS Stage H requires evaluating and implementing one supported virtual audio path if feasible while keeping hardware/device support explicit and testing both playback and device-absence error paths.

## Decision
Define `gp_audio.h` / `gp_audio.c`:
1. Maintain an explicit support matrix (`gp_audio_support_matrix_t`): `VIRT_PCM_SINK` (`48000 Hz`, `16-bit signed`, `stereo`) supported as Stage H virtual PCM baseline; `AC97_PCI`, `INTEL_HDA`, and `VIRTIO_SND_HW` explicitly marked `DEFERRED_STAGE_K`.
2. When no virtual audio sink is attached, playback and mixer calls fail deterministically with `-ENODEV` and clear diagnostic state (`"No supported audio device present"`).
3. When attached (`gp_audio_attach_virtual_pcm`), bounded PCM playback (`48kHz / 2ch / s16`) applies integer volume scaling without floating point and captures frames in a bounded diagnostic ring.

## Consequences
- Desktop audio controls never claim hardware output when no device is present, and host/CI tests verify both virtual PCM playback and `-ENODEV` absence handling.
