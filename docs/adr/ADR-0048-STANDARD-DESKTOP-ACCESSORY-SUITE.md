# ADR-0048: Standard Desktop Accessory Suite Architecture and Integration

## Status
ACCEPTED

## Context
With the completion of Phases G01 through G08, Zefite OS possesses:
1. Low-level display devices, pixel formats, and 2D software surface rasterization (G01–G03).
2. Hardware input event normalization, mouse cursor tracking, and focus dispatch (G04).
3. Window surfaces, server-side decorations, Z-order stacking, and compositor engine (G05).
4. Application Surface Protocol (ASP) and asynchronous window IPC messaging (G06).
5. Application Manifest Schema, App Registry, and Process Lifecycle integration (G07).
6. Desktop Shell, Panel Bar, Taskbar, and Start Menu launcher (G08).

To realize a fully functional, self-hosted graphical workstation environment, Zefite OS requires the foundational **Standard Desktop Accessory Suite** (Phase G09). These four core applications provide immediate user utility, administrative inspection, file organization, and software development interaction:
1. **Terminal Emulator (`org.zefite.terminal`)**: High-performance character grid terminal surface, supporting keyboard input dispatch, prompt formatting, command execution, and ANSI-style clear/scroll operations.
2. **File Manager (`org.zefite.filemgr`)**: Graphical filesystem browser reading VFS directories, displaying file names, attributes, sizes, and directory traversal controls.
3. **System Monitor (`org.zefite.sysmon`)**: Real-time diagnostic viewer exposing kernel physical memory (PMM) usage, kernel heap statistics, process table enumeration, and CPU/timer uptime.
4. **Text Editor (`org.zefite.editor`)**: Multi-line document buffer, keyboard cursor navigation, text insertion/deletion, line/column metrics, and modified-state tracking.

## Decision

### 1. Accessory Architecture and Data Structures (`accessories.h`, `accessories.c`)
Each accessory application is designed with strict boundaries, bounded memory footprints, and clean separation between data model, event dispatch, and surface rasterization.

#### 1.1 Terminal Emulator (`terminal_app_t`)
```c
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
```

#### 1.2 File Manager (`filemgr_app_t`)
```c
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
    uint32_t        window_id;
} filemgr_app_t;
```

#### 1.3 System Monitor (`sysmon_app_t`)
```c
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
    color_t            gauge_bg;
    color_t            gauge_fill;
    color_t            text_color;
    uint32_t           window_id;
} sysmon_app_t;
```

#### 1.4 Text Editor (`editor_app_t`)
```c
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
    color_t  cursor_color;
    uint32_t window_id;
} editor_app_t;
```

### 2. Client Protocol & Surface Integration
Each accessory interacts with the compositor exclusively through `winclient_t` and `surface_t`:
1. **Creation**: The app invokes `winclient_create_window` specifying window title, geometry, and flags from its manifest.
2. **Event Loop**: Input events (keystrokes, mouse clicks) arrive via `winclient_poll_event` and route to the corresponding `_handle_event` routine.
3. **Zero-Allocation Rendering**: The accessory rasterizes directly into its client `surface_t` using font primitives (`surface_draw_string`), rect fills, and line strokes without dynamic memory allocation.
4. **Presentation**: The accessory issues `winclient_commit_damage` to trigger compositor damaged region composition.

### 3. Application Registry Standard Suite Registration
`accessories_register_all()` registers the four standard manifests into `app_registry_t`:
- `org.zefite.terminal` -> "Terminal", category `APP_CATEGORY_UTILITY`, size 640x400
- `org.zefite.filemgr` -> "File Manager", category `APP_CATEGORY_UTILITY`, size 600x420
- `org.zefite.sysmon` -> "System Monitor", category `APP_CATEGORY_SYSTEM`, size 550x380
- `org.zefite.editor` -> "Text Editor", category `APP_CATEGORY_UTILITY`, size 560x400

## Consequences
- Complete first-party graphical application experience is immediately operational upon boot.
- Zero dynamic heap allocation in inner rendering and event handling loops ensures high performance and leak prevention.
- Clean architectural decoupling: each accessory can run either as an in-kernel service task or an isolated user-space process over IPC.
