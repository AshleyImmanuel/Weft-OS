#include "zefite/video/multimon.h"
#include "zefite/kstring.h"

static display_head_t *find_head_internal(display_mgr_t *mgr, uint32_t head_id) {
    if (!mgr || head_id == 0) {
        return NULL;
    }
    for (size_t i = 0; i < DISPLAY_MAX_HEADS; i++) {
        if (mgr->heads[i].active && mgr->heads[i].head_id == head_id) {
            return &mgr->heads[i];
        }
    }
    return NULL;
}

int display_mgr_init(display_mgr_t *mgr) {
    if (!mgr) {
        return -EINVAL;
    }

    spinlock_init(&mgr->lock);

    for (size_t i = 0; i < DISPLAY_MAX_HEADS; i++) {
        mgr->heads[i].active = false;
        mgr->heads[i].head_id = 0;
        mgr->heads[i].flags = DISPLAY_HEAD_NONE;
        mgr->heads[i].width = 0;
        mgr->heads[i].height = 0;
        mgr->heads[i].refresh_rate_hz = 60;
        mgr->heads[i].bounds = rect_make(0, 0, 0, 0);
        kmemset(&mgr->heads[i].framebuffer, 0, sizeof(surface_t));
        mgr->heads[i].name[0] = '\0';
    }

    mgr->head_count = 0;
    mgr->primary_head_id = 0;
    mgr->next_head_id = 1;
    mgr->topology_mode = DISPLAY_TOPOLOGY_SINGLE;

    mgr->unified_bounds = rect_make(0, 0, 0, 0);
    mgr->pointer_pos.x = 0;
    mgr->pointer_pos.y = 0;
    mgr->pointer_head_id = 0;

    mgr->on_topology_changed = NULL;
    mgr->callback_ctx = NULL;

    return 0;
}

void display_mgr_destroy(display_mgr_t *mgr) {
    if (!mgr) {
        return;
    }

    spinlock_acquire(&mgr->lock);
    for (size_t i = 0; i < DISPLAY_MAX_HEADS; i++) {
        if (mgr->heads[i].active) {
            if (mgr->heads[i].flags & DISPLAY_HEAD_VIRTUAL) {
                surface_destroy(&mgr->heads[i].framebuffer);
            }
            mgr->heads[i].active = false;
            mgr->heads[i].head_id = 0;
        }
    }
    mgr->head_count = 0;
    mgr->primary_head_id = 0;
    mgr->unified_bounds = rect_make(0, 0, 0, 0);
    spinlock_release(&mgr->lock);
}

int display_mgr_update_unified_bounds(display_mgr_t *mgr) {
    if (!mgr) {
        return -EINVAL;
    }

    if (mgr->head_count == 0) {
        mgr->unified_bounds = rect_make(0, 0, 0, 0);
        return 0;
    }

    if (mgr->topology_mode == DISPLAY_TOPOLOGY_SINGLE || mgr->topology_mode == DISPLAY_TOPOLOGY_CLONE) {
        display_head_t *pri = find_head_internal(mgr, mgr->primary_head_id);
        if (pri && (pri->flags & DISPLAY_HEAD_ENABLED)) {
            mgr->unified_bounds = pri->bounds;
            return 0;
        }
    }

    int32_t min_x = 0x7FFFFFFF;
    int32_t min_y = 0x7FFFFFFF;
    int32_t max_x = -0x7FFFFFFF;
    int32_t max_y = -0x7FFFFFFF;
    bool any_enabled = false;

    for (size_t i = 0; i < DISPLAY_MAX_HEADS; i++) {
        display_head_t *h = &mgr->heads[i];
        if (h->active && (h->flags & DISPLAY_HEAD_CONNECTED) && (h->flags & DISPLAY_HEAD_ENABLED)) {
            any_enabled = true;
            if (h->bounds.x < min_x) min_x = h->bounds.x;
            if (h->bounds.y < min_y) min_y = h->bounds.y;
            int32_t r_x = h->bounds.x + (int32_t)h->bounds.width;
            int32_t b_y = h->bounds.y + (int32_t)h->bounds.height;
            if (r_x > max_x) max_x = r_x;
            if (b_y > max_y) max_y = b_y;
        }
    }

    if (any_enabled) {
        mgr->unified_bounds = rect_make(min_x, min_y, max_x - min_x, max_y - min_y);
    } else {
        mgr->unified_bounds = rect_make(0, 0, 0, 0);
    }

    return 0;
}

