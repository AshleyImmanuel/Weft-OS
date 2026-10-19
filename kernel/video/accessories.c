#include "zefite/video/accessories.h"
#include "zefite/kstring.h"

/* --------------------------------------------------------------------------
 * 1. Terminal Emulator (org.zefite.terminal)
 * -------------------------------------------------------------------------- */

int terminal_init(terminal_app_t *app) {
    if (!app) {
        return -EINVAL;
    }

    kmemset(app, 0, sizeof(*app));
    for (size_t r = 0; r < TERMINAL_ROWS; r++) {
        for (size_t c = 0; c < TERMINAL_COLS; c++) {
            app->grid[r][c] = ' ';
        }
    }

    app->cursor_row = 0;
    app->cursor_col = 0;
    app->cmd_buffer[0] = '\0';
    app->cmd_len = 0;
    app->bg_color = COLOR_RGB(15, 23, 42);       /* Slate 900 */
    app->fg_color = COLOR_RGB(74, 222, 128);     /* Emerald Green */
    app->cursor_color = COLOR_WHITE;
    app->cursor_blink = true;
    app->window_id = 0;

    terminal_write(app, "Zefite OS Terminal v0.1\n" TERMINAL_PROMPT);
    return 0;
}

int terminal_write(terminal_app_t *app, const char *str) {
    if (!app || !str) {
        return -EINVAL;
    }

    while (*str) {
        char ch = *str++;
        if (ch == '\n') {
            app->cursor_col = 0;
            app->cursor_row++;
            if (app->cursor_row >= TERMINAL_ROWS) {
                /* Scroll up one row */
                for (size_t r = 0; r < TERMINAL_ROWS - 1; r++) {
                    kmemcpy(app->grid[r], app->grid[r + 1], TERMINAL_COLS);
                }
                for (size_t c = 0; c < TERMINAL_COLS; c++) {
                    app->grid[TERMINAL_ROWS - 1][c] = ' ';
                }
                app->cursor_row = TERMINAL_ROWS - 1;
            }
        } else if (ch >= 32 && ch <= 126) {
            if (app->cursor_col >= TERMINAL_COLS) {
                app->cursor_col = 0;
                app->cursor_row++;
                if (app->cursor_row >= TERMINAL_ROWS) {
                    for (size_t r = 0; r < TERMINAL_ROWS - 1; r++) {
                        kmemcpy(app->grid[r], app->grid[r + 1], TERMINAL_COLS);
                    }
                    for (size_t c = 0; c < TERMINAL_COLS; c++) {
                        app->grid[TERMINAL_ROWS - 1][c] = ' ';
                    }
                    app->cursor_row = TERMINAL_ROWS - 1;
                }
            }
            app->grid[app->cursor_row][app->cursor_col++] = ch;
        }
    }

    return 0;
}

int terminal_handle_char(terminal_app_t *app, char ch) {
    if (!app) {
        return -EINVAL;
    }

    if (ch == '\b' || ch == 127) {
        if (app->cmd_len > 0) {
            app->cmd_len--;
            app->cmd_buffer[app->cmd_len] = '\0';
            if (app->cursor_col > 0) {
                app->cursor_col--;
                app->grid[app->cursor_row][app->cursor_col] = ' ';
            }
        }
        return 0;
    }

    if (ch == '\n' || ch == '\r') {
        return terminal_execute(app);
    }

    if (ch >= 32 && ch <= 126) {
        if (app->cmd_len + 1 < TERMINAL_CMD_MAX) {
            app->cmd_buffer[app->cmd_len++] = ch;
            app->cmd_buffer[app->cmd_len] = '\0';

            char s[2] = { ch, '\0' };
            terminal_write(app, s);
        }
    }

    return 0;
}

int terminal_execute(terminal_app_t *app) {
    if (!app) {
        return -EINVAL;
    }

    terminal_write(app, "\n");

    if (kstrcmp(app->cmd_buffer, "clear") == 0) {
        terminal_clear(app);
    } else if (kstrcmp(app->cmd_buffer, "help") == 0) {
        terminal_write(app, "Available commands: help, clear, uname, version\n");
    } else if (kstrcmp(app->cmd_buffer, "uname") == 0) {
        terminal_write(app, "Zefite OS x86_64 freestanding\n");
    } else if (kstrcmp(app->cmd_buffer, "version") == 0) {
        terminal_write(app, "Zefite Kernel v0.1.0-release\n");
    } else if (app->cmd_len > 0) {
        terminal_write(app, "command not found: ");
        terminal_write(app, app->cmd_buffer);
        terminal_write(app, "\n");
    }

    app->cmd_len = 0;
    app->cmd_buffer[0] = '\0';
    terminal_write(app, TERMINAL_PROMPT);
    return 0;
}

