#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/video/surface.h"
#include "zefite/video/framebuffer.h"
#include "zefite/drivers/device.h"
#include "zefite/drivers/devmgr.h"
#include "zefite/core/bootinfo.h"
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

static uint8_t g_heap_pool[1024 * 1024]; /* 1 MiB host heap */

static void init_test_environment(void) {
    kmalloc_init(g_heap_pool, sizeof(g_heap_pool));
    device_subsystem_init();
}

/* 1. Pixel Format Queries */
static void test_pixel_format_queries(void) {
    TEST_ASSERT(pixel_format_get_bpp(PIXEL_FORMAT_RGBA8888) == 32);
    TEST_ASSERT(pixel_format_get_bpp(PIXEL_FORMAT_BGRA8888) == 32);
    TEST_ASSERT(pixel_format_get_bpp(PIXEL_FORMAT_RGB888) == 24);
    TEST_ASSERT(pixel_format_get_bpp(PIXEL_FORMAT_BGR888) == 24);
    TEST_ASSERT(pixel_format_get_bpp(PIXEL_FORMAT_RGB565) == 16);
    TEST_ASSERT(pixel_format_get_bpp(PIXEL_FORMAT_UNKNOWN) == 0);
    TEST_ASSERT(pixel_format_get_bpp((pixel_format_t)99) == 0);

    TEST_ASSERT(pixel_format_get_bytes(PIXEL_FORMAT_RGBA8888) == 4);
    TEST_ASSERT(pixel_format_get_bytes(PIXEL_FORMAT_BGRA8888) == 4);
    TEST_ASSERT(pixel_format_get_bytes(PIXEL_FORMAT_RGB888) == 3);
    TEST_ASSERT(pixel_format_get_bytes(PIXEL_FORMAT_BGR888) == 3);
    TEST_ASSERT(pixel_format_get_bytes(PIXEL_FORMAT_RGB565) == 2);
    TEST_ASSERT(pixel_format_get_bytes(PIXEL_FORMAT_UNKNOWN) == 0);

    printf("[PASS] test_pixel_format_queries\n");
}

/* 2. Color Packing, Extraction, and Porter-Duff Alpha Compositing */
static void test_color_and_blend(void) {
    color_t c = COLOR_ARGB(0xAA, 0x11, 0x22, 0x33);
    TEST_ASSERT(COLOR_GET_A(c) == 0xAA);
    TEST_ASSERT(COLOR_GET_R(c) == 0x11);
    TEST_ASSERT(COLOR_GET_G(c) == 0x22);
    TEST_ASSERT(COLOR_GET_B(c) == 0x33);

    color_t rgb = COLOR_RGB(0x44, 0x55, 0x66);
    TEST_ASSERT(COLOR_GET_A(rgb) == 0xFF);
    TEST_ASSERT(COLOR_GET_R(rgb) == 0x44);
    TEST_ASSERT(COLOR_GET_G(rgb) == 0x55);
    TEST_ASSERT(COLOR_GET_B(rgb) == 0x66);

    /* Opaque source completely replaces destination */
    color_t src_opaque = COLOR_ARGB(255, 200, 100, 50);
    color_t dst = COLOR_ARGB(255, 10, 20, 30);
    TEST_ASSERT(color_blend_over(src_opaque, dst) == src_opaque);

    /* Transparent source leaves destination untouched */
    color_t src_trans = COLOR_ARGB(0, 200, 100, 50);
    TEST_ASSERT(color_blend_over(src_trans, dst) == dst);

    /* Semi-transparent 50% red over opaque black */
    color_t src_half_red = COLOR_ARGB(128, 255, 0, 0);
    color_t dst_black = COLOR_ARGB(255, 0, 0, 0);
    color_t blended = color_blend_over(src_half_red, dst_black);
    TEST_ASSERT(COLOR_GET_A(blended) == 255);
    /* (255 * 128 + 0 * 127 + 127) / 255 = (32640 + 127) / 255 = 128 */
    TEST_ASSERT(COLOR_GET_R(blended) >= 127 && COLOR_GET_R(blended) <= 129);
    TEST_ASSERT(COLOR_GET_G(blended) == 0);
    TEST_ASSERT(COLOR_GET_B(blended) == 0);

    printf("[PASS] test_color_and_blend\n");
}

