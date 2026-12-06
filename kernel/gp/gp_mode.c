#include "zefite/gp/gp_mode.h"
#include "zefite/kstring.h"

int gp_mode_init_default(gp_mode_profile_t *prof) {
    if (!prof) {
        return -EINVAL;
    }
    kmemset(prof, 0, sizeof(*prof));
    prof->active_profile = GP_PROFILE_GENERAL_PURPOSE;
    prof->gp_mode_enabled = true;
    prof->silent_optional_install_blocked = true;
    kstrlcpy(prof->status_banner, "General Purpose Mode (Default Active)", sizeof(prof->status_banner));
    return 0;
}

int gp_mode_sync_from_store(gp_mode_profile_t *prof,
                            const pkg_txn_store_t *store,
                            settings_app_t *settings) {
    if (!prof || !store) {
        return -EINVAL;
    }

    prof->gp_mode_enabled = true;
    prof->ai_pack_installed = false;
    prof->base_pkg_count = 0;
    prof->optional_pkg_count = 0;

    for (size_t i = 0; i < store->universe.installed_count; i++) {
        const pkg_installed_cap_t *inst = &store->universe.installed[i];
        if (!inst->active) {
            continue;
        }
        switch (inst->manifest.pack_class) {
            case CAP_PACK_BASE:
            case CAP_PACK_MODE:
                prof->base_pkg_count++;
                break;
            case CAP_PACK_AI_PLATFORM:
                prof->ai_pack_installed = true;
                prof->optional_pkg_count++;
                break;
            default:
                prof->optional_pkg_count++;
                break;
        }
    }

    if (!prof->ai_pack_installed) {
        prof->ai_platform_active = false;
        if (prof->active_profile == GP_PROFILE_AI_ASSISTED) {
            prof->active_profile = GP_PROFILE_GENERAL_PURPOSE;
        }
    }

    if (settings) {
        settings->caps.general_purpose_enabled = true;
        settings_set_ai_platform(settings, prof->ai_platform_active);
    }
    return 0;
}

int gp_mode_verify_clean_install(const gp_mode_profile_t *prof,
                                 const pkg_txn_store_t *store) {
    if (!prof || !store) {
        return -EINVAL;
    }
    if (!prof->gp_mode_enabled || prof->active_profile != GP_PROFILE_GENERAL_PURPOSE) {
        return -EINVAL;
    }
    if (!prof->silent_optional_install_blocked) {
        return -EPERM;
    }
    for (size_t i = 0; i < store->universe.installed_count; i++) {
        const pkg_installed_cap_t *inst = &store->universe.installed[i];
        if (!inst->active) {
            continue;
        }
        if (inst->manifest.pack_class == CAP_PACK_AI_PLATFORM) {
            /* Clean GP install must never silently pre-install optional AI pack. */
            return -EEXIST;
        }
    }
    return 0;
}

int gp_mode_request_switch(gp_mode_profile_t *prof,
                           const pkg_txn_store_t *store,
                           settings_app_t *settings,
                           gp_active_profile_t target) {
    if (!prof || !store) {
        return -EINVAL;
    }
    int rc = gp_mode_sync_from_store(prof, store, settings);
    if (rc != 0) {
        return rc;
    }

    if (target == GP_PROFILE_GENERAL_PURPOSE) {
        prof->active_profile = GP_PROFILE_GENERAL_PURPOSE;
        prof->ai_platform_active = false;
        kstrlcpy(prof->status_banner, "General Purpose Mode (Default Active)", sizeof(prof->status_banner));
    } else if (target == GP_PROFILE_AI_ASSISTED) {
        if (!prof->ai_pack_installed) {
            kstrlcpy(prof->status_banner, "AI platform pack not installed", sizeof(prof->status_banner));
            return -ENOENT;
        }
        prof->active_profile = GP_PROFILE_AI_ASSISTED;
        prof->ai_platform_active = true;
        kstrlcpy(prof->status_banner, "AI Assisted Mode Active", sizeof(prof->status_banner));
    } else {
        return -EINVAL;
    }

    if (settings) {
        settings_set_ai_platform(settings, prof->ai_platform_active);
    }
    return 0;
}
