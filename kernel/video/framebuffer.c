#include "zefite/video/framebuffer.h"
#include "zefite/video/surface.h"
#include "zefite/video/damage.h"
#include "zefite/drivers/device.h"
#include "zefite/kstring.h"
#include "zefite/mm/heap.h"
#include "zefite/errno.h"

static int fb_dev_open(device_t *dev) {
    if (!dev) {
        return -EINVAL;
    }
    return EOK;
}

static int fb_dev_close(device_t *dev) {
    if (!dev) {
        return -EINVAL;
    }
    return EOK;
}

static int fb_dev_read(device_t *dev, uint64_t offset, void *buf, size_t count, size_t *bytes_read) {
    if (!dev || !buf) {
        return -EINVAL;
    }
    fb_device_t *fb = (fb_device_t *)dev;
    surface_t *s = fb_get_draw_surface(fb);
    if (!s || !s->pixels) {
        return -EIO;
    }

    size_t total = (size_t)s->pitch * s->height;
    if (offset >= total) {
        if (bytes_read) {
            *bytes_read = 0;
        }
        return EOK;
    }

    size_t to_read = count;
    if (offset + to_read > total) {
        to_read = total - offset;
    }

    kmemcpy(buf, (const uint8_t *)s->pixels + offset, to_read);
    if (bytes_read) {
        *bytes_read = to_read;
    }
    return EOK;
}

static int fb_dev_write(device_t *dev, uint64_t offset, const void *buf, size_t count, size_t *bytes_written) {
    if (!dev || !buf) {
        return -EINVAL;
    }
    fb_device_t *fb = (fb_device_t *)dev;
    surface_t *s = fb_get_draw_surface(fb);
    if (!s || !s->pixels) {
        return -EIO;
    }

    size_t total = (size_t)s->pitch * s->height;
    if (offset >= total) {
        if (bytes_written) {
            *bytes_written = 0;
        }
        return EOK;
    }

    size_t to_write = count;
    if (offset + to_write > total) {
        to_write = total - offset;
    }

    kmemcpy((uint8_t *)s->pixels + offset, buf, to_write);
    if (bytes_written) {
        *bytes_written = to_write;
    }
    return EOK;
}

static int fb_dev_ioctl(device_t *dev, uint32_t cmd, void *arg) {
    if (!dev) {
        return -EINVAL;
    }
    fb_device_t *fb = (fb_device_t *)dev;

    switch (cmd) {
        case FB_IOCTL_GET_INFO: {
            if (!arg) {
                return -EINVAL;
            }
            fb_info_t *info = (fb_info_t *)arg;
            info->width = fb->frontbuffer.width;
            info->height = fb->frontbuffer.height;
            info->pitch = fb->frontbuffer.pitch;
            info->bpp = fb->frontbuffer.bpp;
            info->format = fb->frontbuffer.format;
            info->mmio_base = (uint64_t)(uintptr_t)fb->frontbuffer.pixels;
            return EOK;
        }

        case FB_IOCTL_PRESENT:
            return fb_present(fb);

        case FB_IOCTL_PRESENT_RECT:
            if (!arg) {
                return -EINVAL;
            }
            return fb_present_rect(fb, (const rect_t *)arg);

        case FB_IOCTL_MARK_DAMAGE:
            if (!arg) {
                return -EINVAL;
            }
            return fb_mark_damage(fb, (const rect_t *)arg);

        case FB_IOCTL_PRESENT_DAMAGE:
            return fb_present_damage(fb);

        case FB_IOCTL_GET_STATS:
            if (!arg) {
                return -EINVAL;
            }
            return fb_get_stats(fb, (fb_stats_t *)arg);

        case FB_IOCTL_RESET_STATS:
            return fb_reset_stats(fb);

        case FB_IOCTL_SET_RESOLUTION:
            return -ENOTSUP;

        default:
            return -ENOSYS;
    }
}

static int fb_dev_flush(device_t *dev) {
    if (!dev) {
        return -EINVAL;
    }
    fb_device_t *fb = (fb_device_t *)dev;
    if (!damage_region_is_empty(&fb->damage)) {
        return fb_present_damage(fb);
    }
    return fb_present(fb);
}

static void fb_dev_destructor(device_t *dev) {
    if (!dev) {
        return;
    }
    fb_device_t *fb = (fb_device_t *)dev;
    if (fb->double_buffered && (fb->backbuffer.flags & SURFACE_FLAG_OWNS_BUFFER)) {
        surface_destroy(&fb->backbuffer);
    }
}

static const device_ops_t g_fb_ops = {
    .open = fb_dev_open,
    .close = fb_dev_close,
    .read = fb_dev_read,
    .write = fb_dev_write,
    .ioctl = fb_dev_ioctl,
    .flush = fb_dev_flush
};

