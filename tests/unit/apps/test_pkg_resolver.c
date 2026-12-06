#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/apps/pkg_resolver.h"

static void make_manifest(cap_manifest_t *m,
                          const char *cap_id,
                          uint16_t maj,
                          uint16_t min,
                          uint16_t pat,
                          cap_manifest_pack_class_t pack_class,
                          uint64_t dl_bytes,
                          uint64_t inst_bytes) {
    assert(cap_manifest_init_defaults(m, cap_id, cap_id, "org.zefite.official") == 0);
    app_contract_version_init(&m->version, maj, min, pat);
    m->pack_class = pack_class;
    m->download_size_bytes = dl_bytes;
    m->installed_size_bytes = inst_bytes;
    m->staging_size_bytes = dl_bytes * 2;
    if (pack_class == CAP_PACK_BASE) {
        m->removal.behavior = CAP_REMOVAL_PROTECTED_BASE;
    }
    m->signature.algorithm = CAP_SIG_ALG_ED25519;
    strncpy(m->signature.key_id, "test-key", sizeof(m->signature.key_id) - 1);
    m->signature.timestamp_epoch = 1750000000ULL;
    m->signature.signature_len = 64;
    memset(m->signature.signature, 0xAB, 64);
    assert(cap_manifest_seal_digest(m) == 0);
}

static cap_version_constraint_t ver_range(uint16_t min_maj, uint16_t min_min,
                                          uint16_t max_maj, uint16_t max_min) {
    cap_version_constraint_t c;
    memset(&c, 0, sizeof(c));
    if (min_maj > 0 || min_min > 0) {
        c.has_min = true;
        app_contract_version_init(&c.min_version, min_maj, min_min, 0);
    }
    if (max_maj > 0 || max_min > 0) {
        c.has_max = true;
        app_contract_version_init(&c.max_version, max_maj, max_min, 0);
    }
    return c;
}

