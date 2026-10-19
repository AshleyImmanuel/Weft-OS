#include "zefite/video/workspace.h"
#include "zefite/video/font.h"
#include "zefite/kstring.h"

/* Default Theme Colors */
#define DEFAULT_INDICATOR_BG          COLOR_ARGB(0xFF, 0x33, 0x41, 0x55) /* Slate 700 */
#define DEFAULT_INDICATOR_ACTIVE_BG   COLOR_ARGB(0xFF, 0x25, 0x63, 0xEB) /* Vivid Blue 600 */
#define DEFAULT_INDICATOR_TEXT        COLOR_ARGB(0xFF, 0x94, 0xA3, 0xB8) /* Slate 400 */
#define DEFAULT_INDICATOR_ACTIVE_TEXT COLOR_WHITE
#define DEFAULT_SNAP_PREVIEW_BORDER   COLOR_ARGB(0xFF, 0x60, 0xA5, 0xFA) /* Light Blue 400 */
#define DEFAULT_SNAP_PREVIEW_BG       COLOR_ARGB(0x40, 0x3B, 0x82, 0xF6) /* Translucent Blue */

static workspace_window_state_t *workspace_find_window_state(workspace_mgr_t *mgr, uint32_t win_id) {
    if (!mgr || win_id == 0) {
        return NULL;
    }
    for (size_t i = 0; i < WORKSPACE_MAX_WINDOWS; i++) {
        if (mgr->window_states[i].active && mgr->window_states[i].win_id == win_id) {
            return &mgr->window_states[i];
        }
    }
    return NULL;
}

static workspace_window_state_t *workspace_find_or_create_window_state(workspace_mgr_t *mgr, uint32_t win_id) {
    workspace_window_state_t *st = workspace_find_window_state(mgr, win_id);
    if (st) {
        return st;
    }
    for (size_t i = 0; i < WORKSPACE_MAX_WINDOWS; i++) {
        if (!mgr->window_states[i].active) {
            mgr->window_states[i].active = true;
            mgr->window_states[i].win_id = win_id;
            mgr->window_states[i].workspace_idx = mgr->active_workspace;
            mgr->window_states[i].is_sticky = false;
            mgr->window_states[i].current_snap = SNAP_TARGET_NONE;
            mgr->window_states[i].unsnapped_bounds = rect_make(0, 0, 0, 0);
            mgr->window_state_count++;
            return &mgr->window_states[i];
        }
    }
    return NULL;
}

int workspace_mgr_init(workspace_mgr_t *mgr, compositor_t *comp, const rect_t *work_area) {
    if (!mgr) {
        return -EINVAL;
    }

    spinlock_init(&mgr->lock);
    mgr->comp = comp;

    if (work_area && work_area->width > 0 && work_area->height > 0) {
        mgr->work_area = *work_area;
    } else if (comp && comp->target_surface) {
        mgr->work_area = rect_make(0, 0, (int32_t)comp->target_surface->width, (int32_t)comp->target_surface->height);
    } else {
        mgr->work_area = rect_make(0, 0, 800, 600);
    }

    mgr->active_workspace = 0;
    mgr->snap_threshold = SNAP_THRESHOLD_PIXELS;
    mgr->tiling_gap = TILING_DEFAULT_GAP;

    for (uint8_t i = 0; i < WORKSPACE_MAX; i++) {
        mgr->workspaces[i].window_count = 0;
        mgr->workspaces[i].tiling_mode = TILING_MODE_FLOAT;
        kstrncpy(mgr->workspaces[i].name, "Desktop", WORKSPACE_NAME_MAX - 4);
        size_t len = kstrlen(mgr->workspaces[i].name);
        mgr->workspaces[i].name[len] = ' ';
        mgr->workspaces[i].name[len + 1] = (char)('1' + i);
        mgr->workspaces[i].name[len + 2] = '\0';
    }

    for (size_t i = 0; i < WORKSPACE_MAX_WINDOWS; i++) {
        mgr->window_states[i].active = false;
        mgr->window_states[i].win_id = 0;
        mgr->window_states[i].workspace_idx = 0;
        mgr->window_states[i].is_sticky = false;
        mgr->window_states[i].current_snap = SNAP_TARGET_NONE;
        mgr->window_states[i].unsnapped_bounds = rect_make(0, 0, 0, 0);
    }
    mgr->window_state_count = 0;

    mgr->active_snap_preview = SNAP_TARGET_NONE;
    mgr->active_snap_rect = rect_make(0, 0, 0, 0);
    mgr->show_snap_preview = false;

    mgr->theme.indicator_bg = DEFAULT_INDICATOR_BG;
    mgr->theme.indicator_active_bg = DEFAULT_INDICATOR_ACTIVE_BG;
    mgr->theme.indicator_text = DEFAULT_INDICATOR_TEXT;
    mgr->theme.indicator_active_text = DEFAULT_INDICATOR_ACTIVE_TEXT;
    mgr->theme.snap_preview_border = DEFAULT_SNAP_PREVIEW_BORDER;
    mgr->theme.snap_preview_bg = DEFAULT_SNAP_PREVIEW_BG;

    return 0;
}

