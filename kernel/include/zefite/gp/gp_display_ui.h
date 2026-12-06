#ifndef ZEFITE_GP_DISPLAY_UI_H
#define ZEFITE_GP_DISPLAY_UI_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/video/settings.h"
#include "zefite/video/compositor.h"

#define GP_DISP_MODE_COUNT 5U

typedef enum gp_disp_feature {
    GP_DISP_FEAT_RESOLUTION = 0,
    GP_DISP_FEAT_SCALE,
    GP_DISP_FEAT_MOUSE_ACCEL,
    GP_DISP_FEAT_KEY_REPEAT,
    GP_DISP_FEAT_HDR,         /* Unsupported on Stage H VM */
    GP_DISP_FEAT_VRR_REFRESH, /* Unsupported on Stage H VM */
    GP_DISP_FEAT_MULTI_GPU,   /* Unsupported on Stage H VM */
    GP_DISP_FEAT_TOUCHSCREEN  /* Unsupported on Stage H VM */
} gp_disp_feature_t;

typedef struct gp_disp_mode {
    uint32_t width;
    uint32_t height;
    const char *label;
} gp_disp_mode_t;

typedef struct gp_display_ui {
    bool initialized;
    uint32_t mode_index;
    uint32_t width;
    uint32_t height;
    uint32_t scale_pct;
    uint32_t mouse_accel;
    uint32_t key_repeat_ms;
    theme_preset_t theme;
    desktop_preset_t preset;
    bool high_contrast;
    bool large_text;
    char status_message[96];
} gp_display_ui_t;

int gp_display_ui_init(gp_display_ui_t *ui);
int gp_display_ui_set_mode(gp_display_ui_t *ui, uint32_t width, uint32_t height);
int gp_display_ui_set_scale(gp_display_ui_t *ui, uint32_t scale_pct);
int gp_display_ui_set_input(gp_display_ui_t *ui, uint32_t mouse_accel, uint32_t key_repeat_ms);
int gp_display_ui_probe_feature(gp_display_ui_t *ui, gp_disp_feature_t feat, bool enable);

int gp_display_ui_apply(const gp_display_ui_t *ui, settings_app_t *settings, compositor_t *comp);
int gp_display_ui_serialize(const gp_display_ui_t *ui, char *out_buf, size_t buf_cap, size_t *out_len);
int gp_display_ui_restore(gp_display_ui_t *ui, const char *buf, size_t len);

#endif /* ZEFITE_GP_DISPLAY_UI_H */
