#include "zefite/video/shell.h"
#include "zefite/video/font.h"
#include "zefite/kstring.h"

static shell_theme_t default_shell_theme(void) {
    shell_theme_t t;
    t.panel_bg         = COLOR_ARGB(255, 24, 28, 36);
    t.panel_border     = COLOR_ARGB(255, 50, 58, 70);
    t.button_bg        = COLOR_ARGB(255, 36, 42, 54);
    t.button_hover     = COLOR_ARGB(255, 48, 56, 72);
    t.button_active    = COLOR_ARGB(255, 28, 114, 212);
    t.text_color       = COLOR_ARGB(255, 240, 244, 248);
    t.text_muted       = COLOR_ARGB(255, 140, 150, 165);
    t.menu_bg          = COLOR_ARGB(255, 20, 24, 32);
    t.menu_border      = COLOR_ARGB(255, 60, 70, 85);
    t.menu_item_hover  = COLOR_ARGB(255, 35, 45, 60);
    return t;
}

static void update_panel_geometry(desktop_shell_t *shell) {
    if (!shell || !shell->comp || !shell->comp->target_surface) {
        return;
    }
    int32_t width = (int32_t)shell->comp->target_surface->width;
    int32_t height = (int32_t)shell->comp->target_surface->height;

    if (shell->panel_pos == SHELL_PANEL_BOTTOM) {
        shell->panel_rect = (rect_t){0, height - SHELL_PANEL_HEIGHT, width, SHELL_PANEL_HEIGHT};
    } else {
        shell->panel_rect = (rect_t){0, 0, width, SHELL_PANEL_HEIGHT};
    }
}

static void update_menu_geometry(desktop_shell_t *shell) {
    if (!shell) return;
    size_t count = app_registry_get_count();
    if (count > SHELL_MENU_MAX_ITEMS) {
        count = SHELL_MENU_MAX_ITEMS;
    }
    if (count == 0) {
        count = 1;
    }

    int32_t menu_width = 200;
    int32_t menu_height = (int32_t)(count * 24) + 32;
    int32_t menu_x = 4;
    int32_t menu_y = 0;

    if (shell->panel_pos == SHELL_PANEL_BOTTOM) {
        menu_y = shell->panel_rect.y - menu_height - 4;
    } else {
        menu_y = shell->panel_rect.y + SHELL_PANEL_HEIGHT + 4;
    }

    shell->menu_rect = (rect_t){menu_x, menu_y, menu_width, menu_height};
}

int shell_init(desktop_shell_t *shell, compositor_t *comp, app_launcher_t *launcher, shell_panel_position_t pos) {
    if (!shell || !comp) {
        return -EINVAL;
    }

    spinlock_init(&shell->lock);
    spinlock_acquire(&shell->lock);

    shell->comp = comp;
    shell->launcher = launcher;
    shell->panel_pos = pos;
    shell->theme = default_shell_theme();
    shell->menu_state = SHELL_MENU_CLOSED;

    shell->start_button_hover = false;
    shell->hover_task_index = -1;
    shell->hover_menu_index = -1;

    kstrlcpy(shell->clock_str, "12:00", SHELL_CLOCK_STR_MAX);
    shell->network_status = 1;
    shell->battery_level = 100;
    shell->recovery_count = 0;
    shell->active = true;

    update_panel_geometry(shell);
    update_menu_geometry(shell);

    spinlock_release(&shell->lock);
    return 0;
}

void shell_destroy(desktop_shell_t *shell) {
    if (!shell) {
        return;
    }
    spinlock_acquire(&shell->lock);
    shell->active = false;
    shell->menu_state = SHELL_MENU_CLOSED;
    spinlock_release(&shell->lock);
}

int shell_set_theme(desktop_shell_t *shell, const shell_theme_t *theme) {
    if (!shell || !theme) {
        return -EINVAL;
    }
    spinlock_acquire(&shell->lock);
    shell->theme = *theme;
    spinlock_release(&shell->lock);
    return 0;
}

int shell_set_panel_position(desktop_shell_t *shell, shell_panel_position_t pos) {
    if (!shell) {
        return -EINVAL;
    }
    spinlock_acquire(&shell->lock);
    shell->panel_pos = pos;
    update_panel_geometry(shell);
    update_menu_geometry(shell);
    spinlock_release(&shell->lock);
    return 0;
}

