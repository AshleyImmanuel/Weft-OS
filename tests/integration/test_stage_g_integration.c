#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/kstring.h"
#include "zefite/video/surface.h"
#include "zefite/video/framebuffer.h"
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
#include "zefite/video/notification.h"
#include "zefite/video/lockscreen.h"
#include "zefite/video/clipboard.h"
#include "zefite/video/workspace.h"
#include "zefite/video/multimon.h"
#include "zefite/mm/heap.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/vmm.h"
#include "zefite/mm/aspace.h"
#include "zefite/thread.h"
#include "zefite/process.h"
#include "zefite/timer.h"
#include "zefite/drivers/device.h"
#include "zefite/drivers/devmgr.h"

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
static uint8_t g_heap_pool[16 * 1024 * 1024]; /* 16 MiB heap */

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

/* 1. Display and Shell Bootstrap */
static void test_stage_g_display_and_shell_bootstrap(void) {
    printf("[test_stage_g] 1. Display and Shell Bootstrap...\n");
    display_mgr_t dm;
    TEST_ASSERT(display_mgr_init(&dm) == 0);

    uint32_t primary_head = 0;
    TEST_ASSERT(display_mgr_create_virtual_head(&dm, "Primary-eDP", 1024, 768, 60, &primary_head) == 0);
    TEST_ASSERT(display_mgr_get_primary_head(&dm) == primary_head);

    display_head_t *head = NULL;
    TEST_ASSERT(display_mgr_get_head(&dm, primary_head, &head) == 0);

    damage_region_t damage;
    damage_region_init(&damage);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &head->framebuffer, &damage, NULL) == 0);

    desktop_shell_t shell;
    TEST_ASSERT(shell_init(&shell, &comp, NULL, SHELL_PANEL_BOTTOM) == 0);
    TEST_ASSERT(shell.panel_rect.y == 736 && shell.panel_rect.height == 32);

    TEST_ASSERT(shell_render(&shell, &head->framebuffer) == 0);

    shell_destroy(&shell);
    compositor_destroy(&comp);
    display_mgr_destroy(&dm);
}

