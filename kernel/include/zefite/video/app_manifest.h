#ifndef ZEFITE_VIDEO_APP_MANIFEST_H
#define ZEFITE_VIDEO_APP_MANIFEST_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/capability.h"

#define APP_ID_MAX          64
#define APP_NAME_MAX        64
#define APP_VERSION_MAX     16
#define APP_PATH_MAX        128
#define APP_ICON_ID_MAX     32
#define APP_REGISTRY_MAX_APPS 32

/* Application Categories */
typedef enum app_category {
    APP_CATEGORY_SYSTEM = 0,
    APP_CATEGORY_UTILITY,
    APP_CATEGORY_DEVELOPMENT,
    APP_CATEGORY_MEDIA,
    APP_CATEGORY_SETTINGS,
    APP_CATEGORY_CUSTOM
} app_category_t;

/* Application Window Behavioral Flags */
typedef enum app_window_flags {
    APP_WINDOW_FLAG_RESIZABLE       = (1 << 0),
    APP_WINDOW_FLAG_DECORATED       = (1 << 1),
    APP_WINDOW_FLAG_FULLSCREEN      = (1 << 2),
    APP_WINDOW_FLAG_ALWAYS_ON_TOP   = (1 << 3),
    APP_WINDOW_FLAG_SINGLE_INSTANCE = (1 << 4)
} app_window_flags_t;

/* Application Manifest Schema */
typedef struct app_manifest {
    char app_id[APP_ID_MAX];            /* Unique reverse-DNS identifier (e.g. "org.zefite.terminal") */
    char name[APP_NAME_MAX];            /* Human-readable application title */
    char version[APP_VERSION_MAX];      /* Semantic version string */
    char binary_path[APP_PATH_MAX];     /* Path to executable binary on VFS */
    char icon_id[APP_ICON_ID_MAX];      /* Asset identifier for desktop icon */
    app_category_t category;

    /* Optional in-kernel entrypoint for built-in or test applications */
    void (*entry_fn)(void *arg);
    void *entry_arg;

    /* Window geometry specifications */
    uint32_t default_width;
    uint32_t default_height;
    uint32_t min_width;
    uint32_t min_height;
    uint32_t max_width;
    uint32_t max_height;
    uint32_t window_flags;              /* Bitmask of app_window_flags_t */

    /* Capability requirements */
    uint32_t required_capabilities;     /* Bitmask of CAP_RIGHT_* */
} app_manifest_t;

/* Manifest Helpers and Validation */
int  app_manifest_init_defaults(app_manifest_t *manifest, const char *app_id, const char *name);
int  app_manifest_validate(const app_manifest_t *manifest);

/* Application Registry Interfaces */
int  app_registry_init(void);
int  app_registry_register(const app_manifest_t *manifest);
int  app_registry_unregister(const char *app_id);
const app_manifest_t *app_registry_lookup_by_id(const char *app_id);
const app_manifest_t *app_registry_lookup_by_index(size_t index);
size_t app_registry_get_count(void);
void app_registry_clear(void);

#endif /* ZEFITE_VIDEO_APP_MANIFEST_H */
