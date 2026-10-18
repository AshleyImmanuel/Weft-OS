#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/video/surface.h"
#include "zefite/video/framebuffer.h"
#include "zefite/video/damage.h"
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

static uint8_t g_heap_pool[1024 * 1024]; /* 1 MiB host heap */

static void init_test_environment(void) {
    kmalloc_init(g_heap_pool, sizeof(g_heap_pool));
    device_subsystem_init();
}

/* 1. Damage Accumulator Initialization & Empty State */
static void test_damage_init_and_empty(void) {
    damage_region_t dmg;
    TEST_ASSERT(damage_region_init(NULL) == -EINVAL);
    TEST_ASSERT(damage_region_init(&dmg) == EOK);

    TEST_ASSERT(damage_region_is_empty(&dmg) == true);
    TEST_ASSERT(dmg.count == 0);
    TEST_ASSERT(dmg.dirty_pixels == 0);
    TEST_ASSERT(dmg.is_full_damage == false);

    rect_t b = damage_region_get_bounds(&dmg);
    TEST_ASSERT(rect_is_empty(&b));

    const rect_t *rects = NULL;
    size_t count = damage_region_get_rects(&dmg, &rects);
    TEST_ASSERT(count == 0);
    TEST_ASSERT(rects != NULL);

    printf("[PASS] test_damage_init_and_empty\n");
}

/* 2. Single Rectangle Damage Accumulation */
static void test_damage_single_rect(void) {
    damage_region_t dmg;
    TEST_ASSERT(damage_region_init(&dmg) == EOK);

    rect_t r = rect_make(10, 20, 30, 40);
    rect_t clip = rect_make(0, 0, 100, 100);

    TEST_ASSERT(damage_region_add(&dmg, &r, &clip) == EOK);
    TEST_ASSERT(damage_region_is_empty(&dmg) == false);
    TEST_ASSERT(dmg.count == 1);
    TEST_ASSERT(dmg.dirty_pixels == 30 * 40);

    rect_t b = damage_region_get_bounds(&dmg);
    TEST_ASSERT(b.x == 10 && b.y == 20 && b.width == 30 && b.height == 40);

    const rect_t *rects = NULL;
    size_t count = damage_region_get_rects(&dmg, &rects);
    TEST_ASSERT(count == 1);
    TEST_ASSERT(rects[0].x == 10 && rects[0].y == 20 && rects[0].width == 30 && rects[0].height == 40);

    printf("[PASS] test_damage_single_rect\n");
}

/* 3. Clipping Against Surface Boundaries */
static void test_damage_clipping(void) {
    damage_region_t dmg;
    TEST_ASSERT(damage_region_init(&dmg) == EOK);

    rect_t clip = rect_make(0, 0, 64, 64);

    /* Partially visible rect extending beyond top-left */
    rect_t r_top_left = rect_make(-10, -10, 20, 20);
    TEST_ASSERT(damage_region_add(&dmg, &r_top_left, &clip) == EOK);
    TEST_ASSERT(dmg.count == 1);
    TEST_ASSERT(dmg.rects[0].x == 0 && dmg.rects[0].y == 0 && dmg.rects[0].width == 10 && dmg.rects[0].height == 10);

    /* Wholly outside rect should be ignored */
    rect_t r_outside = rect_make(100, 100, 20, 20);
    TEST_ASSERT(damage_region_add(&dmg, &r_outside, &clip) == EOK);
    TEST_ASSERT(dmg.count == 1); /* Still 1 */

    /* Empty rectangle should be ignored */
    rect_t r_empty = rect_make(0, 0, 0, 10);
    TEST_ASSERT(damage_region_add(&dmg, &r_empty, &clip) == EOK);
    TEST_ASSERT(dmg.count == 1);

    printf("[PASS] test_damage_clipping\n");
}

