#include "zefite/video/compositor.h"
#include "zefite/kstring.h"

/* Default Color Scheme (Modern Sleek Palette) */
#define DEFAULT_BG_COLOR             COLOR_ARGB(0xFF, 0x1E, 0x29, 0x3B) /* Slate Blue Background */
#define DEFAULT_TB_ACTIVE_BG         COLOR_ARGB(0xFF, 0x25, 0x63, 0xEB) /* Vivid Blue */
#define DEFAULT_TB_INACTIVE_BG       COLOR_ARGB(0xFF, 0x47, 0x55, 0x69) /* Muted Slate */
#define DEFAULT_TB_TEXT_ACTIVE       COLOR_WHITE
#define DEFAULT_TB_TEXT_INACTIVE     COLOR_LIGHT_GRAY
#define DEFAULT_BORDER_ACTIVE        COLOR_ARGB(0xFF, 0x3B, 0x82, 0xF6) /* Light Blue Border */
#define DEFAULT_BORDER_INACTIVE      COLOR_ARGB(0xFF, 0x64, 0x74, 0x8B) /* Slate Border */
#define DEFAULT_CLIENT_BG            COLOR_ARGB(0xFF, 0x0F, 0x17, 0x2A) /* Deep Slate Client */
#define DEFAULT_BTN_CLOSE_BG         COLOR_ARGB(0xFF, 0xEF, 0x44, 0x44) /* Red Close Button */
#define DEFAULT_BTN_CLOSE_FG         COLOR_WHITE
#define DEFAULT_CURSOR_COLOR         COLOR_WHITE

/* Software Arrow Cursor Bitmap (12x18) */
static const uint16_t s_cursor_arrow[18] = {
    0b100000000000,
    0b110000000000,
    0b111000000000,
    0b111100000000,
    0b111110000000,
    0b111111000000,
    0b111111100000,
    0b111111110000,
    0b111111111000,
    0b111111111100,
    0b111111000000,
    0b110111100000,
    0b100011110000,
    0b000001111000,
    0b000001111000,
    0b000000111100,
    0b000000111100,
    0b000000011000
};

/* Forward Declarations */
static void compositor_calc_client_bounds(const window_t *win, const window_theme_t *theme, rect_t *out_client);
static window_t *compositor_find_window(compositor_t *comp, uint32_t win_id);
static void compositor_render_decorations(surface_t *target, const window_t *win, const window_theme_t *theme, const font_t *font, bool is_focused, const rect_t *clip_rect);
static void compositor_render_cursor_internal(surface_t *target, int32_t cx, int32_t cy, color_t color, const rect_t *clip_rect);

int compositor_init(compositor_t *comp, surface_t *target_surface, damage_region_t *target_damage, input_pipeline_t *input_pipe) {
    if (!comp) {
        return -EINVAL;
    }

    spinlock_init(&comp->lock);
    comp->target_surface = target_surface;
    comp->target_damage = target_damage;
    comp->input_pipe = input_pipe;
    comp->font = font_get_default();

    for (size_t i = 0; i < COMPOSITOR_MAX_WINDOWS; i++) {
        comp->windows[i].active = false;
        comp->windows[i].id = 0;
        comp->window_ids_z[i] = 0;
    }

    comp->window_count = 0;
    comp->active_window_id = 0;
    comp->next_window_id = 1;

    comp->background_color = DEFAULT_BG_COLOR;

    comp->theme.titlebar_height = WINDOW_DEFAULT_TITLEBAR_HEIGHT;
    comp->theme.border_width = WINDOW_DEFAULT_BORDER_WIDTH;
    comp->theme.titlebar_active_bg = DEFAULT_TB_ACTIVE_BG;
    comp->theme.titlebar_inactive_bg = DEFAULT_TB_INACTIVE_BG;
    comp->theme.titlebar_text_active = DEFAULT_TB_TEXT_ACTIVE;
    comp->theme.titlebar_text_inactive = DEFAULT_TB_TEXT_INACTIVE;
    comp->theme.border_active = DEFAULT_BORDER_ACTIVE;
    comp->theme.border_inactive = DEFAULT_BORDER_INACTIVE;
    comp->theme.client_bg = DEFAULT_CLIENT_BG;
    comp->theme.btn_close_bg = DEFAULT_BTN_CLOSE_BG;
    comp->theme.btn_close_fg = DEFAULT_BTN_CLOSE_FG;

    comp->is_dragging = false;
    comp->drag_window_id = 0;
    comp->drag_offset_x = 0;
    comp->drag_offset_y = 0;

    comp->cursor_visible = true;
    comp->cursor_pos.x = target_surface ? (int32_t)(target_surface->width / 2) : 0;
    comp->cursor_pos.y = target_surface ? (int32_t)(target_surface->height / 2) : 0;
    comp->cursor_color = DEFAULT_CURSOR_COLOR;

    kmemset(&comp->stats, 0, sizeof(comp->stats));

    return 0;
}

void compositor_destroy(compositor_t *comp) {
    if (!comp) {
        return;
    }

    spinlock_acquire(&comp->lock);
    for (size_t i = 0; i < COMPOSITOR_MAX_WINDOWS; i++) {
        if (comp->windows[i].active) {
            surface_destroy(&comp->windows[i].client_surface);
            comp->windows[i].active = false;
            comp->windows[i].id = 0;
        }
        comp->window_ids_z[i] = 0;
    }
    comp->window_count = 0;
    comp->active_window_id = 0;
    spinlock_release(&comp->lock);
}