void terminal_clear(terminal_app_t *app) {
    if (!app) {
        return;
    }

    for (size_t r = 0; r < TERMINAL_ROWS; r++) {
        for (size_t c = 0; c < TERMINAL_COLS; c++) {
            app->grid[r][c] = ' ';
        }
    }
    app->cursor_row = 0;
    app->cursor_col = 0;
}

int terminal_render(terminal_app_t *app, surface_t *target) {
    if (!app || !target) {
        return -EINVAL;
    }

    surface_clear(target, app->bg_color);

    const font_t *font = font_get_default();
    uint32_t char_w = font ? font->metrics.width : 8;
    uint32_t char_h = font ? font->metrics.height : 14;
    int32_t line_height = (int32_t)char_h + 2;

    char line_buf[TERMINAL_COLS + 1];

    for (size_t r = 0; r < TERMINAL_ROWS; r++) {
        kmemcpy(line_buf, app->grid[r], TERMINAL_COLS);
        line_buf[TERMINAL_COLS] = '\0';

        /* Trim trailing whitespace for faster blitting */
        int last_char = TERMINAL_COLS - 1;
        while (last_char >= 0 && line_buf[last_char] == ' ') {
            last_char--;
        }
        line_buf[last_char + 1] = '\0';

        if (line_buf[0] != '\0') {
            surface_draw_string(target, 6, 6 + (int32_t)r * line_height, line_buf, font, app->fg_color, 0, true, NULL);
        }
    }

    /* Render cursor */
    if (app->cursor_blink) {
        int32_t cx = 6 + (int32_t)app->cursor_col * (int32_t)char_w;
        int32_t cy = 6 + (int32_t)app->cursor_row * line_height;
        rect_t cur_r = { .x = cx, .y = cy, .width = char_w, .height = char_h };
        surface_fill_rect(target, &cur_r, app->cursor_color);
    }

    return 0;
}

/* --------------------------------------------------------------------------
 * 2. File Manager (org.zefite.filemgr)
 * -------------------------------------------------------------------------- */

int filemgr_init(filemgr_app_t *app) {
    if (!app) {
        return -EINVAL;
    }

    kmemset(app, 0, sizeof(*app));
    kstrlcpy(app->current_path, "/", FILEMGR_PATH_MAX);
    app->entry_count = 0;
    app->selected_index = 0;
    app->bg_color = COLOR_RGB(15, 23, 42);          /* Slate 900 */
    app->text_color = COLOR_RGB(241, 245, 249);     /* Slate 100 */
    app->select_color = COLOR_RGB(37, 99, 235);     /* Blue 600 */
    app->dir_color = COLOR_RGB(96, 165, 250);       /* Blue 400 */
    app->status_bg = COLOR_RGB(30, 41, 59);         /* Slate 800 */
    app->window_id = 0;

    /* Add default root directories */
    filemgr_add_entry(app, "..", 0, FILEMGR_TYPE_DIR);
    filemgr_add_entry(app, "bin", 0, FILEMGR_TYPE_DIR);
    filemgr_add_entry(app, "etc", 0, FILEMGR_TYPE_DIR);
    filemgr_add_entry(app, "kernel", 0, FILEMGR_TYPE_DIR);
    filemgr_add_entry(app, "readme.txt", 1024, FILEMGR_TYPE_FILE);

    return 0;
}

int filemgr_add_entry(filemgr_app_t *app, const char *name, uint32_t size, filemgr_entry_type_t type) {
    if (!app || !name) {
        return -EINVAL;
    }

    if (app->entry_count >= FILEMGR_MAX_ENTRIES) {
        return -ENOSPC;
    }

    filemgr_entry_t *entry = &app->entries[app->entry_count++];
    kstrlcpy(entry->name, name, FILEMGR_NAME_MAX);
    entry->size_bytes = size;
    entry->type = type;

    return 0;
}

