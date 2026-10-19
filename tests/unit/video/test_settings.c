#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/ipc.h"
#include "zefite/video/surface.h"
#include "zefite/video/damage.h"
#include "zefite/video/font.h"
#include "zefite/video/input_pipeline.h"
#include "zefite/video/compositor.h"
#include "zefite/video/winproto.h"
#include "zefite/video/compositor_service.h"
#include "zefite/video/winclient.h"
#include "zefite/video/app_manifest.h"
#include "zefite/video/app_launch.h"
#include "zefite/video/shell.h"
#include "zefite/video/accessories.h"
#include "zefite/video/settings.h"
#include "zefite/drivers/device.h"
#include "zefite/drivers/devmgr.h"
#include "zefite/mm/heap.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/vmm.h"
#include "zefite/mm/aspace.h"
#include "zefite/thread.h"
#include "zefite/process.h"
#include "zefite/timer.h"

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while(0)

/* Stubs for kernel host test linkage */
void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

#define MOCK_FRAMES 1024
static uint8_t g_phys_pool[MOCK_FRAMES * 4096] __attribute__((aligned(4096)));
static uint8_t g_bitmap[MOCK_FRAMES / 8];
static uint8_t g_heap_pool[16 * 1024 * 1024];

static void init_test_environment(void) {
    pmm_init(g_bitmap, MOCK_FRAMES);
    pmm_set_base_address((uint64_t)g_phys_pool);
    for (int i = 1; i < MOCK_FRAMES; i++) {
        pmm_free_frame((uint64_t)g_phys_pool + (uint64_t)i * PAGE_SIZE);
    }
    kmalloc_init(g_heap_pool, sizeof(g_heap_pool));
    vmm_init();
    aspace_init_subsystem();
    timer_init(100);
    thread_init_subsystem();
    process_init_subsystem();
    device_subsystem_init();
    app_registry_init();
}

/* 1. Settings Init and Defaults */
static void test_settings_init_and_defaults(void) {
    settings_app_t app;
    TEST_ASSERT(settings_init(&app) == 0);
    TEST_ASSERT(app.active_preset == DESKTOP_PRESET_WINDOWS_FAMILIAR);
    TEST_ASSERT(app.active_theme == THEME_PRESET_DARK_SLATE);
    TEST_ASSERT(app.current_tab == SETTINGS_TAB_PRESETS);
    TEST_ASSERT(app.a11y.high_contrast == false);
    TEST_ASSERT(app.a11y.large_text == false);
    TEST_ASSERT(app.a11y.reduced_motion == false);
    TEST_ASSERT(app.a11y.focus_border_width == 2);
    TEST_ASSERT(app.caps.general_purpose_enabled == true);
    TEST_ASSERT(app.caps.cybersecurity_mode_enabled == false);
    TEST_ASSERT(app.caps.ai_platform_enabled == false);
}

/* 2. Settings Tab Navigation */
static void test_settings_tab_navigation(void) {
    settings_app_t app;
    TEST_ASSERT(settings_init(&app) == 0);

    TEST_ASSERT(settings_select_tab(&app, SETTINGS_TAB_THEMES) == 0);
    TEST_ASSERT(app.current_tab == SETTINGS_TAB_THEMES);

    TEST_ASSERT(settings_select_tab(&app, SETTINGS_TAB_ACCESSIBILITY) == 0);
    TEST_ASSERT(app.current_tab == SETTINGS_TAB_ACCESSIBILITY);

    TEST_ASSERT(settings_select_tab(&app, SETTINGS_TAB_MODES) == 0);
    TEST_ASSERT(app.current_tab == SETTINGS_TAB_MODES);

    TEST_ASSERT(settings_select_tab(&app, SETTINGS_TAB_ABOUT) == 0);
    TEST_ASSERT(app.current_tab == SETTINGS_TAB_ABOUT);

    /* Rejection of invalid tab */
    TEST_ASSERT(settings_select_tab(&app, (settings_tab_t)99) == -EINVAL);
}

/* 3. Settings Desktop Preset Switching */
static void test_settings_desktop_preset_switching(void) {
    settings_app_t app;
    TEST_ASSERT(settings_init(&app) == 0);

    TEST_ASSERT(settings_set_preset(&app, DESKTOP_PRESET_MACOS_INSPIRED) == 0);
    TEST_ASSERT(app.active_preset == DESKTOP_PRESET_MACOS_INSPIRED);

    TEST_ASSERT(settings_set_preset(&app, DESKTOP_PRESET_GNOME_UBUNTU) == 0);
    TEST_ASSERT(app.active_preset == DESKTOP_PRESET_GNOME_UBUNTU);

    TEST_ASSERT(settings_set_preset(&app, (desktop_preset_t)10) == -EINVAL);
}

