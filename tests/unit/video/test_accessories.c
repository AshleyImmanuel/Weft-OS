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
    vmm_init(NULL);
    aspace_init_subsystem();
    timer_init(100);
    thread_init_subsystem();
    process_init_subsystem();
    device_subsystem_init();
    app_registry_init();
}

/* 1. Terminal Init and Prompt */
static void test_terminal_init_and_prompt(void) {
    terminal_app_t term;
    TEST_ASSERT(terminal_init(&term) == 0);
    TEST_ASSERT(term.cursor_row == 1); /* 1st row has title, 2nd row has prompt */
    TEST_ASSERT(term.cursor_col == 8); /* strlen("zefite$ ") == 8 */
    TEST_ASSERT(term.cmd_len == 0);
    TEST_ASSERT(term.cmd_buffer[0] == '\0');
    TEST_ASSERT(term.bg_color == COLOR_RGB(15, 23, 42));
    TEST_ASSERT(term.fg_color == COLOR_RGB(74, 222, 128));
}

/* 2. Terminal Character Input and Backspace */
static void test_terminal_char_input_and_backspace(void) {
    terminal_app_t term;
    TEST_ASSERT(terminal_init(&term) == 0);

    TEST_ASSERT(terminal_handle_char(&term, 'l') == 0);
    TEST_ASSERT(terminal_handle_char(&term, 's') == 0);
    TEST_ASSERT(term.cmd_len == 2);
    TEST_ASSERT(strcmp(term.cmd_buffer, "ls") == 0);
    TEST_ASSERT(term.cursor_col == 10);

    /* Backspace */
    TEST_ASSERT(terminal_handle_char(&term, '\b') == 0);
    TEST_ASSERT(term.cmd_len == 1);
    TEST_ASSERT(strcmp(term.cmd_buffer, "l") == 0);
    TEST_ASSERT(term.cursor_col == 9);
}

/* 3. Terminal Command Execution */
static void test_terminal_command_execution(void) {
    terminal_app_t term;
    TEST_ASSERT(terminal_init(&term) == 0);

    /* Type 'uname' and enter */
    terminal_handle_char(&term, 'u');
    terminal_handle_char(&term, 'n');
    terminal_handle_char(&term, 'a');
    terminal_handle_char(&term, 'm');
    terminal_handle_char(&term, 'e');
    TEST_ASSERT(terminal_handle_char(&term, '\n') == 0);

    /* Command buffer cleared, prompt rewritten */
    TEST_ASSERT(term.cmd_len == 0);
    TEST_ASSERT(term.cursor_col == 8);

    /* Test clear command */
    terminal_handle_char(&term, 'c');
    terminal_handle_char(&term, 'l');
    terminal_handle_char(&term, 'e');
    terminal_handle_char(&term, 'a');
    terminal_handle_char(&term, 'r');
    TEST_ASSERT(terminal_handle_char(&term, '\n') == 0);

    /* Cleared grid, prompt at row 0 */
    TEST_ASSERT(term.cursor_row == 0);
    TEST_ASSERT(term.cursor_col == 8);
}

/* 4. Terminal Scrolling */
static void test_terminal_scrolling(void) {
    terminal_app_t term;
    TEST_ASSERT(terminal_init(&term) == 0);

    /* Write 30 newlines */
    for (int i = 0; i < 30; i++) {
        terminal_write(&term, "Line\n");
    }

    /* Row must stay clamped to TERMINAL_ROWS - 1 */
    TEST_ASSERT(term.cursor_row == TERMINAL_ROWS - 1);
}