void workspace_mgr_destroy(workspace_mgr_t *mgr) {
    if (!mgr) {
        return;
    }
    spinlock_acquire(&mgr->lock);
    for (size_t i = 0; i < WORKSPACE_MAX_WINDOWS; i++) {
        mgr->window_states[i].active = false;
    }
    mgr->window_state_count = 0;
    spinlock_release(&mgr->lock);
}

int workspace_mgr_set_work_area(workspace_mgr_t *mgr, const rect_t *work_area) {
    if (!mgr || !work_area || work_area->width <= 0 || work_area->height <= 0) {
        return -EINVAL;
    }
    spinlock_acquire(&mgr->lock);
    mgr->work_area = *work_area;
    spinlock_release(&mgr->lock);
    return 0;
}

int workspace_mgr_get_work_area(const workspace_mgr_t *mgr, rect_t *out_work_area) {
    if (!mgr || !out_work_area) {
        return -EINVAL;
    }
    *out_work_area = mgr->work_area;
    return 0;
}

uint8_t workspace_get_active(const workspace_mgr_t *mgr) {
    if (!mgr) {
        return 0;
    }
    return mgr->active_workspace;
}

int workspace_switch(workspace_mgr_t *mgr, uint8_t target_idx) {
    if (!mgr || target_idx >= WORKSPACE_MAX) {
        return -EINVAL;
    }

    spinlock_acquire(&mgr->lock);
    if (mgr->active_workspace == target_idx) {
        spinlock_release(&mgr->lock);
        return 0;
    }

    mgr->active_workspace = target_idx;

    /* Update window visibility in compositor */
    if (mgr->comp) {
        for (size_t i = 0; i < WORKSPACE_MAX_WINDOWS; i++) {
            if (mgr->window_states[i].active) {
                uint32_t wid = mgr->window_states[i].win_id;
                bool should_be_visible = mgr->window_states[i].is_sticky ||
                                         (mgr->window_states[i].workspace_idx == target_idx);
                compositor_set_window_visibility(mgr->comp, wid, should_be_visible);
            }
        }

        if (mgr->comp->target_surface) {
            rect_t screen = rect_make(0, 0, (int32_t)mgr->comp->target_surface->width, (int32_t)mgr->comp->target_surface->height);
            compositor_damage_screen(mgr->comp, &screen);
        }
    }

    spinlock_release(&mgr->lock);
    return 0;
}

int workspace_next(workspace_mgr_t *mgr) {
    if (!mgr) {
        return -EINVAL;
    }
    uint8_t next_idx = (uint8_t)((mgr->active_workspace + 1) % WORKSPACE_MAX);
    return workspace_switch(mgr, next_idx);
}

int workspace_prev(workspace_mgr_t *mgr) {
    if (!mgr) {
        return -EINVAL;
    }
    uint8_t prev_idx = (uint8_t)((mgr->active_workspace + WORKSPACE_MAX - 1) % WORKSPACE_MAX);
    return workspace_switch(mgr, prev_idx);
}

