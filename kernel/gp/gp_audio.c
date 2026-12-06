#include "zefite/gp/gp_audio.h"
#include "zefite/kstring.h"

int gp_audio_init(gp_audio_ctx_t *ctx) {
    if (!ctx) {
        return -EINVAL;
    }
    kmemset(ctx, 0, sizeof(*ctx));
    spinlock_init(&ctx->lock);
    ctx->initialized = true;
    ctx->device_present = false;
    ctx->active_backend = GP_AUDIO_BACKEND_NONE;
    ctx->sample_rate_hz = GP_AUDIO_SAMPLE_RATE_HZ;
    ctx->channels = GP_AUDIO_CHANNELS;
    ctx->volume_pct = 80U;
    ctx->muted = false;
    /* Keep explicit Stage H hardware vs virtual support matrix */
    ctx->matrix.virt_pcm_supported = true;
    ctx->matrix.ac97_supported = false;
    ctx->matrix.intel_hda_supported = false;
    ctx->matrix.virtio_snd_supported = false;
    kstrlcpy(ctx->status_message, "No supported audio device attached", sizeof(ctx->status_message));
    return 0;
}

int gp_audio_attach_virtual_pcm(gp_audio_ctx_t *ctx) {
    if (!ctx || !ctx->initialized) {
        return -EINVAL;
    }
    uint64_t flags = spinlock_irqsave(&ctx->lock);
    ctx->device_present = true;
    ctx->active_backend = GP_AUDIO_BACKEND_VIRT_PCM;
    kstrlcpy(ctx->status_message, "Virtual PCM audio sink ready (48kHz stereo)", sizeof(ctx->status_message));
    spinlock_irqrestore(&ctx->lock, flags);
    return 0;
}

int gp_audio_detach_device(gp_audio_ctx_t *ctx) {
    if (!ctx || !ctx->initialized) {
        return -EINVAL;
    }
    uint64_t flags = spinlock_irqsave(&ctx->lock);
    ctx->device_present = false;
    ctx->active_backend = GP_AUDIO_BACKEND_NONE;
    kstrlcpy(ctx->status_message, "Audio device absent", sizeof(ctx->status_message));
    spinlock_irqrestore(&ctx->lock, flags);
    return 0;
}

int gp_audio_set_volume(gp_audio_ctx_t *ctx, uint8_t volume_pct, bool muted) {
    if (!ctx || !ctx->initialized || volume_pct > 100U) {
        return -EINVAL;
    }
    uint64_t flags = spinlock_irqsave(&ctx->lock);
    if (!ctx->device_present) {
        kstrlcpy(ctx->status_message, "Cannot adjust volume: no audio device present", sizeof(ctx->status_message));
        spinlock_irqrestore(&ctx->lock, flags);
        return -ENODEV;
    }
    ctx->volume_pct = volume_pct;
    ctx->muted = muted;
    spinlock_irqrestore(&ctx->lock, flags);
    return 0;
}

int gp_audio_play_pcm_s16(gp_audio_ctx_t *ctx,
                          uint32_t sample_rate_hz,
                          uint16_t channels,
                          const int16_t *samples,
                          size_t frame_count) {
    if (!ctx || !ctx->initialized || !samples || frame_count == 0) {
        return -EINVAL;
    }
    uint64_t flags = spinlock_irqsave(&ctx->lock);
    if (!ctx->device_present || ctx->active_backend != GP_AUDIO_BACKEND_VIRT_PCM) {
        kstrlcpy(ctx->status_message, "Playback failed: audio device absent", sizeof(ctx->status_message));
        spinlock_irqrestore(&ctx->lock, flags);
        return -ENODEV;
    }
    if (sample_rate_hz != ctx->sample_rate_hz || channels != ctx->channels) {
        kstrlcpy(ctx->status_message, "Unsupported PCM format (expected 48kHz 2ch)", sizeof(ctx->status_message));
        spinlock_irqrestore(&ctx->lock, flags);
        return -EINVAL;
    }

    size_t total_samples = frame_count * channels;
    for (size_t i = 0; i < total_samples; i++) {
        int32_t scaled = ctx->muted ? 0 : (((int32_t)samples[i] * (int32_t)ctx->volume_pct) / 100);
        if (scaled > 32767) scaled = 32767;
        if (scaled < -32768) scaled = -32768;
        int16_t val = (int16_t)scaled;
        ctx->monitor_ring[ctx->ring_write_idx % GP_AUDIO_RING_SAMPLES] = val;
        ctx->ring_write_idx++;
        int16_t abs_v = (val < 0) ? (int16_t)(-val) : val;
        if (abs_v > ctx->last_peak_sample) {
            ctx->last_peak_sample = abs_v;
        }
    }
    ctx->frames_played += frame_count;
    ksnprintf(ctx->status_message, sizeof(ctx->status_message), "Played %llu frames",
              (unsigned long long)ctx->frames_played);
    spinlock_irqrestore(&ctx->lock, flags);
    return 0;
}