int display_mgr_add_head(display_mgr_t *mgr, const char *name, uint32_t width, uint32_t height, uint32_t refresh_rate_hz, surface_t *fb_surface, uint32_t *out_head_id) {
    if (!mgr || width == 0 || height == 0 || !out_head_id) {
        return -EINVAL;
    }

    spinlock_acquire(&mgr->lock);

    if (mgr->head_count >= DISPLAY_MAX_HEADS) {
        spinlock_release(&mgr->lock);
        return -ENOMEM;
    }

    display_head_t *slot = NULL;
    for (size_t i = 0; i < DISPLAY_MAX_HEADS; i++) {
        if (!mgr->heads[i].active) {
            slot = &mgr->heads[i];
            break;
        }
    }

    if (!slot) {
        spinlock_release(&mgr->lock);
        return -ENOMEM;
    }

    uint32_t hid = mgr->next_head_id++;
    slot->head_id = hid;
    slot->active = true;
    slot->width = width;
    slot->height = height;
    slot->refresh_rate_hz = refresh_rate_hz > 0 ? refresh_rate_hz : 60;
    slot->flags = DISPLAY_HEAD_CONNECTED | DISPLAY_HEAD_ENABLED;

    if (name) {
        kstrncpy(slot->name, name, DISPLAY_HEAD_NAME_MAX - 1);
        slot->name[DISPLAY_HEAD_NAME_MAX - 1] = '\0';
    } else {
        kstrncpy(slot->name, "Head", DISPLAY_HEAD_NAME_MAX - 1);
    }

    if (fb_surface) {
        slot->framebuffer = *fb_surface;
    } else {
        kmemset(&slot->framebuffer, 0, sizeof(surface_t));
    }

    /* Auto-assign position in extended space */
    if (mgr->head_count == 0) {
        slot->bounds = rect_make(0, 0, (int32_t)width, (int32_t)height);
        slot->flags |= DISPLAY_HEAD_PRIMARY;
        mgr->primary_head_id = hid;
        mgr->pointer_head_id = hid;
        mgr->pointer_pos.x = (int32_t)(width / 2);
        mgr->pointer_pos.y = (int32_t)(height / 2);
    } else {
        /* Default position: placed to right of unified bounds */
        slot->bounds = rect_make(mgr->unified_bounds.x + mgr->unified_bounds.width, 0, (int32_t)width, (int32_t)height);
    }

    mgr->head_count++;
    display_mgr_update_unified_bounds(mgr);

    *out_head_id = hid;

    display_change_cb_t cb = mgr->on_topology_changed;
    void *ctx = mgr->callback_ctx;
    spinlock_release(&mgr->lock);

    if (cb) {
        cb(ctx, mgr);
    }

    return 0;
}

int display_mgr_remove_head(display_mgr_t *mgr, uint32_t head_id) {
    if (!mgr || head_id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&mgr->lock);
    display_head_t *h = find_head_internal(mgr, head_id);
    if (!h) {
        spinlock_release(&mgr->lock);
        return -ENOENT;
    }

    if (h->flags & DISPLAY_HEAD_VIRTUAL) {
        surface_destroy(&h->framebuffer);
    }

    h->active = false;
    h->head_id = 0;
    mgr->head_count--;

    /* Primary head failover if removed */
    if (mgr->primary_head_id == head_id) {
        mgr->primary_head_id = 0;
        for (size_t i = 0; i < DISPLAY_MAX_HEADS; i++) {
            if (mgr->heads[i].active && (mgr->heads[i].flags & DISPLAY_HEAD_ENABLED)) {
                mgr->heads[i].flags |= DISPLAY_HEAD_PRIMARY;
                mgr->primary_head_id = mgr->heads[i].head_id;
                break;
            }
        }
    }

    display_mgr_update_unified_bounds(mgr);

    display_change_cb_t cb = mgr->on_topology_changed;
    void *ctx = mgr->callback_ctx;
    spinlock_release(&mgr->lock);

    if (cb) {
        cb(ctx, mgr);
    }

    return 0;
}