int workspace_register_window(workspace_mgr_t *mgr, uint32_t win_id, uint8_t workspace_idx) {
    if (!mgr || win_id == 0 || (workspace_idx >= WORKSPACE_MAX && workspace_idx != WORKSPACE_ALL)) {
        return -EINVAL;
    }

    spinlock_acquire(&mgr->lock);
    workspace_window_state_t *st = workspace_find_or_create_window_state(mgr, win_id);
    if (!st) {
        spinlock_release(&mgr->lock);
        return -ENOMEM;
    }

    if (workspace_idx == WORKSPACE_ALL) {
        st->is_sticky = true;
        st->workspace_idx = mgr->active_workspace;
    } else {
        st->is_sticky = false;
        st->workspace_idx = workspace_idx;
    }

    st->current_snap = SNAP_TARGET_NONE;

    /* Cache initial unsnapped bounds from compositor if available */
    if (mgr->comp) {
        window_t *w = NULL;
        if (compositor_get_window(mgr->comp, win_id, &w) == 0 && w) {
            st->unsnapped_bounds = w->bounds;
            bool should_be_visible = st->is_sticky || (st->workspace_idx == mgr->active_workspace);
            compositor_set_window_visibility(mgr->comp, win_id, should_be_visible);
        }
    }

    if (st->workspace_idx < WORKSPACE_MAX) {
        mgr->workspaces[st->workspace_idx].window_count++;
    }

    spinlock_release(&mgr->lock);
    return 0;
}

int workspace_unregister_window(workspace_mgr_t *mgr, uint32_t win_id) {
    if (!mgr || win_id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&mgr->lock);
    workspace_window_state_t *st = workspace_find_window_state(mgr, win_id);
    if (!st) {
        spinlock_release(&mgr->lock);
        return -ENOENT;
    }

    if (st->workspace_idx < WORKSPACE_MAX && mgr->workspaces[st->workspace_idx].window_count > 0) {
        mgr->workspaces[st->workspace_idx].window_count--;
    }

    st->active = false;
    st->win_id = 0;
    if (mgr->window_state_count > 0) {
        mgr->window_state_count--;
    }

    spinlock_release(&mgr->lock);
    return 0;
}

int workspace_move_window(workspace_mgr_t *mgr, uint32_t win_id, uint8_t target_ws) {
    if (!mgr || win_id == 0 || target_ws >= WORKSPACE_MAX) {
        return -EINVAL;
    }

    spinlock_acquire(&mgr->lock);
    workspace_window_state_t *st = workspace_find_window_state(mgr, win_id);
    if (!st) {
        spinlock_release(&mgr->lock);
        return -ENOENT;
    }

    if (st->workspace_idx < WORKSPACE_MAX && mgr->workspaces[st->workspace_idx].window_count > 0) {
        mgr->workspaces[st->workspace_idx].window_count--;
    }

    st->workspace_idx = target_ws;
    st->is_sticky = false;
    mgr->workspaces[target_ws].window_count++;

    if (mgr->comp) {
        bool should_be_visible = (target_ws == mgr->active_workspace);
        compositor_set_window_visibility(mgr->comp, win_id, should_be_visible);
    }

    spinlock_release(&mgr->lock);
    return 0;
}

int workspace_set_window_sticky(workspace_mgr_t *mgr, uint32_t win_id, bool sticky) {
    if (!mgr || win_id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&mgr->lock);
    workspace_window_state_t *st = workspace_find_or_create_window_state(mgr, win_id);
    if (!st) {
        spinlock_release(&mgr->lock);
        return -ENOMEM;
    }

    st->is_sticky = sticky;

    if (mgr->comp && sticky) {
        compositor_set_window_visibility(mgr->comp, win_id, true);
    }

    spinlock_release(&mgr->lock);
    return 0;
}

bool workspace_is_window_sticky(const workspace_mgr_t *mgr, uint32_t win_id) {
    if (!mgr || win_id == 0) {
        return false;
    }
    for (size_t i = 0; i < WORKSPACE_MAX_WINDOWS; i++) {
        if (mgr->window_states[i].active && mgr->window_states[i].win_id == win_id) {
            return mgr->window_states[i].is_sticky;
        }
    }
    return false;
}

uint8_t workspace_get_window_workspace(const workspace_mgr_t *mgr, uint32_t win_id) {
    if (!mgr || win_id == 0) {
        return 0;
    }
    for (size_t i = 0; i < WORKSPACE_MAX_WINDOWS; i++) {
        if (mgr->window_states[i].active && mgr->window_states[i].win_id == win_id) {
            return mgr->window_states[i].workspace_idx;
        }
    }
    return 0;
}

