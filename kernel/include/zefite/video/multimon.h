#ifndef ZEFITE_VIDEO_MULTIMON_H
#define ZEFITE_VIDEO_MULTIMON_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/video/surface.h"

#define DISPLAY_MAX_HEADS         4
#define DISPLAY_HEAD_NAME_MAX     32

/* Display Head State Flags */
#define DISPLAY_HEAD_NONE         0x00000000
#define DISPLAY_HEAD_CONNECTED    (1 << 0)
#define DISPLAY_HEAD_ENABLED      (1 << 1)
#define DISPLAY_HEAD_PRIMARY      (1 << 2)
#define DISPLAY_HEAD_VIRTUAL      (1 << 3)

/* Multi-Monitor Topology Modes */
typedef enum display_topology_mode {
    DISPLAY_TOPOLOGY_SINGLE   = 0,
    DISPLAY_TOPOLOGY_EXTENDED = 1,
    DISPLAY_TOPOLOGY_CLONE    = 2
} display_topology_mode_t;

/* Relative Placement Directions */
typedef enum display_direction {
    DISPLAY_PLACE_RIGHT_OF = 0,
    DISPLAY_PLACE_LEFT_OF  = 1,
    DISPLAY_PLACE_ABOVE    = 2,
    DISPLAY_PLACE_BELOW    = 3
} display_direction_t;

/* Individual Display Output Head */
typedef struct display_head {
    uint32_t  head_id;
    char      name[DISPLAY_HEAD_NAME_MAX];
    uint32_t  width;
    uint32_t  height;
    uint32_t  refresh_rate_hz;
    rect_t    bounds;       /* Position and dimensions in global virtual desktop space */
    uint32_t  flags;
    surface_t framebuffer;  /* Local frame backing store */
    bool      active;
} display_head_t;

struct display_mgr;

typedef void (*display_change_cb_t)(void *ctx, struct display_mgr *mgr);

/* Multi-Monitor Display Subsystem Descriptor */
typedef struct display_mgr {
    display_head_t          heads[DISPLAY_MAX_HEADS];
    size_t                  head_count;
    uint32_t                primary_head_id;
    uint32_t                next_head_id;
    display_topology_mode_t topology_mode;

    rect_t                  unified_bounds; /* Bounding union of all active heads */
    point_t                 pointer_pos;    /* Current global cursor position */
    uint32_t                pointer_head_id;

    display_change_cb_t     on_topology_changed;
    void                    *callback_ctx;
    spinlock_t              lock;
} display_mgr_t;

/* Lifecycle */
int  display_mgr_init(display_mgr_t *mgr);
void display_mgr_destroy(display_mgr_t *mgr);

/* Display Head Registration */
int  display_mgr_add_head(display_mgr_t *mgr, const char *name, uint32_t width, uint32_t height, uint32_t refresh_rate_hz, surface_t *fb_surface, uint32_t *out_head_id);
int  display_mgr_remove_head(display_mgr_t *mgr, uint32_t head_id);
int  display_mgr_get_head(display_mgr_t *mgr, uint32_t head_id, display_head_t **out_head);
int  display_mgr_get_head_by_name(display_mgr_t *mgr, const char *name, display_head_t **out_head);

/* Virtual Head Emulation */
int  display_mgr_create_virtual_head(display_mgr_t *mgr, const char *name, uint32_t width, uint32_t height, uint32_t refresh_rate_hz, uint32_t *out_head_id);
int  display_mgr_destroy_virtual_head(display_mgr_t *mgr, uint32_t head_id);
int  display_mgr_hotplug_head(display_mgr_t *mgr, uint32_t head_id, bool connected);

/* Topology & Layout Configuration */
int  display_mgr_set_topology_mode(display_mgr_t *mgr, display_topology_mode_t mode);
display_topology_mode_t display_mgr_get_topology_mode(const display_mgr_t *mgr);
int  display_mgr_set_primary_head(display_mgr_t *mgr, uint32_t head_id);
uint32_t display_mgr_get_primary_head(const display_mgr_t *mgr);
int  display_mgr_place_head(display_mgr_t *mgr, uint32_t head_id, int32_t x, int32_t y);
int  display_mgr_place_head_relative(display_mgr_t *mgr, uint32_t head_id, uint32_t relative_to_head_id, display_direction_t direction);
int  display_mgr_update_unified_bounds(display_mgr_t *mgr);
int  display_mgr_get_unified_bounds(const display_mgr_t *mgr, rect_t *out_bounds);

/* Coordinate Translation & Cursor Traversal */
int  display_mgr_find_head_at(const display_mgr_t *mgr, int32_t global_x, int32_t global_y, uint32_t *out_head_id);
int  display_mgr_global_to_local(const display_mgr_t *mgr, int32_t global_x, int32_t global_y, uint32_t *out_head_id, int32_t *out_local_x, int32_t *out_local_y);
int  display_mgr_local_to_global(const display_mgr_t *mgr, uint32_t head_id, int32_t local_x, int32_t local_y, int32_t *out_global_x, int32_t *out_global_y);
int  display_mgr_move_pointer(display_mgr_t *mgr, int32_t new_global_x, int32_t new_global_y);
int  display_mgr_get_pointer(const display_mgr_t *mgr, int32_t *out_global_x, int32_t *out_global_y, uint32_t *out_head_id);

/* Notification Callbacks */
int  display_mgr_set_callback(display_mgr_t *mgr, display_change_cb_t cb, void *ctx);

#endif /* ZEFITE_VIDEO_MULTIMON_H */