/* 4. Settings Theme Preset Switching */
static void test_settings_theme_preset_switching(void) {
    settings_app_t app;
    TEST_ASSERT(settings_init(&app) == 0);

    /* Switch to Midnight */
    TEST_ASSERT(settings_set_theme(&app, THEME_PRESET_MIDNIGHT) == 0);
    TEST_ASSERT(app.active_theme == THEME_PRESET_MIDNIGHT);
    TEST_ASSERT(app.bg_color == COLOR_RGB(10, 15, 30));

    /* Switch to Light */
    TEST_ASSERT(settings_set_theme(&app, THEME_PRESET_LIGHT) == 0);
    TEST_ASSERT(app.active_theme == THEME_PRESET_LIGHT);
    TEST_ASSERT(app.bg_color == COLOR_RGB(248, 250, 252));

    /* Switch to High Contrast */
    TEST_ASSERT(settings_set_theme(&app, THEME_PRESET_HIGH_CONTRAST) == 0);
    TEST_ASSERT(app.active_theme == THEME_PRESET_HIGH_CONTRAST);
    TEST_ASSERT(app.bg_color == COLOR_BLACK);
    TEST_ASSERT(app.a11y.high_contrast == true);
    TEST_ASSERT(app.a11y.focus_border_width == 4);

    /* Invalid theme */
    TEST_ASSERT(settings_set_theme(&app, (theme_preset_t)99) == -EINVAL);
}

/* 5. Shell Theme Token Generation */
static void test_settings_shell_theme_tokens(void) {
    shell_theme_t st;

    /* Dark Slate */
    TEST_ASSERT(settings_get_shell_theme(THEME_PRESET_DARK_SLATE, &st) == 0);
    TEST_ASSERT(st.panel_bg == COLOR_RGB(15, 23, 42));
    TEST_ASSERT(st.button_active == COLOR_RGB(37, 99, 235));

    /* High Contrast */
    TEST_ASSERT(settings_get_shell_theme(THEME_PRESET_HIGH_CONTRAST, &st) == 0);
    TEST_ASSERT(st.panel_bg == COLOR_BLACK);
    TEST_ASSERT(st.button_active == COLOR_YELLOW);
    TEST_ASSERT(st.text_muted == COLOR_YELLOW);
}

/* 6. Window Theme Token Generation */
static void test_settings_window_theme_tokens(void) {
    window_theme_t wt;

    /* Dark Slate */
    TEST_ASSERT(settings_get_window_theme(THEME_PRESET_DARK_SLATE, &wt) == 0);
    TEST_ASSERT(wt.border_width == 2);
    TEST_ASSERT(wt.border_active == COLOR_RGB(37, 99, 235));

    /* High Contrast */
    TEST_ASSERT(settings_get_window_theme(THEME_PRESET_HIGH_CONTRAST, &wt) == 0);
    TEST_ASSERT(wt.border_width == 4);
    TEST_ASSERT(wt.border_active == COLOR_YELLOW);
    TEST_ASSERT(wt.client_bg == COLOR_BLACK);
}

/* 7. Accessibility Settings Toggles */
static void test_settings_accessibility_toggles(void) {
    settings_app_t app;
    TEST_ASSERT(settings_init(&app) == 0);

    TEST_ASSERT(settings_set_a11y(&app, true, true, true) == 0);
    TEST_ASSERT(app.a11y.high_contrast == true);
    TEST_ASSERT(app.a11y.large_text == true);
    TEST_ASSERT(app.a11y.reduced_motion == true);
    TEST_ASSERT(app.a11y.focus_border_width == 4);
    TEST_ASSERT(app.active_theme == THEME_PRESET_HIGH_CONTRAST);
}

/* 8. Capability Mode Toggles */
static void test_settings_capability_mode_toggles(void) {
    settings_app_t app;
    TEST_ASSERT(settings_init(&app) == 0);

    TEST_ASSERT(settings_set_cybersecurity_mode(&app, true) == 0);
    TEST_ASSERT(app.caps.cybersecurity_mode_enabled == true);

    TEST_ASSERT(settings_set_ai_platform(&app, true) == 0);
    TEST_ASSERT(app.caps.ai_platform_enabled == true);

    TEST_ASSERT(settings_set_cybersecurity_mode(&app, false) == 0);
    TEST_ASSERT(app.caps.cybersecurity_mode_enabled == false);
}

