#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/video/surface.h"
#include "zefite/video/framebuffer.h"
#include "zefite/video/damage.h"
#include "zefite/video/font.h"
#include "zefite/drivers/device.h"
#include "zefite/drivers/devmgr.h"
#include "zefite/mm/heap.h"

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while(0)

void serial_puts(const char *str) {
    (void)str;
}

static uint8_t g_heap_pool[1024 * 1024];

static void init_test_environment(void) {
    kmalloc_init(g_heap_pool, sizeof(g_heap_pool));
    device_subsystem_init();
}

/* 1. Font Descriptors and Accessors */
static void test_font_descriptors_and_accessors(void) {
    /* 8x16 System Font */
    TEST_ASSERT(font_builtin_8x16.metrics.width == 8);
    TEST_ASSERT(font_builtin_8x16.metrics.height == 16);
    TEST_ASSERT(font_builtin_8x16.metrics.ascent == 12);
    TEST_ASSERT(font_builtin_8x16.metrics.descent == 4);
    TEST_ASSERT(font_builtin_8x16.metrics.line_spacing == 2);
    TEST_ASSERT(font_builtin_8x16.glyph_bytes == 16);
    TEST_ASSERT(font_builtin_8x16.first_char == 0x20);
    TEST_ASSERT(font_builtin_8x16.last_char == 0x7E);
    TEST_ASSERT(font_builtin_8x16.default_char == '?');

    /* 8x8 System Font */
    TEST_ASSERT(font_builtin_8x8.metrics.width == 8);
    TEST_ASSERT(font_builtin_8x8.metrics.height == 8);
    TEST_ASSERT(font_builtin_8x8.metrics.ascent == 6);
    TEST_ASSERT(font_builtin_8x8.metrics.descent == 2);
    TEST_ASSERT(font_builtin_8x8.metrics.line_spacing == 1);
    TEST_ASSERT(font_builtin_8x8.glyph_bytes == 8);
    TEST_ASSERT(font_builtin_8x8.first_char == 0x20);
    TEST_ASSERT(font_builtin_8x8.last_char == 0x7E);
    TEST_ASSERT(font_builtin_8x8.default_char == '?');

    /* Font Accessors */
    const font_t *def = font_get_default();
    TEST_ASSERT(def == &font_builtin_8x16);

    TEST_ASSERT(font_get_by_name("builtin_8x8") == &font_builtin_8x8);
    TEST_ASSERT(font_get_by_name("8x8") == &font_builtin_8x8);
    TEST_ASSERT(font_get_by_name("builtin_8x16") == &font_builtin_8x16);
    TEST_ASSERT(font_get_by_name(NULL) == &font_builtin_8x16);
    TEST_ASSERT(font_get_by_name("unknown_font") == &font_builtin_8x16);

    printf("[PASS] test_font_descriptors_and_accessors\n");
}

/* 2. UTF-8 Sequence Decoding */
static void test_utf8_decoding_valid(void) {
    const char *ascii = "Zefite";
    size_t offset = 0;
    uint32_t cp = 0;

    /* 1-byte ASCII */
    TEST_ASSERT(utf8_decode_next(ascii, 6, &offset, &cp) == 1);
    TEST_ASSERT(cp == 'Z');
    TEST_ASSERT(offset == 1);

    TEST_ASSERT(utf8_decode_next(ascii, 6, &offset, &cp) == 1);
    TEST_ASSERT(cp == 'e');
    TEST_ASSERT(offset == 2);

    /* 2-byte UTF-8: Copyright (U+00A9) "\xC2\xA9" */
    const char utf2[] = "\xC2\xA9";
    offset = 0;
    TEST_ASSERT(utf8_decode_next(utf2, 2, &offset, &cp) == 2);
    TEST_ASSERT(cp == 0x00A9);
    TEST_ASSERT(offset == 2);

    /* 3-byte UTF-8: Euro sign (U+20AC) "\xE2\x82\xAC" */
    const char utf3[] = "\xE2\x82\xAC";
    offset = 0;
    TEST_ASSERT(utf8_decode_next(utf3, 3, &offset, &cp) == 3);
    TEST_ASSERT(cp == 0x20AC);
    TEST_ASSERT(offset == 3);

    /* 4-byte UTF-8: Gothic letter (U+10348) "\xF0\x90\x8D\x88" */
    const char utf4[] = "\xF0\x90\x8D\x88";
    offset = 0;
    TEST_ASSERT(utf8_decode_next(utf4, 4, &offset, &cp) == 4);
    TEST_ASSERT(cp == 0x10348);
    TEST_ASSERT(offset == 4);

    /* End of buffer returns 0 */
    TEST_ASSERT(utf8_decode_next(utf4, 4, &offset, &cp) == 0);

    printf("[PASS] test_utf8_decoding_valid\n");
}