int compositor_set_background_color(compositor_t *comp, color_t color) {
    if (!comp) {
        return -EINVAL;
    }
    spinlock_acquire(&comp->lock);
    comp->background_color = color;
    if (comp->target_surface) {
        rect_t screen = rect_make(0, 0, (int32_t)comp->target_surface->width, (int32_t)comp->target_surface->height);
        if (comp->target_damage) {
            damage_region_add(comp->target_damage, &screen, &screen);
        }
    }
    spinlock_release(&comp->lock);
    return 0;
}

int compositor_set_theme(compositor_t *comp, const window_theme_t *theme) {
    if (!comp || !theme) {
        return -EINVAL;
    }
    spinlock_acquire(&comp->lock);
    comp->theme = *theme;
    /* Recalculate client bounds for decorated windows */
    for (size_t i = 0; i < COMPOSITOR_MAX_WINDOWS; i++) {
        if (comp->windows[i].active && (comp->windows[i].flags & WINDOW_FLAG_DECORATED)) {
            compositor_calc_client_bounds(&comp->windows[i], &comp->theme, &comp->windows[i].client_bounds);
        }
    }
    spinlock_release(&comp->lock);
    return 0;
}

static void compositor_calc_client_bounds(const window_t *win, const window_theme_t *theme, rect_t *out_client) {
    if (!win || !theme || !out_client) {
        return;
    }

    if (win->flags & WINDOW_FLAG_DECORATED) {
        out_client->x = win->bounds.x + (int32_t)theme->border_width;
        out_client->y = win->bounds.y + (int32_t)(theme->border_width + theme->titlebar_height);
        out_client->width = win->bounds.width - (int32_t)(2 * theme->border_width);
        out_client->height = win->bounds.height - (int32_t)(2 * theme->border_width + theme->titlebar_height);
    } else {
        out_client->x = win->bounds.x;
        out_client->y = win->bounds.y;
        out_client->width = win->bounds.width;
        out_client->height = win->bounds.height;
    }

    if (out_client->width < 1) out_client->width = 1;
    if (out_client->height < 1) out_client->height = 1;
}

static window_t *compositor_find_window(compositor_t *comp, uint32_t win_id) {
    if (!comp || win_id == 0) {
        return NULL;
    }
    for (size_t i = 0; i < COMPOSITOR_MAX_WINDOWS; i++) {
        if (comp->windows[i].active && comp->windows[i].id == win_id) {
            return &comp->windows[i];
        }
    }
    return NULL;
}

int compositor_create_window(compositor_t *comp, const char *title, int32_t x, int32_t y, int32_t width, int32_t height, uint32_t flags, uint32_t *out_win_id) {
    if (!comp || width <= 0 || height <= 0 || !out_win_id) {
        return -EINVAL;
    }

    spinlock_acquire(&comp->lock);

    if (comp->window_count >= COMPOSITOR_MAX_WINDOWS) {
        spinlock_release(&comp->lock);
        return -ENOMEM;
    }

    /* Find free slot */
    window_t *win = NULL;
    for (size_t i = 0; i < COMPOSITOR_MAX_WINDOWS; i++) {
        if (!comp->windows[i].active) {
            win = &comp->windows[i];
            break;
        }
    }

    if (!win) {
        spinlock_release(&comp->lock);
        return -ENOMEM;
    }

    uint32_t new_id = comp->next_window_id++;
    win->id = new_id;
    win->active = true;

    /* Copy title */
    if (title) {
        kstrncpy(win->title, title, WINDOW_TITLE_MAX_LEN - 1);
        win->title[WINDOW_TITLE_MAX_LEN - 1] = '\0';
    } else {
        kstrncpy(win->title, "Window", WINDOW_TITLE_MAX_LEN - 1);
        win->title[WINDOW_TITLE_MAX_LEN - 1] = '\0';
    }

    win->bounds = rect_make(x, y, width, height);
    win->saved_bounds = win->bounds;
    win->flags = flags | WINDOW_FLAG_VISIBLE;

    compositor_calc_client_bounds(win, &comp->theme, &win->client_bounds);

    /* Allocate client backing store */
    pixel_format_t fmt = (win->flags & WINDOW_FLAG_ALPHA) ? PIXEL_FORMAT_RGBA8888 :
                         (comp->target_surface ? comp->target_surface->format : PIXEL_FORMAT_BGRA8888);

    int rc = surface_create(&win->client_surface, (uint32_t)win->client_bounds.width, (uint32_t)win->client_bounds.height, fmt);
    if (rc != 0) {
        win->active = false;
        win->id = 0;
        spinlock_release(&comp->lock);
        return rc;
    }

    /* Clear client surface with background */
    surface_clear(&win->client_surface, comp->theme.client_bg);

    damage_region_init(&win->damage);
    damage_region_mark_full(&win->damage, &win->client_bounds);

    /* Put at top of Z-stack */
    comp->window_ids_z[comp->window_count] = new_id;
    win->z_order = (int32_t)comp->window_count;
    comp->window_count++;

    /* Activate focus */
    for (size_t i = 0; i < COMPOSITOR_MAX_WINDOWS; i++) {
        if (comp->windows[i].active) {
            comp->windows[i].flags &= ~WINDOW_FLAG_FOCUSED;
        }
    }
    win->flags |= WINDOW_FLAG_FOCUSED;
    comp->active_window_id = new_id;

    /* Synchronize with input pipeline */
    if (comp->input_pipe) {
        input_pipeline_register_surface(comp->input_pipe, new_id, &win->bounds, win->z_order);
        input_pipeline_set_focus(comp->input_pipe, new_id);
    }

    /* Mark screen damaged */
    if (comp->target_damage && comp->target_surface) {
        rect_t screen = rect_make(0, 0, (int32_t)comp->target_surface->width, (int32_t)comp->target_surface->height);
        damage_region_add(comp->target_damage, &win->bounds, &screen);
    }

    *out_win_id = new_id;

    spinlock_release(&comp->lock);
    return 0;
}

