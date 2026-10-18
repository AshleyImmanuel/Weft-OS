#ifndef ZEFITE_VIDEO_FONT_H
#define ZEFITE_VIDEO_FONT_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/video/surface.h"

/* Font Metrics Descriptor */
typedef struct font_metrics {
    uint8_t width;        /* Width of each glyph cell in pixels */
    uint8_t height;       /* Height of each glyph cell in pixels */
    uint8_t ascent;       /* Pixels from top to baseline */
    uint8_t descent;      /* Pixels below baseline */
    uint8_t line_spacing; /* Vertical space added between scanlines */
} font_metrics_t;

/* Monospaced Bitmap Font Structure */
typedef struct font {
    const char *name;
    font_metrics_t metrics;
    uint32_t first_char;       /* First supported codepoint (e.g. 0x20) */
    uint32_t last_char;        /* Last supported codepoint (e.g. 0x7E) */
    const uint8_t *glyph_data; /* 1-bit-per-pixel bitmap data */
    uint32_t glyph_bytes;      /* Bytes per glyph cell */
    char default_char;         /* Replacement character for unmapped glyphs */
} font_t;

/* Built-in Clean-Room System Fonts */
extern const font_t font_builtin_8x16;
extern const font_t font_builtin_8x8;

/* Font Accessors */
const font_t *font_get_default(void);
const font_t *font_get_by_name(const char *name);

/* Text Alignment Modes */
typedef enum text_align {
    TEXT_ALIGN_LEFT   = 0,
    TEXT_ALIGN_CENTER = 1,
    TEXT_ALIGN_RIGHT  = 2
} text_align_t;

/* Text Wrapping Strategies */
typedef enum text_wrap {
    TEXT_WRAP_NONE = 0, /* Clip at right bounding margin */
    TEXT_WRAP_CHAR = 1, /* Wrap at character boundary */
    TEXT_WRAP_WORD = 2  /* Wrap at whitespace/word boundary */
} text_wrap_t;

/* Text Measurement Metrics */
typedef struct text_metrics {
    int32_t width;          /* Total bounding width in pixels */
    int32_t height;         /* Total bounding height in pixels */
    int32_t line_count;     /* Number of formatted lines */
    int32_t max_line_width; /* Width of widest line in pixels */
} text_metrics_t;

/* UTF-8 Byte Stream Decoder */
int utf8_decode_next(const char *str, size_t len, size_t *offset, uint32_t *out_codepoint);

/* Text Dimensions Measurement */
int font_measure_string(const char *str, const font_t *font, text_metrics_t *out_metrics);

/* Single Glyph Rendering */
int surface_draw_char(surface_t *s, int32_t x, int32_t y, uint32_t codepoint,
                      const font_t *font, color_t fg_color, color_t bg_color,
                      bool transparent_bg);

/* String Rendering with Line Breaks and Optional Damage Output */
int surface_draw_string(surface_t *s, int32_t x, int32_t y, const char *str,
                       const font_t *font, color_t fg_color, color_t bg_color,
                       bool transparent_bg, rect_t *out_damaged_rect);

/* Multi-Line Bounded Text Layout and Alignment Engine */
int surface_draw_text_box(surface_t *s, const rect_t *box, const char *text,
                          const font_t *font, color_t fg_color, color_t bg_color,
                          bool transparent_bg, text_align_t align, text_wrap_t wrap,
                          rect_t *out_damaged_rect);

#endif /* ZEFITE_VIDEO_FONT_H */