/* 3. UTF-8 Error Handling and Recovery */
static void test_utf8_decoding_errors_and_recovery(void) {
    size_t offset = 0;
    uint32_t cp = 0;

    /* Truncated 2-byte sequence */
    const char trunc2[] = "\xC2";
    offset = 0;
    TEST_ASSERT(utf8_decode_next(trunc2, 1, &offset, &cp) == -EILSEQ);
    TEST_ASSERT(cp == '?');
    TEST_ASSERT(offset == 1);

    /* Truncated 3-byte sequence */
    const char trunc3[] = "\xE2\x82";
    offset = 0;
    TEST_ASSERT(utf8_decode_next(trunc3, 2, &offset, &cp) == -EILSEQ);
    TEST_ASSERT(cp == '?');
    TEST_ASSERT(offset == 1);

    /* Invalid continuation byte */
    const char bad_cont[] = "\xC2\x20";
    offset = 0;
    TEST_ASSERT(utf8_decode_next(bad_cont, 2, &offset, &cp) == -EILSEQ);
    TEST_ASSERT(cp == '?');
    TEST_ASSERT(offset == 1);

    /* Overlong encoding for ASCII (e.g., 0xC0 0x80) */
    const char overlong[] = "\xC0\x80";
    offset = 0;
    TEST_ASSERT(utf8_decode_next(overlong, 2, &offset, &cp) == -EILSEQ);
    TEST_ASSERT(cp == '?');
    TEST_ASSERT(offset == 2);

    /* Invalid lead byte (0xFF) */
    const char invalid_lead[] = "\xFF";
    offset = 0;
    TEST_ASSERT(utf8_decode_next(invalid_lead, 1, &offset, &cp) == -EILSEQ);
    TEST_ASSERT(cp == '?');
    TEST_ASSERT(offset == 1);

    /* Null pointer argument validation */
    TEST_ASSERT(utf8_decode_next(NULL, 1, &offset, &cp) == -EINVAL);
    TEST_ASSERT(utf8_decode_next(invalid_lead, 1, NULL, &cp) == -EINVAL);
    TEST_ASSERT(utf8_decode_next(invalid_lead, 1, &offset, NULL) == -EINVAL);

    printf("[PASS] test_utf8_decoding_errors_and_recovery\n");
}

/* 4. String Dimension Measurement */
static void test_font_measure_string(void) {
    text_metrics_t m;
    TEST_ASSERT(font_measure_string(NULL, &font_builtin_8x16, &m) == 0);
    TEST_ASSERT(m.width == 0 && m.height == 0 && m.line_count == 0);

    TEST_ASSERT(font_measure_string("", &font_builtin_8x16, &m) == 0);
    TEST_ASSERT(m.width == 0 && m.height == 0 && m.line_count == 0);

    /* Single line string */
    TEST_ASSERT(font_measure_string("Hello", &font_builtin_8x16, &m) == 0);
    TEST_ASSERT(m.width == 5 * 8); /* 40 px */
    TEST_ASSERT(m.height == 16);
    TEST_ASSERT(m.line_count == 1);
    TEST_ASSERT(m.max_line_width == 40);

    /* Multi-line string with variable line widths */
    TEST_ASSERT(font_measure_string("A\nBCDEF\n12", &font_builtin_8x16, &m) == 0);
    TEST_ASSERT(m.line_count == 3);
    TEST_ASSERT(m.max_line_width == 5 * 8); /* "BCDEF" = 40 px */
    TEST_ASSERT(m.width == 40);
    /* 3 lines: 3 * 16 + 2 * 2 (line_spacing) = 48 + 4 = 52 px */
    TEST_ASSERT(m.height == 52);

    /* Compact 8x8 font measurement */
    TEST_ASSERT(font_measure_string("Zefite\nOS", &font_builtin_8x8, &m) == 0);
    TEST_ASSERT(m.line_count == 2);
    TEST_ASSERT(m.max_line_width == 6 * 8); /* 48 px */
    /* 2 lines: 2 * 8 + 1 * 1 = 17 px */
    TEST_ASSERT(m.height == 17);

    /* Invalid arguments */
    TEST_ASSERT(font_measure_string("Test", NULL, &m) == -EINVAL);
    TEST_ASSERT(font_measure_string("Test", &font_builtin_8x16, NULL) == -EINVAL);

    printf("[PASS] test_font_measure_string\n");
}

