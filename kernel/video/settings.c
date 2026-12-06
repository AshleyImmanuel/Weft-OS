#include "zefite/video/settings.h"
#include "zefite/apps/cap_ui.h"
#include "zefite/kstring.h"

/* --------------------------------------------------------------------------
 * 1. Lifecycle and Initialization
 * -------------------------------------------------------------------------- */

int settings_init(settings_app_t *app) {
    if (!app) {
        return -EINVAL;
    }

    kmemset(app, 0, sizeof(*app));
    app->active_preset = DESKTOP_PRESET_WINDOWS_FAMILIAR;
    app->active_theme = THEME_PRESET_DARK_SLATE;

    app->a11y.high_contrast = false;
    app->a11y.large_text = false;
    app->a11y.reduced_motion = false;
    app->a11y.focus_border_width = 2;

    app->caps.general_purpose_enabled = true;
    app->caps.ai_platform_enabled = false;

    app->current_tab = SETTINGS_TAB_PRESETS;
    app->selected_option = 0;

    app->bg_color = COLOR_RGB(15, 23, 42);          /* Slate 900 */
    app->sidebar_bg = COLOR_RGB(30, 41, 59);        /* Slate 800 */
    app->active_tab_bg = COLOR_RGB(37, 99, 235);    /* Blue 600 */
    app->text_color = COLOR_WHITE;
    app->text_muted = COLOR_RGB(148, 163, 184);     /* Slate 400 */
    app->window_id = 0;

    return 0;
}

int settings_select_tab(settings_app_t *app, settings_tab_t tab) {
    if (!app || tab >= SETTINGS_TAB_COUNT) {
        return -EINVAL;
    }

    app->current_tab = tab;
    app->selected_option = 0;
    return 0;
}

int settings_set_preset(settings_app_t *app, desktop_preset_t preset) {
    if (!app || preset > DESKTOP_PRESET_GNOME_UBUNTU) {
        return -EINVAL;
    }

    app->active_preset = preset;
    return 0;
}

int settings_set_theme(settings_app_t *app, theme_preset_t theme) {
    if (!app || theme > THEME_PRESET_HIGH_CONTRAST) {
        return -EINVAL;
    }

    app->active_theme = theme;

    switch (theme) {
        case THEME_PRESET_HIGH_CONTRAST:
            app->a11y.high_contrast = true;
            app->a11y.focus_border_width = 4;
            app->bg_color = COLOR_BLACK;
            app->sidebar_bg = COLOR_RGB(24, 24, 27);
            app->active_tab_bg = COLOR_YELLOW;
            app->text_color = COLOR_WHITE;
            app->text_muted = COLOR_YELLOW;
            break;
        case THEME_PRESET_LIGHT:
            app->a11y.high_contrast = false;
            app->a11y.focus_border_width = 2;
            app->bg_color = COLOR_RGB(248, 250, 252);
            app->sidebar_bg = COLOR_RGB(226, 232, 240);
            app->active_tab_bg = COLOR_RGB(37, 99, 235);
            app->text_color = COLOR_RGB(15, 23, 42);
            app->text_muted = COLOR_RGB(100, 116, 139);
            break;
        case THEME_PRESET_MIDNIGHT:
            app->a11y.high_contrast = false;
            app->a11y.focus_border_width = 2;
            app->bg_color = COLOR_RGB(10, 15, 30);
            app->sidebar_bg = COLOR_RGB(20, 25, 45);
            app->active_tab_bg = COLOR_RGB(99, 102, 241);
            app->text_color = COLOR_WHITE;
            app->text_muted = COLOR_RGB(165, 180, 252);
            break;
        case THEME_PRESET_DARK_SLATE:
        default:
            app->a11y.high_contrast = false;
            app->a11y.focus_border_width = 2;
            app->bg_color = COLOR_RGB(15, 23, 42);
            app->sidebar_bg = COLOR_RGB(30, 41, 59);
            app->active_tab_bg = COLOR_RGB(37, 99, 235);
            app->text_color = COLOR_WHITE;
            app->text_muted = COLOR_RGB(148, 163, 184);
            break;
    }

    return 0;
}