/* 3. 2D Geometry and Rectangle Intersection/Union */
static void test_rectangle_geometry(void) {
    rect_t r = rect_make(10, 20, 30, 40);
    TEST_ASSERT(r.x == 10 && r.y == 20 && r.width == 30 && r.height == 40);
    TEST_ASSERT(!rect_is_empty(&r));

    rect_t empty1 = rect_make(0, 0, 0, 10);
    rect_t empty2 = rect_make(0, 0, 10, -5);
    TEST_ASSERT(rect_is_empty(&empty1));
    TEST_ASSERT(rect_is_empty(&empty2));

    TEST_ASSERT(rect_contains_point(&r, 10, 20));
    TEST_ASSERT(rect_contains_point(&r, 39, 59));
    TEST_ASSERT(!rect_contains_point(&r, 40, 60));
    TEST_ASSERT(!rect_contains_point(&r, 9, 20));

    /* Intersect overlapping rectangles */
    rect_t a = rect_make(10, 10, 20, 20);
    rect_t b = rect_make(20, 20, 20, 20);
    rect_t inter = rect_intersect(&a, &b);
    TEST_ASSERT(inter.x == 20 && inter.y == 20 && inter.width == 10 && inter.height == 10);

    /* Intersect non-overlapping rectangles */
    rect_t c = rect_make(50, 50, 10, 10);
    rect_t no_inter = rect_intersect(&a, &c);
    TEST_ASSERT(rect_is_empty(&no_inter));

    /* Rectangle union */
    rect_t un = rect_union(&a, &b);
    TEST_ASSERT(un.x == 10 && un.y == 10 && un.width == 30 && un.height == 30);

    printf("[PASS] test_rectangle_geometry\n");
}

/* 4. Software Surface Lifecycle and Clipping */
static void test_surface_lifecycle_and_clip(void) {
    uint8_t buffer[64 * 64 * 4];
    surface_t s;

    /* Invalid initialization attempts */
    TEST_ASSERT(surface_init(NULL, 64, 64, 256, PIXEL_FORMAT_RGBA8888, buffer, 0) == -EINVAL);
    TEST_ASSERT(surface_init(&s, 0, 64, 256, PIXEL_FORMAT_RGBA8888, buffer, 0) == -EINVAL);
    TEST_ASSERT(surface_init(&s, 64, 0, 256, PIXEL_FORMAT_RGBA8888, buffer, 0) == -EINVAL);
    TEST_ASSERT(surface_init(&s, 64, 64, 100, PIXEL_FORMAT_RGBA8888, buffer, 0) == -EINVAL); /* Pitch < width * bpp */
    TEST_ASSERT(surface_init(&s, 64, 64, 256, PIXEL_FORMAT_UNKNOWN, buffer, 0) == -EINVAL);
    TEST_ASSERT(surface_init(&s, 64, 64, 256, PIXEL_FORMAT_RGBA8888, NULL, 0) == -EINVAL);

    /* Valid static buffer initialization */
    int rc = surface_init(&s, 64, 64, 256, PIXEL_FORMAT_RGBA8888, buffer, SURFACE_FLAG_NONE);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(s.width == 64 && s.height == 64 && s.pitch == 256);
    TEST_ASSERT(s.bpp == 32 && s.bytes_per_pixel == 4);
    TEST_ASSERT(s.clip.x == 0 && s.clip.y == 0 && s.clip.width == 64 && s.clip.height == 64);

    /* Set custom clipping region clamped to dimensions */
    rect_t custom_clip = rect_make(-10, -5, 50, 40);
    rc = surface_set_clip(&s, &custom_clip);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(s.clip.x == 0 && s.clip.y == 0 && s.clip.width == 40 && s.clip.height == 35);

    /* Reset clip back to full bounds */
    rc = surface_reset_clip(&s);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(s.clip.x == 0 && s.clip.y == 0 && s.clip.width == 64 && s.clip.height == 64);

    /* Dynamic allocation via surface_create & surface_destroy */
    surface_t dyn_s;
    rc = surface_create(&dyn_s, 32, 32, PIXEL_FORMAT_BGRA8888);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(dyn_s.pixels != NULL);
    TEST_ASSERT(dyn_s.flags & SURFACE_FLAG_OWNS_BUFFER);
    surface_destroy(&dyn_s);
    TEST_ASSERT(dyn_s.pixels == NULL);

    printf("[PASS] test_surface_lifecycle_and_clip\n");
}

