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
static uint8_t g_heap_pool[16 * 1024 * 1024]; /* 16 MiB heap */

static void init_test_environment(void) {
    pmm_init(g_bitmap, MOCK_FRAMES);
    pmm_set_base_address((uint64_t)g_phys_pool);
    for (int i = 1; i < MOCK_FRAMES; i++) {
        pmm_free_frame((uint64_t)g_phys_pool + (uint64_t)i * PAGE_SIZE);
    }
    kmalloc_init(g_heap_pool, sizeof(g_heap_pool));
    vmm_init(NULL);
    aspace_init_subsystem();
    timer_init(100);
    thread_init_subsystem();
    process_init_subsystem();
    device_subsystem_init();
    app_registry_init();
}

static void mock_entry_fn(void *arg) {
    (void)arg;
}

/* 1. Shell Initialization and Defaults */
static void test_shell_init_and_defaults(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    desktop_shell_t shell;
    TEST_ASSERT(shell_init(&shell, &comp, NULL, SHELL_PANEL_BOTTOM) == 0);

    TEST_ASSERT(shell.active == true);
    TEST_ASSERT(shell.panel_pos == SHELL_PANEL_BOTTOM);
    TEST_ASSERT(shell.panel_rect.x == 0);
    TEST_ASSERT(shell.panel_rect.y == 600 - SHELL_PANEL_HEIGHT);
    TEST_ASSERT(shell.panel_rect.width == 800);
    TEST_ASSERT(shell.panel_rect.height == SHELL_PANEL_HEIGHT);
    TEST_ASSERT(shell.menu_state == SHELL_MENU_CLOSED);
    TEST_ASSERT(shell.recovery_count == 0);
    TEST_ASSERT(strcmp(shell.clock_str, "12:00") == 0);

    /* Hit testing */
    TEST_ASSERT(shell_hit_test(&shell, 100, 580) == true);
    TEST_ASSERT(shell_hit_test(&shell, 100, 100) == false);

    shell_destroy(&shell);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 2. Top Panel Position and Dynamic Relocation */
static void test_shell_top_panel_position(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    desktop_shell_t shell;
    TEST_ASSERT(shell_init(&shell, &comp, NULL, SHELL_PANEL_TOP) == 0);

    TEST_ASSERT(shell.panel_pos == SHELL_PANEL_TOP);
    TEST_ASSERT(shell.panel_rect.x == 0);
    TEST_ASSERT(shell.panel_rect.y == 0);
    TEST_ASSERT(shell.panel_rect.width == 800);
    TEST_ASSERT(shell.panel_rect.height == SHELL_PANEL_HEIGHT);

    TEST_ASSERT(shell_hit_test(&shell, 200, 15) == true);
    TEST_ASSERT(shell_hit_test(&shell, 200, 580) == false);

    /* Dynamically switch to bottom */
    TEST_ASSERT(shell_set_panel_position(&shell, SHELL_PANEL_BOTTOM) == 0);
    TEST_ASSERT(shell.panel_pos == SHELL_PANEL_BOTTOM);
    TEST_ASSERT(shell.panel_rect.y == 600 - SHELL_PANEL_HEIGHT);

    shell_destroy(&shell);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 3. Theme Customization */
static void test_shell_theme_customization(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    desktop_shell_t shell;
    TEST_ASSERT(shell_init(&shell, &comp, NULL, SHELL_PANEL_BOTTOM) == 0);

    shell_theme_t custom;
    custom.panel_bg = COLOR_RGB(10, 10, 10);
    custom.panel_border = COLOR_RGB(100, 100, 100);
    custom.button_bg = COLOR_RGB(40, 40, 40);
    custom.button_hover = COLOR_RGB(60, 60, 60);
    custom.button_active = COLOR_RGB(200, 50, 50);
    custom.text_color = COLOR_RGB(255, 255, 255);
    custom.text_muted = COLOR_RGB(180, 180, 180);
    custom.menu_bg = COLOR_RGB(20, 20, 20);
    custom.menu_border = COLOR_RGB(80, 80, 80);
    custom.menu_item_hover = COLOR_RGB(50, 50, 50);

    TEST_ASSERT(shell_set_theme(&shell, &custom) == 0);
    TEST_ASSERT(shell.theme.panel_bg == custom.panel_bg);
    TEST_ASSERT(shell.theme.button_active == custom.button_active);

    shell_destroy(&shell);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 4. Clock and System Status Updates */
static void test_shell_clock_and_status_updates(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    desktop_shell_t shell;
    TEST_ASSERT(shell_init(&shell, &comp, NULL, SHELL_PANEL_BOTTOM) == 0);

    /* Clock update */
    TEST_ASSERT(shell_update_clock(&shell, "14:35") == 0);
    TEST_ASSERT(strcmp(shell.clock_str, "14:35") == 0);

    /* Status update */
    TEST_ASSERT(shell_update_status(&shell, 0, 85) == 0);
    TEST_ASSERT(shell.network_status == 0);
    TEST_ASSERT(shell.battery_level == 85);

    shell_destroy(&shell);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 5. Application Menu Toggle and State */
static void test_shell_menu_toggle_and_state(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    desktop_shell_t shell;
    TEST_ASSERT(shell_init(&shell, &comp, NULL, SHELL_PANEL_BOTTOM) == 0);

    TEST_ASSERT(shell.menu_state == SHELL_MENU_CLOSED);

    /* Toggle to open */
    TEST_ASSERT(shell_toggle_app_menu(&shell) == 0);
    TEST_ASSERT(shell.menu_state == SHELL_MENU_OPEN);
    TEST_ASSERT(shell.menu_rect.y < shell.panel_rect.y);
    TEST_ASSERT(shell.menu_rect.width == 200);

    /* Hit testing includes menu while open */
    TEST_ASSERT(shell_hit_test(&shell, shell.menu_rect.x + 10, shell.menu_rect.y + 10) == true);

    /* Toggle to close */
    TEST_ASSERT(shell_toggle_app_menu(&shell) == 0);
    TEST_ASSERT(shell.menu_state == SHELL_MENU_CLOSED);
    TEST_ASSERT(shell_hit_test(&shell, shell.menu_rect.x + 10, shell.menu_rect.y + 10) == false);

    /* Explicit state setter */
    TEST_ASSERT(shell_set_menu_state(&shell, SHELL_MENU_OPEN) == 0);
    TEST_ASSERT(shell.menu_state == SHELL_MENU_OPEN);

    shell_destroy(&shell);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 6. Panel and Clock Rendering */
static void test_shell_render_panel_and_clock(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);
    surface_clear(&target, COLOR_BLACK);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    desktop_shell_t shell;
    TEST_ASSERT(shell_init(&shell, &comp, NULL, SHELL_PANEL_BOTTOM) == 0);
    shell_update_clock(&shell, "15:00");

    TEST_ASSERT(shell_render(&shell, &target) == 0);

    /* Inspect pixel at center of panel background: (400, 580) */
    color_t px = surface_get_pixel(&target, 400, 580);
    TEST_ASSERT(px == shell.theme.panel_bg);

    /* Inspect pixel at top border line: (400, 568) */
    color_t border_px = surface_get_pixel(&target, 400, 568);
    TEST_ASSERT(border_px == shell.theme.panel_border);

    shell_destroy(&shell);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 7. Taskbar Window List Rendering */
static void test_shell_taskbar_window_list_rendering(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);
    surface_clear(&target, COLOR_BLACK);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    uint32_t win1 = 0, win2 = 0;
    TEST_ASSERT(compositor_create_window(&comp, "Editor", 50, 50, 300, 200, 0, &win1) == 0);
    TEST_ASSERT(compositor_create_window(&comp, "Files", 100, 100, 300, 200, 0, &win2) == 0);
    TEST_ASSERT(comp.window_count == 2);
    TEST_ASSERT(comp.active_window_id == win2); /* Win2 is top/active */

    desktop_shell_t shell;
    TEST_ASSERT(shell_init(&shell, &comp, NULL, SHELL_PANEL_BOTTOM) == 0);

    TEST_ASSERT(shell_render(&shell, &target) == 0);

    /* Win1 button is at x = 72 + 12 = 84, y = 572. Color should be button_bg */
    color_t win1_btn_col = surface_get_pixel(&target, 84 + 10, 572 + 10);
    TEST_ASSERT(win1_btn_col == shell.theme.button_bg);

    /* Win2 is active, so button is at x = 84 + 126 = 210, y = 572. Color should be button_active */
    color_t win2_btn_col = surface_get_pixel(&target, 210 + 10, 572 + 10);
    TEST_ASSERT(win2_btn_col == shell.theme.button_active);

    shell_destroy(&shell);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 8. Pointer Event: Taskbar Window Focus and Raise */
static void test_shell_pointer_click_taskbar_focus_and_raise(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    uint32_t win1 = 0, win2 = 0;
    TEST_ASSERT(compositor_create_window(&comp, "Doc 1", 50, 50, 300, 200, 0, &win1) == 0);
    TEST_ASSERT(compositor_create_window(&comp, "Doc 2", 100, 100, 300, 200, 0, &win2) == 0);
    TEST_ASSERT(comp.active_window_id == win2);

    desktop_shell_t shell;
    TEST_ASSERT(shell_init(&shell, &comp, NULL, SHELL_PANEL_BOTTOM) == 0);

    /* Click on Window 1's taskbar button (x = 84 + 20, y = 572 + 10) */
    int rc = shell_handle_pointer_event(&shell, 84 + 20, 572 + 10, 1, true);
    TEST_ASSERT(rc == 1); /* Consumed */

    /* Active window in compositor must switch to win1 */
    TEST_ASSERT(comp.active_window_id == win1);

    /* Now click on Window 2's taskbar button (x = 210 + 20, y = 572 + 10) */
    rc = shell_handle_pointer_event(&shell, 210 + 20, 572 + 10, 1, true);
    TEST_ASSERT(rc == 1);
    TEST_ASSERT(comp.active_window_id == win2);

    shell_destroy(&shell);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 9. Application Menu Item Click and App Launch */
static void test_shell_menu_item_click_and_app_launch(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    compositor_service_t comp_svc;
    TEST_ASSERT(compositor_service_init(&comp_svc, &comp) == 0);

    app_launcher_t launcher;
    TEST_ASSERT(app_launcher_init(&launcher, &comp_svc) == 0);

    /* Register test application */
    app_registry_clear();
    app_manifest_t m;
    app_manifest_init_defaults(&m, "org.zefite.terminal", "Terminal");
    m.entry_fn = mock_entry_fn;
    TEST_ASSERT(app_registry_register(&m) == 0);

    desktop_shell_t shell;
    TEST_ASSERT(shell_init(&shell, &comp, &launcher, SHELL_PANEL_BOTTOM) == 0);

    /* Click Start Button to open menu */
    int rc = shell_handle_pointer_event(&shell, 10, 580, 1, true);
    TEST_ASSERT(rc == 1);
    TEST_ASSERT(shell.menu_state == SHELL_MENU_OPEN);

    /* Click first app item inside the menu */
    int32_t item_x = shell.menu_rect.x + 20;
    int32_t item_y = shell.menu_rect.y + 26 + 10;
    rc = shell_handle_pointer_event(&shell, item_x, item_y, 1, true);
    TEST_ASSERT(rc == 1);

    /* Menu should close automatically */
    TEST_ASSERT(shell.menu_state == SHELL_MENU_CLOSED);

    /* Application launcher should have spawned the application */
    TEST_ASSERT(app_launcher_get_active_count(&launcher) == 1);
    app_instance_t *inst = app_launcher_get_instance_by_app_id(&launcher, "org.zefite.terminal");
    TEST_ASSERT(inst != NULL);
    TEST_ASSERT(inst->state == APP_STATE_RUNNING);

    app_launcher_destroy(&launcher);
    compositor_service_destroy(&comp_svc);
    shell_destroy(&shell);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

/* 10. Shell Crash Recovery and Session Resilience */
static void test_shell_crash_recovery_and_resilience(void) {
    surface_t target;
    TEST_ASSERT(surface_create(&target, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);

    compositor_t comp;
    TEST_ASSERT(compositor_init(&comp, &target, NULL, NULL) == 0);

    compositor_service_t comp_svc;
    TEST_ASSERT(compositor_service_init(&comp_svc, &comp) == 0);

    app_launcher_t launcher;
    TEST_ASSERT(app_launcher_init(&launcher, &comp_svc) == 0);

    /* Launch an application and create client windows */
    app_registry_clear();
    app_manifest_t m;
    app_manifest_init_defaults(&m, "org.zefite.calc", "Calculator");
    m.entry_fn = mock_entry_fn;
    TEST_ASSERT(app_registry_register(&m) == 0);

    uint32_t inst_id = 0;
    TEST_ASSERT(app_launcher_spawn(&launcher, "org.zefite.calc", &inst_id) == 0);

    app_instance_t *inst = app_launcher_get_instance(&launcher, inst_id);
    TEST_ASSERT(inst != NULL);

    uint32_t win_id = 0;
    rect_t bounds;
    uint16_t seq = 0;
    TEST_ASSERT(winclient_send_create_window(&inst->client, "Calc", 40, 40, 250, 300, 0, &seq) == 0);
    TEST_ASSERT(compositor_service_process_messages(&comp_svc) >= 0);
    TEST_ASSERT(winclient_recv_create_window_resp(&inst->client, seq, &win_id, &bounds, 100) == 0);
    TEST_ASSERT(comp.window_count == 1);

    desktop_shell_t shell;
    TEST_ASSERT(shell_init(&shell, &comp, &launcher, SHELL_PANEL_BOTTOM) == 0);
    shell.menu_state = SHELL_MENU_OPEN;

    /* Simulate shell desynchronization / crash recovery */
    TEST_ASSERT(shell_recover(&shell) == 0);
    TEST_ASSERT(shell.recovery_count == 1);
    TEST_ASSERT(shell.menu_state == SHELL_MENU_CLOSED);
    TEST_ASSERT(shell.active == true);

    /* Running client application and compositor windows MUST remain intact */
    TEST_ASSERT(comp.window_count == 1);
    TEST_ASSERT(app_launcher_get_active_count(&launcher) == 1);
    TEST_ASSERT(inst->state == APP_STATE_RUNNING);

    /* Shell should cleanly render with the active window retained in taskbar */
    TEST_ASSERT(shell_render(&shell, &target) == 0);

    app_launcher_destroy(&launcher);
    compositor_service_destroy(&comp_svc);
    shell_destroy(&shell);
    compositor_destroy(&comp);
    surface_destroy(&target);
}

int main(void) {
    printf("[test_shell] Initializing test harness...\n");
    init_test_environment();

    printf("[test_shell] Running test_shell_init_and_defaults...\n");
    test_shell_init_and_defaults();

    printf("[test_shell] Running test_shell_top_panel_position...\n");
    test_shell_top_panel_position();

    printf("[test_shell] Running test_shell_theme_customization...\n");
    test_shell_theme_customization();

    printf("[test_shell] Running test_shell_clock_and_status_updates...\n");
    test_shell_clock_and_status_updates();

    printf("[test_shell] Running test_shell_menu_toggle_and_state...\n");
    test_shell_menu_toggle_and_state();

    printf("[test_shell] Running test_shell_render_panel_and_clock...\n");
    test_shell_render_panel_and_clock();

    printf("[test_shell] Running test_shell_taskbar_window_list_rendering...\n");
    test_shell_taskbar_window_list_rendering();

    printf("[test_shell] Running test_shell_pointer_click_taskbar_focus_and_raise...\n");
    test_shell_pointer_click_taskbar_focus_and_raise();

    printf("[test_shell] Running test_shell_menu_item_click_and_app_launch...\n");
    test_shell_menu_item_click_and_app_launch();

    printf("[test_shell] Running test_shell_crash_recovery_and_resilience...\n");
    test_shell_crash_recovery_and_resilience();

    printf("[test_shell] ALL 10 TEST SUITES PASSED (100%%).\n");
    return 0;
}
