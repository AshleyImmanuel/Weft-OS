#ifndef ZEFITE_VIDEO_SETTINGS_H
#define ZEFITE_VIDEO_SETTINGS_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/video/surface.h"
#include "zefite/video/font.h"
#include "zefite/video/compositor.h"
#include "zefite/video/shell.h"
#include "zefite/video/app_manifest.h"

struct cap_ui_state;

/* --------------------------------------------------------------------------
 * 1. Desktop Presets and Visual Themes
 * -------------------------------------------------------------------------- */

typedef enum desktop_preset {
    DESKTOP_PRESET_WINDOWS_FAMILIAR = 0,
    DESKTOP_PRESET_MACOS_INSPIRED    = 1,
    DESKTOP_PRESET_GNOME_UBUNTU     = 2
} desktop_preset_t;

typedef enum theme_preset {
    THEME_PRESET_DARK_SLATE    = 0,
    THEME_PRESET_MIDNIGHT      = 1,
    THEME_PRESET_LIGHT         = 2,
    THEME_PRESET_HIGH_CONTRAST = 3
} theme_preset_t;

/* --------------------------------------------------------------------------
 * 2. Accessibility Options
 * -------------------------------------------------------------------------- */

typedef struct a11y_settings {
    bool     high_contrast;
    bool     large_text;
    bool     reduced_motion;
    uint32_t focus_border_width;
} a11y_settings_t;

/* --------------------------------------------------------------------------
 * 3. System Modes and Modular Capabilities
 * -------------------------------------------------------------------------- */

typedef struct capability_settings {
    bool     general_purpose_enabled;
    bool     ai_platform_enabled;
} capability_settings_t;

/* --------------------------------------------------------------------------
 * 4. Settings Application Model
 * -------------------------------------------------------------------------- */

typedef enum settings_tab {
    SETTINGS_TAB_PRESETS       = 0,
    SETTINGS_TAB_THEMES        = 1,
    SETTINGS_TAB_ACCESSIBILITY = 2,
    SETTINGS_TAB_MODES         = 3,
    SETTINGS_TAB_ABOUT         = 4,
    SETTINGS_TAB_COUNT         = 5
} settings_tab_t;

typedef struct settings_app {
    desktop_preset_t      active_preset;
    theme_preset_t        active_theme;
    a11y_settings_t       a11y;
    capability_settings_t caps;
    settings_tab_t        current_tab;
    int32_t               selected_option;
    color_t               bg_color;
    color_t               sidebar_bg;
    color_t               active_tab_bg;
    color_t               text_color;
    color_t               text_muted;
    uint32_t              window_id;
    const struct cap_ui_state *cap_ui_view;
} settings_app_t;

/* --------------------------------------------------------------------------
 * 5. Lifecycle and Operation Interfaces
 * -------------------------------------------------------------------------- */

int  settings_init(settings_app_t *app);
int  settings_select_tab(settings_app_t *app, settings_tab_t tab);
int  settings_set_preset(settings_app_t *app, desktop_preset_t preset);
int  settings_set_theme(settings_app_t *app, theme_preset_t theme);
int  settings_set_a11y(settings_app_t *app, bool high_contrast, bool large_text, bool reduced_motion);
int  settings_set_ai_platform(settings_app_t *app, bool enabled);
int  settings_attach_cap_ui(settings_app_t *app, const struct cap_ui_state *view);

int  settings_get_shell_theme(theme_preset_t theme, shell_theme_t *out_theme);
int  settings_get_window_theme(theme_preset_t theme, window_theme_t *out_theme);

int  settings_apply_to_system(settings_app_t *app, desktop_shell_t *shell, compositor_t *comp);
int  settings_render(settings_app_t *app, surface_t *target);

int  settings_register_manifest(void);

#endif /* ZEFITE_VIDEO_SETTINGS_H */
