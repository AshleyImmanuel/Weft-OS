#ifndef ZEFITE_VIDEO_COMPOSITOR_H
#define ZEFITE_VIDEO_COMPOSITOR_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/video/surface.h"
#include "zefite/video/damage.h"
#include "zefite/video/font.h"
#include "zefite/video/input_pipeline.h"

#define COMPOSITOR_MAX_WINDOWS          16
#define WINDOW_TITLE_MAX_LEN            64
#define WINDOW_DEFAULT_TITLEBAR_HEIGHT  24
#define WINDOW_DEFAULT_BORDER_WIDTH     2
#define WINDOW_DEFAULT_BTN_SIZE         16

/* Window State Flags */
#define WINDOW_FLAG_NONE       0x00000000
#define WINDOW_FLAG_VISIBLE    (1 << 0)
#define WINDOW_FLAG_FOCUSED    (1 << 1)
#define WINDOW_FLAG_DECORATED  (1 << 2)
#define WINDOW_FLAG_MINIMIZED  (1 << 3)
#define WINDOW_FLAG_MAXIMIZED  (1 << 4)
#define WINDOW_FLAG_MOVING     (1 << 5)
#define WINDOW_FLAG_RESIZING   (1 << 6)
#define WINDOW_FLAG_ALPHA      (1 << 7)

/* Window Control Hit Types */
typedef enum window_hit_type {
    WINDOW_HIT_NONE     = 0,
    WINDOW_HIT_CLIENT   = 1,
    WINDOW_HIT_TITLEBAR = 2,
    WINDOW_HIT_CLOSE    = 3,
    WINDOW_HIT_MINIMIZE = 4,
    WINDOW_HIT_MAXIMIZE = 5,
    WINDOW_HIT_RESIZE   = 6
} window_hit_type_t;

/* Window Decoration Theme */
typedef struct window_theme {
    uint32_t titlebar_height;
    uint32_t border_width;
    color_t  titlebar_active_bg;
    color_t  titlebar_inactive_bg;
    color_t  titlebar_text_active;
    color_t  titlebar_text_inactive;
    color_t  border_active;
    color_t  border_inactive;
    color_t  client_bg;
    color_t  btn_close_bg;
    color_t  btn_close_fg;
} window_theme_t;

/* Window Descriptor */
typedef struct window {
    uint32_t id;
    char     title[WINDOW_TITLE_MAX_LEN];
    rect_t   bounds;        /* Total window bounds including titlebar and borders */
    rect_t   client_bounds; /* Client interior rendering bounds */
    rect_t   saved_bounds;  /* Bounds cached prior to maximization */
    uint32_t flags;
    int32_t  z_order;
    surface_t client_surface; /* Isolated backing store */
    damage_region_t damage;   /* Local client damage region */
    bool     active;
} window_t;

/* Compositor Performance Telemetry */
typedef struct compositor_stats {
    uint64_t frames_composited;
    uint64_t windows_drawn;
    uint64_t pixels_blitted;
    uint64_t dirty_rects_processed;
} compositor_stats_t;

/* Compositor Engine Structure */
typedef struct compositor {
    surface_t        *target_surface;
    damage_region_t  *target_damage;
    input_pipeline_t *input_pipe;
    const font_t     *font;

    window_t         windows[COMPOSITOR_MAX_WINDOWS];
    uint32_t         window_ids_z[COMPOSITOR_MAX_WINDOWS]; /* Bottom-to-top Z-stack */
    size_t           window_count;
    uint32_t         active_window_id;
    uint32_t         next_window_id;

    color_t          background_color;
    window_theme_t   theme;

    /* Interactive Drag / Move State */
    bool             is_dragging;
    uint32_t         drag_window_id;
    int32_t          drag_offset_x;
    int32_t          drag_offset_y;

    /* Cursor State */
    bool             cursor_visible;
    point_t          cursor_pos;
    color_t          cursor_color;

    compositor_stats_t stats;
    spinlock_t       lock;
} compositor_t;

/* Compositor Lifecycle */
int  compositor_init(compositor_t *comp, surface_t *target_surface, damage_region_t *target_damage, input_pipeline_t *input_pipe);
void compositor_destroy(compositor_t *comp);
int  compositor_set_background_color(compositor_t *comp, color_t color);
int  compositor_set_theme(compositor_t *comp, const window_theme_t *theme);

/* Window Management */
int  compositor_create_window(compositor_t *comp, const char *title, int32_t x, int32_t y, int32_t width, int32_t height, uint32_t flags, uint32_t *out_win_id);
int  compositor_destroy_window(compositor_t *comp, uint32_t win_id);
int  compositor_get_window(compositor_t *comp, uint32_t win_id, window_t **out_win);
int  compositor_set_window_title(compositor_t *comp, uint32_t win_id, const char *title);
int  compositor_move_window(compositor_t *comp, uint32_t win_id, int32_t new_x, int32_t new_y);
int  compositor_resize_window(compositor_t *comp, uint32_t win_id, int32_t new_width, int32_t new_height);
int  compositor_set_window_visibility(compositor_t *comp, uint32_t win_id, bool visible);
int  compositor_minimize_window(compositor_t *comp, uint32_t win_id);
int  compositor_maximize_window(compositor_t *comp, uint32_t win_id);
int  compositor_restore_window(compositor_t *comp, uint32_t win_id);

/* Stacking & Focus */
int      compositor_focus_window(compositor_t *comp, uint32_t win_id);
int      compositor_raise_to_top(compositor_t *comp, uint32_t win_id);
int      compositor_lower_to_bottom(compositor_t *comp, uint32_t win_id);
uint32_t compositor_get_active_window(const compositor_t *comp);

/* Hit-Testing & UI Event Ingestion */
int  compositor_hit_test(const compositor_t *comp, int32_t x, int32_t y, uint32_t *out_win_id, int *out_hit_type);
int  compositor_handle_ui_event(compositor_t *comp, const ui_event_t *ev);

/* Composition Pipeline */
int  compositor_damage_window(compositor_t *comp, uint32_t win_id, const rect_t *client_damage);
int  compositor_damage_screen(compositor_t *comp, const rect_t *screen_rect);
int  compositor_compose_rect(compositor_t *comp, const rect_t *clip_rect);
int  compositor_compose(compositor_t *comp);

/* Cursor Management */
int  compositor_set_cursor(compositor_t *comp, int32_t x, int32_t y, bool visible);

/* Telemetry & Metrics */
int  compositor_get_stats(const compositor_t *comp, compositor_stats_t *out_stats);
int  compositor_reset_stats(compositor_t *comp);

#endif /* ZEFITE_VIDEO_COMPOSITOR_H */