snap_target_t workspace_detect_snap(const workspace_mgr_t *mgr, int32_t cursor_x, int32_t cursor_y) {
    if (!mgr) {
        return SNAP_TARGET_NONE;
    }

    int32_t thresh = (int32_t)mgr->snap_threshold;
    const rect_t *wa = &mgr->work_area;

    bool left   = (cursor_x <= wa->x + thresh);
    bool right  = (cursor_x >= wa->x + wa->width - thresh);
    bool top    = (cursor_y <= wa->y + thresh);
    bool bottom = (cursor_y >= wa->y + wa->height - thresh);

    /* Corner Snapping */
    if (top && left) {
        return SNAP_TARGET_TOP_LEFT;
    }
    if (top && right) {
        return SNAP_TARGET_TOP_RIGHT;
    }
    if (bottom && left) {
        return SNAP_TARGET_BOTTOM_LEFT;
    }
    if (bottom && right) {
        return SNAP_TARGET_BOTTOM_RIGHT;
    }

    /* Edge Snapping */
    if (top) {
        return SNAP_TARGET_TOP_MAX;
    }
    if (left) {
        return SNAP_TARGET_LEFT_HALF;
    }
    if (right) {
        return SNAP_TARGET_RIGHT_HALF;
    }

    return SNAP_TARGET_NONE;
}

int workspace_calc_snap_rect(const workspace_mgr_t *mgr, snap_target_t target, rect_t *out_rect) {
    if (!mgr || !out_rect) {
        return -EINVAL;
    }

    const rect_t *wa = &mgr->work_area;
    int32_t half_w = wa->width / 2;
    int32_t rem_w  = wa->width - half_w;
    int32_t half_h = wa->height / 2;
    int32_t rem_h  = wa->height - half_h;

    switch (target) {
        case SNAP_TARGET_LEFT_HALF:
            *out_rect = rect_make(wa->x, wa->y, half_w, wa->height);
            break;
        case SNAP_TARGET_RIGHT_HALF:
            *out_rect = rect_make(wa->x + half_w, wa->y, rem_w, wa->height);
            break;
        case SNAP_TARGET_TOP_MAX:
            *out_rect = rect_make(wa->x, wa->y, wa->width, wa->height);
            break;
        case SNAP_TARGET_TOP_LEFT:
            *out_rect = rect_make(wa->x, wa->y, half_w, half_h);
            break;
        case SNAP_TARGET_TOP_RIGHT:
            *out_rect = rect_make(wa->x + half_w, wa->y, rem_w, half_h);
            break;
        case SNAP_TARGET_BOTTOM_LEFT:
            *out_rect = rect_make(wa->x, wa->y + half_h, half_w, rem_h);
            break;
        case SNAP_TARGET_BOTTOM_RIGHT:
            *out_rect = rect_make(wa->x + half_w, wa->y + half_h, rem_w, rem_h);
            break;
        case SNAP_TARGET_NONE:
        default:
            *out_rect = rect_make(0, 0, 0, 0);
            return -ENOENT;
    }

    return 0;
}

int workspace_apply_snap(workspace_mgr_t *mgr, uint32_t win_id, snap_target_t target) {
    if (!mgr || win_id == 0 || target == SNAP_TARGET_NONE) {
        return -EINVAL;
    }

    rect_t snap_rect;
    int rc = workspace_calc_snap_rect(mgr, target, &snap_rect);
    if (rc != 0) {
        return rc;
    }

    spinlock_acquire(&mgr->lock);
    workspace_window_state_t *st = workspace_find_or_create_window_state(mgr, win_id);
    if (!st) {
        spinlock_release(&mgr->lock);
        return -ENOMEM;
    }

    /* Cache pre-snap geometry if previously unsnapped */
    if (st->current_snap == SNAP_TARGET_NONE && mgr->comp) {
        window_t *w = NULL;
        if (compositor_get_window(mgr->comp, win_id, &w) == 0 && w) {
            st->unsnapped_bounds = w->bounds;
        }
    }

    st->current_snap = target;

    if (mgr->comp) {
        compositor_move_window(mgr->comp, win_id, snap_rect.x, snap_rect.y);
        compositor_resize_window(mgr->comp, win_id, snap_rect.width, snap_rect.height);
    }

    spinlock_release(&mgr->lock);
    return 0;
}