/* 5. Drawing Primitives (put/get pixel, clear, fill_rect, draw_rect, draw_line) */
static void test_surface_draw_primitives(void) {
    surface_t s;
    TEST_ASSERT(surface_create(&s, 32, 32, PIXEL_FORMAT_RGBA8888) == EOK);

    /* Test surface_clear */
    TEST_ASSERT(surface_clear(&s, COLOR_BLUE) == EOK);
    for (int y = 0; y < 32; y++) {
        for (int x = 0; x < 32; x++) {
            TEST_ASSERT(surface_get_pixel(&s, x, y) == COLOR_BLUE);
        }
    }

    /* Out of bounds pixel queries return 0 */
    TEST_ASSERT(surface_get_pixel(&s, -1, 0) == 0);
    TEST_ASSERT(surface_get_pixel(&s, 32, 10) == 0);
    TEST_ASSERT(surface_put_pixel(&s, -5, -5, COLOR_RED) == 0);
    TEST_ASSERT(surface_put_pixel(&s, 40, 40, COLOR_RED) == 0);

    /* Individual pixel placement */
    TEST_ASSERT(surface_put_pixel(&s, 5, 5, COLOR_RED) == 0);
    TEST_ASSERT(surface_get_pixel(&s, 5, 5) == COLOR_RED);

    /* Test pixel formats: BGRA8888, RGB888, BGR888, RGB565 */
    pixel_format_t test_formats[] = {
        PIXEL_FORMAT_BGRA8888,
        PIXEL_FORMAT_RGB888,
        PIXEL_FORMAT_BGR888,
        PIXEL_FORMAT_RGB565
    };

    for (size_t i = 0; i < sizeof(test_formats)/sizeof(test_formats[0]); i++) {
        surface_t fmt_s;
        TEST_ASSERT(surface_create(&fmt_s, 16, 16, test_formats[i]) == EOK);
        color_t test_c = COLOR_ARGB(0xFF, 0x80, 0x40, 0x20);

        TEST_ASSERT(surface_clear(&fmt_s, test_c) == EOK);
        color_t read_back = surface_get_pixel(&fmt_s, 8, 8);

        if (test_formats[i] == PIXEL_FORMAT_RGB565) {
            /* 16-bit RGB565 has 5-bit R/B, 6-bit G quantization */
            TEST_ASSERT(COLOR_GET_A(read_back) == 0xFF);
            TEST_ASSERT(abs((int)COLOR_GET_R(read_back) - (int)COLOR_GET_R(test_c)) <= 8);
            TEST_ASSERT(abs((int)COLOR_GET_G(read_back) - (int)COLOR_GET_G(test_c)) <= 4);
            TEST_ASSERT(abs((int)COLOR_GET_B(read_back) - (int)COLOR_GET_B(test_c)) <= 8);
        } else {
            TEST_ASSERT(read_back == test_c);
        }
        surface_destroy(&fmt_s);
    }

    /* Fill rectangle */
    rect_t fill_r = rect_make(10, 10, 10, 10);
    TEST_ASSERT(surface_fill_rect(&s, &fill_r, COLOR_GREEN) == EOK);
    TEST_ASSERT(surface_get_pixel(&s, 10, 10) == COLOR_GREEN);
    TEST_ASSERT(surface_get_pixel(&s, 19, 19) == COLOR_GREEN);
    TEST_ASSERT(surface_get_pixel(&s, 9, 10) == COLOR_BLUE);
    TEST_ASSERT(surface_get_pixel(&s, 20, 20) == COLOR_BLUE);

    /* Draw rectangle outline */
    rect_t outline_r = rect_make(2, 2, 6, 6);
    TEST_ASSERT(surface_draw_rect(&s, &outline_r, COLOR_YELLOW, 1) == EOK);
    TEST_ASSERT(surface_get_pixel(&s, 2, 2) == COLOR_YELLOW);
    TEST_ASSERT(surface_get_pixel(&s, 7, 2) == COLOR_YELLOW);
    TEST_ASSERT(surface_get_pixel(&s, 2, 7) == COLOR_YELLOW);
    TEST_ASSERT(surface_get_pixel(&s, 7, 7) == COLOR_YELLOW);
    TEST_ASSERT(surface_get_pixel(&s, 4, 4) == COLOR_BLUE); /* Interior intact */

    /* Draw lines (horizontal, vertical, diagonal) */
    TEST_ASSERT(surface_draw_line(&s, 0, 0, 31, 0, COLOR_WHITE) == EOK);
    TEST_ASSERT(surface_get_pixel(&s, 0, 0) == COLOR_WHITE);
    TEST_ASSERT(surface_get_pixel(&s, 15, 0) == COLOR_WHITE);
    TEST_ASSERT(surface_get_pixel(&s, 31, 0) == COLOR_WHITE);

    TEST_ASSERT(surface_draw_line(&s, 0, 0, 0, 31, COLOR_WHITE) == EOK);
    TEST_ASSERT(surface_get_pixel(&s, 0, 15) == COLOR_WHITE);
    TEST_ASSERT(surface_get_pixel(&s, 0, 31) == COLOR_WHITE);

    /* Diagonal line */
    TEST_ASSERT(surface_draw_line(&s, 1, 1, 30, 30, COLOR_CYAN) == EOK);
    TEST_ASSERT(surface_get_pixel(&s, 1, 1) == COLOR_CYAN);
    TEST_ASSERT(surface_get_pixel(&s, 15, 15) == COLOR_CYAN);
    TEST_ASSERT(surface_get_pixel(&s, 30, 30) == COLOR_CYAN);

    surface_destroy(&s);
    printf("[PASS] test_surface_draw_primitives\n");
}