/* 4. Complete Enclosure De-duplication */
static void test_damage_enclosure(void) {
    damage_region_t dmg;
    TEST_ASSERT(damage_region_init(&dmg) == EOK);

    rect_t big = rect_make(10, 10, 50, 50);
    rect_t clip = rect_make(0, 0, 100, 100);

    TEST_ASSERT(damage_region_add(&dmg, &big, &clip) == EOK);
    TEST_ASSERT(dmg.count == 1);

    /* Add small rectangle completely contained within big */
    rect_t small = rect_make(20, 20, 10, 10);
    TEST_ASSERT(damage_region_add(&dmg, &small, &clip) == EOK);
    TEST_ASSERT(dmg.count == 1); /* Count must not increase */
    TEST_ASSERT(dmg.dirty_pixels == 50 * 50);

    printf("[PASS] test_damage_enclosure\n");
}

/* 5. Overlapping & Touching Rectangle Coalescing */
static void test_damage_coalescing(void) {
    damage_region_t dmg;
    TEST_ASSERT(damage_region_init(&dmg) == EOK);

    rect_t clip = rect_make(0, 0, 100, 100);

    /* Two overlapping rectangles */
    rect_t r1 = rect_make(10, 10, 20, 20);
    rect_t r2 = rect_make(20, 20, 20, 20);
    TEST_ASSERT(damage_region_add(&dmg, &r1, &clip) == EOK);
    TEST_ASSERT(damage_region_add(&dmg, &r2, &clip) == EOK);

    /* Should coalesce into single bounding union (10, 10, 30, 30) */
    TEST_ASSERT(dmg.count == 1);
    TEST_ASSERT(dmg.rects[0].x == 10 && dmg.rects[0].y == 10 && dmg.rects[0].width == 30 && dmg.rects[0].height == 30);

    /* Reset and test horizontally touching rectangles */
    TEST_ASSERT(damage_region_reset(&dmg) == EOK);
    rect_t t1 = rect_make(0, 0, 10, 10);
    rect_t t2 = rect_make(10, 0, 10, 10);
    TEST_ASSERT(damage_region_add(&dmg, &t1, &clip) == EOK);
    TEST_ASSERT(damage_region_add(&dmg, &t2, &clip) == EOK);

    TEST_ASSERT(dmg.count == 1);
    TEST_ASSERT(dmg.rects[0].x == 0 && dmg.rects[0].y == 0 && dmg.rects[0].width == 20 && dmg.rects[0].height == 10);

    printf("[PASS] test_damage_coalescing\n");
}

/* 6. Disjoint Damage Accumulation and Capacity Saturation */
static void test_damage_saturation(void) {
    damage_region_t dmg;
    TEST_ASSERT(damage_region_init(&dmg) == EOK);

    rect_t clip = rect_make(0, 0, 1000, 1000);

    /* Add DAMAGE_MAX_RECTS (16) disjoint rectangles spaced far apart */
    for (int i = 0; i < DAMAGE_MAX_RECTS; i++) {
        rect_t r = rect_make(i * 50, i * 50, 10, 10);
        TEST_ASSERT(damage_region_add(&dmg, &r, &clip) == EOK);
    }
    TEST_ASSERT(dmg.count == DAMAGE_MAX_RECTS);
    TEST_ASSERT(dmg.is_full_damage == false);

    /* Add 17th rectangle: saturates capacity and collapses into minimal bounding union */
    rect_t r_extra = rect_make(850, 850, 10, 10);
    TEST_ASSERT(damage_region_add(&dmg, &r_extra, &clip) == EOK);
    TEST_ASSERT(dmg.count == 1); /* Collapsed */
    TEST_ASSERT(dmg.rects[0].x == 0 && dmg.rects[0].y == 0 && dmg.rects[0].width == 860 && dmg.rects[0].height == 860);

    /* Test full damage saturation (covering >= 75% of surface) */
    TEST_ASSERT(damage_region_reset(&dmg) == EOK);
    rect_t small_clip = rect_make(0, 0, 100, 100);
    rect_t r_large = rect_make(0, 0, 80, 100); /* 8,000 / 10,000 = 80% */
    TEST_ASSERT(damage_region_add(&dmg, &r_large, &small_clip) == EOK);
    TEST_ASSERT(dmg.is_full_damage == true);

    printf("[PASS] test_damage_saturation\n");
}