int filemgr_select_next(filemgr_app_t *app) {
    if (!app || app->entry_count == 0) {
        return -EINVAL;
    }

    if (app->selected_index + 1 < (int32_t)app->entry_count) {
        app->selected_index++;
    }
    return 0;
}

int filemgr_select_prev(filemgr_app_t *app) {
    if (!app || app->entry_count == 0) {
        return -EINVAL;
    }

    if (app->selected_index > 0) {
        app->selected_index--;
    }
    return 0;
}

int filemgr_activate_selected(filemgr_app_t *app) {
    if (!app || app->selected_index < 0 || (size_t)app->selected_index >= app->entry_count) {
        return -EINVAL;
    }

    const filemgr_entry_t *entry = &app->entries[app->selected_index];
    if (entry->type == FILEMGR_TYPE_DIR) {
        if (kstrcmp(entry->name, "..") == 0) {
            kstrlcpy(app->current_path, "/", FILEMGR_PATH_MAX);
        } else {
            kstrlcpy(app->current_path, "/", FILEMGR_PATH_MAX);
            kstrlcat(app->current_path, entry->name, FILEMGR_PATH_MAX);
        }
        return 0;
    }

    return 0;
}

int filemgr_render(filemgr_app_t *app, surface_t *target) {
    if (!app || !target) {
        return -EINVAL;
    }

    surface_clear(target, app->bg_color);
    const font_t *font = font_get_default();

    /* 1. Header Location Bar */
    rect_t hdr_rect = { .x = 0, .y = 0, .width = target->width, .height = 28 };
    surface_fill_rect(target, &hdr_rect, app->status_bg);

    char loc_str[FILEMGR_PATH_MAX + 16];
    ksnprintf(loc_str, sizeof(loc_str), "Location: %s", app->current_path);
    surface_draw_string(target, 10, 7, loc_str, font, app->text_color, 0, true, NULL);

    /* 2. File List Entries */
    int32_t y = 36;
    for (size_t i = 0; i < app->entry_count; i++) {
        filemgr_entry_t *entry = &app->entries[i];

        if ((int32_t)i == app->selected_index) {
            rect_t sel_rect = { .x = 4, .y = y - 2, .width = target->width - 8, .height = 20 };
            surface_fill_rect(target, &sel_rect, app->select_color);
        }

        color_t item_color = (entry->type == FILEMGR_TYPE_DIR) ? app->dir_color : app->text_color;
        char item_buf[64];
        if (entry->type == FILEMGR_TYPE_DIR) {
            ksnprintf(item_buf, sizeof(item_buf), "[DIR]  %s", entry->name);
        } else {
            ksnprintf(item_buf, sizeof(item_buf), "[FILE] %s (%u B)", entry->name, (unsigned int)entry->size_bytes);
        }

        surface_draw_string(target, 12, y, item_buf, font, item_color, 0, true, NULL);
        y += 22;
    }

    /* 3. Footer Status Bar */
    rect_t footer_rect = { .x = 0, .y = (int32_t)target->height - 24, .width = target->width, .height = 24 };
    surface_fill_rect(target, &footer_rect, app->status_bg);

    char status_str[64];
    ksnprintf(status_str, sizeof(status_str), "Total: %u items", (unsigned int)app->entry_count);
    surface_draw_string(target, 10, (int32_t)target->height - 18, status_str, font, COLOR_LIGHT_GRAY, 0, true, NULL);

    return 0;
}

/* --------------------------------------------------------------------------
 * 3. System Monitor (org.zefite.sysmon)
 * -------------------------------------------------------------------------- */

int sysmon_init(sysmon_app_t *app) {
    if (!app) {
        return -EINVAL;
    }

    kmemset(app, 0, sizeof(*app));
    app->total_memory_kb = 16384;   /* 16 MiB default mock */
    app->used_memory_kb = 4096;     /* 4 MiB used default */
    app->uptime_ticks = 1000;
    app->process_count = 0;

    app->bg_color = COLOR_RGB(15, 23, 42);          /* Slate 900 */
    app->card_bg = COLOR_RGB(30, 41, 59);           /* Slate 800 */
    app->gauge_bg = COLOR_RGB(51, 65, 85);          /* Slate 700 */
    app->gauge_fill = COLOR_RGB(34, 197, 94);       /* Emerald 500 */
    app->text_color = COLOR_WHITE;
    app->text_muted = COLOR_RGB(148, 163, 184);     /* Slate 400 */
    app->window_id = 0;

    sysmon_add_process(app, 1, "kernel", 1, 4);
    sysmon_add_process(app, 2, "compositor", 1, 2);
    sysmon_add_process(app, 3, "desktop_shell", 1, 1);

    return 0;
}