/* 6. Bit-Block Transfers (Blitting: fast-path, format conversion, alpha blending, clipping) */
static void test_surface_blit(void) {
    surface_t dst;
    surface_t src;

    TEST_ASSERT(surface_create(&dst, 32, 32, PIXEL_FORMAT_RGBA8888) == EOK);
    TEST_ASSERT(surface_create(&src, 16, 16, PIXEL_FORMAT_RGBA8888) == EOK);

    TEST_ASSERT(surface_clear(&dst, COLOR_BLACK) == EOK);
    TEST_ASSERT(surface_clear(&src, COLOR_WHITE) == EOK);

    /* Fast-path blit (same format, no alpha) */
    TEST_ASSERT(surface_blit(&dst, 8, 8, &src, false) == EOK);
    TEST_ASSERT(surface_get_pixel(&dst, 7, 8) == COLOR_BLACK);
    TEST_ASSERT(surface_get_pixel(&dst, 8, 8) == COLOR_WHITE);
    TEST_ASSERT(surface_get_pixel(&dst, 23, 23) == COLOR_WHITE);
    TEST_ASSERT(surface_get_pixel(&dst, 24, 24) == COLOR_BLACK);

    /* Cross-format blit: RGB565 source into BGRA8888 destination */
    surface_t dst_bgra;
    surface_t src_565;
    TEST_ASSERT(surface_create(&dst_bgra, 16, 16, PIXEL_FORMAT_BGRA8888) == EOK);
    TEST_ASSERT(surface_create(&src_565, 8, 8, PIXEL_FORMAT_RGB565) == EOK);

    TEST_ASSERT(surface_clear(&dst_bgra, COLOR_BLACK) == EOK);
    TEST_ASSERT(surface_clear(&src_565, COLOR_RED) == EOK);

    TEST_ASSERT(surface_blit(&dst_bgra, 4, 4, &src_565, false) == EOK);
    color_t px = surface_get_pixel(&dst_bgra, 5, 5);
    TEST_ASSERT(COLOR_GET_R(px) >= 240);
    TEST_ASSERT(COLOR_GET_G(px) == 0);
    TEST_ASSERT(COLOR_GET_B(px) == 0);

    /* Alpha-blended blit: 50% translucent overlay */
    surface_t alpha_src;
    TEST_ASSERT(surface_create(&alpha_src, 16, 16, PIXEL_FORMAT_RGBA8888) == EOK);
    TEST_ASSERT(surface_clear(&alpha_src, COLOR_ARGB(128, 255, 0, 0)) == EOK); /* 50% red */

    TEST_ASSERT(surface_clear(&dst, COLOR_ARGB(255, 0, 0, 255)) == EOK); /* 100% blue */
    TEST_ASSERT(surface_blit(&dst, 0, 0, &alpha_src, true) == EOK);

    color_t blended_px = surface_get_pixel(&dst, 5, 5);
    TEST_ASSERT(COLOR_GET_A(blended_px) == 255);
    TEST_ASSERT(COLOR_GET_R(blended_px) >= 127 && COLOR_GET_R(blended_px) <= 129);
    TEST_ASSERT(COLOR_GET_G(blended_px) == 0);
    TEST_ASSERT(COLOR_GET_B(blended_px) >= 126 && COLOR_GET_B(blended_px) <= 128);

    /* Blit with clipping (negative dst offset) */
    TEST_ASSERT(surface_clear(&dst, COLOR_BLACK) == EOK);
    TEST_ASSERT(surface_blit(&dst, -8, -8, &src, false) == EOK);
    TEST_ASSERT(surface_get_pixel(&dst, 0, 0) == COLOR_WHITE);
    TEST_ASSERT(surface_get_pixel(&dst, 7, 7) == COLOR_WHITE);
    TEST_ASSERT(surface_get_pixel(&dst, 8, 8) == COLOR_BLACK);

    surface_destroy(&dst);
    surface_destroy(&src);
    surface_destroy(&dst_bgra);
    surface_destroy(&src_565);
    surface_destroy(&alpha_src);
    printf("[PASS] test_surface_blit\n");
}