int compositor_destroy_window(compositor_t *comp, uint32_t win_id) {
    if (!comp || win_id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&comp->lock);

    window_t *win = compositor_find_window(comp, win_id);
    if (!win) {
        spinlock_release(&comp->lock);
        return -ENOENT;
    }

    rect_t old_bounds = win->bounds;

    /* Unregister from input pipeline */
    if (comp->input_pipe) {
        input_pipeline_unregister_surface(comp->input_pipe, win_id);
    }

    /* Destroy backing surface */
    surface_destroy(&win->client_surface);
    win->active = false;
    win->id = 0;

    /* Remove from Z-order array */
    size_t z_idx = comp->window_count;
    for (size_t i = 0; i < comp->window_count; i++) {
        if (comp->window_ids_z[i] == win_id) {
            z_idx = i;
            break;
        }
    }

    if (z_idx < comp->window_count) {
        for (size_t i = z_idx; i + 1 < comp->window_count; i++) {
            comp->window_ids_z[i] = comp->window_ids_z[i + 1];
            window_t *w = compositor_find_window(comp, comp->window_ids_z[i]);
            if (w) {
                w->z_order = (int32_t)i;
                if (comp->input_pipe) {
                    input_pipeline_register_surface(comp->input_pipe, w->id, &w->bounds, w->z_order);
                }
            }
        }
        comp->window_ids_z[comp->window_count - 1] = 0;
        comp->window_count--;
    }

    /* Reset drag state if destroying dragged window */
    if (comp->is_dragging && comp->drag_window_id == win_id) {
        comp->is_dragging = false;
        comp->drag_window_id = 0;
    }

    /* Focus new top-most visible window */
    if (comp->active_window_id == win_id) {
        comp->active_window_id = 0;
        for (int i = (int)comp->window_count - 1; i >= 0; i--) {
            window_t *top_w = compositor_find_window(comp, comp->window_ids_z[i]);
            if (top_w && (top_w->flags & WINDOW_FLAG_VISIBLE) && !(top_w->flags & WINDOW_FLAG_MINIMIZED)) {
                top_w->flags |= WINDOW_FLAG_FOCUSED;
                comp->active_window_id = top_w->id;
                if (comp->input_pipe) {
                    input_pipeline_set_focus(comp->input_pipe, top_w->id);
                }
                break;
            }
        }
    }

    /* Mark screen damaged */
    if (comp->target_damage && comp->target_surface) {
        rect_t screen = rect_make(0, 0, (int32_t)comp->target_surface->width, (int32_t)comp->target_surface->height);
        damage_region_add(comp->target_damage, &old_bounds, &screen);
    }

    spinlock_release(&comp->lock);
    return 0;
}

int compositor_get_window(compositor_t *comp, uint32_t win_id, window_t **out_win) {
    if (!comp || win_id == 0 || !out_win) {
        return -EINVAL;
    }

    spinlock_acquire(&comp->lock);
    window_t *w = compositor_find_window(comp, win_id);
    if (!w) {
        spinlock_release(&comp->lock);
        return -ENOENT;
    }
    *out_win = w;
    spinlock_release(&comp->lock);
    return 0;
}

int compositor_set_window_title(compositor_t *comp, uint32_t win_id, const char *title) {
    if (!comp || win_id == 0 || !title) {
        return -EINVAL;
    }

    spinlock_acquire(&comp->lock);
    window_t *w = compositor_find_window(comp, win_id);
    if (!w) {
        spinlock_release(&comp->lock);
        return -ENOENT;
    }

    kstrncpy(w->title, title, WINDOW_TITLE_MAX_LEN - 1);
    w->title[WINDOW_TITLE_MAX_LEN - 1] = '\0';

    /* Damage titlebar */
    if (comp->target_damage && comp->target_surface) {
        rect_t screen = rect_make(0, 0, (int32_t)comp->target_surface->width, (int32_t)comp->target_surface->height);
        rect_t tb_rect = rect_make(w->bounds.x, w->bounds.y, w->bounds.width, (int32_t)(comp->theme.titlebar_height + comp->theme.border_width));
        damage_region_add(comp->target_damage, &tb_rect, &screen);
    }

    spinlock_release(&comp->lock);
    return 0;
}

int compositor_move_window(compositor_t *comp, uint32_t win_id, int32_t new_x, int32_t new_y) {
    if (!comp || win_id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&comp->lock);
    window_t *w = compositor_find_window(comp, win_id);
    if (!w) {
        spinlock_release(&comp->lock);
        return -ENOENT;
    }

    rect_t old_bounds = w->bounds;
    int32_t dx = new_x - w->bounds.x;
    int32_t dy = new_y - w->bounds.y;

    w->bounds.x = new_x;
    w->bounds.y = new_y;
    w->client_bounds.x += dx;
    w->client_bounds.y += dy;

    if (comp->input_pipe) {
        input_pipeline_update_surface_bounds(comp->input_pipe, win_id, &w->bounds);
    }

    if (comp->target_damage && comp->target_surface) {
        rect_t screen = rect_make(0, 0, (int32_t)comp->target_surface->width, (int32_t)comp->target_surface->height);
        damage_region_add(comp->target_damage, &old_bounds, &screen);
        damage_region_add(comp->target_damage, &w->bounds, &screen);
    }

    spinlock_release(&comp->lock);
    return 0;
}