int sysmon_set_metrics(sysmon_app_t *app, uint64_t total_mem_kb, uint64_t used_mem_kb, uint64_t uptime_ticks) {
    if (!app) {
        return -EINVAL;
    }

    app->total_memory_kb = total_mem_kb;
    app->used_memory_kb = used_mem_kb;
    app->uptime_ticks = uptime_ticks;
    return 0;
}

int sysmon_add_process(sysmon_app_t *app, uint32_t pid, const char *name, uint32_t state, uint32_t thread_count) {
    if (!app || !name) {
        return -EINVAL;
    }

    if (app->process_count >= SYSMON_MAX_PROCESSES) {
        return -ENOSPC;
    }

    sysmon_proc_info_t *proc = &app->processes[app->process_count++];
    proc->pid = pid;
    kstrlcpy(proc->name, name, sizeof(proc->name));
    proc->state = state;
    proc->thread_count = thread_count;

    return 0;
}

int sysmon_render(sysmon_app_t *app, surface_t *target) {
    if (!app || !target) {
        return -EINVAL;
    }

    surface_clear(target, app->bg_color);
    const font_t *font = font_get_default();

    /* 1. Memory Gauge Card */
    rect_t card_rect = { .x = 10, .y = 10, .width = target->width - 20, .height = 64 };
    surface_fill_rect(target, &card_rect, app->card_bg);

    uint32_t pct = (app->total_memory_kb > 0) ? (uint32_t)((app->used_memory_kb * 100) / app->total_memory_kb) : 0;
    char mem_str[64];
    ksnprintf(mem_str, sizeof(mem_str), "Physical Memory: %llu / %llu KB (%u%%)",
              (unsigned long long)app->used_memory_kb,
              (unsigned long long)app->total_memory_kb,
              (unsigned int)pct);
    surface_draw_string(target, 20, 18, mem_str, font, app->text_color, 0, true, NULL);

    /* Gauge bar */
    int32_t gauge_w = (int32_t)target->width - 44;
    rect_t gauge_bg = { .x = 22, .y = 42, .width = (uint32_t)gauge_w, .height = 16 };
    surface_fill_rect(target, &gauge_bg, app->gauge_bg);

    int32_t fill_w = (int32_t)((gauge_w * pct) / 100);
    if (fill_w > 0) {
        rect_t gauge_fill = { .x = 22, .y = 42, .width = (uint32_t)fill_w, .height = 16 };
        surface_fill_rect(target, &gauge_fill, app->gauge_fill);
    }

    /* 2. Process Table Header */
    int32_t y = 86;
    rect_t tbl_hdr = { .x = 10, .y = y, .width = target->width - 20, .height = 24 };
    surface_fill_rect(target, &tbl_hdr, app->card_bg);
    surface_draw_string(target, 20, y + 5, "PID    NAME             STATE    THREADS", font, app->text_muted, 0, true, NULL);

    /* 3. Process Rows */
    y += 28;
    for (size_t i = 0; i < app->process_count; i++) {
        sysmon_proc_info_t *proc = &app->processes[i];
        char row_str[64];
        ksnprintf(row_str, sizeof(row_str), "%u  %s  %s  %u",
                  (unsigned int)proc->pid,
                  proc->name,
                  (proc->state == 1) ? "RUNNING" : "SLEEP",
                  (unsigned int)proc->thread_count);
        surface_draw_string(target, 20, y, row_str, font, app->text_color, 0, true, NULL);
        y += 20;
    }

    /* 4. Footer Uptime */
    char uptime_str[64];
    ksnprintf(uptime_str, sizeof(uptime_str), "Uptime: %llu ticks", (unsigned long long)app->uptime_ticks);
    surface_draw_string(target, 12, (int32_t)target->height - 20, uptime_str, font, app->text_muted, 0, true, NULL);

    return 0;
}

/* --------------------------------------------------------------------------
 * 4. Text Editor (org.zefite.editor)
 * -------------------------------------------------------------------------- */