int workspace_restore_snap(workspace_mgr_t *mgr, uint32_t win_id) {
    if (!mgr || win_id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&mgr->lock);
    workspace_window_state_t *st = workspace_find_window_state(mgr, win_id);
    if (!st || st->current_snap == SNAP_TARGET_NONE) {
        spinlock_release(&mgr->lock);
        return 0; /* Nothing to restore */
    }

    rect_t restore_bounds = st->unsnapped_bounds;
    st->current_snap = SNAP_TARGET_NONE;

    if (mgr->comp && restore_bounds.width > 0 && restore_bounds.height > 0) {
        compositor_move_window(mgr->comp, win_id, restore_bounds.x, restore_bounds.y);
        compositor_resize_window(mgr->comp, win_id, restore_bounds.width, restore_bounds.height);
    }

    spinlock_release(&mgr->lock);
    return 0;
}

int workspace_update_snap_preview(workspace_mgr_t *mgr, int32_t cursor_x, int32_t cursor_y, bool dragging) {
    if (!mgr) {
        return -EINVAL;
    }

    spinlock_acquire(&mgr->lock);
    if (!dragging) {
        mgr->show_snap_preview = false;
        mgr->active_snap_preview = SNAP_TARGET_NONE;
        spinlock_release(&mgr->lock);
        return 0;
    }

    snap_target_t target = workspace_detect_snap(mgr, cursor_x, cursor_y);
    if (target != SNAP_TARGET_NONE) {
        mgr->active_snap_preview = target;
        workspace_calc_snap_rect(mgr, target, &mgr->active_snap_rect);
        mgr->show_snap_preview = true;
    } else {
        mgr->active_snap_preview = SNAP_TARGET_NONE;
        mgr->show_snap_preview = false;
    }

    spinlock_release(&mgr->lock);
    return 0;
}

int workspace_set_tiling_mode(workspace_mgr_t *mgr, uint8_t workspace_idx, tiling_mode_t mode) {
    if (!mgr || workspace_idx >= WORKSPACE_MAX) {
        return -EINVAL;
    }
    spinlock_acquire(&mgr->lock);
    mgr->workspaces[workspace_idx].tiling_mode = mode;
    spinlock_release(&mgr->lock);
    return 0;
}

tiling_mode_t workspace_get_tiling_mode(const workspace_mgr_t *mgr, uint8_t workspace_idx) {
    if (!mgr || workspace_idx >= WORKSPACE_MAX) {
        return TILING_MODE_FLOAT;
    }
    return mgr->workspaces[workspace_idx].tiling_mode;
}