int compositor_resize_window(compositor_t *comp, uint32_t win_id, int32_t new_width, int32_t new_height) {
    if (!comp || win_id == 0 || new_width <= 0 || new_height <= 0) {
        return -EINVAL;
    }

    spinlock_acquire(&comp->lock);
    window_t *w = compositor_find_window(comp, win_id);
    if (!w) {
        spinlock_release(&comp->lock);
        return -ENOENT;
    }

    rect_t old_bounds = w->bounds;
    w->bounds.width = new_width;
    w->bounds.height = new_height;

    compositor_calc_client_bounds(w, &comp->theme, &w->client_bounds);

    /* Reallocate client surface */
    surface_destroy(&w->client_surface);
    pixel_format_t fmt = (w->flags & WINDOW_FLAG_ALPHA) ? PIXEL_FORMAT_RGBA8888 :
                         (comp->target_surface ? comp->target_surface->format : PIXEL_FORMAT_BGRA8888);

    int rc = surface_create(&w->client_surface, (uint32_t)w->client_bounds.width, (uint32_t)w->client_bounds.height, fmt);
    if (rc != 0) {
        spinlock_release(&comp->lock);
        return rc;
    }
    surface_clear(&w->client_surface, comp->theme.client_bg);

    damage_region_init(&w->damage);
    damage_region_mark_full(&w->damage, &w->client_bounds);

    if (comp->input_pipe) {
        input_pipeline_update_surface_bounds(comp->input_pipe, win_id, &w->bounds);
    }

    if (comp->target_damage && comp->target_surface) {
        rect_t screen = rect_make(0, 0, (int32_t)comp->target_surface->width, (int32_t)comp->target_surface->height);
        damage_region_add(comp->target_damage, &old_bounds, &screen);
        damage_region_add(comp->target_damage, &w->bounds, &screen);
    }

    spinlock_release(&comp->lock);
    return 0;
}

int compositor_set_window_visibility(compositor_t *comp, uint32_t win_id, bool visible) {
    if (!comp || win_id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&comp->lock);
    window_t *w = compositor_find_window(comp, win_id);
    if (!w) {
        spinlock_release(&comp->lock);
        return -ENOENT;
    }

    if (visible) {
        w->flags |= WINDOW_FLAG_VISIBLE;
        w->flags &= ~WINDOW_FLAG_MINIMIZED;
    } else {
        w->flags &= ~WINDOW_FLAG_VISIBLE;
    }

    if (comp->target_damage && comp->target_surface) {
        rect_t screen = rect_make(0, 0, (int32_t)comp->target_surface->width, (int32_t)comp->target_surface->height);
        damage_region_add(comp->target_damage, &w->bounds, &screen);
    }

    spinlock_release(&comp->lock);
    return 0;
}

int compositor_minimize_window(compositor_t *comp, uint32_t win_id) {
    if (!comp || win_id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&comp->lock);
    window_t *w = compositor_find_window(comp, win_id);
    if (!w) {
        spinlock_release(&comp->lock);
        return -ENOENT;
    }

    rect_t old_bounds = w->bounds;
    w->flags |= WINDOW_FLAG_MINIMIZED;
    w->flags &= ~WINDOW_FLAG_VISIBLE;
    w->flags &= ~WINDOW_FLAG_FOCUSED;

    /* Focus next top visible window */
    if (comp->active_window_id == win_id) {
        comp->active_window_id = 0;
        for (int i = (int)comp->window_count - 1; i >= 0; i--) {
            window_t *top_w = compositor_find_window(comp, comp->window_ids_z[i]);
            if (top_w && (top_w->flags & WINDOW_FLAG_VISIBLE) && !(top_w->flags & WINDOW_FLAG_MINIMIZED)) {
                top_w->flags |= WINDOW_FLAG_FOCUSED;
                comp->active_window_id = top_w->id;
                if (comp->input_pipe) {
                    input_pipeline_set_focus(comp->input_pipe, top_w->id);
                }
                break;
            }
        }
    }

    if (comp->target_damage && comp->target_surface) {
        rect_t screen = rect_make(0, 0, (int32_t)comp->target_surface->width, (int32_t)comp->target_surface->height);
        damage_region_add(comp->target_damage, &old_bounds, &screen);
    }

    spinlock_release(&comp->lock);
    return 0;
}

