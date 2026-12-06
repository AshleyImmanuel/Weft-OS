#include "zefite/apps/pkg_resolver.h"
#include "zefite/kstring.h"

int pkg_resolver_universe_init(pkg_resolver_universe_t *u,
                               cap_manifest_arch_t host_arch,
                               const app_contract_version_t *host_os_ver) {
    if (!u || !host_os_ver || host_arch == CAP_ARCH_NONE) {
        return -EINVAL;
    }
    kmemset(u, 0, sizeof(*u));
    u->host_arch = host_arch;
    u->host_os_ver = *host_os_ver;
    return 0;
}

int pkg_resolver_add_installed(pkg_resolver_universe_t *u,
                               const cap_manifest_t *manifest,
                               bool explicitly_installed) {
    if (!u || !manifest) {
        return -EINVAL;
    }
    if (cap_manifest_validate_against_host(manifest, u->host_arch, &u->host_os_ver, NULL) != 0) {
        return -EINVAL;
    }
    if (pkg_resolver_find_installed(u, manifest->cap_id) != NULL) {
        return -EEXIST;
    }
    if (u->installed_count >= PKG_RESOLVER_MAX_INSTALLED) {
        return -ENOSPC;
    }

    pkg_installed_cap_t *slot = &u->installed[u->installed_count++];
    slot->active = true;
    slot->explicitly_installed = explicitly_installed;
    slot->manifest = *manifest;
    return 0;
}

int pkg_resolver_add_candidate(pkg_resolver_universe_t *u,
                               const cap_manifest_t *manifest) {
    if (!u || !manifest) {
        return -EINVAL;
    }
    if (cap_manifest_validate(manifest, NULL) != 0) {
        return -EINVAL;
    }
    for (size_t i = 0; i < u->candidate_count; i++) {
        if (kstrcmp(u->candidates[i].cap_id, manifest->cap_id) == 0 &&
            app_contract_version_compare(&u->candidates[i].version, &manifest->version) == 0) {
            return -EEXIST;
        }
    }
    if (u->candidate_count >= PKG_RESOLVER_MAX_CANDIDATES) {
        return -ENOSPC;
    }

    u->candidates[u->candidate_count++] = *manifest;
    return 0;
}

const pkg_installed_cap_t *pkg_resolver_find_installed(const pkg_resolver_universe_t *u,
                                                       const char *cap_id) {
    if (!u || !cap_id) {
        return NULL;
    }
    for (size_t i = 0; i < u->installed_count; i++) {
        if (u->installed[i].active && kstrcmp(u->installed[i].manifest.cap_id, cap_id) == 0) {
            return &u->installed[i];
        }
    }
    return NULL;
}

uint32_t pkg_resolver_count_dependents(const pkg_resolver_universe_t *u,
                                       const char *cap_id) {
    if (!u || !cap_id) {
        return 0;
    }
    uint32_t refs = 0;
    for (size_t i = 0; i < u->installed_count; i++) {
        const pkg_installed_cap_t *inst = &u->installed[i];
        if (!inst->active || kstrcmp(inst->manifest.cap_id, cap_id) == 0) {
            continue;
        }
        for (uint16_t d = 0; d < inst->manifest.dep_count; d++) {
            const cap_dependency_entry_t *dep = &inst->manifest.dependencies[d];
            if ((dep->kind == CAP_DEP_REQUIRED_RUNTIME || dep->kind == CAP_DEP_SHARED_SERVICE) &&
                kstrcmp(dep->cap_id, cap_id) == 0) {
                refs++;
                break;
            }
        }
    }
    return refs;
}