int workspace_apply_tiling_layout(workspace_mgr_t *mgr, uint8_t workspace_idx) {
    if (!mgr || workspace_idx >= WORKSPACE_MAX || !mgr->comp) {
        return -EINVAL;
    }

    spinlock_acquire(&mgr->lock);
    tiling_mode_t mode = mgr->workspaces[workspace_idx].tiling_mode;
    if (mode == TILING_MODE_FLOAT) {
        spinlock_release(&mgr->lock);
        return 0;
    }

    /* Collect visible, non-minimized windows for workspace */
    uint32_t win_list[WORKSPACE_MAX_WINDOWS];
    size_t count = 0;

    for (size_t i = 0; i < WORKSPACE_MAX_WINDOWS; i++) {
        if (mgr->window_states[i].active &&
            (mgr->window_states[i].is_sticky || mgr->window_states[i].workspace_idx == workspace_idx)) {
            uint32_t wid = mgr->window_states[i].win_id;
            window_t *w = NULL;
            if (compositor_get_window(mgr->comp, wid, &w) == 0 && w) {
                if ((w->flags & WINDOW_FLAG_VISIBLE) && !(w->flags & WINDOW_FLAG_MINIMIZED)) {
                    win_list[count++] = wid;
                }
            }
        }
    }

    if (count == 0) {
        spinlock_release(&mgr->lock);
        return 0;
    }

    const rect_t *wa = &mgr->work_area;
    int32_t gap = (int32_t)mgr->tiling_gap;

    if (mode == TILING_MODE_SPLIT_VERTICAL) {
        int32_t total_gaps = gap * (int32_t)(count + 1);
        int32_t avail_w = wa->width - total_gaps;
        if (avail_w < (int32_t)count * 40) avail_w = (int32_t)count * 40;
        int32_t col_w = avail_w / (int32_t)count;
        int32_t h = wa->height - 2 * gap;

        for (size_t i = 0; i < count; i++) {
            int32_t x = wa->x + gap + (int32_t)i * (col_w + gap);
            int32_t y = wa->y + gap;
            compositor_move_window(mgr->comp, win_list[i], x, y);
            compositor_resize_window(mgr->comp, win_list[i], col_w, h);
        }
    } else if (mode == TILING_MODE_SPLIT_HORIZONTAL) {
        int32_t total_gaps = gap * (int32_t)(count + 1);
        int32_t avail_h = wa->height - total_gaps;
        if (avail_h < (int32_t)count * 40) avail_h = (int32_t)count * 40;
        int32_t row_h = avail_h / (int32_t)count;
        int32_t w = wa->width - 2 * gap;

        for (size_t i = 0; i < count; i++) {
            int32_t x = wa->x + gap;
            int32_t y = wa->y + gap + (int32_t)i * (row_h + gap);
            compositor_move_window(mgr->comp, win_list[i], x, y);
            compositor_resize_window(mgr->comp, win_list[i], w, row_h);
        }
    } else if (mode == TILING_MODE_GRID) {
        if (count == 1) {
            int32_t x = wa->x + gap;
            int32_t y = wa->y + gap;
            int32_t w = wa->width - 2 * gap;
            int32_t h = wa->height - 2 * gap;
            compositor_move_window(mgr->comp, win_list[0], x, y);
            compositor_resize_window(mgr->comp, win_list[0], w, h);
        } else if (count == 2) {
            int32_t half_w = (wa->width - 3 * gap) / 2;
            int32_t h = wa->height - 2 * gap;
            compositor_move_window(mgr->comp, win_list[0], wa->x + gap, wa->y + gap);
            compositor_resize_window(mgr->comp, win_list[0], half_w, h);

            compositor_move_window(mgr->comp, win_list[1], wa->x + 2 * gap + half_w, wa->y + gap);
            compositor_resize_window(mgr->comp, win_list[1], half_w, h);
        } else {
            /* 3 or 4 windows in 2x2 grid */
            int32_t half_w = (wa->width - 3 * gap) / 2;
            int32_t half_h = (wa->height - 3 * gap) / 2;

            /* Quadrant 0: Top-Left */
            compositor_move_window(mgr->comp, win_list[0], wa->x + gap, wa->y + gap);
            compositor_resize_window(mgr->comp, win_list[0], half_w, half_h);

            /* Quadrant 1: Top-Right */
            compositor_move_window(mgr->comp, win_list[1], wa->x + 2 * gap + half_w, wa->y + gap);
            compositor_resize_window(mgr->comp, win_list[1], half_w, half_h);

            /* Quadrant 2: Bottom-Left */
            compositor_move_window(mgr->comp, win_list[2], wa->x + gap, wa->y + 2 * gap + half_h);
            compositor_resize_window(mgr->comp, win_list[2], half_w, half_h);

            /* Quadrant 3: Bottom-Right */
            if (count >= 4) {
                compositor_move_window(mgr->comp, win_list[3], wa->x + 2 * gap + half_w, wa->y + 2 * gap + half_h);
                compositor_resize_window(mgr->comp, win_list[3], half_w, half_h);
            }
        }
    } else if (mode == TILING_MODE_MASTER_STACK) {
        if (count == 1) {
            int32_t x = wa->x + gap;
            int32_t y = wa->y + gap;
            int32_t w = wa->width - 2 * gap;
            int32_t h = wa->height - 2 * gap;
            compositor_move_window(mgr->comp, win_list[0], x, y);
            compositor_resize_window(mgr->comp, win_list[0], w, h);
        } else {
            int32_t total_w = wa->width - 3 * gap;
            int32_t master_w = (total_w * TILING_MASTER_RATIO_PCT) / 100;
            int32_t stack_w = total_w - master_w;
            int32_t total_h = wa->height - 2 * gap;

            /* Master Window (index 0) */
            compositor_move_window(mgr->comp, win_list[0], wa->x + gap, wa->y + gap);
            compositor_resize_window(mgr->comp, win_list[0], master_w, total_h);

            /* Stack Windows (indices 1 to count-1) */
            size_t stack_count = count - 1;
            int32_t stack_gaps = gap * (int32_t)(stack_count - 1);
            int32_t avail_stack_h = total_h - stack_gaps;
            int32_t item_h = avail_stack_h / (int32_t)stack_count;

            for (size_t i = 1; i < count; i++) {
                int32_t x = wa->x + 2 * gap + master_w;
                int32_t y = wa->y + gap + (int32_t)(i - 1) * (item_h + gap);
                compositor_move_window(mgr->comp, win_list[i], x, y);
                compositor_resize_window(mgr->comp, win_list[i], stack_w, item_h);
            }
        }
    }

    spinlock_release(&mgr->lock);
    return 0;
}