/* 7. Framebuffer Device Abstraction and Double Buffering */
static void test_framebuffer_device(void) {
    uint8_t front_pixels[32 * 32 * 4];
    uint8_t back_pixels[32 * 32 * 4];
    memset(front_pixels, 0, sizeof(front_pixels));
    memset(back_pixels, 0, sizeof(back_pixels));

    fb_device_t fb;
    int rc = fb_device_init(&fb, 32, 32, 128, PIXEL_FORMAT_BGRA8888, front_pixels, back_pixels);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(fb.double_buffered == true);
    TEST_ASSERT(strcmp(fb.base.name, FB_DEVICE_NAME) == 0);
    TEST_ASSERT(fb.base.dev_class == DEV_CLASS_DISPLAY);
    TEST_ASSERT(fb.base.status == DEV_STATUS_ONLINE);

    /* Verify registration in devmgr */
    device_t *found = device_lookup_by_name(FB_DEVICE_NAME);
    TEST_ASSERT(found != NULL);
    TEST_ASSERT(found == &fb.base);

    /* Draw surface must point to backbuffer in double-buffered mode */
    surface_t *draw_surf = fb_get_draw_surface(&fb);
    TEST_ASSERT(draw_surf == &fb.backbuffer);
    TEST_ASSERT(draw_surf->pixels == back_pixels);

    /* Drawing to draw surface does NOT immediately alter frontbuffer */
    TEST_ASSERT(surface_clear(draw_surf, COLOR_RED) == EOK);
    TEST_ASSERT(surface_get_pixel(&fb.frontbuffer, 0, 0) == 0); /* Frontbuffer still 0 */

    /* Present specific dirty rect */
    rect_t dirty = rect_make(0, 0, 16, 16);
    TEST_ASSERT(fb_present_rect(&fb, &dirty) == EOK);
    TEST_ASSERT(surface_get_pixel(&fb.frontbuffer, 8, 8) == COLOR_RED);
    TEST_ASSERT(surface_get_pixel(&fb.frontbuffer, 24, 24) == 0); /* Outside dirty rect */

    /* Present entire backbuffer */
    TEST_ASSERT(fb_present(&fb) == EOK);
    TEST_ASSERT(surface_get_pixel(&fb.frontbuffer, 24, 24) == COLOR_RED);

    /* Test device operations */
    const device_ops_t *ops = fb_get_ops();
    TEST_ASSERT(ops != NULL);
    TEST_ASSERT(ops->open(&fb.base) == EOK);
    TEST_ASSERT(ops->close(&fb.base) == EOK);

    /* IOCTL GET_INFO */
    fb_info_t info;
    memset(&info, 0, sizeof(info));
    TEST_ASSERT(ops->ioctl(&fb.base, FB_IOCTL_GET_INFO, &info) == EOK);
    TEST_ASSERT(info.width == 32 && info.height == 32 && info.pitch == 128);
    TEST_ASSERT(info.bpp == 32 && info.format == PIXEL_FORMAT_BGRA8888);
    TEST_ASSERT(info.mmio_base == (uint64_t)(uintptr_t)front_pixels);

    /* IOCTL PRESENT and PRESENT_RECT */
    TEST_ASSERT(surface_clear(draw_surf, COLOR_GREEN) == EOK);
    TEST_ASSERT(ops->ioctl(&fb.base, FB_IOCTL_PRESENT_RECT, &dirty) == EOK);
    TEST_ASSERT(surface_get_pixel(&fb.frontbuffer, 8, 8) == COLOR_GREEN);
    TEST_ASSERT(ops->ioctl(&fb.base, FB_IOCTL_PRESENT, NULL) == EOK);
    TEST_ASSERT(surface_get_pixel(&fb.frontbuffer, 24, 24) == COLOR_GREEN);

    /* Unsupported resolution switch IOCTL */
    TEST_ASSERT(ops->ioctl(&fb.base, FB_IOCTL_SET_RESOLUTION, NULL) == -ENOTSUP);

    /* Unregister and cleanup */
    TEST_ASSERT(device_unregister(&fb.base) == EOK);

    printf("[PASS] test_framebuffer_device\n");
}

