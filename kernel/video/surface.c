#include "zefite/video/surface.h"
#include "zefite/kstring.h"
#include "zefite/mm/heap.h"

uint8_t pixel_format_get_bpp(pixel_format_t format) {
    switch (format) {
        case PIXEL_FORMAT_RGBA8888:
        case PIXEL_FORMAT_BGRA8888:
            return 32;
        case PIXEL_FORMAT_RGB888:
        case PIXEL_FORMAT_BGR888:
            return 24;
        case PIXEL_FORMAT_RGB565:
            return 16;
        default:
            return 0;
    }
}

uint8_t pixel_format_get_bytes(pixel_format_t format) {
    uint8_t bpp = pixel_format_get_bpp(format);
    return (uint8_t)((bpp + 7) / 8);
}

color_t color_blend_over(color_t src, color_t dst) {
    uint32_t sa = COLOR_GET_A(src);
    if (sa == 255) {
        return src;
    }
    if (sa == 0) {
        return dst;
    }

    uint32_t inv_sa = 255 - sa;
    uint32_t da = COLOR_GET_A(dst);

    uint32_t out_a = sa + ((da * inv_sa + 127) / 255);
    if (out_a > 255) out_a = 255;

    uint32_t sr = COLOR_GET_R(src);
    uint32_t sg = COLOR_GET_G(src);
    uint32_t sb = COLOR_GET_B(src);

    uint32_t dr = COLOR_GET_R(dst);
    uint32_t dg = COLOR_GET_G(dst);
    uint32_t db = COLOR_GET_B(dst);

    uint32_t out_r = (sr * sa + dr * inv_sa + 127) / 255;
    uint32_t out_g = (sg * sa + dg * inv_sa + 127) / 255;
    uint32_t out_b = (sb * sa + db * inv_sa + 127) / 255;

    if (out_r > 255) out_r = 255;
    if (out_g > 255) out_g = 255;
    if (out_b > 255) out_b = 255;

    return COLOR_ARGB(out_a, out_r, out_g, out_b);
}

rect_t rect_make(int32_t x, int32_t y, int32_t width, int32_t height) {
    rect_t r;
    r.x = x;
    r.y = y;
    r.width = (width > 0) ? width : 0;
    r.height = (height > 0) ? height : 0;
    return r;
}

bool rect_is_empty(const rect_t *r) {
    if (!r || r->width <= 0 || r->height <= 0) {
        return true;
    }
    return false;
}

bool rect_contains_point(const rect_t *r, int32_t x, int32_t y) {
    if (rect_is_empty(r)) {
        return false;
    }
    return (x >= r->x && x < r->x + r->width &&
            y >= r->y && y < r->y + r->height);
}

rect_t rect_intersect(const rect_t *a, const rect_t *b) {
    if (rect_is_empty(a) || rect_is_empty(b)) {
        return rect_make(0, 0, 0, 0);
    }

    int32_t x1 = (a->x > b->x) ? a->x : b->x;
    int32_t y1 = (a->y > b->y) ? a->y : b->y;

    int32_t a_x2 = a->x + a->width;
    int32_t b_x2 = b->x + b->width;
    int32_t x2 = (a_x2 < b_x2) ? a_x2 : b_x2;

    int32_t a_y2 = a->y + a->height;
    int32_t b_y2 = b->y + b->height;
    int32_t y2 = (a_y2 < b_y2) ? a_y2 : b_y2;

    if (x2 <= x1 || y2 <= y1) {
        return rect_make(0, 0, 0, 0);
    }

    return rect_make(x1, y1, x2 - x1, y2 - y1);
}

rect_t rect_union(const rect_t *a, const rect_t *b) {
    if (rect_is_empty(a)) return (b ? *b : rect_make(0, 0, 0, 0));
    if (rect_is_empty(b)) return (a ? *a : rect_make(0, 0, 0, 0));

    int32_t x1 = (a->x < b->x) ? a->x : b->x;
    int32_t y1 = (a->y < b->y) ? a->y : b->y;

    int32_t a_x2 = a->x + a->width;
    int32_t b_x2 = b->x + b->width;
    int32_t x2 = (a_x2 > b_x2) ? a_x2 : b_x2;

    int32_t a_y2 = a->y + a->height;
    int32_t b_y2 = b->y + b->height;
    int32_t y2 = (a_y2 > b_y2) ? a_y2 : b_y2;

    return rect_make(x1, y1, x2 - x1, y2 - y1);
}