int compositor_maximize_window(compositor_t *comp, uint32_t win_id) {
    if (!comp || win_id == 0 || !comp->target_surface) {
        return -EINVAL;
    }

    spinlock_acquire(&comp->lock);
    window_t *w = compositor_find_window(comp, win_id);
    if (!w) {
        spinlock_release(&comp->lock);
        return -ENOENT;
    }

    if (!(w->flags & WINDOW_FLAG_MAXIMIZED)) {
        w->saved_bounds = w->bounds;
        w->flags |= WINDOW_FLAG_MAXIMIZED;
    }

    rect_t old_bounds = w->bounds;
    w->bounds = rect_make(0, 0, (int32_t)comp->target_surface->width, (int32_t)comp->target_surface->height);
    compositor_calc_client_bounds(w, &comp->theme, &w->client_bounds);

    /* Reallocate client surface */
    surface_destroy(&w->client_surface);
    pixel_format_t fmt = (w->flags & WINDOW_FLAG_ALPHA) ? PIXEL_FORMAT_RGBA8888 :
                         comp->target_surface->format;
    surface_create(&w->client_surface, (uint32_t)w->client_bounds.width, (uint32_t)w->client_bounds.height, fmt);
    surface_clear(&w->client_surface, comp->theme.client_bg);

    if (comp->input_pipe) {
        input_pipeline_update_surface_bounds(comp->input_pipe, win_id, &w->bounds);
    }

    if (comp->target_damage && comp->target_surface) {
        rect_t screen = rect_make(0, 0, (int32_t)comp->target_surface->width, (int32_t)comp->target_surface->height);
        damage_region_add(comp->target_damage, &old_bounds, &screen);
        damage_region_add(comp->target_damage, &w->bounds, &screen);
    }

    spinlock_release(&comp->lock);
    return 0;
}

int compositor_restore_window(compositor_t *comp, uint32_t win_id) {
    if (!comp || win_id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&comp->lock);
    window_t *w = compositor_find_window(comp, win_id);
    if (!w) {
        spinlock_release(&comp->lock);
        return -ENOENT;
    }

    rect_t old_bounds = w->bounds;
    w->bounds = w->saved_bounds;
    w->flags &= ~WINDOW_FLAG_MAXIMIZED;
    w->flags &= ~WINDOW_FLAG_MINIMIZED;
    w->flags |= WINDOW_FLAG_VISIBLE;

    compositor_calc_client_bounds(w, &comp->theme, &w->client_bounds);

    surface_destroy(&w->client_surface);
    pixel_format_t fmt = (w->flags & WINDOW_FLAG_ALPHA) ? PIXEL_FORMAT_RGBA8888 :
                         (comp->target_surface ? comp->target_surface->format : PIXEL_FORMAT_BGRA8888);
    surface_create(&w->client_surface, (uint32_t)w->client_bounds.width, (uint32_t)w->client_bounds.height, fmt);
    surface_clear(&w->client_surface, comp->theme.client_bg);

    if (comp->input_pipe) {
        input_pipeline_update_surface_bounds(comp->input_pipe, win_id, &w->bounds);
    }

    if (comp->target_damage && comp->target_surface) {
        rect_t screen = rect_make(0, 0, (int32_t)comp->target_surface->width, (int32_t)comp->target_surface->height);
        damage_region_add(comp->target_damage, &old_bounds, &screen);
        damage_region_add(comp->target_damage, &w->bounds, &screen);
    }

    spinlock_release(&comp->lock);
    return 0;
}

int compositor_raise_to_top(compositor_t *comp, uint32_t win_id) {
    if (!comp || win_id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&comp->lock);

    window_t *w = compositor_find_window(comp, win_id);
    if (!w) {
        spinlock_release(&comp->lock);
        return -ENOENT;
    }

    size_t z_idx = comp->window_count;
    for (size_t i = 0; i < comp->window_count; i++) {
        if (comp->window_ids_z[i] == win_id) {
            z_idx = i;
            break;
        }
    }

    if (z_idx < comp->window_count - 1) {
        /* Shift windows above down */
        for (size_t i = z_idx; i + 1 < comp->window_count; i++) {
            comp->window_ids_z[i] = comp->window_ids_z[i + 1];
            window_t *win_adj = compositor_find_window(comp, comp->window_ids_z[i]);
            if (win_adj) {
                win_adj->z_order = (int32_t)i;
                if (comp->input_pipe) {
                    input_pipeline_register_surface(comp->input_pipe, win_adj->id, &win_adj->bounds, win_adj->z_order);
                }
            }
        }
        comp->window_ids_z[comp->window_count - 1] = win_id;
        w->z_order = (int32_t)(comp->window_count - 1);
        if (comp->input_pipe) {
            input_pipeline_register_surface(comp->input_pipe, w->id, &w->bounds, w->z_order);
        }
    }

    /* Assign focus */
    for (size_t i = 0; i < COMPOSITOR_MAX_WINDOWS; i++) {
        if (comp->windows[i].active) {
            comp->windows[i].flags &= ~WINDOW_FLAG_FOCUSED;
        }
    }
    w->flags |= WINDOW_FLAG_FOCUSED;
    comp->active_window_id = win_id;

    if (comp->input_pipe) {
        input_pipeline_set_focus(comp->input_pipe, win_id);
    }

    if (comp->target_damage && comp->target_surface) {
        rect_t screen = rect_make(0, 0, (int32_t)comp->target_surface->width, (int32_t)comp->target_surface->height);
        damage_region_add(comp->target_damage, &w->bounds, &screen);
    }

    spinlock_release(&comp->lock);
    return 0;
}