/* 8. Framebuffer Bootinfo Auto-Discovery */
static void test_framebuffer_bootinfo(void) {
    uint8_t fake_vram[64 * 64 * 4];
    memset(fake_vram, 0, sizeof(fake_vram));

    struct zefite_boot_info info;
    memset(&info, 0, sizeof(info));
    info.magic = ZEFITE_BOOT_MAGIC;
    info.total_memory_bytes = 1024 * 1024 * 64;
    info.memory_map_count = 1;
    info.memory_map[0].base = 0x100000;
    info.memory_map[0].length = 0x2000000;
    info.memory_map[0].type = ZEFITE_MEM_USABLE;

    info.fb.base_address = (uint64_t)(uintptr_t)fake_vram;
    info.fb.width = 64;
    info.fb.height = 64;
    info.fb.bpp = 32;
    info.fb.pitch = 64 * 4;

    fb_device_t fb;
    int rc = fb_device_init_from_bootinfo(&fb, &info);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(fb.frontbuffer.width == 64 && fb.frontbuffer.height == 64);
    TEST_ASSERT(fb.frontbuffer.format == PIXEL_FORMAT_BGRA8888);
    TEST_ASSERT(fb.frontbuffer.pixels == fake_vram);
    TEST_ASSERT(fb.double_buffered == true);

    TEST_ASSERT(device_unregister(&fb.base) == EOK);

    /* Invalid bootinfo checks */
    TEST_ASSERT(fb_device_init_from_bootinfo(NULL, &info) == -EINVAL);
    TEST_ASSERT(fb_device_init_from_bootinfo(&fb, NULL) == -EINVAL);

    struct zefite_boot_info bad_info = info;
    bad_info.magic = 0xDEADBEEF;
    TEST_ASSERT(fb_device_init_from_bootinfo(&fb, &bad_info) == -EINVAL);

    bad_info = info;
    bad_info.fb.width = 0;
    TEST_ASSERT(fb_device_init_from_bootinfo(&fb, &bad_info) == -EINVAL);

    printf("[PASS] test_framebuffer_bootinfo\n");
}

int main(void) {
    printf("=== Starting Phase G01 Video & Framebuffer Unit Tests ===\n");

    init_test_environment();

    test_pixel_format_queries();
    test_color_and_blend();
    test_rectangle_geometry();
    test_surface_lifecycle_and_clip();
    test_surface_draw_primitives();
    test_surface_blit();
    test_framebuffer_device();
    test_framebuffer_bootinfo();

    printf("=== All Phase G01 Video & Framebuffer Unit Tests Passed Successfully ===\n");
    return 0;
}