int editor_init(editor_app_t *app, const char *filename) {
    if (!app) {
        return -EINVAL;
    }

    kmemset(app, 0, sizeof(*app));
    for (size_t i = 0; i < EDITOR_MAX_LINES; i++) {
        app->lines[i][0] = '\0';
    }

    app->line_count = 1;
    app->cursor_row = 0;
    app->cursor_col = 0;
    kstrlcpy(app->filename, filename ? filename : "untitled.txt", EDITOR_FILENAME_MAX);
    app->is_modified = false;

    app->bg_color = COLOR_RGB(15, 23, 42);          /* Slate 900 */
    app->text_color = COLOR_WHITE;
    app->status_bg = COLOR_RGB(30, 41, 59);         /* Slate 800 */
    app->status_text = COLOR_RGB(148, 163, 184);     /* Slate 400 */
    app->cursor_color = COLOR_RGB(59, 130, 246);     /* Blue 500 */
    app->window_id = 0;

    return 0;
}

int editor_insert_char(editor_app_t *app, char ch) {
    if (!app) {
        return -EINVAL;
    }

    if (app->cursor_row >= EDITOR_MAX_LINES) {
        return -ENOSPC;
    }

    char *line = app->lines[app->cursor_row];
    size_t len = kstrlen(line);

    if (len + 1 >= EDITOR_LINE_MAX_CHARS) {
        return -ENOSPC;
    }

    if (app->cursor_col > len) {
        app->cursor_col = (uint32_t)len;
    }

    /* Shift right from cursor_col */
    for (size_t i = len + 1; i > app->cursor_col; i--) {
        line[i] = line[i - 1];
    }
    line[app->cursor_col++] = ch;
    app->is_modified = true;

    return 0;
}

int editor_delete_backspace(editor_app_t *app) {
    if (!app) {
        return -EINVAL;
    }

    if (app->cursor_col > 0) {
        char *line = app->lines[app->cursor_row];
        size_t len = kstrlen(line);
        for (size_t i = app->cursor_col - 1; i < len; i++) {
            line[i] = line[i + 1];
        }
        app->cursor_col--;
        app->is_modified = true;
        return 0;
    }

    /* At beginning of line: merge with previous line if cursor_row > 0 */
    if (app->cursor_row > 0) {
        char *prev_line = app->lines[app->cursor_row - 1];
        char *curr_line = app->lines[app->cursor_row];
        size_t prev_len = kstrlen(prev_line);
        size_t curr_len = kstrlen(curr_line);

        if (prev_len + curr_len < EDITOR_LINE_MAX_CHARS) {
            kmemcpy(prev_line + prev_len, curr_line, curr_len + 1);
            app->cursor_col = (uint32_t)prev_len;

            /* Shift remaining lines up */
            for (size_t i = app->cursor_row; i + 1 < app->line_count; i++) {
                kmemcpy(app->lines[i], app->lines[i + 1], EDITOR_LINE_MAX_CHARS);
            }
            app->lines[app->line_count - 1][0] = '\0';
            app->line_count--;
            app->cursor_row--;
            app->is_modified = true;
            return 0;
        }
    }

    return 0;
}

int editor_insert_newline(editor_app_t *app) {
    if (!app) {
        return -EINVAL;
    }

    if (app->line_count + 1 >= EDITOR_MAX_LINES) {
        return -ENOSPC;
    }

    /* Shift lines down from cursor_row + 1 */
    for (size_t i = app->line_count; i > app->cursor_row + 1; i--) {
        kmemcpy(app->lines[i], app->lines[i - 1], EDITOR_LINE_MAX_CHARS);
    }

    char *curr_line = app->lines[app->cursor_row];
    char *next_line = app->lines[app->cursor_row + 1];

    /* Split current line at cursor_col */
    size_t len = kstrlen(curr_line);
    if (app->cursor_col < len) {
        kmemcpy(next_line, curr_line + app->cursor_col, len - app->cursor_col + 1);
        curr_line[app->cursor_col] = '\0';
    } else {
        next_line[0] = '\0';
    }

    app->line_count++;
    app->cursor_row++;
    app->cursor_col = 0;
    app->is_modified = true;

    return 0;
}