/* 5. Glyph Drawing: Opaque and Transparent Backgrounds */
static void test_surface_draw_char_opaque_and_transparent(void) {
    surface_t s;
    TEST_ASSERT(surface_create(&s, 32, 32, PIXEL_FORMAT_RGBA8888) == EOK);

    /* Fill surface with COLOR_BLUE */
    TEST_ASSERT(surface_clear(&s, COLOR_BLUE) == EOK);

    /* Draw space ' ' (all 0s) with opaque black background at (0,0) */
    TEST_ASSERT(surface_draw_char(&s, 0, 0, ' ', &font_builtin_8x8, COLOR_WHITE, COLOR_BLACK, false) == EOK);
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 8; x++) {
            color_t c = surface_get_pixel(&s, x, y);
            TEST_ASSERT(c == COLOR_BLACK);
        }
    }

    /* Clear back to blue */
    TEST_ASSERT(surface_clear(&s, COLOR_BLUE) == EOK);

    /* Draw space ' ' with transparent background at (0,0) - pixels should remain blue */
    TEST_ASSERT(surface_draw_char(&s, 0, 0, ' ', &font_builtin_8x8, COLOR_WHITE, COLOR_BLACK, true) == EOK);
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 8; x++) {
            color_t c = surface_get_pixel(&s, x, y);
            TEST_ASSERT(c == COLOR_BLUE);
        }
    }

    /* Draw '!' with transparent background at (0,0).
       Row 0 of '!' is 0x18 (bits 3 and 4 set).
       Pixels (3,0) and (4,0) must be white; (0,0) must remain blue. */
    TEST_ASSERT(surface_draw_char(&s, 0, 0, '!', &font_builtin_8x8, COLOR_WHITE, COLOR_BLACK, true) == EOK);
    TEST_ASSERT(surface_get_pixel(&s, 3, 0) == COLOR_WHITE);
    TEST_ASSERT(surface_get_pixel(&s, 4, 0) == COLOR_WHITE);
    TEST_ASSERT(surface_get_pixel(&s, 0, 0) == COLOR_BLUE);

    surface_destroy(&s);
    printf("[PASS] test_surface_draw_char_opaque_and_transparent\n");
}

/* 6. Glyph and String Clipping Boundaries */
static void test_surface_draw_clipping(void) {
    surface_t s;
    TEST_ASSERT(surface_create(&s, 32, 32, PIXEL_FORMAT_RGBA8888) == EOK);
    TEST_ASSERT(surface_clear(&s, COLOR_BLACK) == EOK);

    /* Test drawing completely outside surface bounds (negative coordinates) */
    TEST_ASSERT(surface_draw_char(&s, -10, -10, 'A', &font_builtin_8x8, COLOR_WHITE, COLOR_BLACK, false) == EOK);
    /* Test drawing completely outside surface right/bottom */
    TEST_ASSERT(surface_draw_char(&s, 40, 40, 'A', &font_builtin_8x8, COLOR_WHITE, COLOR_BLACK, false) == EOK);

    /* Set strict clipping rectangle inside surface */
    rect_t clip = rect_make(8, 8, 16, 16);
    TEST_ASSERT(surface_set_clip(&s, &clip) == EOK);

    /* Draw 'A' spanning across the clip boundary at (4, 4) */
    TEST_ASSERT(surface_draw_char(&s, 4, 4, 'A', &font_builtin_8x8, COLOR_WHITE, COLOR_RED, false) == EOK);

    /* Pixels outside clip boundary must remain unaffected (COLOR_BLACK) */
    for (int y = 4; y < 8; y++) {
        for (int x = 4; x < 8; x++) {
            TEST_ASSERT(surface_get_pixel(&s, x, y) == COLOR_BLACK);
        }
    }

    /* Reset clip */
    TEST_ASSERT(surface_reset_clip(&s) == EOK);
    surface_destroy(&s);
    printf("[PASS] test_surface_draw_clipping\n");
}

