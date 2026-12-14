#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/kernel.h"

void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

static uint8_t g_phys[512 * 4096] __attribute__((aligned(4096)));
static uint8_t g_bm[512 / 8];
static uint8_t g_heap[8 * 1024 * 1024];

int main(void) {
    printf("[test_gp_milestone] Running U14 General Purpose mode freeze & accessibility regression...\n");

    pmm_init(g_bm, 512);
    pmm_set_base_address((uint64_t)g_phys);
    for (int i = 1; i < 512; i++) pmm_free_frame((uint64_t)g_phys + (uint64_t)i * PAGE_SIZE);
    kmalloc_init(g_heap, sizeof(g_heap));
    vmm_init(NULL);
    aspace_init_subsystem();
    timer_init(100);
    thread_init_subsystem();
    process_init_subsystem();
    device_subsystem_init();
    devmgr_init();
    net_subsystem_init();
    identity_init();
    app_registry_init();

    /* Accessibility + Display + Compositor verification */
    surface_t surf;
    damage_region_t dmg;
    input_pipeline_t inp;
    compositor_t comp;
    settings_app_t settings;
    gp_display_ui_t disp;
    assert(surface_create(&surf, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);
    damage_region_init(&dmg);
    assert(input_pipeline_init(&inp, 800, 600) == 0);
    assert(compositor_init(&comp, &surf, &dmg, &inp) == 0);
    assert(settings_init(&settings) == 0);
    assert(gp_display_ui_init(&disp) == 0);

    disp.theme = THEME_PRESET_HIGH_CONTRAST;
    disp.high_contrast = true;
    disp.large_text = true;
    assert(gp_display_ui_apply(&disp, &settings, &comp) == 0);
    assert(settings.a11y.high_contrast == true && settings.a11y.large_text == true);
    assert(comp.theme.border_width == 4);
    for (int tab = 0; tab < SETTINGS_TAB_COUNT; tab++) {
        assert(settings_select_tab(&settings, (settings_tab_t)tab) == 0);
        assert(settings_render(&settings, &surf) == 0);
    }

    /* Mode + Audio + Recovery + Storage integrated freeze check */
    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);
    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    assert(store != NULL);
    assert(pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os) == 0);

    gp_mode_profile_t prof;
    assert(gp_mode_init_default(&prof) == 0);
    assert(gp_mode_verify_clean_install(&prof, store) == 0);

    gp_audio_ctx_t audio;
    assert(gp_audio_init(&audio) == 0);
    int16_t tones[4] = { 100, -100, 200, -200 };
    assert(gp_audio_play_pcm_s16(&audio, 48000, 2, tones, 2) == -ENODEV);
    assert(gp_audio_attach_virtual_pcm(&audio) == 0);
    assert(gp_audio_play_pcm_s16(&audio, 48000, 2, tones, 2) == 0);

    gp_recovery_ui_t rec;
    assert(gp_recovery_ui_init(&rec) == 0);
    assert(gp_recovery_ui_scan(&rec, store) == 0);
    assert(rec.consistency_ok == true);

    compositor_destroy(&comp);
    surface_destroy(&surf);
    free(store);
    printf("[test_gp_milestone] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
