#include "zefite/gp/gp_display_ui.h"
#include "zefite/kstring.h"

static const gp_disp_mode_t g_vm_modes[GP_DISP_MODE_COUNT] = {
    { 640U,  480U,  "640x480" },
    { 800U,  600U,  "800x600" },
    { 1024U, 768U,  "1024x768" },
    { 1280U, 720U,  "1280x720" },
    { 1920U, 1080U, "1920x1080" }
};

static bool is_valid_scale(uint32_t scale_pct) {
    return (scale_pct == 100U || scale_pct == 125U || scale_pct == 150U || scale_pct == 200U);
}

static bool parse_u32_token(const char **p, uint32_t *out_val) {
    if (!p || !*p || !out_val) {
        return false;
    }
    const char *s = *p;
    if (*s < '0' || *s > '9') {
        return false;
    }
    uint64_t acc = 0;
    while (*s >= '0' && *s <= '9') {
        acc = acc * 10ULL + (uint64_t)(*s - '0');
        if (acc > 0xFFFFFFFFULL) {
            return false;
        }
        s++;
    }
    *out_val = (uint32_t)acc;
    *p = s;
    return true;
}

int gp_display_ui_init(gp_display_ui_t *ui) {
    if (!ui) {
        return -EINVAL;
    }
    kmemset(ui, 0, sizeof(*ui));
    ui->initialized = true;
    ui->mode_index = 2U; /* 1024x768 default VM mode */
    ui->width = g_vm_modes[2].width;
    ui->height = g_vm_modes[2].height;
    ui->scale_pct = 100U;
    ui->mouse_accel = 5U;
    ui->key_repeat_ms = 40U;
    ui->theme = THEME_PRESET_DARK_SLATE;
    ui->preset = DESKTOP_PRESET_WINDOWS_FAMILIAR;
    kstrlcpy(ui->status_message, "Display & input defaults loaded", sizeof(ui->status_message));
    return 0;
}

int gp_display_ui_set_mode(gp_display_ui_t *ui, uint32_t width, uint32_t height) {
    if (!ui || !ui->initialized) {
        return -EINVAL;
    }
    for (uint32_t i = 0; i < GP_DISP_MODE_COUNT; i++) {
        if (g_vm_modes[i].width == width && g_vm_modes[i].height == height) {
            ui->mode_index = i;
            ui->width = width;
            ui->height = height;
            ksnprintf(ui->status_message, sizeof(ui->status_message), "Mode set to %s", g_vm_modes[i].label);
            return 0;
        }
    }
    kstrlcpy(ui->status_message, "Unsupported display resolution", sizeof(ui->status_message));
    return -EINVAL;
}

int gp_display_ui_set_scale(gp_display_ui_t *ui, uint32_t scale_pct) {
    if (!ui || !ui->initialized || !is_valid_scale(scale_pct)) {
        if (ui) {
            kstrlcpy(ui->status_message, "Unsupported scale preset (use 100/125/150/200)", sizeof(ui->status_message));
        }
        return -EINVAL;
    }
    ui->scale_pct = scale_pct;
    return 0;
}

int gp_display_ui_set_input(gp_display_ui_t *ui, uint32_t mouse_accel, uint32_t key_repeat_ms) {
    if (!ui || !ui->initialized || mouse_accel < 1U || mouse_accel > 10U ||
        key_repeat_ms < 20U || key_repeat_ms > 100U) {
        if (ui) {
            kstrlcpy(ui->status_message, "Input tuning parameter out of supported range", sizeof(ui->status_message));
        }
        return -EINVAL;
    }
    ui->mouse_accel = mouse_accel;
    ui->key_repeat_ms = key_repeat_ms;
    return 0;
}

int gp_display_ui_probe_feature(gp_display_ui_t *ui, gp_disp_feature_t feat, bool enable) {
    if (!ui || !ui->initialized) {
        return -EINVAL;
    }
    (void)enable;
    if (feat >= GP_DISP_FEAT_HDR) {
        kstrlcpy(ui->status_message, "Unsupported hardware feature not exposed on VM target", sizeof(ui->status_message));
        return -EOPNOTSUPP;
    }
    return 0;
}

int gp_display_ui_apply(const gp_display_ui_t *ui, settings_app_t *settings, compositor_t *comp) {
    if (!ui || !ui->initialized || !settings) {
        return -EINVAL;
    }
    settings_set_preset(settings, ui->preset);
    settings_set_theme(settings, ui->theme);
    settings_set_a11y(settings, ui->high_contrast, ui->large_text, false);
    if (comp) {
        window_theme_t wtheme;
        if (settings_get_window_theme(ui->theme, &wtheme) == 0) {
            compositor_set_theme(comp, &wtheme);
        }
    }
    return 0;
}

int gp_display_ui_serialize(const gp_display_ui_t *ui, char *out_buf, size_t buf_cap, size_t *out_len) {
    if (!ui || !ui->initialized || !out_buf || buf_cap < 32U) {
        return -EINVAL;
    }
    int n = ksnprintf(out_buf, buf_cap, "ZDISP1|%u|%u|%u|%u|%u|%u|%u|%u|%u",
                      ui->width, ui->height, ui->scale_pct, ui->mouse_accel,
                      ui->key_repeat_ms, (uint32_t)ui->theme, (uint32_t)ui->preset,
                      ui->high_contrast ? 1U : 0U, ui->large_text ? 1U : 0U);
    if (n <= 0 || (size_t)n >= buf_cap) {
        return -ENOSPC;
    }
    if (out_len) {
        *out_len = (size_t)n;
    }
    return 0;
}

int gp_display_ui_restore(gp_display_ui_t *ui, const char *buf, size_t len) {
    if (!ui || !buf || len < 7U || kstrncmp(buf, "ZDISP1|", 7) != 0) {
        return -EBADMSG;
    }
    gp_display_ui_t tmp;
    gp_display_ui_init(&tmp);

    const char *p = buf + 7;
    uint32_t w = 0, h = 0, sc = 0, ma = 0, kr = 0, th = 0, pr = 0, hc = 0, lt = 0;
    if (!parse_u32_token(&p, &w) || *p++ != '|' ||
        !parse_u32_token(&p, &h) || *p++ != '|' ||
        !parse_u32_token(&p, &sc) || *p++ != '|' ||
        !parse_u32_token(&p, &ma) || *p++ != '|' ||
        !parse_u32_token(&p, &kr) || *p++ != '|' ||
        !parse_u32_token(&p, &th) || *p++ != '|' ||
        !parse_u32_token(&p, &pr) || *p++ != '|' ||
        !parse_u32_token(&p, &hc) || *p++ != '|' ||
        !parse_u32_token(&p, &lt) || *p != '\0') {
        return -EINVAL;
    }

    if (gp_display_ui_set_mode(&tmp, w, h) != 0 ||
        gp_display_ui_set_scale(&tmp, sc) != 0 ||
        gp_display_ui_set_input(&tmp, ma, kr) != 0 ||
        th > THEME_PRESET_HIGH_CONTRAST || pr > DESKTOP_PRESET_GNOME_UBUNTU) {
        return -EINVAL;
    }

    tmp.theme = (theme_preset_t)th;
    tmp.preset = (desktop_preset_t)pr;
    tmp.high_contrast = (hc != 0);
    tmp.large_text = (lt != 0);
    *ui = tmp;
    return 0;
}