int editor_move_cursor(editor_app_t *app, int32_t drow, int32_t dcol) {
    if (!app) {
        return -EINVAL;
    }

    int32_t new_row = (int32_t)app->cursor_row + drow;
    if (new_row < 0) {
        new_row = 0;
    }
    if ((size_t)new_row >= app->line_count) {
        new_row = (int32_t)app->line_count - 1;
    }
    app->cursor_row = (uint32_t)new_row;

    size_t line_len = kstrlen(app->lines[app->cursor_row]);
    int32_t new_col = (int32_t)app->cursor_col + dcol;
    if (new_col < 0) {
        new_col = 0;
    }
    if ((size_t)new_col > line_len) {
        new_col = (int32_t)line_len;
    }
    app->cursor_col = (uint32_t)new_col;

    return 0;
}

int editor_render(editor_app_t *app, surface_t *target) {
    if (!app || !target) {
        return -EINVAL;
    }

    surface_clear(target, app->bg_color);
    const font_t *font = font_get_default();
    uint32_t char_w = font ? font->metrics.width : 8;
    uint32_t char_h = font ? font->metrics.height : 14;
    int32_t line_height = (int32_t)char_h + 2;

    /* Render text lines */
    for (size_t i = 0; i < app->line_count; i++) {
        char prefix[16];
        ksnprintf(prefix, sizeof(prefix), "%u | ", (unsigned int)(i + 1));
        int32_t y = 8 + (int32_t)i * line_height;

        surface_draw_string(target, 6, y, prefix, font, app->status_text, 0, true, NULL);
        if (app->lines[i][0] != '\0') {
            surface_draw_string(target, 6 + 5 * (int32_t)char_w, y, app->lines[i], font, app->text_color, 0, true, NULL);
        }
    }

    /* Draw cursor */
    int32_t cx = 6 + 5 * (int32_t)char_w + (int32_t)app->cursor_col * (int32_t)char_w;
    int32_t cy = 8 + (int32_t)app->cursor_row * line_height;
    rect_t cur_r = { .x = cx, .y = cy, .width = 2, .height = char_h };
    surface_fill_rect(target, &cur_r, app->cursor_color);

    /* Bottom status bar */
    rect_t bar_r = { .x = 0, .y = (int32_t)target->height - 24, .width = target->width, .height = 24 };
    surface_fill_rect(target, &bar_r, app->status_bg);

    char stat_buf[128];
    ksnprintf(stat_buf, sizeof(stat_buf), "File: %s | Line %u, Col %u | %s",
              app->filename,
              (unsigned int)(app->cursor_row + 1),
              (unsigned int)(app->cursor_col + 1),
              app->is_modified ? "Modified" : "Saved");
    surface_draw_string(target, 10, (int32_t)target->height - 18, stat_buf, font, app->status_text, 0, true, NULL);

    return 0;
}

/* --------------------------------------------------------------------------
 * 5. Accessory Suite Global Registry Integration
 * -------------------------------------------------------------------------- */

int accessories_register_all(void) {
    app_manifest_t m;

    /* 1. Terminal */
    app_manifest_init_defaults(&m, "org.zefite.terminal", "Terminal");
    kstrlcpy(m.binary_path, "/bin/terminal", sizeof(m.binary_path));
    m.category = APP_CATEGORY_UTILITY;
    m.default_width = 640;
    m.default_height = 400;
    m.min_width = 320;
    m.min_height = 200;
    app_registry_register(&m);

    /* 2. File Manager */
    app_manifest_init_defaults(&m, "org.zefite.filemgr", "File Manager");
    kstrlcpy(m.binary_path, "/bin/filemgr", sizeof(m.binary_path));
    m.category = APP_CATEGORY_UTILITY;
    m.default_width = 600;
    m.default_height = 420;
    m.min_width = 300;
    m.min_height = 200;
    app_registry_register(&m);

    /* 3. System Monitor */
    app_manifest_init_defaults(&m, "org.zefite.sysmon", "System Monitor");
    kstrlcpy(m.binary_path, "/bin/sysmon", sizeof(m.binary_path));
    m.category = APP_CATEGORY_SYSTEM;
    m.default_width = 550;
    m.default_height = 380;
    m.min_width = 300;
    m.min_height = 200;
    app_registry_register(&m);

    /* 4. Text Editor */
    app_manifest_init_defaults(&m, "org.zefite.editor", "Text Editor");
    kstrlcpy(m.binary_path, "/bin/editor", sizeof(m.binary_path));
    m.category = APP_CATEGORY_UTILITY;
    m.default_width = 560;
    m.default_height = 400;
    m.min_width = 320;
    m.min_height = 200;
    app_registry_register(&m);

    return 0;
}