static inline void pack_pixel(pixel_format_t fmt, color_t c, uint8_t *dst) {
    uint8_t a = (uint8_t)COLOR_GET_A(c);
    uint8_t r = (uint8_t)COLOR_GET_R(c);
    uint8_t g = (uint8_t)COLOR_GET_G(c);
    uint8_t b = (uint8_t)COLOR_GET_B(c);

    switch (fmt) {
        case PIXEL_FORMAT_RGBA8888:
            dst[0] = r;
            dst[1] = g;
            dst[2] = b;
            dst[3] = a;
            break;
        case PIXEL_FORMAT_BGRA8888:
            dst[0] = b;
            dst[1] = g;
            dst[2] = r;
            dst[3] = a;
            break;
        case PIXEL_FORMAT_RGB888:
            dst[0] = r;
            dst[1] = g;
            dst[2] = b;
            break;
        case PIXEL_FORMAT_BGR888:
            dst[0] = b;
            dst[1] = g;
            dst[2] = r;
            break;
        case PIXEL_FORMAT_RGB565: {
            uint16_t v = (uint16_t)((((r >> 3) & 0x1F) << 11) |
                                   (((g >> 2) & 0x3F) << 5)  |
                                   ((b >> 3) & 0x1F));
            *(uint16_t *)dst = v;
            break;
        }
        default:
            break;
    }
}

static inline color_t unpack_pixel(pixel_format_t fmt, const uint8_t *src) {
    switch (fmt) {
        case PIXEL_FORMAT_RGBA8888:
            return COLOR_ARGB(src[3], src[0], src[1], src[2]);
        case PIXEL_FORMAT_BGRA8888:
            return COLOR_ARGB(src[3], src[2], src[1], src[0]);
        case PIXEL_FORMAT_RGB888:
            return COLOR_RGB(src[0], src[1], src[2]);
        case PIXEL_FORMAT_BGR888:
            return COLOR_RGB(src[2], src[1], src[0]);
        case PIXEL_FORMAT_RGB565: {
            uint16_t v = *(const uint16_t *)src;
            uint32_t r = (uint32_t)(((v >> 11) & 0x1F) * 255 / 31);
            uint32_t g = (uint32_t)(((v >> 5) & 0x3F) * 255 / 63);
            uint32_t b = (uint32_t)((v & 0x1F) * 255 / 31);
            return COLOR_RGB(r, g, b);
        }
        default:
            return COLOR_TRANSPARENT;
    }
}

int surface_init(surface_t *s, uint32_t width, uint32_t height, uint32_t pitch, pixel_format_t format, void *pixels, uint32_t flags) {
    if (!s || width == 0 || height == 0 || !pixels || format == PIXEL_FORMAT_UNKNOWN) {
        return -EINVAL;
    }

    uint8_t bytes = pixel_format_get_bytes(format);
    if (bytes == 0) {
        return -EINVAL;
    }

    if (pitch < width * bytes) {
        return -EINVAL;
    }

    s->width = width;
    s->height = height;
    s->pitch = pitch;
    s->bpp = pixel_format_get_bpp(format);
    s->bytes_per_pixel = bytes;
    s->format = format;
    s->flags = flags;
    s->pixels = pixels;
    s->clip = rect_make(0, 0, (int32_t)width, (int32_t)height);
    spinlock_init(&s->lock);

    return 0;
}

int surface_create(surface_t *s, uint32_t width, uint32_t height, pixel_format_t format) {
    if (!s || width == 0 || height == 0 || format == PIXEL_FORMAT_UNKNOWN) {
        return -EINVAL;
    }

    uint8_t bytes = pixel_format_get_bytes(format);
    if (bytes == 0) {
        return -EINVAL;
    }

    uint32_t pitch = width * bytes;
    size_t total_bytes = (size_t)pitch * height;

    void *buf = kmalloc(total_bytes);
    if (!buf) {
        return -ENOMEM;
    }

    kmemset(buf, 0, total_bytes);
    return surface_init(s, width, height, pitch, format, buf, SURFACE_FLAG_OWNS_BUFFER);
}

void surface_destroy(surface_t *s) {
    if (!s) {
        return;
    }

    spinlock_acquire(&s->lock);
    if ((s->flags & SURFACE_FLAG_OWNS_BUFFER) && s->pixels != NULL) {
        kfree(s->pixels);
        s->pixels = NULL;
    }
    s->width = 0;
    s->height = 0;
    s->pitch = 0;
    s->flags = 0;
    spinlock_release(&s->lock);
}

int surface_set_clip(surface_t *s, const rect_t *clip) {
    if (!s) {
        return -EINVAL;
    }

    spinlock_acquire(&s->lock);
    rect_t surface_bounds = rect_make(0, 0, (int32_t)s->width, (int32_t)s->height);
    if (!clip || rect_is_empty(clip)) {
        s->clip = surface_bounds;
    } else {
        s->clip = rect_intersect(&surface_bounds, clip);
    }
    spinlock_release(&s->lock);
    return 0;
}

