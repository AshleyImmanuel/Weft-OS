#include "zefite/video/app_manifest.h"
#include "zefite/kstring.h"

static bool is_alnum_char(char c) {
    return (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9');
}

static bool is_valid_id_char(char c) {
    return is_alnum_char(c) || c == '.' || c == '-' || c == '_';
}

int app_manifest_init_defaults(app_manifest_t *manifest, const char *app_id, const char *name) {
    if (!manifest || !app_id || !name) {
        return -EINVAL;
    }

    kmemset(manifest, 0, sizeof(app_manifest_t));
    kstrlcpy(manifest->app_id, app_id, APP_ID_MAX);
    kstrlcpy(manifest->name, name, APP_NAME_MAX);
    kstrlcpy(manifest->version, "1.0.0", APP_VERSION_MAX);
    kstrlcpy(manifest->icon_id, "default_app", APP_ICON_ID_MAX);
    manifest->category = APP_CATEGORY_UTILITY;

    manifest->default_width = 640;
    manifest->default_height = 480;
    manifest->min_width = 200;
    manifest->min_height = 150;
    manifest->max_width = 1920;
    manifest->max_height = 1080;

    manifest->window_flags = APP_WINDOW_FLAG_RESIZABLE | APP_WINDOW_FLAG_DECORATED;
    manifest->required_capabilities = CAP_RIGHT_READ | CAP_RIGHT_WRITE;

    return 0;
}

int app_manifest_validate(const app_manifest_t *manifest) {
    if (!manifest) {
        return -EINVAL;
    }

    /* Validate app_id */
    size_t id_len = kstrlen(manifest->app_id);
    if (id_len < 3 || id_len >= APP_ID_MAX) {
        return -EINVAL;
    }

    if (!is_alnum_char(manifest->app_id[0]) || !is_alnum_char(manifest->app_id[id_len - 1])) {
        return -EINVAL;
    }

    size_t dot_count = 0;
    for (size_t i = 0; i < id_len; i++) {
        char c = manifest->app_id[i];
        if (!is_valid_id_char(c)) {
            return -EINVAL;
        }
        if (c == '.') {
            dot_count++;
            if (i + 1 < id_len && manifest->app_id[i + 1] == '.') {
                return -EINVAL; /* Consecutive dots forbidden */
            }
        }
    }

    if (dot_count == 0) {
        return -EINVAL; /* Reverse-DNS requires at least one dot */
    }

    /* Validate name */
    size_t name_len = kstrlen(manifest->name);
    if (name_len == 0 || name_len >= APP_NAME_MAX) {
        return -EINVAL;
    }

    /* Validate executable source: binary path or in-kernel entrypoint */
    bool has_binary = (manifest->binary_path[0] != '\0');
    bool has_entry = (manifest->entry_fn != NULL);
    if (!has_binary && !has_entry) {
        return -EINVAL;
    }

    /* Validate geometry and constraints */
    if (manifest->default_width == 0 || manifest->default_height == 0) {
        return -EINVAL;
    }
    if (manifest->min_width == 0 || manifest->min_height == 0) {
        return -EINVAL;
    }
    if (manifest->max_width == 0 || manifest->max_height == 0) {
        return -EINVAL;
    }
    if (manifest->min_width > manifest->default_width ||
        manifest->default_width > manifest->max_width) {
        return -EINVAL;
    }
    if (manifest->min_height > manifest->default_height ||
        manifest->default_height > manifest->max_height) {
        return -EINVAL;
    }

    /* Validate category */
    if ((int)manifest->category < (int)APP_CATEGORY_SYSTEM ||
        (int)manifest->category > (int)APP_CATEGORY_CUSTOM) {
        return -EINVAL;
    }

    /* Validate capabilities mask */
    uint32_t valid_caps = CAP_RIGHT_ALL;
    if ((manifest->required_capabilities & ~valid_caps) != 0) {
        return -EINVAL;
    }

    return 0;
}

/* Application Registry State */
typedef struct app_registry {
    app_manifest_t manifests[APP_REGISTRY_MAX_APPS];
    bool occupied[APP_REGISTRY_MAX_APPS];
    size_t count;
    spinlock_t lock;
    bool initialized;
} app_registry_t;

static app_registry_t g_registry;

int app_registry_init(void) {
    spinlock_init(&g_registry.lock);
    spinlock_acquire(&g_registry.lock);
    kmemset(g_registry.manifests, 0, sizeof(g_registry.manifests));
    for (size_t i = 0; i < APP_REGISTRY_MAX_APPS; i++) {
        g_registry.occupied[i] = false;
    }
    g_registry.count = 0;
    g_registry.initialized = true;
    spinlock_release(&g_registry.lock);
    return 0;
}

int app_registry_register(const app_manifest_t *manifest) {
    if (!manifest) {
        return -EINVAL;
    }

    int rc = app_manifest_validate(manifest);
    if (rc != 0) {
        return rc;
    }

    if (!g_registry.initialized) {
        app_registry_init();
    }

    spinlock_acquire(&g_registry.lock);

    /* Verify uniqueness of app_id */
    for (size_t i = 0; i < APP_REGISTRY_MAX_APPS; i++) {
        if (g_registry.occupied[i]) {
            if (kstrcmp(g_registry.manifests[i].app_id, manifest->app_id) == 0) {
                spinlock_release(&g_registry.lock);
                return -EEXIST;
            }
        }
    }

    if (g_registry.count >= APP_REGISTRY_MAX_APPS) {
        spinlock_release(&g_registry.lock);
        return -ENOSPC;
    }

    /* Locate available slot */
    for (size_t i = 0; i < APP_REGISTRY_MAX_APPS; i++) {
        if (!g_registry.occupied[i]) {
            kmemcpy(&g_registry.manifests[i], manifest, sizeof(app_manifest_t));
            g_registry.occupied[i] = true;
            g_registry.count++;
            spinlock_release(&g_registry.lock);
            return 0;
        }
    }

    spinlock_release(&g_registry.lock);
    return -ENOSPC;
}

int app_registry_unregister(const char *app_id) {
    if (!app_id || !g_registry.initialized) {
        return -EINVAL;
    }

    spinlock_acquire(&g_registry.lock);
    for (size_t i = 0; i < APP_REGISTRY_MAX_APPS; i++) {
        if (g_registry.occupied[i] && kstrcmp(g_registry.manifests[i].app_id, app_id) == 0) {
            g_registry.occupied[i] = false;
            kmemset(&g_registry.manifests[i], 0, sizeof(app_manifest_t));
            g_registry.count--;
            spinlock_release(&g_registry.lock);
            return 0;
        }
    }
    spinlock_release(&g_registry.lock);
    return -ENOENT;
}

const app_manifest_t *app_registry_lookup_by_id(const char *app_id) {
    if (!app_id || !g_registry.initialized) {
        return NULL;
    }

    spinlock_acquire(&g_registry.lock);
    for (size_t i = 0; i < APP_REGISTRY_MAX_APPS; i++) {
        if (g_registry.occupied[i] && kstrcmp(g_registry.manifests[i].app_id, app_id) == 0) {
            const app_manifest_t *ptr = &g_registry.manifests[i];
            spinlock_release(&g_registry.lock);
            return ptr;
        }
    }
    spinlock_release(&g_registry.lock);
    return NULL;
}

const app_manifest_t *app_registry_lookup_by_index(size_t index) {
    if (!g_registry.initialized) {
        return NULL;
    }

    spinlock_acquire(&g_registry.lock);
    size_t current = 0;
    for (size_t i = 0; i < APP_REGISTRY_MAX_APPS; i++) {
        if (g_registry.occupied[i]) {
            if (current == index) {
                const app_manifest_t *ptr = &g_registry.manifests[i];
                spinlock_release(&g_registry.lock);
                return ptr;
            }
            current++;
        }
    }
    spinlock_release(&g_registry.lock);
    return NULL;
}

size_t app_registry_get_count(void) {
    if (!g_registry.initialized) {
        return 0;
    }
    spinlock_acquire(&g_registry.lock);
    size_t count = g_registry.count;
    spinlock_release(&g_registry.lock);
    return count;
}

void app_registry_clear(void) {
    spinlock_acquire(&g_registry.lock);
    for (size_t i = 0; i < APP_REGISTRY_MAX_APPS; i++) {
        g_registry.occupied[i] = false;
        kmemset(&g_registry.manifests[i], 0, sizeof(app_manifest_t));
    }
    g_registry.count = 0;
    spinlock_release(&g_registry.lock);
}
