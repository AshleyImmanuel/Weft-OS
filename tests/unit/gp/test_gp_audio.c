#include "gp_test_harness.h"

int main(void) {
    printf("[test_gp_audio] Running U05 audio baseline & absence tests...\n");
    gp_test_init_kernel_env();

    gp_audio_ctx_t audio;
    assert(gp_audio_init(&audio) == 0);
    assert(audio.matrix.virt_pcm_supported == true);
    assert(audio.matrix.ac97_supported == false);
    assert(audio.matrix.intel_hda_supported == false);

    int16_t pcm_frames[8] = { 1000, -1000, 2000, -2000, 4000, -4000, 500, -500 };

    /* 1. Device absence path must return -ENODEV cleanly */
    assert(gp_audio_set_volume(&audio, 50, false) == -ENODEV);
    assert(gp_audio_play_pcm_s16(&audio, 48000, 2, pcm_frames, 4) == -ENODEV);

    /* 2. Attach supported virtual PCM sink -> playback & volume scaling succeed */
    assert(gp_audio_attach_virtual_pcm(&audio) == 0);
    assert(gp_audio_set_volume(&audio, 50, false) == 0);
    assert(gp_audio_play_pcm_s16(&audio, 44100, 2, pcm_frames, 4) == -EINVAL);
    assert(gp_audio_play_pcm_s16(&audio, 48000, 2, pcm_frames, 4) == 0);
    assert(audio.frames_played == 4);
    assert(audio.last_peak_sample == 2000); /* 4000 * 50% volume */

    /* 3. Detach restores -ENODEV safely */
    assert(gp_audio_detach_device(&audio) == 0);
    assert(gp_audio_play_pcm_s16(&audio, 48000, 2, pcm_frames, 4) == -ENODEV);

    printf("[test_gp_audio] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
