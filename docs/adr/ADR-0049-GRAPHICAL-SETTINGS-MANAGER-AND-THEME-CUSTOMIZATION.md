# ADR-0049: Graphical Settings Manager and Desktop Theme Customization

## Status
ACCEPTED

## Context
With the completion of Phases G01 through G09, Zefite OS provides:
1. Low-level display devices, pixel formats, and 2D software surface rasterization (G01–G03).
2. Hardware input event normalization, mouse cursor tracking, and focus dispatch (G04).
3. Window surfaces, server-side decorations, Z-order stacking, and compositor engine (G05).
4. Application Surface Protocol (ASP) and asynchronous window IPC messaging (G06).
5. Application Manifest Schema, App Registry, and Process Lifecycle integration (G07).
6. Desktop Shell, Panel Bar, Taskbar, and Start Menu launcher (G08).
7. Standard Desktop Accessory Suite (Terminal, File Manager, System Monitor, Text Editor) (G09).

To satisfy the core usability and product requirements defined in `PRODUCT_REQUIREMENTS.md` (Sections 4 and 5), Zefite OS requires a centralized **Graphical Settings Manager and Theme Customization Subsystem** (Phase G10):
1. **Desktop Presets**: Users must be able to switch dynamically between:
   - *Windows-Familiar*: Bottom panel bar, start menu on bottom-left, clock on bottom-right.
   - *macOS-Inspired*: Top panel menu bar, bottom taskbar dock.
   - *Ubuntu/GNOME-Inspired*: Top status panel bar, left edge taskbar.
2. **Cohesive Color Themes**: The system must offer curated color palettes (Dark Slate, Midnight Navy, Clean Light, and High Contrast Accessibility) and propagate theme tokens across both `desktop_shell_t` and `compositor_t` in real time without restarting sessions or closing active windows.
3. **Accessibility (a11y)**: Built-in high-contrast contrast ratios, text scaling indicators, reduced-motion controls, and focus highlight borders.
4. **Modes & Capabilities Inspection**: Graphical switches and storage footprint inspection for optional capability packs (Cybersecurity Mode, AI Platform).

## Decision

### 1. Settings Architecture & Theme Tokens (`settings.h`, `settings.c`)
The settings subsystem provides a unified model separating settings state, presets, and live compositor/shell synchronization.

#### 1.1 Desktop Layout Presets
```c
typedef enum desktop_preset {
    DESKTOP_PRESET_WINDOWS_FAMILIAR = 0,
    DESKTOP_PRESET_MACOS_INSPIRED    = 1,
    DESKTOP_PRESET_GNOME_UBUNTU     = 2
} desktop_preset_t;
```

#### 1.2 Color Themes
```c
typedef enum theme_preset {
    THEME_PRESET_DARK_SLATE    = 0,
    THEME_PRESET_MIDNIGHT      = 1,
    THEME_PRESET_LIGHT         = 2,
    THEME_PRESET_HIGH_CONTRAST = 3
} theme_preset_t;
```

#### 1.3 Accessibility Options
```c
typedef struct a11y_settings {
    bool     high_contrast;
    bool     large_text;
    bool     reduced_motion;
    uint32_t focus_border_width;
} a11y_settings_t;
```

#### 1.4 Modes & Capabilities
```c
typedef struct capability_settings {
    bool     general_purpose_enabled;
    bool     cybersecurity_mode_enabled;
    bool     ai_platform_enabled;
} capability_settings_t;
```

#### 1.5 Graphical Settings Application (`settings_app_t`)
```c
typedef enum settings_tab {
    SETTINGS_TAB_PRESETS       = 0,
    SETTINGS_TAB_THEMES        = 1,
    SETTINGS_TAB_ACCESSIBILITY = 2,
    SETTINGS_TAB_MODES         = 3,
    SETTINGS_TAB_ABOUT         = 4,
    SETTINGS_TAB_COUNT         = 5
} settings_tab_t;

typedef struct settings_app {
    desktop_preset_t      active_preset;
    theme_preset_t        active_theme;
    a11y_settings_t       a11y;
    capability_settings_t caps;
    settings_tab_t        current_tab;
    int32_t               selected_option;
    color_t               bg_color;
    color_t               sidebar_bg;
    color_t               active_tab_bg;
    color_t               text_color;
    color_t               text_muted;
    uint32_t              window_id;
} settings_app_t;
```

### 2. Live Subsystem Synchronization
`settings_apply_to_system(settings_app_t *app, desktop_shell_t *shell, compositor_t *comp)` translates the active `theme_preset_t` into corresponding `shell_theme_t` and `window_theme_t` structs, updating the active shell and compositor via `shell_set_theme` and `compositor_set_theme`. If a preset specifies panel repositioning (top vs bottom), `shell_init` or panel bounds are updated dynamically.

### 3. Application Manifest Registration
Registers manifest `org.zefite.settings`:
- Name: "Settings"
- Category: `APP_CATEGORY_SETTINGS`
- Binary Path: `/bin/settings`
- Window Geometry: 600x420 (min 350x250, max 1920x1080)
- Flags: `APP_WINDOW_FLAG_RESIZABLE | APP_WINDOW_FLAG_DECORATED | APP_WINDOW_FLAG_SINGLE_INSTANCE`

## Consequences
- Clean, unified graphical configuration interface accessible directly from the Start Menu.
- Zero-restart theme and preset switching keeps user sessions uninterrupted.
- Fully adheres to size budgets and zero-allocation rendering principles.