/* 2. Application Launch and Window Creation */
static void test_stage_g_app_launch_and_window_creation(void) {
    printf("[test_stage_g] 2. App Launch and Window Creation...\n");
    surface_t target;
    TEST_ASSERT(surface_create(&target, 1024, 768, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    uint32_t win1 = 0, win2 = 0;
    TEST_ASSERT(compositor_create_window(&comp, "Editor", 50, 50, 400, 300, WINDOW_FLAG_DECORATED, &win1) == 0);
    TEST_ASSERT(compositor_create_window(&comp, "Terminal", 100, 100, 500, 350, WINDOW_FLAG_DECORATED, &win2) == 0);

    TEST_ASSERT(win1 > 0 && win2 > 0);
    TEST_ASSERT(comp.window_count == 2);
    TEST_ASSERT(compositor_get_active_window(&comp) == win2); /* Top of stack */

    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 3. Window Manipulation and Focus */
static void test_stage_g_window_manipulation_and_focus(void) {
    printf("[test_stage_g] 3. Window Manipulation and Focus...\n");
    surface_t target;
    TEST_ASSERT(surface_create(&target, 1024, 768, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    uint32_t win1 = 0, win2 = 0;
    TEST_ASSERT(compositor_create_window(&comp, "W1", 50, 50, 300, 200, 0, &win1) == 0);
    TEST_ASSERT(compositor_create_window(&comp, "W2", 100, 100, 300, 200, 0, &win2) == 0);

    /* Move window */
    TEST_ASSERT(compositor_move_window(&comp, win1, 150, 150) == 0);
    window_t *w1 = NULL;
    TEST_ASSERT(compositor_get_window(&comp, win1, &w1) == 0);
    TEST_ASSERT(w1->bounds.x == 150 && w1->bounds.y == 150);

    /* Resize window */
    TEST_ASSERT(compositor_resize_window(&comp, win1, 450, 350) == 0);
    TEST_ASSERT(w1->bounds.width == 450 && w1->bounds.height == 350);

    /* Minimize win2 -> win1 should become focused */
    TEST_ASSERT(compositor_minimize_window(&comp, win2) == 0);
    TEST_ASSERT(compositor_get_active_window(&comp) == win1);

    /* Restore win2 */
    TEST_ASSERT(compositor_set_window_visibility(&comp, win2, true) == 0);
    window_t *w2 = NULL;
    TEST_ASSERT(compositor_get_window(&comp, win2, &w2) == 0);
    TEST_ASSERT(w2->flags & WINDOW_FLAG_VISIBLE);

    /* Maximize and restore */
    TEST_ASSERT(compositor_maximize_window(&comp, win1) == 0);
    TEST_ASSERT(w1->bounds.width == 1024 && w1->bounds.height == 768);

    TEST_ASSERT(compositor_restore_window(&comp, win1) == 0);
    TEST_ASSERT(w1->bounds.width == 450 && w1->bounds.height == 350);

    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 4. Window Snapping and Tiling */
static void test_stage_g_window_snapping_and_tiling(void) {
    printf("[test_stage_g] 4. Window Snapping and Tiling...\n");
    surface_t target;
    TEST_ASSERT(surface_create(&target, 1024, 768, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    workspace_mgr_t wm;
    rect_t wa = rect_make(0, 0, 1024, 736); /* subtracting panel bar */
    TEST_ASSERT(workspace_mgr_init(&wm, &comp, &wa) == 0);

    uint32_t w1 = 0, w2 = 0;
    TEST_ASSERT(compositor_create_window(&comp, "Snap1", 50, 50, 300, 200, 0, &w1) == 0);
    TEST_ASSERT(compositor_create_window(&comp, "Snap2", 100, 100, 300, 200, 0, &w2) == 0);
    TEST_ASSERT(workspace_register_window(&wm, w1, 0) == 0);
    TEST_ASSERT(workspace_register_window(&wm, w2, 0) == 0);

    /* Snap to left half */
    TEST_ASSERT(workspace_apply_snap(&wm, w1, SNAP_TARGET_LEFT_HALF) == 0);
    window_t *win1 = NULL;
    TEST_ASSERT(compositor_get_window(&comp, w1, &win1) == 0);
    TEST_ASSERT(win1->bounds.x == 0 && win1->bounds.y == 0 && win1->bounds.width == 512 && win1->bounds.height == 736);

    /* Restore snap */
    TEST_ASSERT(workspace_restore_snap(&wm, w1) == 0);
    TEST_ASSERT(win1->bounds.x == 50 && win1->bounds.y == 50 && win1->bounds.width == 300 && win1->bounds.height == 200);

    /* Master-stack tiling */
    TEST_ASSERT(workspace_set_tiling_mode(&wm, 0, TILING_MODE_MASTER_STACK) == 0);
    TEST_ASSERT(workspace_apply_tiling_layout(&wm, 0) == 0);
    TEST_ASSERT(win1->bounds.width > 500);

    workspace_mgr_destroy(&wm);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 5. Virtual Workspaces Switching */
static void test_stage_g_virtual_workspaces_switching(void) {
    printf("[test_stage_g] 5. Virtual Workspaces Switching...\n");
    surface_t target;
    TEST_ASSERT(surface_create(&target, 1024, 768, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    workspace_mgr_t wm;
    TEST_ASSERT(workspace_mgr_init(&wm, &comp, NULL) == 0);

    uint32_t w1 = 0, w2 = 0, w_sticky = 0;
    TEST_ASSERT(compositor_create_window(&comp, "DevApp", 10, 10, 200, 200, 0, &w1) == 0);
    TEST_ASSERT(compositor_create_window(&comp, "WebBrowser", 20, 20, 200, 200, 0, &w2) == 0);
    TEST_ASSERT(compositor_create_window(&comp, "MusicPlayer", 30, 30, 200, 200, 0, &w_sticky) == 0);

    TEST_ASSERT(workspace_register_window(&wm, w1, 0) == 0);
    TEST_ASSERT(workspace_register_window(&wm, w2, 1) == 0);
    TEST_ASSERT(workspace_register_window(&wm, w_sticky, WORKSPACE_ALL) == 0);

    window_t *win1 = NULL, *win2 = NULL, *win_s = NULL;
    TEST_ASSERT(compositor_get_window(&comp, w1, &win1) == 0);
    TEST_ASSERT(compositor_get_window(&comp, w2, &win2) == 0);
    TEST_ASSERT(compositor_get_window(&comp, w_sticky, &win_s) == 0);

    /* On workspace 0: win1 & win_s visible, win2 hidden */
    TEST_ASSERT(win1->flags & WINDOW_FLAG_VISIBLE);
    TEST_ASSERT(!(win2->flags & WINDOW_FLAG_VISIBLE));
    TEST_ASSERT(win_s->flags & WINDOW_FLAG_VISIBLE);

    /* Switch to workspace 1 */
    TEST_ASSERT(workspace_switch(&wm, 1) == 0);
    TEST_ASSERT(!(win1->flags & WINDOW_FLAG_VISIBLE));
    TEST_ASSERT(win2->flags & WINDOW_FLAG_VISIBLE);
    TEST_ASSERT(win_s->flags & WINDOW_FLAG_VISIBLE);

    workspace_mgr_destroy(&wm);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 6. Multi-Monitor Extended Desktop Traversal */
static void test_stage_g_multimon_extended_desktop_traversal(void) {
    printf("[test_stage_g] 6. Multi-Monitor Extended Desktop Traversal...\n");
    display_mgr_t dm;
    TEST_ASSERT(display_mgr_init(&dm) == 0);

    uint32_t h1 = 0, h2 = 0;
    TEST_ASSERT(display_mgr_create_virtual_head(&dm, "Head-1", 1024, 768, 60, &h1) == 0);
    TEST_ASSERT(display_mgr_create_virtual_head(&dm, "Head-2", 1920, 1080, 60, &h2) == 0);

    TEST_ASSERT(display_mgr_set_topology_mode(&dm, DISPLAY_TOPOLOGY_EXTENDED) == 0);
    TEST_ASSERT(display_mgr_place_head_relative(&dm, h2, h1, DISPLAY_PLACE_RIGHT_OF) == 0);

    rect_t ub;
    TEST_ASSERT(display_mgr_get_unified_bounds(&dm, &ub) == 0);
    TEST_ASSERT(ub.width == 2944 && ub.height == 1080);

    /* Pointer movement across boundary */
    TEST_ASSERT(display_mgr_move_pointer(&dm, 500, 300) == 0);
    uint32_t cur_head = 0;
    TEST_ASSERT(display_mgr_get_pointer(&dm, NULL, NULL, &cur_head) == 0);
    TEST_ASSERT(cur_head == h1);

    TEST_ASSERT(display_mgr_move_pointer(&dm, 1500, 300) == 0);
    TEST_ASSERT(display_mgr_get_pointer(&dm, NULL, NULL, &cur_head) == 0);
    TEST_ASSERT(cur_head == h2);

    display_mgr_destroy(&dm);
}

/* 7. Desktop Accessories Execution */
static void test_stage_g_desktop_accessories_execution(void) {
    printf("[test_stage_g] 7. Desktop Accessories Execution...\n");

    /* Register all accessory manifests */
    TEST_ASSERT(accessories_register_all() == 0);

    /* 1. Terminal Emulator */
    terminal_app_t term;
    TEST_ASSERT(terminal_init(&term) == 0);
    TEST_ASSERT(terminal_write(&term, "uname -a\nZefite OS x86_64\n") == 0);
    TEST_ASSERT(term.cursor_row > 0);

    /* 2. Text Editor */
    editor_app_t ed;
    TEST_ASSERT(editor_init(&ed, "test.txt") == 0);
    TEST_ASSERT(editor_insert_char(&ed, 'Z') == 0);
    TEST_ASSERT(editor_insert_char(&ed, 'e') == 0);
    TEST_ASSERT(editor_insert_char(&ed, 'f') == 0);
    TEST_ASSERT(ed.cursor_col == 3);
    TEST_ASSERT(ed.line_count == 1);
    TEST_ASSERT(ed.is_modified == true);

    /* 3. File Manager */
    filemgr_app_t fm;
    TEST_ASSERT(filemgr_init(&fm) == 0);
    TEST_ASSERT(fm.entry_count == 5);
    TEST_ASSERT(filemgr_add_entry(&fm, "custom", 0, FILEMGR_TYPE_DIR) == 0);
    TEST_ASSERT(filemgr_add_entry(&fm, "kernel.bin", 1024, FILEMGR_TYPE_FILE) == 0);
    TEST_ASSERT(fm.entry_count == 7);
    TEST_ASSERT(filemgr_select_next(&fm) == 0);

    /* 4. System Monitor */
    sysmon_app_t sm;
    TEST_ASSERT(sysmon_init(&sm) == 0);
    TEST_ASSERT(sm.process_count == 3);
    TEST_ASSERT(sysmon_set_metrics(&sm, 65536, 16384, 1000) == 0);
    TEST_ASSERT(sysmon_add_process(&sm, 4, "user_app", 1, 1) == 0);
    TEST_ASSERT(sm.process_count == 4);
}

/* 8. Inter-Client Clipboard and Drag-and-Drop */
static void test_stage_g_inter_client_clipboard_and_dnd(void) {
    printf("[test_stage_g] 8. Inter-Client Clipboard and Drag-and-Drop...\n");
    clipboard_t cb;
    TEST_ASSERT(clipboard_init(&cb, NULL) == 0);

    /* Regular clipboard */
    const char *text = "Zefite OS Desktop Integration";
    TEST_ASSERT(clipboard_set_text(&cb, CLIPBOARD_TYPE_REGULAR, text, 1) == 0);

    char buf[64];
    TEST_ASSERT(clipboard_get_text(&cb, CLIPBOARD_TYPE_REGULAR, buf, sizeof(buf)) == 0);
    TEST_ASSERT(strcmp(buf, text) == 0);

    /* Primary selection independence */
    TEST_ASSERT(clipboard_set_text(&cb, CLIPBOARD_TYPE_PRIMARY, "HighlightData", 2) == 0);
    TEST_ASSERT(clipboard_get_text(&cb, CLIPBOARD_TYPE_REGULAR, buf, sizeof(buf)) == 0);
    TEST_ASSERT(strcmp(buf, text) == 0); /* Still original text */

    /* Drag-and-Drop session */
    uint32_t src_win = 1, dst_win = 2;
    const char *dnd_text = "Milestone G16 DnD Content";
    size_t dnd_len = strlen(dnd_text) + 1;
    TEST_ASSERT(dnd_start_session(&cb, src_win, 100, 100, "text/plain", dnd_text, dnd_len, DND_ACTION_COPY) == 0);
    TEST_ASSERT(dnd_is_active(&cb));

    TEST_ASSERT(dnd_update_position(&cb, 200, 200) == 0);
    TEST_ASSERT(dnd_set_target_accepted(&cb, dst_win, true) == 0);

    char drop_buf[64];
    size_t drop_len = 0;
    uint32_t target_win = 0;
    TEST_ASSERT(dnd_perform_drop(&cb, 200, 200, drop_buf, sizeof(drop_buf), &drop_len, &target_win) == 0);
    TEST_ASSERT(target_win == dst_win);
    TEST_ASSERT(drop_len == dnd_len);
    TEST_ASSERT(strcmp(drop_buf, dnd_text) == 0);

    clipboard_destroy(&cb);
}

/* 9. Settings and Theme Customization */
static void test_stage_g_settings_and_theme_propagation(void) {
    printf("[test_stage_g] 9. Settings and Theme Customization...\n");
    settings_app_t app;
    TEST_ASSERT(settings_init(&app) == 0);

    /* Switch theme */
    TEST_ASSERT(settings_set_theme(&app, THEME_PRESET_LIGHT) == 0);
    TEST_ASSERT(app.active_theme == THEME_PRESET_LIGHT);

    /* Switch preset */
    TEST_ASSERT(settings_set_preset(&app, DESKTOP_PRESET_MACOS_INSPIRED) == 0);
    TEST_ASSERT(app.active_preset == DESKTOP_PRESET_MACOS_INSPIRED);

    /* Accessibility settings */
    TEST_ASSERT(settings_set_a11y(&app, true, false, false) == 0);
    TEST_ASSERT(app.a11y.high_contrast == true);

    /* System modes */
    TEST_ASSERT(settings_set_cybersecurity_mode(&app, true) == 0);
    TEST_ASSERT(app.caps.cybersecurity_mode_enabled == true);
    TEST_ASSERT(settings_set_ai_platform(&app, true) == 0);
    TEST_ASSERT(app.caps.ai_platform_enabled == true);

    /* Tab navigation */
    TEST_ASSERT(settings_select_tab(&app, SETTINGS_TAB_THEMES) == 0);
    TEST_ASSERT(app.current_tab == SETTINGS_TAB_THEMES);
}

/* 10. Notification and Lock Screen Security */
static void test_stage_g_notification_and_lockscreen_security(void) {
    printf("[test_stage_g] 10. Notification and Lock Screen Security...\n");
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    /* Notification Daemon */
    notification_daemon_t nd;
    TEST_ASSERT(notification_daemon_init(&nd, NULL, NULL) == 0);

    uint32_t notif_id = 0;
    TEST_ASSERT(notification_post(&nd, "System", "Milestone", "Stage G Verified!", NOTIF_LEVEL_INFO, 5000, &notif_id) == 0);
    TEST_ASSERT(notification_get_unread_count(&nd) == 1);

    /* Lock Screen Subsystem */
    lockscreen_t ls;
    TEST_ASSERT(lockscreen_init(&ls, NULL) == 0);
    TEST_ASSERT(ls.state == LOCKSCREEN_STATE_UNLOCKED);

    /* Lock the session */
    TEST_ASSERT(lockscreen_lock(&ls) == 0);
    TEST_ASSERT(ls.state == LOCKSCREEN_STATE_LOCKED);

    /* Key input capture */
    TEST_ASSERT(lockscreen_handle_key(&ls, 0x19, 'p') == 1);
    TEST_ASSERT(ls.pass_len == 1);

    /* Clear and manual unlock */
    TEST_ASSERT(lockscreen_unlock_manual(&ls) == 0);
    TEST_ASSERT(ls.state == LOCKSCREEN_STATE_UNLOCKED);

    lockscreen_destroy(&ls);
    notification_daemon_destroy(&nd);
    surface_destroy(&target);
}

int main(void) {
    printf("[test_stage_g] Initializing Stage G Comprehensive Integration Harness...\n");
    init_test_environment();

    test_stage_g_display_and_shell_bootstrap();
    test_stage_g_app_launch_and_window_creation();
    test_stage_g_window_manipulation_and_focus();
    test_stage_g_window_snapping_and_tiling();
    test_stage_g_virtual_workspaces_switching();
    test_stage_g_multimon_extended_desktop_traversal();
    test_stage_g_desktop_accessories_execution();
    test_stage_g_inter_client_clipboard_and_dnd();
    test_stage_g_settings_and_theme_propagation();
    test_stage_g_notification_and_lockscreen_security();

    printf("[test_stage_g] ALL 10 STAGE G INTEGRATION SUITES PASSED (100%%).\n");
    return 0;
}