int display_mgr_get_head(display_mgr_t *mgr, uint32_t head_id, display_head_t **out_head) {
    if (!mgr || head_id == 0 || !out_head) {
        return -EINVAL;
    }

    spinlock_acquire(&mgr->lock);
    display_head_t *h = find_head_internal(mgr, head_id);
    if (!h) {
        spinlock_release(&mgr->lock);
        return -ENOENT;
    }
    *out_head = h;
    spinlock_release(&mgr->lock);
    return 0;
}

int display_mgr_get_head_by_name(display_mgr_t *mgr, const char *name, display_head_t **out_head) {
    if (!mgr || !name || !out_head) {
        return -EINVAL;
    }

    spinlock_acquire(&mgr->lock);
    for (size_t i = 0; i < DISPLAY_MAX_HEADS; i++) {
        if (mgr->heads[i].active && kstrcmp(mgr->heads[i].name, name) == 0) {
            *out_head = &mgr->heads[i];
            spinlock_release(&mgr->lock);
            return 0;
        }
    }
    spinlock_release(&mgr->lock);
    return -ENOENT;
}

int display_mgr_create_virtual_head(display_mgr_t *mgr, const char *name, uint32_t width, uint32_t height, uint32_t refresh_rate_hz, uint32_t *out_head_id) {
    if (!mgr || width == 0 || height == 0 || !out_head_id) {
        return -EINVAL;
    }

    surface_t virt_surface;
    int rc = surface_create(&virt_surface, width, height, PIXEL_FORMAT_BGRA8888);
    if (rc != 0) {
        return rc;
    }

    rc = display_mgr_add_head(mgr, name ? name : "VIRT-HEAD", width, height, refresh_rate_hz, &virt_surface, out_head_id);
    if (rc != 0) {
        surface_destroy(&virt_surface);
        return rc;
    }

    /* Mark as virtual */
    spinlock_acquire(&mgr->lock);
    display_head_t *h = find_head_internal(mgr, *out_head_id);
    if (h) {
        h->flags |= DISPLAY_HEAD_VIRTUAL;
    }
    spinlock_release(&mgr->lock);

    return 0;
}

int display_mgr_destroy_virtual_head(display_mgr_t *mgr, uint32_t head_id) {
    return display_mgr_remove_head(mgr, head_id);
}

int display_mgr_hotplug_head(display_mgr_t *mgr, uint32_t head_id, bool connected) {
    if (!mgr || head_id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&mgr->lock);
    display_head_t *h = find_head_internal(mgr, head_id);
    if (!h) {
        spinlock_release(&mgr->lock);
        return -ENOENT;
    }

    if (connected) {
        h->flags |= (DISPLAY_HEAD_CONNECTED | DISPLAY_HEAD_ENABLED);
        if (mgr->primary_head_id == 0) {
            h->flags |= DISPLAY_HEAD_PRIMARY;
            mgr->primary_head_id = head_id;
        }
    } else {
        h->flags &= ~(DISPLAY_HEAD_CONNECTED | DISPLAY_HEAD_ENABLED);
        if (mgr->primary_head_id == head_id) {
            h->flags &= ~DISPLAY_HEAD_PRIMARY;
            mgr->primary_head_id = 0;
            for (size_t i = 0; i < DISPLAY_MAX_HEADS; i++) {
                if (mgr->heads[i].active && (mgr->heads[i].flags & DISPLAY_HEAD_ENABLED)) {
                    mgr->heads[i].flags |= DISPLAY_HEAD_PRIMARY;
                    mgr->primary_head_id = mgr->heads[i].head_id;
                    break;
                }
            }
        }
    }

    display_mgr_update_unified_bounds(mgr);

    display_change_cb_t cb = mgr->on_topology_changed;
    void *ctx = mgr->callback_ctx;
    spinlock_release(&mgr->lock);

    if (cb) {
        cb(ctx, mgr);
    }

    return 0;
}

int display_mgr_set_topology_mode(display_mgr_t *mgr, display_topology_mode_t mode) {
    if (!mgr) {
        return -EINVAL;
    }

    spinlock_acquire(&mgr->lock);
    mgr->topology_mode = mode;
    display_mgr_update_unified_bounds(mgr);

    display_change_cb_t cb = mgr->on_topology_changed;
    void *ctx = mgr->callback_ctx;
    spinlock_release(&mgr->lock);

    if (cb) {
        cb(ctx, mgr);
    }

    return 0;
}