int shell_update_clock(desktop_shell_t *shell, const char *clock_str) {
    if (!shell || !clock_str) {
        return -EINVAL;
    }
    spinlock_acquire(&shell->lock);
    kstrlcpy(shell->clock_str, clock_str, SHELL_CLOCK_STR_MAX);
    spinlock_release(&shell->lock);
    return 0;
}

int shell_update_status(desktop_shell_t *shell, uint32_t network_status, uint32_t battery_level) {
    if (!shell) {
        return -EINVAL;
    }
    spinlock_acquire(&shell->lock);
    shell->network_status = network_status;
    shell->battery_level = battery_level;
    spinlock_release(&shell->lock);
    return 0;
}

int shell_toggle_app_menu(desktop_shell_t *shell) {
    if (!shell) {
        return -EINVAL;
    }
    spinlock_acquire(&shell->lock);
    if (shell->menu_state == SHELL_MENU_CLOSED) {
        shell->menu_state = SHELL_MENU_OPEN;
        update_menu_geometry(shell);
    } else {
        shell->menu_state = SHELL_MENU_CLOSED;
    }
    spinlock_release(&shell->lock);
    return 0;
}

int shell_set_menu_state(desktop_shell_t *shell, shell_menu_state_t state) {
    if (!shell) {
        return -EINVAL;
    }
    spinlock_acquire(&shell->lock);
    shell->menu_state = state;
    if (state == SHELL_MENU_OPEN) {
        update_menu_geometry(shell);
    }
    spinlock_release(&shell->lock);
    return 0;
}

bool shell_hit_test(const desktop_shell_t *shell, int32_t x, int32_t y) {
    if (!shell || !shell->active) {
        return false;
    }
    if (rect_contains_point(&shell->panel_rect, x, y)) {
        return true;
    }
    if (shell->menu_state == SHELL_MENU_OPEN && rect_contains_point(&shell->menu_rect, x, y)) {
        return true;
    }
    return false;
}