static int find_step_index(const pkg_resolution_plan_t *plan, const char *cap_id) {
    for (size_t i = 0; i < plan->step_count; i++) {
        if (strcmp(plan->steps[i].cap_id, cap_id) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static void test_transitive_and_optional_install(void) {
    printf("[test_pkg_resolver] Running test_transitive_and_optional_install...\n");

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 2, 0);

    pkg_resolver_universe_t *u = (pkg_resolver_universe_t *)calloc(1, sizeof(pkg_resolver_universe_t));
    assert(u != NULL);
    assert(pkg_resolver_universe_init(u, CAP_ARCH_X86_64, &host_os) == 0);

    /* Base OS installed */
    cap_manifest_t base;
    make_manifest(&base, "org.zefite.base.core", 1, 0, 0, CAP_PACK_BASE, 1000, 10000);
    assert(pkg_resolver_add_installed(u, &base, true) == 0);

    /* Candidates: shared service D, runtime lib C, intermediate B, top-level A */
    cap_manifest_t d, c, b, a;
    make_manifest(&d, "org.zefite.svc.auditd", 1, 0, 0, CAP_PACK_OPTIONAL, 200, 1000);
    make_manifest(&c, "org.zefite.lib.pcap", 1, 4, 0, CAP_PACK_OPTIONAL, 300, 1500);
    make_manifest(&b, "org.zefite.tool.netmon", 1, 0, 0, CAP_PACK_OPTIONAL, 400, 2000);
    assert(cap_manifest_add_dependency(&b, "org.zefite.lib.pcap", CAP_DEP_REQUIRED_RUNTIME, NULL) == 0);
    assert(cap_manifest_add_dependency(&b, "org.zefite.svc.auditd", CAP_DEP_SHARED_SERVICE, NULL) == 0);
    assert(cap_manifest_seal_digest(&b) == 0);

    make_manifest(&a, "org.zefite.opt.devtools", 1, 2, 0, CAP_PACK_OPTIONAL, 500, 3000);
    assert(cap_manifest_add_dependency(&a, "org.zefite.base.core", CAP_DEP_REQUIRED_RUNTIME, NULL) == 0);
    assert(cap_manifest_add_dependency(&a, "org.zefite.tool.netmon", CAP_DEP_REQUIRED_RUNTIME, NULL) == 0);
    assert(cap_manifest_add_dependency(&a, "org.zefite.opt.docs", CAP_DEP_OPTIONAL_INTEGRATION, NULL) == 0);
    assert(cap_manifest_seal_digest(&a) == 0);

    assert(pkg_resolver_add_candidate(u, &d) == 0);
    assert(pkg_resolver_add_candidate(u, &c) == 0);
    assert(pkg_resolver_add_candidate(u, &b) == 0);
    assert(pkg_resolver_add_candidate(u, &a) == 0);

    pkg_resolution_plan_t plan;
    assert(pkg_resolver_plan_install(u, "org.zefite.opt.devtools", NULL, &plan) == 0);

    int idx_c = find_step_index(&plan, "org.zefite.lib.pcap");
    int idx_d = find_step_index(&plan, "org.zefite.svc.auditd");
    int idx_b = find_step_index(&plan, "org.zefite.tool.netmon");
    int idx_opt = find_step_index(&plan, "org.zefite.opt.docs");
    int idx_a = find_step_index(&plan, "org.zefite.opt.devtools");

    /* Base already installed -> not emitted; optional missing -> SKIP_OPTIONAL; deps precede dependents */
    assert(find_step_index(&plan, "org.zefite.base.core") == -1);
    assert(idx_c >= 0 && idx_d >= 0 && idx_b > idx_c && idx_b > idx_d && idx_a > idx_b);
    assert(idx_opt >= 0 && plan.steps[idx_opt].action == PKG_ACTION_SKIP_OPTIONAL);
    assert(plan.total_download_bytes == (200 + 300 + 400 + 500));
    assert(plan.total_installed_delta_bytes == (1000 + 1500 + 2000 + 3000));

    free(u);
    printf("[test_pkg_resolver] test_transitive_and_optional_install passed.\n");
}

static void test_cycles_conflicts_and_version_intersection(void) {
    printf("[test_pkg_resolver] Running test_cycles_conflicts_and_version_intersection...\n");

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 5, 0);

    pkg_resolver_universe_t *u = (pkg_resolver_universe_t *)calloc(1, sizeof(pkg_resolver_universe_t));
    assert(u != NULL);
    assert(pkg_resolver_universe_init(u, CAP_ARCH_X86_64, &host_os) == 0);

    /* 1. Indirect dependency cycle: A -> B -> C -> A */
    cap_manifest_t ca, cb, cc;
    make_manifest(&ca, "org.zefite.cyc.a", 1, 0, 0, CAP_PACK_OPTIONAL, 100, 100);
    assert(cap_manifest_add_dependency(&ca, "org.zefite.cyc.b", CAP_DEP_REQUIRED_RUNTIME, NULL) == 0);
    assert(cap_manifest_seal_digest(&ca) == 0);

    make_manifest(&cb, "org.zefite.cyc.b", 1, 0, 0, CAP_PACK_OPTIONAL, 100, 100);
    assert(cap_manifest_add_dependency(&cb, "org.zefite.cyc.c", CAP_DEP_REQUIRED_RUNTIME, NULL) == 0);
    assert(cap_manifest_seal_digest(&cb) == 0);

    make_manifest(&cc, "org.zefite.cyc.c", 1, 0, 0, CAP_PACK_OPTIONAL, 100, 100);
    assert(cap_manifest_add_dependency(&cc, "org.zefite.cyc.a", CAP_DEP_REQUIRED_RUNTIME, NULL) == 0);
    assert(cap_manifest_seal_digest(&cc) == 0);

    assert(pkg_resolver_add_candidate(u, &ca) == 0);
    assert(pkg_resolver_add_candidate(u, &cb) == 0);
    assert(pkg_resolver_add_candidate(u, &cc) == 0);

    pkg_resolution_plan_t plan;
    assert(pkg_resolver_plan_install(u, "org.zefite.cyc.a", NULL, &plan) == -EDEADLK);

    /* 2. Mutual exclusion & conflict detection */
    cap_manifest_t fw_old, fw_new;
    make_manifest(&fw_old, "org.zefite.net.fw_legacy", 1, 0, 0, CAP_PACK_OPTIONAL, 100, 500);
    assert(pkg_resolver_add_installed(u, &fw_old, true) == 0);

    make_manifest(&fw_new, "org.zefite.net.fw_hardened", 1, 0, 0, CAP_PACK_OPTIONAL, 200, 800);
    assert(cap_manifest_add_dependency(&fw_new, "org.zefite.net.fw_legacy",
                                       CAP_DEP_MUTUALLY_EXCLUSIVE, NULL) == 0);
    assert(cap_manifest_seal_digest(&fw_new) == 0);
    assert(pkg_resolver_add_candidate(u, &fw_new) == 0);

    assert(pkg_resolver_plan_install(u, "org.zefite.net.fw_hardened", NULL, &plan) == -EEXIST);
    assert(strcmp(plan.conflict_cap_id, "org.zefite.net.fw_legacy") == 0);

    /* 3. Multi-parent version constraint intersection */
    cap_manifest_t lib_v12, lib_v14, lib_v16, app_top, helper_b;
    make_manifest(&lib_v12, "org.zefite.lib.crypto", 1, 2, 0, CAP_PACK_OPTIONAL, 100, 500);
    make_manifest(&lib_v14, "org.zefite.lib.crypto", 1, 4, 0, CAP_PACK_OPTIONAL, 100, 500);
    make_manifest(&lib_v16, "org.zefite.lib.crypto", 1, 6, 0, CAP_PACK_OPTIONAL, 100, 500);

    cap_version_constraint_t c_wide = ver_range(1, 0, 2, 0);
    cap_version_constraint_t c_narrow = ver_range(1, 2, 1, 5);

    make_manifest(&helper_b, "org.zefite.helper.b", 1, 0, 0, CAP_PACK_OPTIONAL, 100, 500);
    assert(cap_manifest_add_dependency(&helper_b, "org.zefite.lib.crypto",
                                       CAP_DEP_REQUIRED_RUNTIME, &c_narrow) == 0);
    assert(cap_manifest_seal_digest(&helper_b) == 0);

    make_manifest(&app_top, "org.zefite.app.top", 1, 0, 0, CAP_PACK_OPTIONAL, 100, 500);
    assert(cap_manifest_add_dependency(&app_top, "org.zefite.helper.b",
                                       CAP_DEP_REQUIRED_RUNTIME, NULL) == 0);
    assert(cap_manifest_add_dependency(&app_top, "org.zefite.lib.crypto",
                                       CAP_DEP_REQUIRED_RUNTIME, &c_wide) == 0);
    assert(cap_manifest_seal_digest(&app_top) == 0);

    assert(pkg_resolver_add_candidate(u, &lib_v12) == 0);
    assert(pkg_resolver_add_candidate(u, &lib_v14) == 0);
    assert(pkg_resolver_add_candidate(u, &lib_v16) == 0);
    assert(pkg_resolver_add_candidate(u, &helper_b) == 0);
    assert(pkg_resolver_add_candidate(u, &app_top) == 0);

    assert(pkg_resolver_plan_install(u, "org.zefite.app.top", NULL, &plan) == 0);
    int idx_lib = find_step_index(&plan, "org.zefite.lib.crypto");
    assert(idx_lib >= 0);
    assert(plan.steps[idx_lib].version.major == 1 && plan.steps[idx_lib].version.minor == 4);

    /* Unsatisfiable constraint */
    cap_version_constraint_t c_impossible = ver_range(9, 0, 10, 0);
    assert(pkg_resolver_plan_install(u, "org.zefite.lib.crypto", &c_impossible, &plan) == -EPROTONOSUPPORT);

    free(u);
    printf("[test_pkg_resolver] test_cycles_conflicts_and_version_intersection passed.\n");
}

static void test_removal_shared_protection_and_cascade(void) {
    printf("[test_pkg_resolver] Running test_removal_shared_protection_and_cascade...\n");

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 2, 0);

    pkg_resolver_universe_t *u = (pkg_resolver_universe_t *)calloc(1, sizeof(pkg_resolver_universe_t));
    assert(u != NULL);
    assert(pkg_resolver_universe_init(u, CAP_ARCH_X86_64, &host_os) == 0);

    cap_manifest_t base, shared_svc, app1, app2;
    make_manifest(&base, "org.zefite.base.core", 1, 0, 0, CAP_PACK_BASE, 1000, 10000);
    make_manifest(&shared_svc, "org.zefite.svc.policy", 1, 0, 0, CAP_PACK_OPTIONAL, 200, 1000);

    make_manifest(&app1, "org.zefite.app.one", 1, 0, 0, CAP_PACK_OPTIONAL, 300, 2000);
    assert(cap_manifest_add_dependency(&app1, "org.zefite.svc.policy", CAP_DEP_SHARED_SERVICE, NULL) == 0);
    assert(cap_manifest_seal_digest(&app1) == 0);

    make_manifest(&app2, "org.zefite.app.two", 1, 0, 0, CAP_PACK_OPTIONAL, 400, 2500);
    assert(cap_manifest_add_dependency(&app2, "org.zefite.svc.policy", CAP_DEP_SHARED_SERVICE, NULL) == 0);
    assert(cap_manifest_seal_digest(&app2) == 0);

    assert(pkg_resolver_add_installed(u, &base, true) == 0);
    assert(pkg_resolver_add_installed(u, &shared_svc, false) == 0); /* Auto-installed shared service */
    assert(pkg_resolver_add_installed(u, &app1, true) == 0);
    assert(pkg_resolver_add_installed(u, &app2, true) == 0);

    assert(pkg_resolver_count_dependents(u, "org.zefite.svc.policy") == 2);

    pkg_resolution_plan_t plan;

    /* Base OS removal rejected */
    assert(pkg_resolver_plan_remove(u, "org.zefite.base.core", false, true, &plan) == -EPERM);

    /* Direct removal of shared service blocked while app1/app2 depend on it */
    assert(pkg_resolver_plan_remove(u, "org.zefite.svc.policy", false, true, &plan) == -EBUSY);

    /* Removing app1 retains shared service because app2 still needs it */
    assert(pkg_resolver_plan_remove(u, "org.zefite.app.one", false, true, &plan) == 0);
    int idx_app1 = find_step_index(&plan, "org.zefite.app.one");
    int idx_svc = find_step_index(&plan, "org.zefite.svc.policy");
    assert(idx_app1 >= 0 && plan.steps[idx_app1].action == PKG_ACTION_REMOVE);
    assert(idx_svc >= 0 && plan.steps[idx_svc].action == PKG_ACTION_KEEP_SHARED);
    assert(plan.steps[idx_svc].dependents_after == 1);
    assert(plan.total_installed_delta_bytes == -2000);

    /* Simulate app1 removed; now removing app2 prunes unused auto-installed shared service */
    u->installed[2].active = false;
    assert(pkg_resolver_plan_remove(u, "org.zefite.app.two", false, true, &plan) == 0);
    int idx_app2 = find_step_index(&plan, "org.zefite.app.two");
    idx_svc = find_step_index(&plan, "org.zefite.svc.policy");
    assert(idx_app2 >= 0 && plan.steps[idx_app2].action == PKG_ACTION_REMOVE);
    assert(idx_svc > idx_app2 && plan.steps[idx_svc].action == PKG_ACTION_REMOVE);
    assert(plan.total_installed_delta_bytes == -(2500 + 1000));

    /* Cascade removal of shared service removes both app2 (first) and shared service (second) */
    assert(pkg_resolver_plan_remove(u, "org.zefite.svc.policy", true, true, &plan) == 0);
    idx_app2 = find_step_index(&plan, "org.zefite.app.two");
    idx_svc = find_step_index(&plan, "org.zefite.svc.policy");
    assert(idx_app2 >= 0 && idx_svc > idx_app2);

    free(u);
    printf("[test_pkg_resolver] test_removal_shared_protection_and_cascade passed.\n");
}

int main(void) {
    printf("[test_pkg_resolver] Starting Phase A05 Dependency Resolver Unit Tests...\n");

    test_transitive_and_optional_install();
    test_cycles_conflicts_and_version_intersection();
    test_removal_shared_protection_and_cascade();

    printf("[test_pkg_resolver] ALL 3 PHASE A05 DEPENDENCY RESOLVER SUITES PASSED.\n");
    return 0;
}