/* 7. Mark Full and Reset Lifecycle */
static void test_damage_mark_full_and_reset(void) {
    damage_region_t dmg;
    TEST_ASSERT(damage_region_init(&dmg) == EOK);

    rect_t screen = rect_make(0, 0, 640, 480);
    TEST_ASSERT(damage_region_mark_full(&dmg, &screen) == EOK);
    TEST_ASSERT(dmg.is_full_damage == true);
    TEST_ASSERT(dmg.count == 1);
    TEST_ASSERT(dmg.dirty_pixels == 640 * 480);
    TEST_ASSERT(!damage_region_is_empty(&dmg));

    TEST_ASSERT(damage_region_reset(&dmg) == EOK);
    TEST_ASSERT(damage_region_is_empty(&dmg));
    TEST_ASSERT(dmg.count == 0);
    TEST_ASSERT(dmg.is_full_damage == false);

    printf("[PASS] test_damage_mark_full_and_reset\n");
}

/* 8. Framebuffer Damage-Driven Presentation & Bandwidth Telemetry */
static void test_fb_damage_presentation(void) {
    uint8_t front[32 * 32 * 4];
    uint8_t back[32 * 32 * 4];
    memset(front, 0, sizeof(front));
    memset(back, 0, sizeof(back));

    fb_device_t fb;
    int rc = fb_device_init(&fb, 32, 32, 32 * 4, PIXEL_FORMAT_BGRA8888, front, back);
    TEST_ASSERT(rc == EOK);
    TEST_ASSERT(fb.double_buffered == true);

    surface_t *back_surf = fb_get_draw_surface(&fb);

    /* Draw full black background on backbuffer */
    TEST_ASSERT(surface_clear(back_surf, COLOR_BLACK) == EOK);
    TEST_ASSERT(fb_present(&fb) == EOK);

    /* Verify all frontbuffer pixels are black */
    TEST_ASSERT(surface_get_pixel(&fb.frontbuffer, 0, 0) == COLOR_BLACK);
    TEST_ASSERT(surface_get_pixel(&fb.frontbuffer, 31, 31) == COLOR_BLACK);

    /* Reset telemetry */
    TEST_ASSERT(fb_reset_stats(&fb) == EOK);

    /* Localized update: draw a small 8x8 red box at (4, 4) */
    rect_t damage_box = rect_make(4, 4, 8, 8);
    TEST_ASSERT(surface_fill_rect(back_surf, &damage_box, COLOR_RED) == EOK);

    /* Mark damage */
    TEST_ASSERT(fb_mark_damage(&fb, &damage_box) == EOK);
    TEST_ASSERT(fb.damage.count == 1);
    TEST_ASSERT(fb.damage.dirty_pixels == 64);

    /* Frontbuffer has NOT updated yet */
    TEST_ASSERT(surface_get_pixel(&fb.frontbuffer, 4, 4) == COLOR_BLACK);

    /* Present only the damaged area */
    TEST_ASSERT(fb_present_damage(&fb) == EOK);

    /* Damaged region in frontbuffer is now red */
    TEST_ASSERT(surface_get_pixel(&fb.frontbuffer, 4, 4) == COLOR_RED);
    TEST_ASSERT(surface_get_pixel(&fb.frontbuffer, 11, 11) == COLOR_RED);

    /* Areas outside the damaged region remain black */
    TEST_ASSERT(surface_get_pixel(&fb.frontbuffer, 3, 3) == COLOR_BLACK);
    TEST_ASSERT(surface_get_pixel(&fb.frontbuffer, 12, 12) == COLOR_BLACK);
    TEST_ASSERT(surface_get_pixel(&fb.frontbuffer, 25, 25) == COLOR_BLACK);

    /* Damage region should now be reset */
    TEST_ASSERT(damage_region_is_empty(&fb.damage));

    /* Verify Telemetry */
    fb_stats_t stats;
    TEST_ASSERT(fb_get_stats(&fb, &stats) == EOK);
    TEST_ASSERT(stats.frames_presented == 1);
    TEST_ASSERT(stats.damage_flips == 1);
    TEST_ASSERT(stats.full_flips == 0);
    TEST_ASSERT(stats.rects_batched == 1);

    /* Full frame is 32 * 32 * 4 = 4096 bytes. Copied only 8 * 8 * 4 = 256 bytes */
    TEST_ASSERT(stats.bytes_copied == 256);
    TEST_ASSERT(stats.bytes_saved == (4096 - 256));

    /* Bandwidth reduction is (3840 / 4096) = 93.75% */
    uint64_t total = stats.bytes_copied + stats.bytes_saved;
    uint64_t savings_pct = (stats.bytes_saved * 100) / total;
    TEST_ASSERT(savings_pct >= 93);

    /* Cleanup */
    TEST_ASSERT(device_unregister(&fb.base) == EOK);

    printf("[PASS] test_fb_damage_presentation\n");
}