/* 9. Live System Synchronization */
static void test_settings_live_system_sync(void) {
    surface_t surf;
    TEST_ASSERT(surface_create(&surf, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &surf, NULL, NULL) == 0);

    desktop_shell_t shell;
    TEST_ASSERT(shell_init(&shell, &comp, NULL, SHELL_PANEL_BOTTOM) == 0);
    TEST_ASSERT(shell.panel_pos == SHELL_PANEL_BOTTOM);

    settings_app_t app;
    TEST_ASSERT(settings_init(&app) == 0);

    /* Switch to macOS-inspired preset (top panel) and High Contrast theme */
    settings_set_preset(&app, DESKTOP_PRESET_MACOS_INSPIRED);
    settings_set_theme(&app, THEME_PRESET_HIGH_CONTRAST);

    /* Synchronize live system components */
    TEST_ASSERT(settings_apply_to_system(&app, &shell, &comp) == 0);

    /* Verify shell panel relocated to top */
    TEST_ASSERT(shell.panel_pos == SHELL_PANEL_TOP);
    TEST_ASSERT(shell.panel_rect.y == 0);
    TEST_ASSERT(shell.theme.panel_bg == COLOR_BLACK);
    TEST_ASSERT(shell.theme.button_active == COLOR_YELLOW);

    /* Verify compositor updated with high-contrast window borders */
    TEST_ASSERT(comp.theme.border_width == 4);
    TEST_ASSERT(comp.theme.border_active == COLOR_YELLOW);
    TEST_ASSERT(comp.theme.client_bg == COLOR_BLACK);

    shell_destroy(&shell);
    compositor_destroy(&comp);
    surface_destroy(&surf);
}

/* 10. Manifest Registration and Surface Rendering */
static void test_settings_manifest_registration_and_render(void) {
    app_registry_clear();
    TEST_ASSERT(settings_register_manifest() == 0);
    TEST_ASSERT(app_registry_get_count() == 1);

    const app_manifest_t *m = app_registry_lookup_by_id("org.zefite.settings");
    TEST_ASSERT(m != NULL);
    TEST_ASSERT(strcmp(m->name, "Settings") == 0);
    TEST_ASSERT(m->category == APP_CATEGORY_SETTINGS);
    TEST_ASSERT(m->default_width == 600);
    TEST_ASSERT(m->default_height == 420);

    /* Render all 5 tabs */
    surface_t surf;
    TEST_ASSERT(surface_create(&surf, 600, 420, PIXEL_FORMAT_BGRA8888) == 0);

    settings_app_t app;
    TEST_ASSERT(settings_init(&app) == 0);

    for (size_t t = 0; t < SETTINGS_TAB_COUNT; t++) {
        settings_select_tab(&app, (settings_tab_t)t);
        TEST_ASSERT(settings_render(&app, &surf) == 0);
    }

    surface_destroy(&surf);
}

int main(void) {
    printf("[test_settings] Initializing test harness...\n");
    init_test_environment();

    printf("[test_settings] Running test_settings_init_and_defaults...\n");
    test_settings_init_and_defaults();

    printf("[test_settings] Running test_settings_tab_navigation...\n");
    test_settings_tab_navigation();

    printf("[test_settings] Running test_settings_desktop_preset_switching...\n");
    test_settings_desktop_preset_switching();

    printf("[test_settings] Running test_settings_theme_preset_switching...\n");
    test_settings_theme_preset_switching();

    printf("[test_settings] Running test_settings_shell_theme_tokens...\n");
    test_settings_shell_theme_tokens();

    printf("[test_settings] Running test_settings_window_theme_tokens...\n");
    test_settings_window_theme_tokens();

    printf("[test_settings] Running test_settings_accessibility_toggles...\n");
    test_settings_accessibility_toggles();

    printf("[test_settings] Running test_settings_capability_mode_toggles...\n");
    test_settings_capability_mode_toggles();

    printf("[test_settings] Running test_settings_live_system_sync...\n");
    test_settings_live_system_sync();

    printf("[test_settings] Running test_settings_manifest_registration_and_render...\n");
    test_settings_manifest_registration_and_render();

    printf("[test_settings] ALL 10 TEST SUITES PASSED (100%%).\n");
    return 0;
}
