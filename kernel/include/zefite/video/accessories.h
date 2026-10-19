#ifndef ZEFITE_VIDEO_ACCESSORIES_H
#define ZEFITE_VIDEO_ACCESSORIES_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/video/surface.h"
#include "zefite/video/font.h"
#include "zefite/video/winclient.h"
#include "zefite/video/app_manifest.h"

/* --------------------------------------------------------------------------
 * 1. Terminal Emulator (org.zefite.terminal)
 * -------------------------------------------------------------------------- */
#define TERMINAL_COLS           80
#define TERMINAL_ROWS           25
#define TERMINAL_CMD_MAX        128
#define TERMINAL_PROMPT         "zefite$ "

typedef struct terminal_app {
    char        grid[TERMINAL_ROWS][TERMINAL_COLS];
    uint32_t    cursor_row;
    uint32_t    cursor_col;
    char        cmd_buffer[TERMINAL_CMD_MAX];
    size_t      cmd_len;
    color_t     bg_color;
    color_t     fg_color;
    color_t     cursor_color;
    bool        cursor_blink;
    uint32_t    window_id;
} terminal_app_t;

int  terminal_init(terminal_app_t *app);
int  terminal_write(terminal_app_t *app, const char *str);
int  terminal_handle_char(terminal_app_t *app, char ch);
int  terminal_execute(terminal_app_t *app);
void terminal_clear(terminal_app_t *app);
int  terminal_render(terminal_app_t *app, surface_t *target);

/* --------------------------------------------------------------------------
 * 2. File Manager (org.zefite.filemgr)
 * -------------------------------------------------------------------------- */
#define FILEMGR_PATH_MAX        128
#define FILEMGR_MAX_ENTRIES     32
#define FILEMGR_NAME_MAX        32

typedef enum filemgr_entry_type {
    FILEMGR_TYPE_FILE = 0,
    FILEMGR_TYPE_DIR  = 1
} filemgr_entry_type_t;

typedef struct filemgr_entry {
    char                 name[FILEMGR_NAME_MAX];
    uint32_t             size_bytes;
    filemgr_entry_type_t type;
} filemgr_entry_t;

typedef struct filemgr_app {
    char            current_path[FILEMGR_PATH_MAX];
    filemgr_entry_t entries[FILEMGR_MAX_ENTRIES];
    size_t          entry_count;
    int32_t         selected_index;
    color_t         bg_color;
    color_t         text_color;
    color_t         select_color;
    color_t         dir_color;
    color_t         status_bg;
    uint32_t        window_id;
} filemgr_app_t;

int  filemgr_init(filemgr_app_t *app);
int  filemgr_add_entry(filemgr_app_t *app, const char *name, uint32_t size, filemgr_entry_type_t type);
int  filemgr_select_next(filemgr_app_t *app);
int  filemgr_select_prev(filemgr_app_t *app);
int  filemgr_activate_selected(filemgr_app_t *app);
int  filemgr_render(filemgr_app_t *app, surface_t *target);

/* --------------------------------------------------------------------------
 * 3. System Monitor (org.zefite.sysmon)
 * -------------------------------------------------------------------------- */
#define SYSMON_MAX_PROCESSES    16

typedef struct sysmon_proc_info {
    uint32_t pid;
    char     name[32];
    uint32_t state;
    uint32_t thread_count;
} sysmon_proc_info_t;

typedef struct sysmon_app {
    uint64_t           total_memory_kb;
    uint64_t           used_memory_kb;
    uint64_t           uptime_ticks;
    sysmon_proc_info_t processes[SYSMON_MAX_PROCESSES];
    size_t             process_count;
    color_t            bg_color;
    color_t            card_bg;
    color_t            gauge_bg;
    color_t            gauge_fill;
    color_t            text_color;
    color_t            text_muted;
    uint32_t           window_id;
} sysmon_app_t;

int  sysmon_init(sysmon_app_t *app);
int  sysmon_set_metrics(sysmon_app_t *app, uint64_t total_mem_kb, uint64_t used_mem_kb, uint64_t uptime_ticks);
int  sysmon_add_process(sysmon_app_t *app, uint32_t pid, const char *name, uint32_t state, uint32_t thread_count);
int  sysmon_render(sysmon_app_t *app, surface_t *target);

/* --------------------------------------------------------------------------
 * 4. Text Editor (org.zefite.editor)
 * -------------------------------------------------------------------------- */
#define EDITOR_MAX_LINES        64
#define EDITOR_LINE_MAX_CHARS   80
#define EDITOR_FILENAME_MAX     64

typedef struct editor_app {
    char     lines[EDITOR_MAX_LINES][EDITOR_LINE_MAX_CHARS];
    size_t   line_count;
    uint32_t cursor_row;
    uint32_t cursor_col;
    char     filename[EDITOR_FILENAME_MAX];
    bool     is_modified;
    color_t  bg_color;
    color_t  text_color;
    color_t  status_bg;
    color_t  status_text;
    color_t  cursor_color;
    uint32_t window_id;
} editor_app_t;

int  editor_init(editor_app_t *app, const char *filename);
int  editor_insert_char(editor_app_t *app, char ch);
int  editor_delete_backspace(editor_app_t *app);
int  editor_insert_newline(editor_app_t *app);
int  editor_move_cursor(editor_app_t *app, int32_t drow, int32_t dcol);
int  editor_render(editor_app_t *app, surface_t *target);

/* --------------------------------------------------------------------------
 * 5. Accessory Suite Global Registry Integration
 * -------------------------------------------------------------------------- */
int  accessories_register_all(void);

#endif /* ZEFITE_VIDEO_ACCESSORIES_H */