int workspace_render_indicators(workspace_mgr_t *mgr, surface_t *target, const rect_t *strip_rect, const font_t *font) {
    if (!mgr || !target || !strip_rect || strip_rect->width <= 0 || strip_rect->height <= 0) {
        return -EINVAL;
    }

    const font_t *f = font ? font : font_get_default();
    int32_t btn_gap = 4;
    int32_t total_gap = btn_gap * (WORKSPACE_MAX - 1);
    int32_t avail_w = strip_rect->width - total_gap;
    int32_t btn_w = avail_w / WORKSPACE_MAX;
    if (btn_w < 16) btn_w = 16;

    for (uint8_t i = 0; i < WORKSPACE_MAX; i++) {
        int32_t bx = strip_rect->x + (int32_t)i * (btn_w + btn_gap);
        int32_t by = strip_rect->y;
        rect_t btn_rect = rect_make(bx, by, btn_w, strip_rect->height);

        bool is_active = (mgr->active_workspace == i);
        color_t bg_col = is_active ? mgr->theme.indicator_active_bg : mgr->theme.indicator_bg;
        color_t fg_col = is_active ? mgr->theme.indicator_active_text : mgr->theme.indicator_text;

        surface_fill_rect(target, &btn_rect, bg_col);

        /* Draw number label */
        char lbl[2];
        lbl[0] = (char)('1' + i);
        lbl[1] = '\0';

        int32_t text_x = bx + (btn_w - 8) / 2;
        int32_t text_y = by + (strip_rect->height - 12) / 2;
        if (text_x < bx) text_x = bx;
        if (text_y < by) text_y = by;

        if (f) {
            surface_draw_string(target, text_x, text_y, lbl, f, fg_col, COLOR_BLACK, true, NULL);
        }
    }

    return 0;
}

int workspace_hit_test_indicators(const workspace_mgr_t *mgr, const rect_t *strip_rect, int32_t x, int32_t y, uint8_t *out_idx) {
    if (!mgr || !strip_rect || !out_idx) {
        return -EINVAL;
    }

    if (!rect_contains_point(strip_rect, x, y)) {
        return -ENOENT;
    }

    int32_t btn_gap = 4;
    int32_t total_gap = btn_gap * (WORKSPACE_MAX - 1);
    int32_t avail_w = strip_rect->width - total_gap;
    int32_t btn_w = avail_w / WORKSPACE_MAX;
    if (btn_w < 16) btn_w = 16;

    for (uint8_t i = 0; i < WORKSPACE_MAX; i++) {
        int32_t bx = strip_rect->x + (int32_t)i * (btn_w + btn_gap);
        rect_t btn_rect = rect_make(bx, strip_rect->y, btn_w, strip_rect->height);
        if (rect_contains_point(&btn_rect, x, y)) {
            *out_idx = i;
            return 0;
        }
    }

    return -ENOENT;
}

int workspace_render_snap_preview(const workspace_mgr_t *mgr, surface_t *target) {
    if (!mgr || !target) {
        return -EINVAL;
    }

    if (!mgr->show_snap_preview || mgr->active_snap_preview == SNAP_TARGET_NONE) {
        return 0;
    }

    surface_fill_rect(target, &mgr->active_snap_rect, mgr->theme.snap_preview_bg);
    surface_draw_rect(target, &mgr->active_snap_rect, mgr->theme.snap_preview_border, 2);

    return 0;
}