int shell_render(desktop_shell_t *shell, surface_t *target_surface) {
    if (!shell || !target_surface || !shell->active) {
        return -EINVAL;
    }

    spinlock_acquire(&shell->lock);

    /* Sync panel width with surface */
    shell->panel_rect.width = (int32_t)target_surface->width;
    if (shell->panel_pos == SHELL_PANEL_BOTTOM) {
        shell->panel_rect.y = (int32_t)target_surface->height - SHELL_PANEL_HEIGHT;
    } else {
        shell->panel_rect.y = 0;
    }

    /* 1. Draw Panel Background */
    surface_fill_rect(target_surface, &shell->panel_rect, shell->theme.panel_bg);

    /* 2. Draw Panel Boundary Line */
    if (shell->panel_pos == SHELL_PANEL_BOTTOM) {
        surface_draw_line(target_surface, 0, shell->panel_rect.y,
                          (int32_t)target_surface->width - 1, shell->panel_rect.y,
                          shell->theme.panel_border);
    } else {
        surface_draw_line(target_surface, 0, shell->panel_rect.y + SHELL_PANEL_HEIGHT - 1,
                          (int32_t)target_surface->width - 1, shell->panel_rect.y + SHELL_PANEL_HEIGHT - 1,
                          shell->theme.panel_border);
    }

    /* 3. Draw Start / Application Menu Button */
    rect_t btn_rect = {
        shell->panel_rect.x + 4,
        shell->panel_rect.y + 4,
        SHELL_START_BTN_WIDTH,
        SHELL_START_BTN_HEIGHT
    };

    color_t btn_col = shell->theme.button_bg;
    if (shell->menu_state == SHELL_MENU_OPEN) {
        btn_col = shell->theme.button_active;
    } else if (shell->start_button_hover) {
        btn_col = shell->theme.button_hover;
    }

    surface_fill_rect(target_surface, &btn_rect, btn_col);
    surface_draw_rect(target_surface, &btn_rect, shell->theme.panel_border, 1);
    surface_draw_string(target_surface, btn_rect.x + 12, btn_rect.y + 4,
                        "Zefite", font_get_default(), shell->theme.text_color, 0, true, NULL);

    /* 4. Draw Taskbar Window Buttons */
    int32_t task_x = btn_rect.x + btn_rect.width + 8;
    if (shell->comp) {
        for (size_t i = 0; i < COMPOSITOR_MAX_WINDOWS; i++) {
            window_t *win = &shell->comp->windows[i];
            if (win->active) {
                rect_t task_btn = {task_x, shell->panel_rect.y + 4, 120, 24};
                if (task_btn.x + task_btn.width > (int32_t)target_surface->width - 160) {
                    break; /* Avoid tray collision */
                }

                bool is_focused = (win->id == shell->comp->active_window_id);
                color_t task_col = is_focused ? shell->theme.button_active : shell->theme.button_bg;
                if (!is_focused && shell->hover_task_index == (int32_t)i) {
                    task_col = shell->theme.button_hover;
                }

                surface_fill_rect(target_surface, &task_btn, task_col);
                surface_draw_rect(target_surface, &task_btn,
                                  is_focused ? shell->theme.text_color : shell->theme.panel_border, 1);

                /* Truncate title to fit in button */
                char title_buf[14];
                kstrlcpy(title_buf, win->title, sizeof(title_buf));
                surface_draw_string(target_surface, task_btn.x + 6, task_btn.y + 4,
                                    title_buf, font_get_default(), shell->theme.text_color, 0, true, NULL);

                task_x += 126;
            }
        }
    }

    /* 5. Draw System Tray / Status and Clock Area */
    int32_t clock_x = (int32_t)target_surface->width - 64;
    surface_draw_string(target_surface, clock_x, shell->panel_rect.y + 8,
                        shell->clock_str, font_get_default(), shell->theme.text_color, 0, true, NULL);

    /* Network Indicator */
    color_t net_col = (shell->network_status > 0) ? COLOR_ARGB(255, 70, 200, 100) : shell->theme.text_muted;
    surface_draw_string(target_surface, clock_x - 36, shell->panel_rect.y + 8,
                        "NET", font_get_default(), net_col, 0, true, NULL);

    /* 6. Draw Application Menu Drawer (if open) */
    if (shell->menu_state == SHELL_MENU_OPEN) {
        update_menu_geometry(shell);
        surface_fill_rect(target_surface, &shell->menu_rect, shell->theme.menu_bg);
        surface_draw_rect(target_surface, &shell->menu_rect, shell->theme.menu_border, 1);

        /* Menu Header */
        surface_draw_string(target_surface, shell->menu_rect.x + 8, shell->menu_rect.y + 6,
                            "Applications", font_get_default(), shell->theme.text_muted, 0, true, NULL);
        surface_draw_line(target_surface,
                          shell->menu_rect.x, shell->menu_rect.y + 24,
                          shell->menu_rect.x + shell->menu_rect.width - 1, shell->menu_rect.y + 24,
                          shell->theme.menu_border);

        /* List Items */
        size_t app_count = app_registry_get_count();
        if (app_count == 0) {
            surface_draw_string(target_surface, shell->menu_rect.x + 8, shell->menu_rect.y + 30,
                                "No Apps Found", font_get_default(), shell->theme.text_muted, 0, true, NULL);
        } else {
            for (size_t i = 0; i < app_count && i < SHELL_MENU_MAX_ITEMS; i++) {
                const app_manifest_t *app = app_registry_lookup_by_index(i);
                if (!app) continue;

                rect_t item_rect = {
                    shell->menu_rect.x + 4,
                    shell->menu_rect.y + 26 + (int32_t)(i * 24),
                    shell->menu_rect.width - 8,
                    22
                };

                if (shell->hover_menu_index == (int32_t)i) {
                    surface_fill_rect(target_surface, &item_rect, shell->theme.menu_item_hover);
                }

                char name_buf[20];
                kstrlcpy(name_buf, app->name, sizeof(name_buf));
                surface_draw_string(target_surface, item_rect.x + 8, item_rect.y + 3,
                                    name_buf, font_get_default(), shell->theme.text_color, 0, true, NULL);
            }
        }
    }

    spinlock_release(&shell->lock);
    return 0;
}