int compositor_lower_to_bottom(compositor_t *comp, uint32_t win_id) {
    if (!comp || win_id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&comp->lock);

    window_t *w = compositor_find_window(comp, win_id);
    if (!w) {
        spinlock_release(&comp->lock);
        return -ENOENT;
    }

    size_t z_idx = comp->window_count;
    for (size_t i = 0; i < comp->window_count; i++) {
        if (comp->window_ids_z[i] == win_id) {
            z_idx = i;
            break;
        }
    }

    if (z_idx > 0 && z_idx < comp->window_count) {
        /* Shift windows below up */
        for (size_t i = z_idx; i > 0; i--) {
            comp->window_ids_z[i] = comp->window_ids_z[i - 1];
            window_t *win_adj = compositor_find_window(comp, comp->window_ids_z[i]);
            if (win_adj) {
                win_adj->z_order = (int32_t)i;
                if (comp->input_pipe) {
                    input_pipeline_register_surface(comp->input_pipe, win_adj->id, &win_adj->bounds, win_adj->z_order);
                }
            }
        }
        comp->window_ids_z[0] = win_id;
        w->z_order = 0;
        if (comp->input_pipe) {
            input_pipeline_register_surface(comp->input_pipe, w->id, &w->bounds, 0);
        }
    }

    if (comp->target_damage && comp->target_surface) {
        rect_t screen = rect_make(0, 0, (int32_t)comp->target_surface->width, (int32_t)comp->target_surface->height);
        damage_region_add(comp->target_damage, &w->bounds, &screen);
    }

    spinlock_release(&comp->lock);
    return 0;
}

int compositor_focus_window(compositor_t *comp, uint32_t win_id) {
    return compositor_raise_to_top(comp, win_id);
}

uint32_t compositor_get_active_window(const compositor_t *comp) {
    if (!comp) {
        return 0;
    }
    return comp->active_window_id;
}

int compositor_hit_test(const compositor_t *comp, int32_t x, int32_t y, uint32_t *out_win_id, int *out_hit_type) {
    if (!comp || !out_win_id || !out_hit_type) {
        return -EINVAL;
    }

    /* Iterate top to bottom */
    for (int i = (int)comp->window_count - 1; i >= 0; i--) {
        uint32_t wid = comp->window_ids_z[i];
        const window_t *w = NULL;
        for (size_t j = 0; j < COMPOSITOR_MAX_WINDOWS; j++) {
            if (comp->windows[j].active && comp->windows[j].id == wid) {
                w = &comp->windows[j];
                break;
            }
        }

        if (!w || !(w->flags & WINDOW_FLAG_VISIBLE) || (w->flags & WINDOW_FLAG_MINIMIZED)) {
            continue;
        }

        if (rect_contains_point(&w->bounds, x, y)) {
            *out_win_id = w->id;

            if (w->flags & WINDOW_FLAG_DECORATED) {
                /* Check Close Button */
                int32_t btn_sz = (int32_t)(comp->theme.titlebar_height - 6);
                if (btn_sz < 10) btn_sz = 10;
                int32_t btn_x = w->bounds.x + w->bounds.width - (int32_t)comp->theme.border_width - btn_sz - 3;
                int32_t btn_y = w->bounds.y + (int32_t)comp->theme.border_width + 3;
                rect_t close_btn = rect_make(btn_x, btn_y, btn_sz, btn_sz);

                if (rect_contains_point(&close_btn, x, y)) {
                    *out_hit_type = WINDOW_HIT_CLOSE;
                    return 0;
                }

                /* Check Titlebar */
                rect_t tb_rect = rect_make(w->bounds.x, w->bounds.y, w->bounds.width, (int32_t)(comp->theme.titlebar_height + comp->theme.border_width));
                if (rect_contains_point(&tb_rect, x, y)) {
                    *out_hit_type = WINDOW_HIT_TITLEBAR;
                    return 0;
                }

                /* Check Client Area */
                if (rect_contains_point(&w->client_bounds, x, y)) {
                    *out_hit_type = WINDOW_HIT_CLIENT;
                    return 0;
                }

                *out_hit_type = WINDOW_HIT_RESIZE;
                return 0;
            } else {
                *out_hit_type = WINDOW_HIT_CLIENT;
                return 0;
            }
        }
    }

    *out_win_id = 0;
    *out_hit_type = WINDOW_HIT_NONE;
    return -ENOENT;
}

int compositor_handle_ui_event(compositor_t *comp, const ui_event_t *ev) {
    if (!comp || !ev) {
        return -EINVAL;
    }

    if (ev->type == UI_EV_MOUSE_MOVE) {
        comp->cursor_pos.x = ev->mouse.x;
        comp->cursor_pos.y = ev->mouse.y;

        if (comp->is_dragging && comp->drag_window_id != 0) {
            int32_t new_x = ev->mouse.x - comp->drag_offset_x;
            int32_t new_y = ev->mouse.y - comp->drag_offset_y;
            compositor_move_window(comp, comp->drag_window_id, new_x, new_y);
            return 0;
        }
    } else if (ev->type == UI_EV_MOUSE_DOWN && (ev->mouse.button == MOUSE_BTN_LEFT)) {
        uint32_t hit_id = 0;
        int hit_type = WINDOW_HIT_NONE;
        int rc = compositor_hit_test(comp, ev->mouse.x, ev->mouse.y, &hit_id, &hit_type);
        if (rc == 0 && hit_id != 0) {
            compositor_focus_window(comp, hit_id);

            if (hit_type == WINDOW_HIT_CLOSE) {
                compositor_destroy_window(comp, hit_id);
                return 0;
            } else if (hit_type == WINDOW_HIT_TITLEBAR) {
                window_t *w = compositor_find_window(comp, hit_id);
                if (w) {
                    comp->is_dragging = true;
                    comp->drag_window_id = hit_id;
                    comp->drag_offset_x = ev->mouse.x - w->bounds.x;
                    comp->drag_offset_y = ev->mouse.y - w->bounds.y;
                    if (comp->input_pipe) {
                        input_pipeline_grab_pointer(comp->input_pipe, hit_id);
                    }
                }
                return 0;
            }
        }
    } else if (ev->type == UI_EV_MOUSE_UP && (ev->mouse.button == MOUSE_BTN_LEFT)) {
        if (comp->is_dragging) {
            comp->is_dragging = false;
            comp->drag_window_id = 0;
            if (comp->input_pipe) {
                input_pipeline_ungrab_pointer(comp->input_pipe);
            }
            return 0;
        }
    }

    return 0;
}