const device_ops_t *fb_get_ops(void) {
    return &g_fb_ops;
}

int fb_device_init(fb_device_t *fb, uint32_t width, uint32_t height, uint32_t pitch,
                   pixel_format_t format, void *mmio_base, void *backbuffer_mem) {
    if (!fb || !mmio_base || width == 0 || height == 0 || pitch == 0) {
        return -EINVAL;
    }
    if (format == PIXEL_FORMAT_UNKNOWN) {
        return -EINVAL;
    }

    kmemset(fb, 0, sizeof(*fb));
    fb->base.dev_id = DEVICE_ID_INVALID;
    fb->base.parent_id = DEVICE_ID_INVALID;
    kstrncpy(fb->base.name, FB_DEVICE_NAME, DEVICE_NAME_MAX_LEN - 1);
    fb->base.dev_class = DEV_CLASS_DISPLAY;
    fb->base.status = DEV_STATUS_ONLINE;
    fb->base.flags = DEV_FLAG_NONE;
    fb->base.ops = fb_get_ops();
    fb->base.driver_data = fb;
    fb->base.destructor = fb_dev_destructor;
    spinlock_init(&fb->lock);

    int rc = surface_init(&fb->frontbuffer, width, height, pitch, format, mmio_base, SURFACE_FLAG_HARDWARE_FB);
    if (rc != EOK) {
        return rc;
    }

    damage_region_init(&fb->damage);
    kmemset(&fb->stats, 0, sizeof(fb->stats));

    if (backbuffer_mem != NULL) {
        rc = surface_init(&fb->backbuffer, width, height, pitch, format, backbuffer_mem, SURFACE_FLAG_NONE);
        if (rc == EOK) {
            fb->double_buffered = true;
        } else {
            fb->double_buffered = false;
        }
    } else {
        /* Allocate offscreen backbuffer in cacheable kernel RAM if possible */
        size_t buf_size = (size_t)pitch * height;
        void *alloc_buf = kmalloc(buf_size);
        if (alloc_buf != NULL) {
            rc = surface_init(&fb->backbuffer, width, height, pitch, format, alloc_buf, SURFACE_FLAG_OWNS_BUFFER);
            if (rc == EOK) {
                fb->double_buffered = true;
            } else {
                kfree(alloc_buf);
                fb->double_buffered = false;
            }
        } else {
            /* Fallback to single-buffered MMIO direct rendering */
            fb->double_buffered = false;
        }
    }

    rc = device_register(&fb->base);
    if (rc != EOK) {
        if (fb->double_buffered && (fb->backbuffer.flags & SURFACE_FLAG_OWNS_BUFFER)) {
            surface_destroy(&fb->backbuffer);
        }
        return rc;
    }

    return EOK;
}

int fb_device_init_from_bootinfo(fb_device_t *fb, const struct zefite_boot_info *info) {
    if (!fb || !info) {
        return -EINVAL;
    }

    int valid = bootinfo_validate(info);
    if (valid != BOOTINFO_OK) {
        return -EINVAL;
    }

    if (info->fb.base_address == 0 || info->fb.width == 0 || info->fb.height == 0) {
        return -ENODEV;
    }

    pixel_format_t format = PIXEL_FORMAT_UNKNOWN;
    if (info->fb.bpp == 32) {
        format = PIXEL_FORMAT_BGRA8888;
    } else if (info->fb.bpp == 24) {
        format = PIXEL_FORMAT_BGR888;
    } else if (info->fb.bpp == 16) {
        format = PIXEL_FORMAT_RGB565;
    } else {
        return -EINVAL;
    }

    return fb_device_init(fb, info->fb.width, info->fb.height, info->fb.pitch,
                          format, (void *)(uintptr_t)info->fb.base_address, NULL);
}

static int fb_copy_rect_raw(fb_device_t *fb, const rect_t *clipped, size_t *out_bytes_copied) {
    uint8_t bytes_per_pixel = fb->frontbuffer.bytes_per_pixel;
    size_t copy_bytes = (size_t)clipped->width * bytes_per_pixel;
    size_t copied = 0;

    for (int32_t row = 0; row < clipped->height; row++) {
        int32_t y = clipped->y + row;
        size_t offset = ((size_t)y * fb->frontbuffer.pitch) + ((size_t)clipped->x * bytes_per_pixel);

        uint8_t *dst = (uint8_t *)fb->frontbuffer.pixels + offset;
        const uint8_t *src = (const uint8_t *)fb->backbuffer.pixels + offset;

        kmemcpy(dst, src, copy_bytes);
        copied += copy_bytes;
    }

    if (out_bytes_copied) {
        *out_bytes_copied = copied;
    }
    return EOK;
}