/* 5. File Manager Init and Entries */
static void test_filemgr_init_and_entries(void) {
    filemgr_app_t fm;
    TEST_ASSERT(filemgr_init(&fm) == 0);
    TEST_ASSERT(strcmp(fm.current_path, "/") == 0);
    TEST_ASSERT(fm.entry_count == 5);
    TEST_ASSERT(fm.selected_index == 0);

    /* Add custom entry */
    TEST_ASSERT(filemgr_add_entry(&fm, "config.sys", 512, FILEMGR_TYPE_FILE) == 0);
    TEST_ASSERT(fm.entry_count == 6);
    TEST_ASSERT(strcmp(fm.entries[5].name, "config.sys") == 0);
    TEST_ASSERT(fm.entries[5].size_bytes == 512);
}

/* 6. File Manager Selection and Navigation */
static void test_filemgr_selection_and_navigation(void) {
    filemgr_app_t fm;
    TEST_ASSERT(filemgr_init(&fm) == 0);

    TEST_ASSERT(filemgr_select_next(&fm) == 0);
    TEST_ASSERT(fm.selected_index == 1); /* "bin" */

    /* Activate directory */
    TEST_ASSERT(filemgr_activate_selected(&fm) == 0);
    TEST_ASSERT(strcmp(fm.current_path, "/bin") == 0);

    /* Select ".." and activate to return to root */
    TEST_ASSERT(filemgr_select_prev(&fm) == 0);
    TEST_ASSERT(fm.selected_index == 0); /* ".." */
    TEST_ASSERT(filemgr_activate_selected(&fm) == 0);
    TEST_ASSERT(strcmp(fm.current_path, "/") == 0);
}

/* 7. System Monitor Metrics and Processes */
static void test_sysmon_metrics_and_processes(void) {
    sysmon_app_t sm;
    TEST_ASSERT(sysmon_init(&sm) == 0);
    TEST_ASSERT(sm.process_count == 3);

    /* Update metrics */
    TEST_ASSERT(sysmon_set_metrics(&sm, 32768, 8192, 2500) == 0);
    TEST_ASSERT(sm.total_memory_kb == 32768);
    TEST_ASSERT(sm.used_memory_kb == 8192);
    TEST_ASSERT(sm.uptime_ticks == 2500);

    /* Add process */
    TEST_ASSERT(sysmon_add_process(&sm, 10, "terminal", 1, 1) == 0);
    TEST_ASSERT(sm.process_count == 4);
    TEST_ASSERT(sm.processes[3].pid == 10);
    TEST_ASSERT(strcmp(sm.processes[3].name, "terminal") == 0);
}

/* 8. Text Editor Init and Text Entry */
static void test_editor_init_and_text_entry(void) {
    editor_app_t ed;
    TEST_ASSERT(editor_init(&ed, "test.txt") == 0);
    TEST_ASSERT(strcmp(ed.filename, "test.txt") == 0);
    TEST_ASSERT(ed.line_count == 1);
    TEST_ASSERT(ed.cursor_row == 0);
    TEST_ASSERT(ed.cursor_col == 0);
    TEST_ASSERT(ed.is_modified == false);

    /* Insert text */
    TEST_ASSERT(editor_insert_char(&ed, 'H') == 0);
    TEST_ASSERT(editor_insert_char(&ed, 'e') == 0);
    TEST_ASSERT(editor_insert_char(&ed, 'y') == 0);
    TEST_ASSERT(ed.cursor_col == 3);
    TEST_ASSERT(strcmp(ed.lines[0], "Hey") == 0);
    TEST_ASSERT(ed.is_modified == true);
}

/* 9. Text Editor Backspace, Newline, and Cursor */
static void test_editor_backspace_newline_and_cursor(void) {
    editor_app_t ed;
    TEST_ASSERT(editor_init(&ed, "sample.txt") == 0);

    editor_insert_char(&ed, 'A');
    editor_insert_char(&ed, 'B');
    TEST_ASSERT(editor_insert_newline(&ed) == 0);
    TEST_ASSERT(ed.line_count == 2);
    TEST_ASSERT(ed.cursor_row == 1);
    TEST_ASSERT(ed.cursor_col == 0);

    editor_insert_char(&ed, 'C');
    TEST_ASSERT(strcmp(ed.lines[0], "AB") == 0);
    TEST_ASSERT(strcmp(ed.lines[1], "C") == 0);

    /* Move cursor */
    TEST_ASSERT(editor_move_cursor(&ed, -1, 0) == 0);
    TEST_ASSERT(ed.cursor_row == 0);

    /* Backspace */
    TEST_ASSERT(editor_delete_backspace(&ed) == 0);
    TEST_ASSERT(ed.cursor_col == 0);
}

