#ifndef ZEFITE_VIDEO_DAMAGE_H
#define ZEFITE_VIDEO_DAMAGE_H

#include "zefite/types.h"
#include "zefite/video/surface.h"
#include "zefite/sync.h"

#define DAMAGE_MAX_RECTS 16

/* Damage Region Accumulator */
typedef struct damage_region {
    rect_t rects[DAMAGE_MAX_RECTS];
    size_t count;
    rect_t bounds;          /* Minimal bounding box encompassing all damage */
    uint64_t dirty_pixels;  /* Approximate sum of dirty pixels */
    bool is_full_damage;    /* True if entire surface requires redraw */
    spinlock_t lock;
} damage_region_t;

/* Damage Region Lifecycle & Operations */
int  damage_region_init(damage_region_t *dmg);
int  damage_region_reset(damage_region_t *dmg);
int  damage_region_add(damage_region_t *dmg, const rect_t *r, const rect_t *clip);
int  damage_region_mark_full(damage_region_t *dmg, const rect_t *surface_bounds);
bool damage_region_is_empty(const damage_region_t *dmg);
rect_t damage_region_get_bounds(const damage_region_t *dmg);
size_t damage_region_get_rects(const damage_region_t *dmg, const rect_t **out_rects);
uint64_t damage_region_get_dirty_pixels(const damage_region_t *dmg);

#endif /* ZEFITE_VIDEO_DAMAGE_H */