int fb_present(fb_device_t *fb) {
    if (!fb) {
        return -EINVAL;
    }
    if (!fb->double_buffered) {
        return EOK;
    }
    if (!fb->frontbuffer.pixels || !fb->backbuffer.pixels) {
        return -EIO;
    }

    rect_t entire = rect_make(0, 0, (int32_t)fb->frontbuffer.width, (int32_t)fb->frontbuffer.height);
    size_t bytes_copied = 0;

    spinlock_acquire(&fb->lock);
    fb_copy_rect_raw(fb, &entire, &bytes_copied);
    spinlock_release(&fb->lock);

    fb->stats.frames_presented++;
    fb->stats.full_flips++;
    fb->stats.bytes_copied += bytes_copied;
    damage_region_reset(&fb->damage);

    return EOK;
}

int fb_present_rect(fb_device_t *fb, const rect_t *dirty_rect) {
    if (!fb || !dirty_rect) {
        return -EINVAL;
    }
    if (!fb->double_buffered) {
        return EOK;
    }
    if (!fb->frontbuffer.pixels || !fb->backbuffer.pixels) {
        return -EIO;
    }

    rect_t fb_bounds = rect_make(0, 0, (int32_t)fb->frontbuffer.width, (int32_t)fb->frontbuffer.height);
    rect_t clipped = rect_intersect(dirty_rect, &fb_bounds);
    if (rect_is_empty(&clipped)) {
        return EOK;
    }

    size_t bytes_copied = 0;

    spinlock_acquire(&fb->lock);
    fb_copy_rect_raw(fb, &clipped, &bytes_copied);
    spinlock_release(&fb->lock);

    uint64_t full_frame = (uint64_t)fb->frontbuffer.pitch * fb->frontbuffer.height;
    fb->stats.frames_presented++;
    fb->stats.damage_flips++;
    fb->stats.rects_batched++;
    fb->stats.bytes_copied += bytes_copied;
    if (full_frame > bytes_copied) {
        fb->stats.bytes_saved += (full_frame - bytes_copied);
    }

    return EOK;
}

int fb_mark_damage(fb_device_t *fb, const rect_t *dirty_rect) {
    if (!fb || !dirty_rect) {
        return -EINVAL;
    }
    rect_t fb_bounds = rect_make(0, 0, (int32_t)fb->frontbuffer.width, (int32_t)fb->frontbuffer.height);
    return damage_region_add(&fb->damage, dirty_rect, &fb_bounds);
}

int fb_present_damage(fb_device_t *fb) {
    if (!fb) {
        return -EINVAL;
    }
    if (!fb->double_buffered) {
        return EOK;
    }
    if (!fb->frontbuffer.pixels || !fb->backbuffer.pixels) {
        return -EIO;
    }

    if (damage_region_is_empty(&fb->damage)) {
        return EOK;
    }

    if (fb->damage.is_full_damage) {
        return fb_present(fb);
    }

    const rect_t *rects = NULL;
    size_t count = damage_region_get_rects(&fb->damage, &rects);
    if (count == 0) {
        return EOK;
    }

    rect_t fb_bounds = rect_make(0, 0, (int32_t)fb->frontbuffer.width, (int32_t)fb->frontbuffer.height);
    size_t total_copied = 0;

    spinlock_acquire(&fb->lock);

    for (size_t i = 0; i < count; i++) {
        rect_t clipped = rect_intersect(&rects[i], &fb_bounds);
        if (rect_is_empty(&clipped)) {
            continue;
        }

        size_t batch_bytes = 0;
        fb_copy_rect_raw(fb, &clipped, &batch_bytes);
        total_copied += batch_bytes;
    }

    spinlock_release(&fb->lock);

    uint64_t full_frame = (uint64_t)fb->frontbuffer.pitch * fb->frontbuffer.height;
    fb->stats.frames_presented++;
    fb->stats.damage_flips++;
    fb->stats.rects_batched += count;
    fb->stats.bytes_copied += total_copied;
    if (full_frame > total_copied) {
        fb->stats.bytes_saved += (full_frame - total_copied);
    }

    damage_region_reset(&fb->damage);
    return EOK;
}

int fb_get_stats(const fb_device_t *fb, fb_stats_t *out_stats) {
    if (!fb || !out_stats) {
        return -EINVAL;
    }
    *out_stats = fb->stats;
    return EOK;
}

int fb_reset_stats(fb_device_t *fb) {
    if (!fb) {
        return -EINVAL;
    }
    spinlock_acquire(&fb->lock);
    kmemset(&fb->stats, 0, sizeof(fb->stats));
    spinlock_release(&fb->lock);
    return EOK;
}

surface_t *fb_get_draw_surface(fb_device_t *fb) {
    if (!fb) {
        return NULL;
    }
    if (fb->double_buffered) {
        return &fb->backbuffer;
    }
    return &fb->frontbuffer;
}
