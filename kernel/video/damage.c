#include "zefite/video/damage.h"
#include "zefite/kstring.h"
#include "zefite/errno.h"

int damage_region_init(damage_region_t *dmg) {
    if (!dmg) {
        return -EINVAL;
    }
    kmemset(dmg, 0, sizeof(*dmg));
    dmg->bounds = rect_make(0, 0, 0, 0);
    spinlock_init(&dmg->lock);
    return EOK;
}

int damage_region_reset(damage_region_t *dmg) {
    if (!dmg) {
        return -EINVAL;
    }
    spinlock_acquire(&dmg->lock);
    dmg->count = 0;
    dmg->bounds = rect_make(0, 0, 0, 0);
    dmg->dirty_pixels = 0;
    dmg->is_full_damage = false;
    kmemset(dmg->rects, 0, sizeof(dmg->rects));
    spinlock_release(&dmg->lock);
    return EOK;
}

int damage_region_mark_full(damage_region_t *dmg, const rect_t *surface_bounds) {
    if (!dmg) {
        return -EINVAL;
    }
    spinlock_acquire(&dmg->lock);
    rect_t r = surface_bounds ? *surface_bounds : rect_make(0, 0, 0, 0);
    dmg->count = 1;
    dmg->rects[0] = r;
    dmg->bounds = r;
    dmg->dirty_pixels = (uint64_t)r.width * r.height;
    dmg->is_full_damage = true;
    spinlock_release(&dmg->lock);
    return EOK;
}

static inline bool rect_is_touching_or_adjacent(const rect_t *a, const rect_t *b) {
    if (rect_is_empty(a) || rect_is_empty(b)) {
        return false;
    }
    /* Horizontal adjacency: same y range, x edges touch */
    if (a->y == b->y && a->height == b->height) {
        if (a->x + a->width == b->x || b->x + b->width == a->x) {
            return true;
        }
    }
    /* Vertical adjacency: same x range, y edges touch */
    if (a->x == b->x && a->width == b->width) {
        if (a->y + a->height == b->y || b->y + b->height == a->y) {
            return true;
        }
    }
    return false;
}

int damage_region_add(damage_region_t *dmg, const rect_t *r, const rect_t *clip) {
    if (!dmg || !r) {
        return -EINVAL;
    }
    if (rect_is_empty(r)) {
        return EOK;
    }

    rect_t clipped = *r;
    if (clip != NULL) {
        clipped = rect_intersect(r, clip);
        if (rect_is_empty(&clipped)) {
            return EOK;
        }
    }

    spinlock_acquire(&dmg->lock);

    if (dmg->is_full_damage) {
        spinlock_release(&dmg->lock);
        return EOK;
    }

    if (dmg->count == 0) {
        dmg->rects[0] = clipped;
        dmg->count = 1;
        dmg->bounds = clipped;
        dmg->dirty_pixels = (uint64_t)clipped.width * clipped.height;
        if (clip != NULL && clip->width > 0 && clip->height > 0) {
            uint64_t clip_area = (uint64_t)clip->width * clip->height;
            if (dmg->dirty_pixels * 4 >= clip_area * 3) {
                dmg->is_full_damage = true;
            }
        }
        spinlock_release(&dmg->lock);
        return EOK;
    }

    /* Check if the new rectangle is already completely enclosed */
    for (size_t i = 0; i < dmg->count; i++) {
        rect_t inter = rect_intersect(&dmg->rects[i], &clipped);
        if (inter.width == clipped.width && inter.height == clipped.height &&
            inter.x == clipped.x && inter.y == clipped.y) {
            spinlock_release(&dmg->lock);
            return EOK;
        }
    }

    uint64_t clipped_area = (uint64_t)clipped.width * clipped.height;
    bool merged = false;

    /* Attempt to merge with an overlapping or contiguous existing rectangle */
    for (size_t i = 0; i < dmg->count; i++) {
        rect_t inter = rect_intersect(&dmg->rects[i], &clipped);
        bool touches = rect_is_touching_or_adjacent(&dmg->rects[i], &clipped);

        if (!rect_is_empty(&inter) || touches) {
            rect_t u = rect_union(&dmg->rects[i], &clipped);
            uint64_t u_area = (uint64_t)u.width * u.height;
            uint64_t cur_area = (uint64_t)dmg->rects[i].width * dmg->rects[i].height;
            uint64_t sum_area = cur_area + clipped_area;

            /* Allow union if wasted pixels are bounded (<= 125% of combined area) */
            if (touches || (u_area * 100 <= sum_area * 125)) {
                dmg->rects[i] = u;
                merged = true;
                break;
            }
        }
    }

    if (merged) {
        /* Recalculate bounding box and pixel count */
        dmg->bounds = rect_union(&dmg->bounds, &clipped);
        uint64_t total = 0;
        for (size_t i = 0; i < dmg->count; i++) {
            total += (uint64_t)dmg->rects[i].width * dmg->rects[i].height;
        }
        dmg->dirty_pixels = total;
        if (clip != NULL && clip->width > 0 && clip->height > 0) {
            uint64_t clip_area = (uint64_t)clip->width * clip->height;
            if (dmg->dirty_pixels * 4 >= clip_area * 3) {
                dmg->is_full_damage = true;
            }
        }
        spinlock_release(&dmg->lock);
        return EOK;
    }

    /* Add as a new distinct dirty rectangle if capacity permits */
    if (dmg->count < DAMAGE_MAX_RECTS) {
        dmg->rects[dmg->count++] = clipped;
        dmg->bounds = rect_union(&dmg->bounds, &clipped);
        dmg->dirty_pixels += clipped_area;
        if (clip != NULL && clip->width > 0 && clip->height > 0) {
            uint64_t clip_area = (uint64_t)clip->width * clip->height;
            if (dmg->dirty_pixels * 4 >= clip_area * 3) {
                dmg->is_full_damage = true;
            }
        }
        spinlock_release(&dmg->lock);
        return EOK;
    }

    /* Saturated: Coalesce all entries into the minimal bounding union */
    dmg->bounds = rect_union(&dmg->bounds, &clipped);
    dmg->count = 1;
    dmg->rects[0] = dmg->bounds;
    dmg->dirty_pixels = (uint64_t)dmg->bounds.width * dmg->bounds.height;

    if (clip != NULL && clip->width > 0 && clip->height > 0) {
        uint64_t clip_area = (uint64_t)clip->width * clip->height;
        if (dmg->dirty_pixels * 4 >= clip_area * 3) {
            /* Damage covers >= 75% of surface: mark as full screen redraw */
            dmg->is_full_damage = true;
        }
    }

    spinlock_release(&dmg->lock);
    return EOK;
}

bool damage_region_is_empty(const damage_region_t *dmg) {
    if (!dmg) {
        return true;
    }
    return (dmg->count == 0) && !dmg->is_full_damage;
}

rect_t damage_region_get_bounds(const damage_region_t *dmg) {
    if (!dmg || dmg->count == 0) {
        return rect_make(0, 0, 0, 0);
    }
    return dmg->bounds;
}

size_t damage_region_get_rects(const damage_region_t *dmg, const rect_t **out_rects) {
    if (!dmg) {
        if (out_rects) {
            *out_rects = NULL;
        }
        return 0;
    }
    if (out_rects) {
        *out_rects = dmg->rects;
    }
    return dmg->count;
}

uint64_t damage_region_get_dirty_pixels(const damage_region_t *dmg) {
    if (!dmg) {
        return 0;
    }
    return dmg->dirty_pixels;
}
