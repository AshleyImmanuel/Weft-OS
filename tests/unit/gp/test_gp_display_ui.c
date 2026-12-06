#include "gp_test_harness.h"

int main(void) {
    printf("[test_gp_display_ui] Running U04 display & input settings tests...\n");
    gp_test_init_kernel_env();

    gp_display_ui_t ui;
    assert(gp_display_ui_init(&ui) == 0);
    assert(gp_display_ui_set_mode(&ui, 1280, 720) == 0);
    assert(gp_display_ui_set_scale(&ui, 125) == 0);
    assert(gp_display_ui_set_input(&ui, 7, 30) == 0);

    /* Unsupported controls must reject honestly rather than faking */
    assert(gp_display_ui_probe_feature(&ui, GP_DISP_FEAT_HDR, true) == -EOPNOTSUPP);
    assert(gp_display_ui_probe_feature(&ui, GP_DISP_FEAT_MULTI_GPU, true) == -EOPNOTSUPP);
    assert(gp_display_ui_set_mode(&ui, 9999, 9999) == -EINVAL);
    assert(gp_display_ui_set_scale(&ui, 133) == -EINVAL);
    assert(gp_display_ui_set_input(&ui, 50, 30) == -EINVAL);

    /* Apply to settings & compositor */
    settings_app_t settings;
    surface_t surf;
    damage_region_t dmg;
    input_pipeline_t inp;
    compositor_t comp;
    assert(settings_init(&settings) == 0);
    assert(surface_create(&surf, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);
    damage_region_init(&dmg);
    assert(input_pipeline_init(&inp, 800, 600) == 0);
    assert(compositor_init(&comp, &surf, &dmg, &inp) == 0);

    ui.theme = THEME_PRESET_HIGH_CONTRAST;
    ui.high_contrast = true;
    ui.large_text = true;
    assert(gp_display_ui_apply(&ui, &settings, &comp) == 0);
    assert(settings.a11y.high_contrast == true);
    assert(comp.theme.border_width == 4);

    /* Persist & restore across simulated reboot; reject corruption */
    char blob[128];
    size_t blen = 0;
    assert(gp_display_ui_serialize(&ui, blob, sizeof(blob), &blen) == 0);

    gp_display_ui_t restored;
    assert(gp_display_ui_restore(&restored, blob, blen) == 0);
    assert(restored.width == 1280 && restored.height == 720);
    assert(restored.scale_pct == 125 && restored.mouse_accel == 7 && restored.high_contrast == true);
    assert(gp_display_ui_restore(&restored, "CORRUPT", 7) == -EBADMSG);

    compositor_destroy(&comp);
    surface_destroy(&surf);
    printf("[test_gp_display_ui] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