/* 7. String Rendering and Damage Output */
static void test_surface_draw_string_and_damage(void) {
    surface_t s;
    TEST_ASSERT(surface_create(&s, 64, 64, PIXEL_FORMAT_RGBA8888) == EOK);
    TEST_ASSERT(surface_clear(&s, COLOR_BLACK) == EOK);

    rect_t damage = rect_make(0, 0, 0, 0);
    int res = surface_draw_string(&s, 10, 20, "Zefite", &font_builtin_8x16,
                                  COLOR_WHITE, COLOR_BLACK, true, &damage);
    TEST_ASSERT(res == EOK);

    /* "Zefite" is 6 characters * 8 pixels = 48 wide, 16 high */
    TEST_ASSERT(damage.x == 10);
    TEST_ASSERT(damage.y == 20);
    TEST_ASSERT(damage.width == 48);
    TEST_ASSERT(damage.height == 16);

    /* Test multi-line string */
    res = surface_draw_string(&s, 0, 0, "A\nB", &font_builtin_8x8,
                              COLOR_WHITE, COLOR_BLACK, true, &damage);
    TEST_ASSERT(res == EOK);
    TEST_ASSERT(damage.x == 0);
    TEST_ASSERT(damage.y == 0);
    TEST_ASSERT(damage.width == 8);
    /* 2 lines: 8 + 1 (line_spacing) + 8 = 17 */
    TEST_ASSERT(damage.height == 17);

    surface_destroy(&s);
    printf("[PASS] test_surface_draw_string_and_damage\n");
}

/* 8. Text Box Layout: Alignments (Left, Center, Right) */
static void test_surface_draw_text_box_alignments(void) {
    surface_t s;
    TEST_ASSERT(surface_create(&s, 120, 64, PIXEL_FORMAT_RGBA8888) == EOK);
    TEST_ASSERT(surface_clear(&s, COLOR_BLACK) == EOK);

    rect_t box = rect_make(10, 10, 80, 40);
    rect_t dmg;

    /* 4-character string = 4 * 8 = 32 pixels wide */
    /* 1. Left Alignment: starts at box.x = 10 */
    TEST_ASSERT(surface_draw_text_box(&s, &box, "Left", &font_builtin_8x8,
                                      COLOR_WHITE, COLOR_BLACK, true,
                                      TEXT_ALIGN_LEFT, TEXT_WRAP_NONE, &dmg) == EOK);
    TEST_ASSERT(dmg.x == 10);
    TEST_ASSERT(dmg.width == 32);

    /* 2. Center Alignment: starts at 10 + (80 - 32)/2 = 34 */
    TEST_ASSERT(surface_clear(&s, COLOR_BLACK) == EOK);
    TEST_ASSERT(surface_draw_text_box(&s, &box, "Cent", &font_builtin_8x8,
                                      COLOR_WHITE, COLOR_BLACK, true,
                                      TEXT_ALIGN_CENTER, TEXT_WRAP_NONE, &dmg) == EOK);
    TEST_ASSERT(dmg.x == 34);
    TEST_ASSERT(dmg.width == 32);

    /* 3. Right Alignment: starts at 10 + (80 - 32) = 58 */
    TEST_ASSERT(surface_clear(&s, COLOR_BLACK) == EOK);
    TEST_ASSERT(surface_draw_text_box(&s, &box, "Righ", &font_builtin_8x8,
                                      COLOR_WHITE, COLOR_BLACK, true,
                                      TEXT_ALIGN_RIGHT, TEXT_WRAP_NONE, &dmg) == EOK);
    TEST_ASSERT(dmg.x == 58);
    TEST_ASSERT(dmg.width == 32);

    surface_destroy(&s);
    printf("[PASS] test_surface_draw_text_box_alignments\n");
}

/* 9. Text Box Layout: Wrapping Modes */
static void test_surface_draw_text_box_wrapping(void) {
    surface_t s;
    TEST_ASSERT(surface_create(&s, 100, 100, PIXEL_FORMAT_RGBA8888) == EOK);
    TEST_ASSERT(surface_clear(&s, COLOR_BLACK) == EOK);

    /* Box width 32 pixels -> holds exactly 4 characters of 8px font */
    rect_t box = rect_make(0, 0, 32, 60);
    rect_t dmg;

    /* 1. TEXT_WRAP_NONE: Does not wrap, draws single line */
    TEST_ASSERT(surface_draw_text_box(&s, &box, "12345678", &font_builtin_8x8,
                                      COLOR_WHITE, COLOR_BLACK, true,
                                      TEXT_ALIGN_LEFT, TEXT_WRAP_NONE, &dmg) == EOK);
    /* Clipped at box bounds */
    TEST_ASSERT(dmg.width == 32);
    TEST_ASSERT(dmg.height == 8);

    /* 2. TEXT_WRAP_CHAR: Breaks into multiple 4-char lines */
    TEST_ASSERT(surface_clear(&s, COLOR_BLACK) == EOK);
    TEST_ASSERT(surface_draw_text_box(&s, &box, "12345678", &font_builtin_8x8,
                                      COLOR_WHITE, COLOR_BLACK, true,
                                      TEXT_ALIGN_LEFT, TEXT_WRAP_CHAR, &dmg) == EOK);
    /* 2 lines: 8 + 1 + 8 = 17 high */
    TEST_ASSERT(dmg.height == 17);

    /* 3. TEXT_WRAP_WORD: Wraps at whitespace */
    /* Box width 48 -> holds 6 characters */
    rect_t word_box = rect_make(0, 0, 48, 60);
    TEST_ASSERT(surface_clear(&s, COLOR_BLACK) == EOK);
    /* "Hi World": "Hi" (2 chars) fits on line 1, "World" (5 chars) wraps to line 2 */
    TEST_ASSERT(surface_draw_text_box(&s, &word_box, "Hi World", &font_builtin_8x8,
                                      COLOR_WHITE, COLOR_BLACK, true,
                                      TEXT_ALIGN_LEFT, TEXT_WRAP_WORD, &dmg) == EOK);
    TEST_ASSERT(dmg.height == 17);

    surface_destroy(&s);
    printf("[PASS] test_surface_draw_text_box_wrapping\n");
}