int compositor_damage_window(compositor_t *comp, uint32_t win_id, const rect_t *client_damage) {
    if (!comp || win_id == 0 || !client_damage) {
        return -EINVAL;
    }

    spinlock_acquire(&comp->lock);
    window_t *w = compositor_find_window(comp, win_id);
    if (!w) {
        spinlock_release(&comp->lock);
        return -ENOENT;
    }

    /* Translate client damage coordinates to screen coordinates */
    rect_t screen_damage = rect_make(w->client_bounds.x + client_damage->x,
                                     w->client_bounds.y + client_damage->y,
                                     client_damage->width,
                                     client_damage->height);

    if (comp->target_damage && comp->target_surface) {
        rect_t screen = rect_make(0, 0, (int32_t)comp->target_surface->width, (int32_t)comp->target_surface->height);
        damage_region_add(comp->target_damage, &screen_damage, &screen);
    }

    spinlock_release(&comp->lock);
    return 0;
}

int compositor_damage_screen(compositor_t *comp, const rect_t *screen_rect) {
    if (!comp || !screen_rect) {
        return -EINVAL;
    }

    spinlock_acquire(&comp->lock);
    if (comp->target_damage && comp->target_surface) {
        rect_t screen = rect_make(0, 0, (int32_t)comp->target_surface->width, (int32_t)comp->target_surface->height);
        damage_region_add(comp->target_damage, screen_rect, &screen);
    }
    spinlock_release(&comp->lock);
    return 0;
}

static void compositor_render_decorations(surface_t *target, const window_t *win, const window_theme_t *theme, const font_t *font, bool is_focused, const rect_t *clip_rect) {
    if (!target || !win || !theme) {
        return;
    }

    color_t border_col = is_focused ? theme->border_active : theme->border_inactive;
    color_t tb_bg = is_focused ? theme->titlebar_active_bg : theme->titlebar_inactive_bg;
    color_t tb_fg = is_focused ? theme->titlebar_text_active : theme->titlebar_text_inactive;

    /* 1. Window Frame Border */
    for (uint32_t b = 0; b < theme->border_width; b++) {
        rect_t b_rect = rect_make(win->bounds.x + (int32_t)b,
                                  win->bounds.y + (int32_t)b,
                                  win->bounds.width - (int32_t)(2 * b),
                                  win->bounds.height - (int32_t)(2 * b));
        rect_t draw_clip = rect_intersect(&b_rect, clip_rect);
        if (!rect_is_empty(&draw_clip)) {
            surface_draw_rect(target, &b_rect, border_col, 1);
        }
    }

    /* 2. Titlebar Background */
    rect_t tb_rect = rect_make(win->bounds.x + (int32_t)theme->border_width,
                               win->bounds.y + (int32_t)theme->border_width,
                               win->bounds.width - (int32_t)(2 * theme->border_width),
                               (int32_t)theme->titlebar_height);
    rect_t tb_clip = rect_intersect(&tb_rect, clip_rect);
    if (!rect_is_empty(&tb_clip)) {
        surface_fill_rect(target, &tb_clip, tb_bg);
    }

    /* 3. Titlebar Close Button */
    int32_t btn_sz = (int32_t)(theme->titlebar_height - 6);
    if (btn_sz < 10) btn_sz = 10;
    int32_t btn_x = win->bounds.x + win->bounds.width - (int32_t)theme->border_width - btn_sz - 3;
    int32_t btn_y = win->bounds.y + (int32_t)theme->border_width + 3;
    rect_t btn_rect = rect_make(btn_x, btn_y, btn_sz, btn_sz);
    rect_t btn_clip = rect_intersect(&btn_rect, clip_rect);
    if (!rect_is_empty(&btn_clip)) {
        surface_fill_rect(target, &btn_clip, theme->btn_close_bg);
        /* Draw X icon inside button */
        int32_t pad = btn_sz / 4;
        surface_draw_line(target, btn_x + pad, btn_y + pad, btn_x + btn_sz - pad, btn_y + btn_sz - pad, theme->btn_close_fg);
        surface_draw_line(target, btn_x + btn_sz - pad, btn_y + pad, btn_x + pad, btn_y + btn_sz - pad, theme->btn_close_fg);
    }

    /* 4. Title Text */
    if (font && win->title[0] != '\0') {
        int32_t text_x = win->bounds.x + (int32_t)theme->border_width + 6;
        int32_t text_y = win->bounds.y + (int32_t)theme->border_width + (int32_t)(theme->titlebar_height - font->metrics.height) / 2;
        /* Draw string clipped */
        surface_set_clip(target, &tb_clip);
        surface_draw_string(target, text_x, text_y, win->title, font, tb_fg, tb_bg, true, NULL);
        surface_reset_clip(target);
    }
}