int settings_set_a11y(settings_app_t *app, bool high_contrast, bool large_text, bool reduced_motion) {
    if (!app) {
        return -EINVAL;
    }

    app->a11y.high_contrast = high_contrast;
    app->a11y.large_text = large_text;
    app->a11y.reduced_motion = reduced_motion;
    app->a11y.focus_border_width = high_contrast ? 4 : 2;

    if (high_contrast) {
        settings_set_theme(app, THEME_PRESET_HIGH_CONTRAST);
    }
    return 0;
}

int settings_set_ai_platform(settings_app_t *app, bool enabled) {
    if (!app) {
        return -EINVAL;
    }

    app->caps.ai_platform_enabled = enabled;
    return 0;
}

int settings_attach_cap_ui(settings_app_t *app, const struct cap_ui_state *view) {
    if (!app) {
        return -EINVAL;
    }
    app->cap_ui_view = view;
    return 0;
}

/* --------------------------------------------------------------------------
 * 2. Theme Token Generation
 * -------------------------------------------------------------------------- */

int settings_get_shell_theme(theme_preset_t theme, shell_theme_t *out_theme) {
    if (!out_theme) {
        return -EINVAL;
    }

    switch (theme) {
        case THEME_PRESET_MIDNIGHT:
            out_theme->panel_bg = COLOR_RGB(10, 15, 30);
            out_theme->panel_border = COLOR_RGB(30, 40, 70);
            out_theme->button_bg = COLOR_RGB(20, 25, 45);
            out_theme->button_hover = COLOR_RGB(40, 50, 85);
            out_theme->button_active = COLOR_RGB(99, 102, 241);
            out_theme->text_color = COLOR_WHITE;
            out_theme->text_muted = COLOR_RGB(165, 180, 252);
            out_theme->menu_bg = COLOR_RGB(10, 15, 30);
            out_theme->menu_border = COLOR_RGB(30, 40, 70);
            out_theme->menu_item_hover = COLOR_RGB(99, 102, 241);
            break;
        case THEME_PRESET_LIGHT:
            out_theme->panel_bg = COLOR_RGB(241, 245, 249);
            out_theme->panel_border = COLOR_RGB(203, 213, 225);
            out_theme->button_bg = COLOR_RGB(226, 232, 240);
            out_theme->button_hover = COLOR_RGB(203, 213, 225);
            out_theme->button_active = COLOR_RGB(37, 99, 235);
            out_theme->text_color = COLOR_RGB(15, 23, 42);
            out_theme->text_muted = COLOR_RGB(100, 116, 139);
            out_theme->menu_bg = COLOR_RGB(241, 245, 249);
            out_theme->menu_border = COLOR_RGB(203, 213, 225);
            out_theme->menu_item_hover = COLOR_RGB(219, 234, 254);
            break;
        case THEME_PRESET_HIGH_CONTRAST:
            out_theme->panel_bg = COLOR_BLACK;
            out_theme->panel_border = COLOR_WHITE;
            out_theme->button_bg = COLOR_BLACK;
            out_theme->button_hover = COLOR_RGB(50, 50, 50);
            out_theme->button_active = COLOR_YELLOW;
            out_theme->text_color = COLOR_WHITE;
            out_theme->text_muted = COLOR_YELLOW;
            out_theme->menu_bg = COLOR_BLACK;
            out_theme->menu_border = COLOR_WHITE;
            out_theme->menu_item_hover = COLOR_YELLOW;
            break;
        case THEME_PRESET_DARK_SLATE:
        default:
            out_theme->panel_bg = COLOR_RGB(15, 23, 42);
            out_theme->panel_border = COLOR_RGB(51, 65, 85);
            out_theme->button_bg = COLOR_RGB(30, 41, 59);
            out_theme->button_hover = COLOR_RGB(51, 65, 85);
            out_theme->button_active = COLOR_RGB(37, 99, 235);
            out_theme->text_color = COLOR_WHITE;
            out_theme->text_muted = COLOR_RGB(148, 163, 184);
            out_theme->menu_bg = COLOR_RGB(15, 23, 42);
            out_theme->menu_border = COLOR_RGB(51, 65, 85);
            out_theme->menu_item_hover = COLOR_RGB(37, 99, 235);
            break;
    }

    return 0;
}

