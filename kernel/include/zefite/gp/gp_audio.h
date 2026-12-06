#ifndef ZEFITE_GP_AUDIO_H
#define ZEFITE_GP_AUDIO_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"

#define GP_AUDIO_SAMPLE_RATE_HZ  48000U /* INVARIANT: Stage H fixed PCM baseline */
#define GP_AUDIO_CHANNELS        2U
#define GP_AUDIO_RING_SAMPLES    256U

typedef enum gp_audio_backend {
    GP_AUDIO_BACKEND_NONE = 0,
    GP_AUDIO_BACKEND_VIRT_PCM,
    GP_AUDIO_BACKEND_AC97_DEFERRED,
    GP_AUDIO_BACKEND_HDA_DEFERRED,
    GP_AUDIO_BACKEND_VIRTIO_SND_DEFERRED
} gp_audio_backend_t;

typedef struct gp_audio_support_matrix {
    bool virt_pcm_supported;
    bool ac97_supported;
    bool intel_hda_supported;
    bool virtio_snd_supported;
} gp_audio_support_matrix_t;

typedef struct gp_audio_ctx {
    spinlock_t lock;
    bool initialized;
    bool device_present;
    gp_audio_backend_t active_backend;
    uint32_t sample_rate_hz;
    uint16_t channels;
    uint8_t volume_pct;
    bool muted;
    int16_t monitor_ring[GP_AUDIO_RING_SAMPLES];
    uint32_t ring_write_idx;
    uint64_t frames_played;
    int16_t last_peak_sample;
    gp_audio_support_matrix_t matrix;
    char status_message[96];
} gp_audio_ctx_t;

int gp_audio_init(gp_audio_ctx_t *ctx);
int gp_audio_attach_virtual_pcm(gp_audio_ctx_t *ctx);
int gp_audio_detach_device(gp_audio_ctx_t *ctx);
int gp_audio_set_volume(gp_audio_ctx_t *ctx, uint8_t volume_pct, bool muted);
int gp_audio_play_pcm_s16(gp_audio_ctx_t *ctx,
                          uint32_t sample_rate_hz,
                          uint16_t channels,
                          const int16_t *samples,
                          size_t frame_count);

#endif /* ZEFITE_GP_AUDIO_H */
