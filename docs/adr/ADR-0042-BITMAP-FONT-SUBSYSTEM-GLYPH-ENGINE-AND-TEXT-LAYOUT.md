# ADR-0042: Bitmap Font Subsystem, Glyph Engine, and Text Layout

## Status
ACCEPTED

## Context
With the completion of Phase G01 (Framebuffer Device & Software Surface) and Phase G02 (Damage Tracking & Presentation Sync), Zefite OS possesses the capability to manage display hardware, perform accelerated offscreen rasterization, and batch dirty updates.

To construct graphical user interface elements, terminal emulators, window titles, diagnostic HUDs, and desktop widgets, the system requires an efficient, memory-safe, and self-contained **text rendering and layout subsystem**:
1. **Lightweight Freestanding Execution**: Early boot, kernel crash screens, system services, and compositor core must render readable text without depending on complex user-space vector font libraries (such as FreeType or HarfBuzz).
2. **Zero-Allocation Operation**: Text measurement, line wrapping, and glyph blitting must execute without heap allocations ($O(1)$ memory overhead) to remain safe within high-frequency rendering loops and interrupt-safe diagnostic contexts.
3. **Format & Clipping Agnostic**: Glyphs must render cleanly across all five supported display formats (`RGBA8888`, `BGRA8888`, `RGB888`, `BGR888`, `RGB565`), respecting the active surface clipping bounds (`surface->clip`).
4. **UTF-8 Support & Error Recovery**: The engine must safely decode UTF-8 byte streams, handling invalid byte sequences, overlong encodings, and unexpected truncation gracefully with fallback substitution.
5. **Layout and Alignment**: Applications require multi-line bounding box layout with horizontal alignment (Left, Center, Right) and wrapping modes (None, Character, Word).
6. **Damage Region Integration**: Text drawing operations must compute their affected bounding rectangles so the damage tracker can invalidate only the modified pixel regions.

## Decision

### 1. Monospaced Bitmap Font Architecture (`font_t`)
The system introduces a compact, 1-bit-per-pixel bitmap font model:
```c
typedef struct font_metrics {
    uint8_t width;        /* Glyph cell width in pixels */
    uint8_t height;       /* Glyph cell height in pixels */
    uint8_t ascent;       /* Pixels above baseline */
    uint8_t descent;      /* Pixels below baseline */
    uint8_t line_spacing; /* Additional vertical gap between lines */
} font_metrics_t;

typedef struct font {
    const char *name;
    font_metrics_t metrics;
    uint32_t first_char;  /* First supported codepoint (e.g., 0x20) */
    uint32_t last_char;   /* Last supported codepoint (e.g., 0x7E) */
    const uint8_t *glyph_data; /* 1-bit-per-pixel packed bitmap array */
    uint32_t glyph_bytes; /* Bytes per glyph (e.g., 16 for 8x16, 8 for 8x8) */
    char default_char;    /* Fallback replacement for unmapped glyphs */
} font_t;
```

### 2. Built-in Clean-Room System Fonts
Zefite OS provides two embedded, clean-room bitmap fonts:
- `font_builtin_8x16`: Standard 8x16 console/desktop font offering optimal legibility on modern high-resolution displays (1080p, 1440p).
- `font_builtin_8x8`: Compact 8x8 font tailored for debug logs, high-density panels, and embedded telemetry widgets.

Both fonts cover standard printable ASCII characters (0x20 through 0x7E) and use unmapped fallback characters (`?`) for missing codepoints.

### 3. Bounded UTF-8 Decoding (`utf8_decode_next`)
The decoder extracts 32-bit Unicode codepoints from byte streams:
```c
int utf8_decode_next(const char *str, size_t len, size_t *offset, uint32_t *out_codepoint);
```
- Accepts standard 1-byte (ASCII), 2-byte, 3-byte, and 4-byte UTF-8 sequences.
- Validates continuation bytes (`0x80..0xBF`) and rejects overlong encodings.
- On decoding errors or truncated sequences, returns a replacement character (`'?'` or `0xFFFD`) and advances by 1 byte to prevent infinite parsing loops.

### 4. Glyph Rasterization & Surface Drawing
Text rendering primitives integrate directly with `surface_t`:
- `surface_draw_char`: Blits a single glyph at `(x, y)` using foreground color, with opaque background or transparent alpha background.
- `surface_draw_string`: Draws a single or multi-line string, updating caret position and computing the dirty bounding box.
- Pixel blitting utilizes scanline bit-mask expansion directly into the target surface pixel format, strictly bounds-checked against `surface->clip`.

### 5. Text Layout & Bounding Box Engine (`surface_draw_text_box`)
The text layout engine formats text inside a designated rectangle `rect_t`:
```c
typedef enum text_align {
    TEXT_ALIGN_LEFT   = 0,
    TEXT_ALIGN_CENTER = 1,
    TEXT_ALIGN_RIGHT  = 2
} text_align_t;

typedef enum text_wrap {
    TEXT_WRAP_NONE = 0, /* Clip at right boundary */
    TEXT_WRAP_CHAR = 1, /* Wrap at character boundary */
    TEXT_WRAP_WORD = 2  /* Wrap at word/whitespace boundary */
} text_wrap_t;

int surface_draw_text_box(surface_t *s, const rect_t *box, const char *text,
                          const font_t *font, color_t fg, color_t bg,
                          bool transparent_bg, text_align_t align, text_wrap_t wrap,
                          rect_t *out_damaged_rect);
```
- Performs two passes or lookahead word measurement without heap allocation.
- Computes line widths for centered and right-aligned text placement.
- Breaks lines at whitespace delimiters (`' '`, `'\t'`, `'\n'`) for word-wrap mode.

### 6. Damage Region Output
Every drawing and layout routine optionally outputs a `rect_t out_damaged_rect` defining the bounding box of pixels modified on the surface. Callers can immediately feed this into `fb_mark_damage`, ensuring only the drawn text regions are blitted to the hardware display.

## Consequences

### Positive
- **Deterministic & Freestanding**: Zero heap dependencies; completely self-contained for early boot, kernel panic console, and desktop windowing.
- **High Performance**: Direct scanline bit-testing blitter requires minimal cycles per character.
- **Robustness**: Complete bounds clipping against `surface->clip` prevents any display memory corruption.
- **Flexible Layout**: First-class alignment and word wrapping support building buttons, labels, dialogs, and terminal windows.
- **Minimal Footprint**: Both 8x16 and 8x8 font tables combined consume less than 3 KiB of read-only binary space.

### Negative / Trade-offs
- Monospaced bitmap fonts do not scale smoothly to fractional sizes or arbitrary rotations (vector fonts and FreeType/HarfBuzz will be introduced in user space during Stage A).