int surface_reset_clip(surface_t *s) {
    return surface_set_clip(s, NULL);
}

int surface_put_pixel(surface_t *s, int32_t x, int32_t y, color_t color) {
    if (!s || !s->pixels) {
        return -EINVAL;
    }

    if (!rect_contains_point(&s->clip, x, y)) {
        return 0; /* Clipped safely */
    }

    uint8_t *p = (uint8_t *)s->pixels + (y * s->pitch) + (x * s->bytes_per_pixel);

    uint32_t alpha = COLOR_GET_A(color);
    if (alpha < 255) {
        if (alpha == 0) {
            return 0;
        }
        color_t cur = unpack_pixel(s->format, p);
        color = color_blend_over(color, cur);
    }

    pack_pixel(s->format, color, p);
    return 0;
}

color_t surface_get_pixel(const surface_t *s, int32_t x, int32_t y) {
    if (!s || !s->pixels) {
        return COLOR_TRANSPARENT;
    }

    if (x < 0 || (uint32_t)x >= s->width || y < 0 || (uint32_t)y >= s->height) {
        return COLOR_TRANSPARENT;
    }

    const uint8_t *p = (const uint8_t *)s->pixels + (y * s->pitch) + (x * s->bytes_per_pixel);
    return unpack_pixel(s->format, p);
}

int surface_clear(surface_t *s, color_t color) {
    if (!s || !s->pixels) {
        return -EINVAL;
    }

    spinlock_acquire(&s->lock);
    uint8_t pixel_bytes[4];
    pack_pixel(s->format, color, pixel_bytes);
    uint8_t bpp_bytes = s->bytes_per_pixel;

    if (bpp_bytes == 4) {
        uint32_t val = *(uint32_t *)pixel_bytes;
        for (uint32_t y = 0; y < s->height; y++) {
            uint32_t *row = (uint32_t *)((uint8_t *)s->pixels + (y * s->pitch));
            for (uint32_t x = 0; x < s->width; x++) {
                row[x] = val;
            }
        }
    } else {
        for (uint32_t y = 0; y < s->height; y++) {
            uint8_t *row = (uint8_t *)s->pixels + (y * s->pitch);
            for (uint32_t x = 0; x < s->width; x++) {
                kmemcpy(row + (x * bpp_bytes), pixel_bytes, bpp_bytes);
            }
        }
    }
    spinlock_release(&s->lock);
    return 0;
}

int surface_fill_rect(surface_t *s, const rect_t *r, color_t color) {
    if (!s || !s->pixels || !r) {
        return -EINVAL;
    }

    spinlock_acquire(&s->lock);
    rect_t clipped = rect_intersect(r, &s->clip);
    if (rect_is_empty(&clipped)) {
        spinlock_release(&s->lock);
        return 0;
    }

    uint8_t bpp_bytes = s->bytes_per_pixel;
    uint32_t alpha = COLOR_GET_A(color);

    /* Fast path for solid opaque 32-bit fills */
    if (alpha == 255 && bpp_bytes == 4) {
        uint8_t pixel_bytes[4];
        pack_pixel(s->format, color, pixel_bytes);
        uint32_t raw_val = *(uint32_t *)pixel_bytes;

        for (int32_t row = clipped.y; row < clipped.y + clipped.height; row++) {
            uint32_t *line = (uint32_t *)((uint8_t *)s->pixels + (row * s->pitch) + (clipped.x * 4));
            for (int32_t col = 0; col < clipped.width; col++) {
                line[col] = raw_val;
            }
        }
        spinlock_release(&s->lock);
        return 0;
    }

    /* General path supporting alpha blending across all formats */
    for (int32_t row = clipped.y; row < clipped.y + clipped.height; row++) {
        uint8_t *p = (uint8_t *)s->pixels + (row * s->pitch) + (clipped.x * bpp_bytes);
        for (int32_t col = 0; col < clipped.width; col++) {
            color_t final_color = color;
            if (alpha < 255) {
                if (alpha == 0) {
                    p += bpp_bytes;
                    continue;
                }
                color_t cur = unpack_pixel(s->format, p);
                final_color = color_blend_over(color, cur);
            }
            pack_pixel(s->format, final_color, p);
            p += bpp_bytes;
        }
    }

    spinlock_release(&s->lock);
    return 0;
}