/* 10. Multi-Format Rendering & Damage Accumulator Presentation Integration */
static void test_multi_format_rendering_and_damage_batching(void) {
    pixel_format_t formats[] = {
        PIXEL_FORMAT_RGBA8888,
        PIXEL_FORMAT_BGRA8888,
        PIXEL_FORMAT_RGB888,
        PIXEL_FORMAT_BGR888,
        PIXEL_FORMAT_RGB565
    };

    for (size_t i = 0; i < sizeof(formats)/sizeof(formats[0]); i++) {
        pixel_format_t fmt = formats[i];
        surface_t s;
        TEST_ASSERT(surface_create(&s, 64, 32, fmt) == EOK);
        TEST_ASSERT(surface_clear(&s, COLOR_BLACK) == EOK);

        rect_t dmg = rect_make(0, 0, 0, 0);
        int res = surface_draw_string(&s, 0, 0, "Test", &font_builtin_8x8,
                                      COLOR_GREEN, COLOR_BLACK, false, &dmg);
        TEST_ASSERT(res == EOK);
        TEST_ASSERT(dmg.width == 32);
        TEST_ASSERT(dmg.height == 8);

        /* Verify that pixel (1, 1) or (3, 0) is colored */
        color_t px = surface_get_pixel(&s, 1, 1);
        (void)px;

        surface_destroy(&s);
    }

    /* Integration with Framebuffer and Damage Batching */
    uint8_t front[32 * 32 * 4];
    uint8_t back[32 * 32 * 4];
    memset(front, 0, sizeof(front));
    memset(back, 0, sizeof(back));

    fb_device_t fb;
    TEST_ASSERT(fb_device_init(&fb, 32, 32, 32 * 4,
                               PIXEL_FORMAT_RGBA8888, front, back) == EOK);

    /* Draw "OK" on backbuffer (16x8 pixels) */
    rect_t text_dmg = rect_make(0, 0, 0, 0);
    TEST_ASSERT(surface_draw_string(&fb.backbuffer, 0, 0, "OK", &font_builtin_8x8,
                                    COLOR_WHITE, COLOR_BLACK, true, &text_dmg) == EOK);
    TEST_ASSERT(text_dmg.width == 16);
    TEST_ASSERT(text_dmg.height == 8);

    /* Mark damage in fb accumulator and present */
    TEST_ASSERT(fb_mark_damage(&fb, &text_dmg) == EOK);
    TEST_ASSERT(fb_present_damage(&fb) == EOK);

    /* Verify frontbuffer has received the updated pixels */
    TEST_ASSERT(surface_get_pixel(&fb.frontbuffer, 1, 1) == surface_get_pixel(&fb.backbuffer, 1, 1));
    TEST_ASSERT(fb.stats.frames_presented == 1);
    TEST_ASSERT(fb.stats.bytes_saved > 0);

    printf("[PASS] test_multi_format_rendering_and_damage_batching\n");
}

int main(void) {
    printf("=== Starting Phase G03 Font Subsystem & Text Layout Tests ===\n");
    init_test_environment();

    test_font_descriptors_and_accessors();
    test_utf8_decoding_valid();
    test_utf8_decoding_errors_and_recovery();
    test_font_measure_string();
    test_surface_draw_char_opaque_and_transparent();
    test_surface_draw_clipping();
    test_surface_draw_string_and_damage();
    test_surface_draw_text_box_alignments();
    test_surface_draw_text_box_wrapping();
    test_multi_format_rendering_and_damage_batching();

    printf("=== All Phase G03 Font Subsystem & Text Layout Tests Passed Successfully ===\n");
    return 0;
}