display_topology_mode_t display_mgr_get_topology_mode(const display_mgr_t *mgr) {
    if (!mgr) {
        return DISPLAY_TOPOLOGY_SINGLE;
    }
    return mgr->topology_mode;
}

int display_mgr_set_primary_head(display_mgr_t *mgr, uint32_t head_id) {
    if (!mgr || head_id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&mgr->lock);
    display_head_t *target = find_head_internal(mgr, head_id);
    if (!target || !(target->flags & DISPLAY_HEAD_ENABLED)) {
        spinlock_release(&mgr->lock);
        return -ENOENT;
    }

    for (size_t i = 0; i < DISPLAY_MAX_HEADS; i++) {
        if (mgr->heads[i].active) {
            mgr->heads[i].flags &= ~DISPLAY_HEAD_PRIMARY;
        }
    }

    target->flags |= DISPLAY_HEAD_PRIMARY;
    mgr->primary_head_id = head_id;

    display_mgr_update_unified_bounds(mgr);

    display_change_cb_t cb = mgr->on_topology_changed;
    void *ctx = mgr->callback_ctx;
    spinlock_release(&mgr->lock);

    if (cb) {
        cb(ctx, mgr);
    }

    return 0;
}

uint32_t display_mgr_get_primary_head(const display_mgr_t *mgr) {
    if (!mgr) {
        return 0;
    }
    return mgr->primary_head_id;
}

int display_mgr_place_head(display_mgr_t *mgr, uint32_t head_id, int32_t x, int32_t y) {
    if (!mgr || head_id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&mgr->lock);
    display_head_t *h = find_head_internal(mgr, head_id);
    if (!h) {
        spinlock_release(&mgr->lock);
        return -ENOENT;
    }

    h->bounds.x = x;
    h->bounds.y = y;

    display_mgr_update_unified_bounds(mgr);

    display_change_cb_t cb = mgr->on_topology_changed;
    void *ctx = mgr->callback_ctx;
    spinlock_release(&mgr->lock);

    if (cb) {
        cb(ctx, mgr);
    }

    return 0;
}

int display_mgr_place_head_relative(display_mgr_t *mgr, uint32_t head_id, uint32_t relative_to_head_id, display_direction_t direction) {
    if (!mgr || head_id == 0 || relative_to_head_id == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&mgr->lock);
    display_head_t *h = find_head_internal(mgr, head_id);
    display_head_t *rel = find_head_internal(mgr, relative_to_head_id);

    if (!h || !rel) {
        spinlock_release(&mgr->lock);
        return -ENOENT;
    }

    switch (direction) {
        case DISPLAY_PLACE_RIGHT_OF:
            h->bounds.x = rel->bounds.x + rel->bounds.width;
            h->bounds.y = rel->bounds.y;
            break;
        case DISPLAY_PLACE_LEFT_OF:
            h->bounds.x = rel->bounds.x - h->bounds.width;
            h->bounds.y = rel->bounds.y;
            break;
        case DISPLAY_PLACE_ABOVE:
            h->bounds.x = rel->bounds.x;
            h->bounds.y = rel->bounds.y - h->bounds.height;
            break;
        case DISPLAY_PLACE_BELOW:
            h->bounds.x = rel->bounds.x;
            h->bounds.y = rel->bounds.y + rel->bounds.height;
            break;
        default:
            spinlock_release(&mgr->lock);
            return -EINVAL;
    }

    display_mgr_update_unified_bounds(mgr);

    display_change_cb_t cb = mgr->on_topology_changed;
    void *ctx = mgr->callback_ctx;
    spinlock_release(&mgr->lock);

    if (cb) {
        cb(ctx, mgr);
    }

    return 0;
}

int display_mgr_get_unified_bounds(const display_mgr_t *mgr, rect_t *out_bounds) {
    if (!mgr || !out_bounds) {
        return -EINVAL;
    }
    *out_bounds = mgr->unified_bounds;
    return 0;
}