static void compositor_render_cursor_internal(surface_t *target, int32_t cx, int32_t cy, color_t color, const rect_t *clip_rect) {
    if (!target || !clip_rect) {
        return;
    }

    for (int32_t r = 0; r < 18; r++) {
        uint16_t row_bits = s_cursor_arrow[r];
        int32_t py = cy + r;
        if (py < clip_rect->y || py >= clip_rect->y + clip_rect->height) {
            continue;
        }

        for (int32_t c = 0; c < 12; c++) {
            if (row_bits & (0x800 >> c)) {
                int32_t px = cx + c;
                if (px >= clip_rect->x && px < clip_rect->x + clip_rect->width) {
                    surface_put_pixel(target, px, py, color);
                }
            }
        }
    }
}

int compositor_compose_rect(compositor_t *comp, const rect_t *clip_rect) {
    if (!comp || !comp->target_surface || !clip_rect) {
        return -EINVAL;
    }

    surface_t *target = comp->target_surface;
    rect_t target_screen = rect_make(0, 0, (int32_t)target->width, (int32_t)target->height);
    rect_t render_clip = rect_intersect(clip_rect, &target_screen);

    if (rect_is_empty(&render_clip)) {
        return 0;
    }

    /* 1. Paint Background */
    surface_fill_rect(target, &render_clip, comp->background_color);

    /* 2. Paint Windows Bottom to Top */
    for (size_t i = 0; i < comp->window_count; i++) {
        uint32_t wid = comp->window_ids_z[i];
        window_t *w = compositor_find_window(comp, wid);
        if (!w || !(w->flags & WINDOW_FLAG_VISIBLE) || (w->flags & WINDOW_FLAG_MINIMIZED)) {
            continue;
        }

        rect_t win_intersect = rect_intersect(&w->bounds, &render_clip);
        if (rect_is_empty(&win_intersect)) {
            continue;
        }

        bool is_focused = (w->id == comp->active_window_id);

        /* Render decorations if decorated */
        if (w->flags & WINDOW_FLAG_DECORATED) {
            compositor_render_decorations(target, w, &comp->theme, comp->font, is_focused, &win_intersect);
        }

        /* Render client surface */
        rect_t client_intersect = rect_intersect(&w->client_bounds, &win_intersect);
        if (!rect_is_empty(&client_intersect) && w->client_surface.pixels) {
            rect_t src_sub = rect_make(client_intersect.x - w->client_bounds.x,
                                       client_intersect.y - w->client_bounds.y,
                                       client_intersect.width,
                                       client_intersect.height);

            bool blend = (w->flags & WINDOW_FLAG_ALPHA) != 0;
            surface_blit_rect(target, client_intersect.x, client_intersect.y, &w->client_surface, &src_sub, blend);
            comp->stats.pixels_blitted += (uint64_t)client_intersect.width * client_intersect.height;
        }

        comp->stats.windows_drawn++;
    }

    /* 3. Render Cursor Overlay */
    if (comp->cursor_visible) {
        rect_t cursor_box = rect_make(comp->cursor_pos.x, comp->cursor_pos.y, 12, 18);
        rect_t cursor_clip = rect_intersect(&cursor_box, &render_clip);
        if (!rect_is_empty(&cursor_clip)) {
            compositor_render_cursor_internal(target, comp->cursor_pos.x, comp->cursor_pos.y, comp->cursor_color, &render_clip);
        }
    }

    comp->stats.dirty_rects_processed++;
    return 0;
}

int compositor_compose(compositor_t *comp) {
    if (!comp || !comp->target_surface) {
        return -EINVAL;
    }

    spinlock_acquire(&comp->lock);

    if (comp->target_damage && !damage_region_is_empty(comp->target_damage)) {
        const rect_t *rects = NULL;
        size_t count = damage_region_get_rects(comp->target_damage, &rects);
        for (size_t i = 0; i < count; i++) {
            compositor_compose_rect(comp, &rects[i]);
        }
        damage_region_reset(comp->target_damage);
    } else {
        /* Full redraw */
        rect_t full_screen = rect_make(0, 0, (int32_t)comp->target_surface->width, (int32_t)comp->target_surface->height);
        compositor_compose_rect(comp, &full_screen);
    }

    comp->stats.frames_composited++;
    spinlock_release(&comp->lock);
    return 0;
}

int compositor_set_cursor(compositor_t *comp, int32_t x, int32_t y, bool visible) {
    if (!comp) {
        return -EINVAL;
    }

    spinlock_acquire(&comp->lock);

    rect_t old_box = rect_make(comp->cursor_pos.x, comp->cursor_pos.y, 12, 18);
    comp->cursor_pos.x = x;
    comp->cursor_pos.y = y;
    comp->cursor_visible = visible;
    rect_t new_box = rect_make(x, y, 12, 18);

    if (comp->target_damage && comp->target_surface) {
        rect_t screen = rect_make(0, 0, (int32_t)comp->target_surface->width, (int32_t)comp->target_surface->height);
        damage_region_add(comp->target_damage, &old_box, &screen);
        damage_region_add(comp->target_damage, &new_box, &screen);
    }

    spinlock_release(&comp->lock);
    return 0;
}

int compositor_get_stats(const compositor_t *comp, compositor_stats_t *out_stats) {
    if (!comp || !out_stats) {
        return -EINVAL;
    }
    *out_stats = comp->stats;
    return 0;
}

int compositor_reset_stats(compositor_t *comp) {
    if (!comp) {
        return -EINVAL;
    }
    spinlock_acquire(&comp->lock);
    kmemset(&comp->stats, 0, sizeof(comp->stats));
    spinlock_release(&comp->lock);
    return 0;
}
