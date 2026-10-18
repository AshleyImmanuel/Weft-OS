#ifndef ZEFITE_VIDEO_FRAMEBUFFER_H
#define ZEFITE_VIDEO_FRAMEBUFFER_H

#include "zefite/types.h"
#include "zefite/drivers/device.h"
#include "zefite/video/surface.h"
#include "zefite/video/damage.h"
#include "zefite/core/bootinfo.h"

#define FB_DEVICE_NAME             "fb0"

/* Display Control IOCTLs */
#define FB_IOCTL_GET_INFO          0x5301
#define FB_IOCTL_PRESENT           0x5302
#define FB_IOCTL_PRESENT_RECT      0x5303
#define FB_IOCTL_SET_RESOLUTION    0x5304
#define FB_IOCTL_MARK_DAMAGE       0x5305
#define FB_IOCTL_PRESENT_DAMAGE    0x5306
#define FB_IOCTL_GET_STATS         0x5307
#define FB_IOCTL_RESET_STATS       0x5308

/* Framebuffer Information Descriptor */
typedef struct fb_info {
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint8_t  bpp;
    pixel_format_t format;
    uint64_t mmio_base;
} fb_info_t;

/* Framebuffer Presentation Telemetry */
typedef struct fb_stats {
    uint64_t frames_presented;
    uint64_t full_flips;
    uint64_t damage_flips;
    uint64_t rects_batched;
    uint64_t bytes_copied;
    uint64_t bytes_saved;
} fb_stats_t;

/* Framebuffer Device Extending Unified Device Abstraction */
typedef struct fb_device {
    device_t base;
    surface_t frontbuffer;  /* Directly mapped to hardware video memory */
    surface_t backbuffer;   /* Offscreen cacheable render target */
    damage_region_t damage; /* Batched dirty rectangle accumulator */
    fb_stats_t stats;       /* Presentation & bandwidth telemetry */
    bool double_buffered;
    spinlock_t lock;
} fb_device_t;

/* Framebuffer Device Lifecycle */
int fb_device_init(fb_device_t *fb, uint32_t width, uint32_t height, uint32_t pitch, pixel_format_t format, void *mmio_base, void *backbuffer_mem);
int fb_device_init_from_bootinfo(fb_device_t *fb, const struct zefite_boot_info *info);

/* Buffer Presentation & Damage Sync */
int fb_present(fb_device_t *fb);
int fb_present_rect(fb_device_t *fb, const rect_t *dirty_rect);
int fb_mark_damage(fb_device_t *fb, const rect_t *dirty_rect);
int fb_present_damage(fb_device_t *fb);

/* Telemetry & Metrics */
int fb_get_stats(const fb_device_t *fb, fb_stats_t *out_stats);
int fb_reset_stats(fb_device_t *fb);

/* Accessors */
surface_t *fb_get_draw_surface(fb_device_t *fb);
const device_ops_t *fb_get_ops(void);

#endif /* ZEFITE_VIDEO_FRAMEBUFFER_H */