int surface_draw_rect(surface_t *s, const rect_t *r, color_t color, uint32_t line_width) {
    if (!s || !r || line_width == 0) {
        return -EINVAL;
    }

    int32_t lw = (int32_t)line_width;

    /* Top */
    rect_t top = rect_make(r->x, r->y, r->width, lw);
    surface_fill_rect(s, &top, color);

    /* Bottom */
    rect_t bottom = rect_make(r->x, r->y + r->height - lw, r->width, lw);
    surface_fill_rect(s, &bottom, color);

    /* Left */
    rect_t left = rect_make(r->x, r->y + lw, lw, r->height - (2 * lw));
    surface_fill_rect(s, &left, color);

    /* Right */
    rect_t right = rect_make(r->x + r->width - lw, r->y + lw, lw, r->height - (2 * lw));
    surface_fill_rect(s, &right, color);

    return 0;
}

int surface_draw_line(surface_t *s, int32_t x0, int32_t y0, int32_t x1, int32_t y1, color_t color) {
    if (!s || !s->pixels) {
        return -EINVAL;
    }

    int32_t dx = (x1 > x0) ? (x1 - x0) : (x0 - x1);
    int32_t sx = (x0 < x1) ? 1 : -1;
    int32_t dy = (y1 > y0) ? -(y1 - y0) : -(y0 - y1);
    int32_t sy = (y0 < y1) ? 1 : -1;
    int32_t err = dx + dy;

    spinlock_acquire(&s->lock);

    while (1) {
        surface_put_pixel(s, x0, y0, color);
        if (x0 == x1 && y0 == y1) {
            break;
        }
        int32_t e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }

    spinlock_release(&s->lock);
    return 0;
}

int surface_blit(surface_t *dst, int32_t dst_x, int32_t dst_y, const surface_t *src, bool blend_alpha) {
    if (!src) {
        return -EINVAL;
    }
    rect_t src_bounds = rect_make(0, 0, (int32_t)src->width, (int32_t)src->height);
    return surface_blit_rect(dst, dst_x, dst_y, src, &src_bounds, blend_alpha);
}

int surface_blit_rect(surface_t *dst, int32_t dst_x, int32_t dst_y, const surface_t *src, const rect_t *src_rect, bool blend_alpha) {
    if (!dst || !dst->pixels || !src || !src->pixels || !src_rect) {
        return -EINVAL;
    }

    rect_t src_bounds = rect_make(0, 0, (int32_t)src->width, (int32_t)src->height);
    rect_t valid_src = rect_intersect(src_rect, &src_bounds);
    if (rect_is_empty(&valid_src)) {
        return 0;
    }

    /* Target destination rectangle */
    rect_t target_dst = rect_make(dst_x, dst_y, valid_src.width, valid_src.height);
    rect_t clipped_dst = rect_intersect(&target_dst, &dst->clip);
    if (rect_is_empty(&clipped_dst)) {
        return 0;
    }

    /* Adjust source origin offset by destination clipping */
    int32_t src_start_x = valid_src.x + (clipped_dst.x - dst_x);
    int32_t src_start_y = valid_src.y + (clipped_dst.y - dst_y);

    spinlock_acquire(&dst->lock);

    /* Fast path: identical format, no alpha blending */
    if (dst->format == src->format && !blend_alpha) {
        size_t row_bytes = (size_t)clipped_dst.width * dst->bytes_per_pixel;
        for (int32_t row = 0; row < clipped_dst.height; row++) {
            uint8_t *dst_p = (uint8_t *)dst->pixels + ((clipped_dst.y + row) * dst->pitch) + (clipped_dst.x * dst->bytes_per_pixel);
            const uint8_t *src_p = (const uint8_t *)src->pixels + ((src_start_y + row) * src->pitch) + (src_start_x * src->bytes_per_pixel);
            kmemcpy(dst_p, src_p, row_bytes);
        }
        spinlock_release(&dst->lock);
        return 0;
    }

    /* General blit path with format conversion and optional alpha blending */
    for (int32_t row = 0; row < clipped_dst.height; row++) {
        uint8_t *dst_p = (uint8_t *)dst->pixels + ((clipped_dst.y + row) * dst->pitch) + (clipped_dst.x * dst->bytes_per_pixel);
        const uint8_t *src_p = (const uint8_t *)src->pixels + ((src_start_y + row) * src->pitch) + (src_start_x * src->bytes_per_pixel);

        for (int32_t col = 0; col < clipped_dst.width; col++) {
            color_t sc = unpack_pixel(src->format, src_p);
            color_t final_c = sc;

            if (blend_alpha) {
                color_t dc = unpack_pixel(dst->format, dst_p);
                final_c = color_blend_over(sc, dc);
            }

            pack_pixel(dst->format, final_c, dst_p);

            src_p += src->bytes_per_pixel;
            dst_p += dst->bytes_per_pixel;
        }
    }

    spinlock_release(&dst->lock);
    return 0;
}