int settings_get_window_theme(theme_preset_t theme, window_theme_t *out_theme) {
    if (!out_theme) {
        return -EINVAL;
    }

    out_theme->titlebar_height = 24;
    out_theme->btn_close_bg = COLOR_RGB(239, 68, 68);
    out_theme->btn_close_fg = COLOR_WHITE;

    switch (theme) {
        case THEME_PRESET_MIDNIGHT:
            out_theme->border_width = 2;
            out_theme->titlebar_active_bg = COLOR_RGB(99, 102, 241);
            out_theme->titlebar_inactive_bg = COLOR_RGB(30, 40, 70);
            out_theme->titlebar_text_active = COLOR_WHITE;
            out_theme->titlebar_text_inactive = COLOR_RGB(165, 180, 252);
            out_theme->border_active = COLOR_RGB(99, 102, 241);
            out_theme->border_inactive = COLOR_RGB(30, 40, 70);
            out_theme->client_bg = COLOR_RGB(10, 15, 30);
            break;
        case THEME_PRESET_LIGHT:
            out_theme->border_width = 2;
            out_theme->titlebar_active_bg = COLOR_RGB(37, 99, 235);
            out_theme->titlebar_inactive_bg = COLOR_RGB(203, 213, 225);
            out_theme->titlebar_text_active = COLOR_WHITE;
            out_theme->titlebar_text_inactive = COLOR_RGB(71, 85, 105);
            out_theme->border_active = COLOR_RGB(37, 99, 235);
            out_theme->border_inactive = COLOR_RGB(203, 213, 225);
            out_theme->client_bg = COLOR_RGB(248, 250, 252);
            break;
        case THEME_PRESET_HIGH_CONTRAST:
            out_theme->border_width = 4;
            out_theme->titlebar_active_bg = COLOR_WHITE;
            out_theme->titlebar_inactive_bg = COLOR_RGB(40, 40, 40);
            out_theme->titlebar_text_active = COLOR_BLACK;
            out_theme->titlebar_text_inactive = COLOR_WHITE;
            out_theme->border_active = COLOR_YELLOW;
            out_theme->border_inactive = COLOR_WHITE;
            out_theme->client_bg = COLOR_BLACK;
            break;
        case THEME_PRESET_DARK_SLATE:
        default:
            out_theme->border_width = 2;
            out_theme->titlebar_active_bg = COLOR_RGB(37, 99, 235);
            out_theme->titlebar_inactive_bg = COLOR_RGB(51, 65, 85);
            out_theme->titlebar_text_active = COLOR_WHITE;
            out_theme->titlebar_text_inactive = COLOR_RGB(148, 163, 184);
            out_theme->border_active = COLOR_RGB(37, 99, 235);
            out_theme->border_inactive = COLOR_RGB(51, 65, 85);
            out_theme->client_bg = COLOR_RGB(15, 23, 42);
            break;
    }

    return 0;
}

/* --------------------------------------------------------------------------
 * 3. Live Subsystem Synchronization
 * -------------------------------------------------------------------------- */

int settings_apply_to_system(settings_app_t *app, desktop_shell_t *shell, compositor_t *comp) {
    if (!app) {
        return -EINVAL;
    }

    if (shell) {
        shell_theme_t st;
        settings_get_shell_theme(app->active_theme, &st);
        shell_set_theme(shell, &st);

        /* Update panel position according to active desktop preset */
        if (app->active_preset == DESKTOP_PRESET_MACOS_INSPIRED ||
            app->active_preset == DESKTOP_PRESET_GNOME_UBUNTU) {
            shell->panel_pos = SHELL_PANEL_TOP;
            shell->panel_rect.y = 0;
        } else {
            shell->panel_pos = SHELL_PANEL_BOTTOM;
            if (shell->comp && shell->comp->target_surface) {
                shell->panel_rect.y = (int32_t)shell->comp->target_surface->height - SHELL_PANEL_HEIGHT;
            }
        }
    }

    if (comp) {
        window_theme_t wt;
        settings_get_window_theme(app->active_theme, &wt);
        compositor_set_theme(comp, &wt);
    }

    return 0;
}