int shell_handle_pointer_event(desktop_shell_t *shell, int32_t x, int32_t y, uint32_t buttons, bool is_click) {
    (void)buttons;
    if (!shell || !shell->active) {
        return -EINVAL;
    }

    spinlock_acquire(&shell->lock);

    /* 1. Check Application Menu Click (if open) */
    if (shell->menu_state == SHELL_MENU_OPEN && rect_contains_point(&shell->menu_rect, x, y)) {
        size_t app_count = app_registry_get_count();
        int32_t item_idx = -1;

        for (size_t i = 0; i < app_count && i < SHELL_MENU_MAX_ITEMS; i++) {
            rect_t item_rect = {
                shell->menu_rect.x + 4,
                shell->menu_rect.y + 26 + (int32_t)(i * 24),
                shell->menu_rect.width - 8,
                22
            };
            if (rect_contains_point(&item_rect, x, y)) {
                item_idx = (int32_t)i;
                break;
            }
        }

        shell->hover_menu_index = item_idx;

        if (is_click && item_idx >= 0) {
            const app_manifest_t *app = app_registry_lookup_by_index((size_t)item_idx);
            shell->menu_state = SHELL_MENU_CLOSED;

            if (app && shell->launcher) {
                uint32_t inst_id = 0;
                app_launcher_spawn(shell->launcher, app->app_id, &inst_id);
            }
            spinlock_release(&shell->lock);
            return 1; /* Consumed */
        }
        spinlock_release(&shell->lock);
        return 1; /* Consumed hover within menu */
    }

    /* 2. Check Start Button */
    rect_t btn_rect = {
        shell->panel_rect.x + 4,
        shell->panel_rect.y + 4,
        SHELL_START_BTN_WIDTH,
        SHELL_START_BTN_HEIGHT
    };

    if (rect_contains_point(&btn_rect, x, y)) {
        shell->start_button_hover = true;
        if (is_click) {
            if (shell->menu_state == SHELL_MENU_CLOSED) {
                shell->menu_state = SHELL_MENU_OPEN;
                update_menu_geometry(shell);
            } else {
                shell->menu_state = SHELL_MENU_CLOSED;
            }
            spinlock_release(&shell->lock);
            return 1;
        }
        spinlock_release(&shell->lock);
        return 1;
    } else {
        shell->start_button_hover = false;
    }

    /* 3. Check Taskbar Window Buttons */
    if (rect_contains_point(&shell->panel_rect, x, y)) {
        int32_t task_x = btn_rect.x + btn_rect.width + 8;
        int32_t target_win_idx = -1;

        if (shell->comp) {
            for (size_t i = 0; i < COMPOSITOR_MAX_WINDOWS; i++) {
                window_t *win = &shell->comp->windows[i];
                if (win->active) {
                    rect_t task_btn = {task_x, shell->panel_rect.y + 4, 120, 24};
                    if (rect_contains_point(&task_btn, x, y)) {
                        target_win_idx = (int32_t)i;
                        if (is_click) {
                            compositor_focus_window(shell->comp, win->id);
                            compositor_raise_to_top(shell->comp, win->id);
                            shell->menu_state = SHELL_MENU_CLOSED;
                            spinlock_release(&shell->lock);
                            return 1;
                        }
                    }
                    task_x += 126;
                }
            }
        }
        shell->hover_task_index = target_win_idx;
        spinlock_release(&shell->lock);
        return 1; /* Consumed by panel */
    }

    /* 4. Click outside menu when menu is open dismisses menu */
    if (is_click && shell->menu_state == SHELL_MENU_OPEN) {
        shell->menu_state = SHELL_MENU_CLOSED;
        spinlock_release(&shell->lock);
        return 1;
    }

    spinlock_release(&shell->lock);
    return 0; /* Not handled by shell */
}

int shell_recover(desktop_shell_t *shell) {
    if (!shell) {
        return -EINVAL;
    }

    spinlock_acquire(&shell->lock);
    shell->menu_state = SHELL_MENU_CLOSED;
    shell->start_button_hover = false;
    shell->hover_task_index = -1;
    shell->hover_menu_index = -1;

    update_panel_geometry(shell);
    update_menu_geometry(shell);

    shell->recovery_count++;
    shell->active = true;

    spinlock_release(&shell->lock);
    return 0;
}
