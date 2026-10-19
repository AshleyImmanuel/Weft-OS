#ifndef ZEFITE_VIDEO_WORKSPACE_H
#define ZEFITE_VIDEO_WORKSPACE_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/video/surface.h"
#include "zefite/video/compositor.h"

#define WORKSPACE_MAX                4
#define WORKSPACE_ALL                0xFF
#define SNAP_THRESHOLD_PIXELS        16
#define TILING_DEFAULT_GAP           4
#define TILING_MASTER_RATIO_PCT      55
#define WORKSPACE_MAX_WINDOWS        COMPOSITOR_MAX_WINDOWS
#define WORKSPACE_NAME_MAX           32

/* Window Snapping Target Zones */
typedef enum snap_target {
    SNAP_TARGET_NONE         = 0,
    SNAP_TARGET_LEFT_HALF    = 1,
    SNAP_TARGET_RIGHT_HALF   = 2,
    SNAP_TARGET_TOP_MAX      = 3,
    SNAP_TARGET_TOP_LEFT     = 4,
    SNAP_TARGET_TOP_RIGHT    = 5,
    SNAP_TARGET_BOTTOM_LEFT  = 6,
    SNAP_TARGET_BOTTOM_RIGHT = 7
} snap_target_t;

/* Automated Tiling Layout Modes */
typedef enum tiling_mode {
    TILING_MODE_FLOAT            = 0,
    TILING_MODE_SPLIT_VERTICAL   = 1,
    TILING_MODE_SPLIT_HORIZONTAL = 2,
    TILING_MODE_GRID             = 3,
    TILING_MODE_MASTER_STACK     = 4
} tiling_mode_t;

/* Per-Window Workspace State */
typedef struct workspace_window_state {
    uint32_t      win_id;
    uint8_t       workspace_idx;
    bool          is_sticky;
    snap_target_t current_snap;
    rect_t        unsnapped_bounds;
    bool          active;
} workspace_window_state_t;

/* Metadata per Workspace */
typedef struct workspace_info {
    char          name[WORKSPACE_NAME_MAX];
    uint32_t      window_count;
    tiling_mode_t tiling_mode;
} workspace_info_t;

/* Visual Theme for Indicators and Previews */
typedef struct workspace_theme {
    color_t indicator_bg;
    color_t indicator_active_bg;
    color_t indicator_text;
    color_t indicator_active_text;
    color_t snap_preview_border;
    color_t snap_preview_bg;
} workspace_theme_t;

/* Central Workspace & Layout Manager */
typedef struct workspace_mgr {
    compositor_t            *comp;
    rect_t                  work_area;
    uint8_t                 active_workspace;
    uint32_t                snap_threshold;
    uint32_t                tiling_gap;

    workspace_info_t        workspaces[WORKSPACE_MAX];
    workspace_window_state_t window_states[WORKSPACE_MAX_WINDOWS];
    size_t                  window_state_count;

    snap_target_t           active_snap_preview;
    rect_t                  active_snap_rect;
    bool                    show_snap_preview;

    workspace_theme_t       theme;
    spinlock_t              lock;
} workspace_mgr_t;

/* Lifecycle */
int  workspace_mgr_init(workspace_mgr_t *mgr, compositor_t *comp, const rect_t *work_area);
void workspace_mgr_destroy(workspace_mgr_t *mgr);
int  workspace_mgr_set_work_area(workspace_mgr_t *mgr, const rect_t *work_area);
int  workspace_mgr_get_work_area(const workspace_mgr_t *mgr, rect_t *out_work_area);

/* Workspace Navigation */
uint8_t workspace_get_active(const workspace_mgr_t *mgr);
int     workspace_switch(workspace_mgr_t *mgr, uint8_t target_idx);
int     workspace_next(workspace_mgr_t *mgr);
int     workspace_prev(workspace_mgr_t *mgr);

/* Window Registration & Assignment */
int     workspace_register_window(workspace_mgr_t *mgr, uint32_t win_id, uint8_t workspace_idx);
int     workspace_unregister_window(workspace_mgr_t *mgr, uint32_t win_id);
int     workspace_move_window(workspace_mgr_t *mgr, uint32_t win_id, uint8_t target_ws);
int     workspace_set_window_sticky(workspace_mgr_t *mgr, uint32_t win_id, bool sticky);
bool    workspace_is_window_sticky(const workspace_mgr_t *mgr, uint32_t win_id);
uint8_t workspace_get_window_workspace(const workspace_mgr_t *mgr, uint32_t win_id);

/* Snapping Engine */
snap_target_t workspace_detect_snap(const workspace_mgr_t *mgr, int32_t cursor_x, int32_t cursor_y);
int           workspace_calc_snap_rect(const workspace_mgr_t *mgr, snap_target_t target, rect_t *out_rect);
int           workspace_apply_snap(workspace_mgr_t *mgr, uint32_t win_id, snap_target_t target);
int           workspace_restore_snap(workspace_mgr_t *mgr, uint32_t win_id);
int           workspace_update_snap_preview(workspace_mgr_t *mgr, int32_t cursor_x, int32_t cursor_y, bool dragging);

/* Tiling Grid Engine */
int           workspace_set_tiling_mode(workspace_mgr_t *mgr, uint8_t workspace_idx, tiling_mode_t mode);
tiling_mode_t workspace_get_tiling_mode(const workspace_mgr_t *mgr, uint8_t workspace_idx);
int           workspace_apply_tiling_layout(workspace_mgr_t *mgr, uint8_t workspace_idx);

/* Indicator Rendering & Visual Feedback */
int  workspace_render_indicators(workspace_mgr_t *mgr, surface_t *target, const rect_t *strip_rect, const font_t *font);
int  workspace_hit_test_indicators(const workspace_mgr_t *mgr, const rect_t *strip_rect, int32_t x, int32_t y, uint8_t *out_idx);
int  workspace_render_snap_preview(const workspace_mgr_t *mgr, surface_t *target);

#endif /* ZEFITE_VIDEO_WORKSPACE_H */
