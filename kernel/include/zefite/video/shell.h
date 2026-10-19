#ifndef ZEFITE_VIDEO_SHELL_H
#define ZEFITE_VIDEO_SHELL_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/video/surface.h"
#include "zefite/video/compositor.h"
#include "zefite/video/app_manifest.h"
#include "zefite/video/app_launch.h"

#define SHELL_PANEL_HEIGHT            32
#define SHELL_PANEL_BUTTON_MAX_WIDTH  140
#define SHELL_MENU_MAX_ITEMS          16
#define SHELL_CLOCK_STR_MAX           16
#define SHELL_START_BTN_WIDTH         72
#define SHELL_START_BTN_HEIGHT        24

/* Panel Position */
typedef enum shell_panel_position {
    SHELL_PANEL_BOTTOM = 0,
    SHELL_PANEL_TOP
} shell_panel_position_t;

/* Application Menu State */
typedef enum shell_menu_state {
    SHELL_MENU_CLOSED = 0,
    SHELL_MENU_OPEN
} shell_menu_state_t;

/* Shell Visual Theme Tokens */
typedef struct shell_theme {
    color_t panel_bg;
    color_t panel_border;
    color_t button_bg;
    color_t button_hover;
    color_t button_active;
    color_t text_color;
    color_t text_muted;
    color_t menu_bg;
    color_t menu_border;
    color_t menu_item_hover;
} shell_theme_t;

/* Desktop Shell Subsystem Descriptor */
typedef struct desktop_shell {
    compositor_t     *comp;
    app_launcher_t   *launcher;
    shell_panel_position_t panel_pos;
    rect_t           panel_rect;
    rect_t           menu_rect;
    shell_menu_state_t menu_state;
    shell_theme_t    theme;

    /* Interactive UI state */
    bool             start_button_hover;
    int32_t          hover_task_index;
    int32_t          hover_menu_index;

    /* System Tray state */
    char             clock_str[SHELL_CLOCK_STR_MAX];
    uint32_t         network_status; /* 0 = disconnected, 1 = connected */
    uint32_t         battery_level;  /* 0 - 100% or 0xFF for AC power */

    /* Recovery & State Metrics */
    uint32_t         recovery_count;
    bool             active;
    spinlock_t       lock;
} desktop_shell_t;

/* Shell Lifecycle */
int  shell_init(desktop_shell_t *shell, compositor_t *comp, app_launcher_t *launcher, shell_panel_position_t pos);
void shell_destroy(desktop_shell_t *shell);

/* Configuration & Customization */
int  shell_set_theme(desktop_shell_t *shell, const shell_theme_t *theme);
int  shell_set_panel_position(desktop_shell_t *shell, shell_panel_position_t pos);
int  shell_update_clock(desktop_shell_t *shell, const char *clock_str);
int  shell_update_status(desktop_shell_t *shell, uint32_t network_status, uint32_t battery_level);

/* Menu Management */
int  shell_toggle_app_menu(desktop_shell_t *shell);
int  shell_set_menu_state(desktop_shell_t *shell, shell_menu_state_t state);

/* Rendering & Event Handling */
int  shell_render(desktop_shell_t *shell, surface_t *target_surface);
int  shell_handle_pointer_event(desktop_shell_t *shell, int32_t x, int32_t y, uint32_t buttons, bool is_click);
bool shell_hit_test(const desktop_shell_t *shell, int32_t x, int32_t y);

/* Session Resilience & Crash Recovery */
int  shell_recover(desktop_shell_t *shell);

#endif /* ZEFITE_VIDEO_SHELL_H */