/* 10. Accessories Rendering and Global Registry Integration */
static void test_accessories_rendering_and_registry(void) {
    /* Register all accessories into App Registry */
    app_registry_clear();
    TEST_ASSERT(accessories_register_all() == 0);
    TEST_ASSERT(app_registry_get_count() == 4);

    const app_manifest_t *m_term = app_registry_lookup_by_id("org.zefite.terminal");
    const app_manifest_t *m_fm   = app_registry_lookup_by_id("org.zefite.filemgr");
    const app_manifest_t *m_sm   = app_registry_lookup_by_id("org.zefite.sysmon");
    const app_manifest_t *m_ed   = app_registry_lookup_by_id("org.zefite.editor");

    TEST_ASSERT(m_term != NULL && strcmp(m_term->name, "Terminal") == 0);
    TEST_ASSERT(m_fm   != NULL && strcmp(m_fm->name, "File Manager") == 0);
    TEST_ASSERT(m_sm   != NULL && strcmp(m_sm->name, "System Monitor") == 0);
    TEST_ASSERT(m_ed   != NULL && strcmp(m_ed->name, "Text Editor") == 0);

    /* Verify Surface Rendering for all four apps */
    surface_t surf;
    TEST_ASSERT(surface_create(&surf, 640, 480, PIXEL_FORMAT_BGRA8888) == 0);

    terminal_app_t term;
    terminal_init(&term);
    TEST_ASSERT(terminal_render(&term, &surf) == 0);

    filemgr_app_t fm;
    filemgr_init(&fm);
    TEST_ASSERT(filemgr_render(&fm, &surf) == 0);

    sysmon_app_t sm;
    sysmon_init(&sm);
    TEST_ASSERT(sysmon_render(&sm, &surf) == 0);

    editor_app_t ed;
    editor_init(&ed, "test.txt");
    TEST_ASSERT(editor_render(&ed, &surf) == 0);

    surface_destroy(&surf);
}

int main(void) {
    printf("[test_accessories] Initializing test harness...\n");
    init_test_environment();

    printf("[test_accessories] Running test_terminal_init_and_prompt...\n");
    test_terminal_init_and_prompt();

    printf("[test_accessories] Running test_terminal_char_input_and_backspace...\n");
    test_terminal_char_input_and_backspace();

    printf("[test_accessories] Running test_terminal_command_execution...\n");
    test_terminal_command_execution();

    printf("[test_accessories] Running test_terminal_scrolling...\n");
    test_terminal_scrolling();

    printf("[test_accessories] Running test_filemgr_init_and_entries...\n");
    test_filemgr_init_and_entries();

    printf("[test_accessories] Running test_filemgr_selection_and_navigation...\n");
    test_filemgr_selection_and_navigation();

    printf("[test_accessories] Running test_sysmon_metrics_and_processes...\n");
    test_sysmon_metrics_and_processes();

    printf("[test_accessories] Running test_editor_init_and_text_entry...\n");
    test_editor_init_and_text_entry();

    printf("[test_accessories] Running test_editor_backspace_newline_and_cursor...\n");
    test_editor_backspace_newline_and_cursor();

    printf("[test_accessories] Running test_accessories_rendering_and_registry...\n");
    test_accessories_rendering_and_registry();

    printf("[test_accessories] ALL 10 TEST SUITES PASSED (100%%).\n");
    return 0;
}
