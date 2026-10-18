#ifndef ZEFITE_VIDEO_SURFACE_H
#define ZEFITE_VIDEO_SURFACE_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"

/* Standard Supported Pixel Formats */
typedef enum pixel_format {
    PIXEL_FORMAT_UNKNOWN   = 0,
    PIXEL_FORMAT_RGBA8888  = 1, /* 32 bpp, 4 bytes/pixel: R, G, B, A in memory order */
    PIXEL_FORMAT_BGRA8888  = 2, /* 32 bpp, 4 bytes/pixel: B, G, R, A (UEFI GOP / VESA default) */
    PIXEL_FORMAT_RGB888    = 3, /* 24 bpp, 3 bytes/pixel: R, G, B */
    PIXEL_FORMAT_BGR888    = 4, /* 24 bpp, 3 bytes/pixel: B, G, R */
    PIXEL_FORMAT_RGB565    = 5  /* 16 bpp, 2 bytes/pixel: 5-bit R, 6-bit G, 5-bit B */
} pixel_format_t;

/* Packed 32-bit Color (0xAARRGGBB) */
typedef uint32_t color_t;

#define COLOR_ARGB(a, r, g, b) \
    (((uint32_t)((a) & 0xFF) << 24) | \
     ((uint32_t)((r) & 0xFF) << 16) | \
     ((uint32_t)((g) & 0xFF) << 8)  | \
     ((uint32_t)((b) & 0xFF)))

#define COLOR_RGB(r, g, b) COLOR_ARGB(0xFF, (r), (g), (b))

#define COLOR_GET_A(c) (((c) >> 24) & 0xFF)
#define COLOR_GET_R(c) (((c) >> 16) & 0xFF)
#define COLOR_GET_G(c) (((c) >> 8) & 0xFF)
#define COLOR_GET_B(c) ((c) & 0xFF)

/* Predefined Color Constants */
#define COLOR_BLACK         COLOR_ARGB(0xFF, 0x00, 0x00, 0x00)
#define COLOR_WHITE         COLOR_ARGB(0xFF, 0xFF, 0xFF, 0xFF)
#define COLOR_RED           COLOR_ARGB(0xFF, 0xFF, 0x00, 0x00)
#define COLOR_GREEN         COLOR_ARGB(0xFF, 0x00, 0xFF, 0x00)
#define COLOR_BLUE          COLOR_ARGB(0xFF, 0x00, 0x00, 0xFF)
#define COLOR_YELLOW        COLOR_ARGB(0xFF, 0xFF, 0xFF, 0x00)
#define COLOR_CYAN          COLOR_ARGB(0xFF, 0x00, 0xFF, 0xFF)
#define COLOR_MAGENTA       COLOR_ARGB(0xFF, 0xFF, 0x00, 0xFF)
#define COLOR_GRAY          COLOR_ARGB(0xFF, 0x80, 0x80, 0x80)
#define COLOR_DARK_GRAY     COLOR_ARGB(0xFF, 0x40, 0x40, 0x40)
#define COLOR_LIGHT_GRAY    COLOR_ARGB(0xFF, 0xC0, 0xC0, 0xC0)
#define COLOR_TRANSPARENT   COLOR_ARGB(0x00, 0x00, 0x00, 0x00)

/* Alpha Compositing (Porter-Duff Source-Over) */
color_t color_blend_over(color_t src, color_t dst);

/* 2D Point */
typedef struct point {
    int32_t x;
    int32_t y;
} point_t;

/* 2D Rectangle */
typedef struct rect {
    int32_t x;
    int32_t y;
    int32_t width;
    int32_t height;
} rect_t;

rect_t rect_make(int32_t x, int32_t y, int32_t width, int32_t height);
bool   rect_is_empty(const rect_t *r);
bool   rect_contains_point(const rect_t *r, int32_t x, int32_t y);
rect_t rect_intersect(const rect_t *a, const rect_t *b);
rect_t rect_union(const rect_t *a, const rect_t *b);

/* Surface Flags */
#define SURFACE_FLAG_NONE         0x00000000
#define SURFACE_FLAG_OWNS_BUFFER  0x00000001
#define SURFACE_FLAG_HARDWARE_FB  0x00000002

/* 2D Software Drawing Surface */
typedef struct surface {
    uint32_t width;
    uint32_t height;
    uint32_t pitch;            /* Stride in bytes per scanline */
    uint8_t  bpp;              /* Bits per pixel (16, 24, 32) */
    uint8_t  bytes_per_pixel;  /* 2, 3, 4 */
    pixel_format_t format;
    uint32_t flags;
    void     *pixels;          /* Pointer to pixel buffer */
    rect_t   clip;             /* Active clipping boundary */
    spinlock_t lock;
} surface_t;

/* Pixel format queries */
uint8_t pixel_format_get_bpp(pixel_format_t format);
uint8_t pixel_format_get_bytes(pixel_format_t format);

/* Lifecycle Management */
int  surface_init(surface_t *s, uint32_t width, uint32_t height, uint32_t pitch, pixel_format_t format, void *pixels, uint32_t flags);
int  surface_create(surface_t *s, uint32_t width, uint32_t height, pixel_format_t format);
void surface_destroy(surface_t *s);

/* Clipping Operations */
int  surface_set_clip(surface_t *s, const rect_t *clip);
int  surface_reset_clip(surface_t *s);

/* Raster Drawing Primitives */
int     surface_clear(surface_t *s, color_t color);
int     surface_put_pixel(surface_t *s, int32_t x, int32_t y, color_t color);
color_t surface_get_pixel(const surface_t *s, int32_t x, int32_t y);
int     surface_fill_rect(surface_t *s, const rect_t *r, color_t color);
int     surface_draw_rect(surface_t *s, const rect_t *r, color_t color, uint32_t line_width);
int     surface_draw_line(surface_t *s, int32_t x0, int32_t y0, int32_t x1, int32_t y1, color_t color);

/* Bit-Block Transfers (Blitting) */
int surface_blit(surface_t *dst, int32_t dst_x, int32_t dst_y, const surface_t *src, bool blend_alpha);
int surface_blit_rect(surface_t *dst, int32_t dst_x, int32_t dst_y, const surface_t *src, const rect_t *src_rect, bool blend_alpha);

#endif /* ZEFITE_VIDEO_SURFACE_H */