/* 9. Framebuffer Display IOCTLs for Damage & Telemetry */
static void test_fb_damage_ioctls(void) {
    uint8_t front[16 * 16 * 4];
    uint8_t back[16 * 16 * 4];
    memset(front, 0, sizeof(front));
    memset(back, 0, sizeof(back));

    fb_device_t fb;
    TEST_ASSERT(fb_device_init(&fb, 16, 16, 16 * 4, PIXEL_FORMAT_BGRA8888, front, back) == EOK);

    const device_ops_t *ops = fb.base.ops;
    TEST_ASSERT(ops != NULL);

    /* Test FB_IOCTL_MARK_DAMAGE */
    rect_t dmg = rect_make(2, 2, 4, 4);
    TEST_ASSERT(ops->ioctl(&fb.base, FB_IOCTL_MARK_DAMAGE, &dmg) == EOK);
    TEST_ASSERT(!damage_region_is_empty(&fb.damage));

    /* Test FB_IOCTL_PRESENT_DAMAGE */
    TEST_ASSERT(ops->ioctl(&fb.base, FB_IOCTL_PRESENT_DAMAGE, NULL) == EOK);
    TEST_ASSERT(damage_region_is_empty(&fb.damage));

    /* Test FB_IOCTL_GET_STATS */
    fb_stats_t stats;
    TEST_ASSERT(ops->ioctl(&fb.base, FB_IOCTL_GET_STATS, &stats) == EOK);
    TEST_ASSERT(stats.frames_presented == 1);
    TEST_ASSERT(stats.damage_flips == 1);

    /* Test FB_IOCTL_RESET_STATS */
    TEST_ASSERT(ops->ioctl(&fb.base, FB_IOCTL_RESET_STATS, NULL) == EOK);
    TEST_ASSERT(ops->ioctl(&fb.base, FB_IOCTL_GET_STATS, &stats) == EOK);
    TEST_ASSERT(stats.frames_presented == 0);
    TEST_ASSERT(stats.damage_flips == 0);

    /* Flush via device_ops flushes damage */
    TEST_ASSERT(ops->ioctl(&fb.base, FB_IOCTL_MARK_DAMAGE, &dmg) == EOK);
    TEST_ASSERT(ops->flush(&fb.base) == EOK);
    TEST_ASSERT(damage_region_is_empty(&fb.damage));

    TEST_ASSERT(device_unregister(&fb.base) == EOK);

    printf("[PASS] test_fb_damage_ioctls\n");
}

int main(void) {
    printf("=== Starting Phase G02 Damage Tracking & Presentation Sync Tests ===\n");

    init_test_environment();

    test_damage_init_and_empty();
    test_damage_single_rect();
    test_damage_clipping();
    test_damage_enclosure();
    test_damage_coalescing();
    test_damage_saturation();
    test_damage_mark_full_and_reset();
    test_fb_damage_presentation();
    test_fb_damage_ioctls();

    printf("=== All Phase G02 Damage Tracking & Presentation Sync Tests Passed ===\n");
    return 0;
}