/* --------------------------------------------------------------------------
 * 4. Graphical Rendering
 * -------------------------------------------------------------------------- */

int settings_render(settings_app_t *app, surface_t *target) {
    if (!app || !target) {
        return -EINVAL;
    }

    surface_clear(target, app->bg_color);
    const font_t *font = font_get_default();

    /* 1. Left Navigation Sidebar */
    uint32_t sidebar_w = 140;
    rect_t side_r = { .x = 0, .y = 0, .width = sidebar_w, .height = target->height };
    surface_fill_rect(target, &side_r, app->sidebar_bg);

    const char *tab_names[SETTINGS_TAB_COUNT] = {
        "Presets",
        "Themes",
        "A11y",
        "Modes",
        "About"
    };

    int32_t tab_y = 16;
    for (size_t i = 0; i < SETTINGS_TAB_COUNT; i++) {
        if ((settings_tab_t)i == app->current_tab) {
            rect_t tab_r = { .x = 4, .y = tab_y - 2, .width = sidebar_w - 8, .height = 24 };
            surface_fill_rect(target, &tab_r, app->active_tab_bg);
            surface_draw_string(target, 12, tab_y + 2, tab_names[i], font, COLOR_WHITE, 0, true, NULL);
        } else {
            surface_draw_string(target, 12, tab_y + 2, tab_names[i], font, app->text_muted, 0, true, NULL);
        }
        tab_y += 30;
    }

    /* 2. Content Area */
    int32_t content_x = (int32_t)sidebar_w + 16;
    int32_t content_y = 16;

    switch (app->current_tab) {
        case SETTINGS_TAB_PRESETS: {
            surface_draw_string(target, content_x, content_y, "Desktop Layout Presets", font, app->text_color, 0, true, NULL);
            content_y += 32;

            const char *preset_labels[3] = {
                "Windows-Familiar (Bottom taskbar, start menu)",
                "macOS-Inspired (Top menu bar, bottom dock)",
                "GNOME/Ubuntu (Top panel bar, left taskbar)"
            };

            for (size_t i = 0; i < 3; i++) {
                char opt_buf[64];
                bool is_active = (app->active_preset == (desktop_preset_t)i);
                ksnprintf(opt_buf, sizeof(opt_buf), "%s %s", is_active ? "(o)" : "( )", preset_labels[i]);
                color_t col = is_active ? app->text_color : app->text_muted;
                surface_draw_string(target, content_x + 4, content_y, opt_buf, font, col, 0, true, NULL);
                content_y += 24;
            }
            break;
        }
        case SETTINGS_TAB_THEMES: {
            surface_draw_string(target, content_x, content_y, "Visual Theme Customization", font, app->text_color, 0, true, NULL);
            content_y += 32;

            const char *theme_labels[4] = {
                "Dark Slate (Default sleek palette)",
                "Midnight Navy (Deep indigo tones)",
                "Clean Light (High legibility daylight)",
                "High Contrast Accessibility (Pure black/yellow)"
            };

            for (size_t i = 0; i < 4; i++) {
                char opt_buf[64];
                bool is_active = (app->active_theme == (theme_preset_t)i);
                ksnprintf(opt_buf, sizeof(opt_buf), "%s %s", is_active ? "(o)" : "( )", theme_labels[i]);
                color_t col = is_active ? app->text_color : app->text_muted;
                surface_draw_string(target, content_x + 4, content_y, opt_buf, font, col, 0, true, NULL);
                content_y += 24;
            }
            break;
        }
        case SETTINGS_TAB_ACCESSIBILITY: {
            surface_draw_string(target, content_x, content_y, "Accessibility Settings", font, app->text_color, 0, true, NULL);
            content_y += 32;

            char buf[64];
            ksnprintf(buf, sizeof(buf), "[%c] High Contrast Mode", app->a11y.high_contrast ? 'X' : ' ');
            surface_draw_string(target, content_x + 4, content_y, buf, font, app->text_color, 0, true, NULL);
            content_y += 24;

            ksnprintf(buf, sizeof(buf), "[%c] Large Text Scaling", app->a11y.large_text ? 'X' : ' ');
            surface_draw_string(target, content_x + 4, content_y, buf, font, app->text_color, 0, true, NULL);
            content_y += 24;

            ksnprintf(buf, sizeof(buf), "[%c] Reduced Motion", app->a11y.reduced_motion ? 'X' : ' ');
            surface_draw_string(target, content_x + 4, content_y, buf, font, app->text_color, 0, true, NULL);
            break;
        }
        case SETTINGS_TAB_MODES: {
            surface_draw_string(target, content_x, content_y, "Operating Modes & Capabilities", font, app->text_color, 0, true, NULL);
            content_y += 32;

            surface_draw_string(target, content_x + 4, content_y, "[X] General Purpose Mode (Baseline: Active)", font, app->text_color, 0, true, NULL);
            content_y += 24;

            char buf[64];
            ksnprintf(buf, sizeof(buf), "[%c] AI Assistance Platform (Optional Pack)", app->caps.ai_platform_enabled ? 'X' : ' ');
            surface_draw_string(target, content_x + 4, content_y, buf, font, app->text_color, 0, true, NULL);
            content_y += 28;

            if (app->cap_ui_view && app->cap_ui_view->item_count > 0) {
                char row[160];
                for (uint32_t i = 0; i < app->cap_ui_view->item_count && i < 4; i++) {
                    const cap_ui_item_t *it = &app->cap_ui_view->items[i];
                    ksnprintf(row, sizeof(row),
                              "%s [%s] deps=%u perm=%s conf=%u%s",
                              it->cap_id,
                              it->installed ? "INST" : "AVAIL",
                              it->dependency_count,
                              it->permission_summary,
                              it->conflict_count,
                              it->requires_reboot ? " [REBOOT]" : "");
                    surface_draw_string(target, content_x + 4, content_y, row, font,
                                        it->installed ? app->text_color : app->text_muted, 0, true, NULL);
                    content_y += 20;
                }
            }
            break;
        }
        case SETTINGS_TAB_ABOUT: {
            surface_draw_string(target, content_x, content_y, "About Zefite OS", font, app->text_color, 0, true, NULL);
            content_y += 32;

            surface_draw_string(target, content_x + 4, content_y, "Kernel: Zefite x86_64 Freestanding Microkernel", font, app->text_color, 0, true, NULL);
            content_y += 22;
            surface_draw_string(target, content_x + 4, content_y, "Architecture: Hybrid Microkernel with User Compositor", font, app->text_muted, 0, true, NULL);
            content_y += 22;
            surface_draw_string(target, content_x + 4, content_y, "Version: 0.1.0-release (Deterministic Build)", font, app->text_muted, 0, true, NULL);
            content_y += 22;
            surface_draw_string(target, content_x + 4, content_y, "License: Private Proprietary (ADR-0003 Hardened)", font, app->text_muted, 0, true, NULL);
            break;
        }
        default:
            break;
    }

    return 0;
}

/* --------------------------------------------------------------------------
 * 5. Global Manifest Registration
 * -------------------------------------------------------------------------- */

int settings_register_manifest(void) {
    app_manifest_t m;
    app_manifest_init_defaults(&m, "org.zefite.settings", "Settings");
    kstrlcpy(m.binary_path, "/bin/settings", sizeof(m.binary_path));
    m.category = APP_CATEGORY_SETTINGS;
    m.default_width = 600;
    m.default_height = 420;
    m.min_width = 350;
    m.min_height = 250;
    m.window_flags = APP_WINDOW_FLAG_RESIZABLE | APP_WINDOW_FLAG_DECORATED | APP_WINDOW_FLAG_SINGLE_INSTANCE;

    return app_registry_register(&m);
}