int display_mgr_find_head_at(const display_mgr_t *mgr, int32_t global_x, int32_t global_y, uint32_t *out_head_id) {
    if (!mgr || !out_head_id) {
        return -EINVAL;
    }

    if (mgr->topology_mode == DISPLAY_TOPOLOGY_CLONE) {
        for (size_t i = 0; i < DISPLAY_MAX_HEADS; i++) {
            if (mgr->heads[i].active && mgr->heads[i].head_id == mgr->primary_head_id) {
                if (rect_contains_point(&mgr->heads[i].bounds, global_x, global_y)) {
                    *out_head_id = mgr->primary_head_id;
                    return 0;
                }
            }
        }
        return -ENOENT;
    }

    for (size_t i = 0; i < DISPLAY_MAX_HEADS; i++) {
        const display_head_t *h = &mgr->heads[i];
        if (h->active && (h->flags & DISPLAY_HEAD_CONNECTED) && (h->flags & DISPLAY_HEAD_ENABLED)) {
            if (rect_contains_point(&h->bounds, global_x, global_y)) {
                *out_head_id = h->head_id;
                return 0;
            }
        }
    }

    return -ENOENT;
}

int display_mgr_global_to_local(const display_mgr_t *mgr, int32_t global_x, int32_t global_y, uint32_t *out_head_id, int32_t *out_local_x, int32_t *out_local_y) {
    if (!mgr || !out_head_id || !out_local_x || !out_local_y) {
        return -EINVAL;
    }

    uint32_t hid = 0;
    int rc = display_mgr_find_head_at(mgr, global_x, global_y, &hid);
    if (rc != 0) {
        return rc;
    }

    for (size_t i = 0; i < DISPLAY_MAX_HEADS; i++) {
        if (mgr->heads[i].active && mgr->heads[i].head_id == hid) {
            *out_head_id = hid;
            *out_local_x = global_x - mgr->heads[i].bounds.x;
            *out_local_y = global_y - mgr->heads[i].bounds.y;
            return 0;
        }
    }

    return -ENOENT;
}

int display_mgr_local_to_global(const display_mgr_t *mgr, uint32_t head_id, int32_t local_x, int32_t local_y, int32_t *out_global_x, int32_t *out_global_y) {
    if (!mgr || head_id == 0 || !out_global_x || !out_global_y) {
        return -EINVAL;
    }

    for (size_t i = 0; i < DISPLAY_MAX_HEADS; i++) {
        if (mgr->heads[i].active && mgr->heads[i].head_id == head_id) {
            *out_global_x = mgr->heads[i].bounds.x + local_x;
            *out_global_y = mgr->heads[i].bounds.y + local_y;
            return 0;
        }
    }

    return -ENOENT;
}

int display_mgr_move_pointer(display_mgr_t *mgr, int32_t new_global_x, int32_t new_global_y) {
    if (!mgr) {
        return -EINVAL;
    }

    spinlock_acquire(&mgr->lock);

    /* Clamp within unified bounds */
    if (mgr->unified_bounds.width > 0 && mgr->unified_bounds.height > 0) {
        int32_t min_x = mgr->unified_bounds.x;
        int32_t min_y = mgr->unified_bounds.y;
        int32_t max_x = mgr->unified_bounds.x + mgr->unified_bounds.width - 1;
        int32_t max_y = mgr->unified_bounds.y + mgr->unified_bounds.height - 1;

        if (new_global_x < min_x) new_global_x = min_x;
        if (new_global_x > max_x) new_global_x = max_x;
        if (new_global_y < min_y) new_global_y = min_y;
        if (new_global_y > max_y) new_global_y = max_y;
    }

    mgr->pointer_pos.x = new_global_x;
    mgr->pointer_pos.y = new_global_y;

    uint32_t hid = 0;
    if (display_mgr_find_head_at(mgr, new_global_x, new_global_y, &hid) == 0) {
        mgr->pointer_head_id = hid;
    }

    spinlock_release(&mgr->lock);
    return 0;
}

int display_mgr_get_pointer(const display_mgr_t *mgr, int32_t *out_global_x, int32_t *out_global_y, uint32_t *out_head_id) {
    if (!mgr) {
        return -EINVAL;
    }

    if (out_global_x) *out_global_x = mgr->pointer_pos.x;
    if (out_global_y) *out_global_y = mgr->pointer_pos.y;
    if (out_head_id) *out_head_id = mgr->pointer_head_id;

    return 0;
}

int display_mgr_set_callback(display_mgr_t *mgr, display_change_cb_t cb, void *ctx) {
    if (!mgr) {
        return -EINVAL;
    }

    spinlock_acquire(&mgr->lock);
    mgr->on_topology_changed = cb;
    mgr->callback_ctx = ctx;
    spinlock_release(&mgr->lock);

    return 0;
}
