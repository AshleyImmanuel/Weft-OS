#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/apps/cap_manifest.h"

static void fill_test_sha256(uint8_t out[SHA256_DIGEST_SIZE], const char *seed) {
    sha256_hash(seed, strlen(seed), out);
}

static void fill_test_signature(cap_manifest_t *m, const char *key_id) {
    m->signature.algorithm = CAP_SIG_ALG_ED25519;
    strncpy(m->signature.key_id, key_id, sizeof(m->signature.key_id) - 1);
    m->signature.timestamp_epoch = 1792400000ULL;
    m->signature.signature_len = 64;
    for (uint16_t i = 0; i < m->signature.signature_len; i++) {
        m->signature.signature[i] = (uint8_t)((i + 1) ^ 0xA5);
    }
    assert(cap_manifest_seal_digest(m) == 0);
}

static void build_valid_optional_manifest(cap_manifest_t *m) {
    assert(cap_manifest_init_defaults(m,
                                      "org.zefite.opt.devtools",
                                      "Developer Tools Capability Pack",
                                      "org.zefite.official") == 0);
    strncpy(m->description,
            "Native compilers, profilers, and isolated debugging workspaces",
            sizeof(m->description) - 1);
    app_contract_version_init(&m->version, 1, 2, 0);
    app_contract_version_init(&m->min_os_version, 1, 0, 0);
    m->pack_class = CAP_PACK_OPTIONAL;
    m->supported_archs = CAP_ARCH_X86_64;
    m->update_channel = CAP_CHANNEL_STABLE;
    m->download_size_bytes = 2048576ULL;
    m->installed_size_bytes = 8388608ULL;
    m->staging_size_bytes = 4194304ULL;

    cap_version_constraint_t base_req;
    memset(&base_req, 0, sizeof(base_req));
    base_req.has_min = true;
    app_contract_version_init(&base_req.min_version, 1, 0, 0);
    base_req.has_max = true;
    app_contract_version_init(&base_req.max_version, 2, 0, 0);

    assert(cap_manifest_add_dependency(m, "org.zefite.base.core",
                                       CAP_DEP_REQUIRED_RUNTIME, &base_req) == 0);
    assert(cap_manifest_add_dependency(m, "org.zefite.net.policy",
                                       CAP_DEP_SHARED_SERVICE, NULL) == 0);
    assert(cap_manifest_add_conflict(m, "org.zefite.legacy.firewall",
                                     NULL, "Conflicts with hardened packet filter") == 0);

    m->permissions.scopes = CAP_PERM_FILESYSTEM | CAP_PERM_NETWORK | CAP_PERM_SERVICE | CAP_PERM_ADMIN;
    m->permissions.cap_rights_mask = CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_EXEC | CAP_RIGHT_INSPECT;
    strncpy(m->permissions.fs_read_paths, "/usr/lib/devtools:/etc/zefite/devtools",
            sizeof(m->permissions.fs_read_paths) - 1);
    strncpy(m->permissions.fs_write_paths, "/var/lib/devtools/workspaces",
            sizeof(m->permissions.fs_write_paths) - 1);
    strncpy(m->permissions.network_policy_note, "Requires local loopback workspace option",
            sizeof(m->permissions.network_policy_note) - 1);
    m->permissions.requires_elevation = true;
    m->permissions.requires_reboot_for_boundary = true;

    assert(cap_manifest_add_service(m, "zefite-ids", "/usr/sbin/zefite-ids",
                                    CAP_SVC_START_MODE_GATED, APP_RESTART_ON_FAILURE, 3, 10) == 0);

    uint8_t bin_hash[SHA256_DIGEST_SIZE];
    uint8_t cfg_hash[SHA256_DIGEST_SIZE];
    fill_test_sha256(bin_hash, "zefite-ids-binary-v1.2.0");
    fill_test_sha256(cfg_hash, "zefite-ids-config-v1.2.0");

    assert(cap_manifest_add_file(m, "/usr/sbin/zefite-ids", CAP_FILE_BINARY,
                                 524288ULL, 0755, bin_hash, false) == 0);
    assert(cap_manifest_add_file(m, "/etc/zefite/sec/ids.conf", CAP_FILE_CONFIG,
                                 4096ULL, 0644, cfg_hash, true) == 0);

    m->removal.behavior = CAP_REMOVAL_KEEP_USER_DATA;
    m->removal.retain_shared_deps = true;
    m->removal.prompt_user_data = true;
    m->removal.require_service_stop = true;
    strncpy(m->removal.user_data_path, "/var/lib/devtools/workspaces",
            sizeof(m->removal.user_data_path) - 1);
    strncpy(m->removal.fallback_mode_id, "org.zefite.mode.gp",
            sizeof(m->removal.fallback_mode_id) - 1);

    m->recovery.rollback_strategy = CAP_ROLLBACK_SNAPSHOT;
    m->recovery.health_check_kind = CAP_HEALTH_SERVICE_PING;
    strncpy(m->recovery.health_target, "zefite-ids", sizeof(m->recovery.health_target) - 1);
    m->recovery.health_timeout_ms = 5000;
    m->recovery.checkpoint_required = true;
    strncpy(m->recovery.recovery_instructions,
            "Run zefite-cap recover org.zefite.opt.devtools",
            sizeof(m->recovery.recovery_instructions) - 1);

    fill_test_signature(m, "zefite-release-key-2026");
}

static void test_valid_manifests_and_host_compat(void) {
    printf("[test_cap_manifest] Running test_valid_manifests_and_host_compat...\n");

    cap_manifest_t devtools;
    build_valid_optional_manifest(&devtools);

    cap_manifest_validation_result_t res;
    int rc = cap_manifest_validate(&devtools, &res);
    assert(rc == 0);
    assert(res.error_code == 0);

    app_contract_version_t host_ver;
    app_contract_version_init(&host_ver, 1, 3, 0);
    assert(cap_manifest_validate_against_host(&devtools, CAP_ARCH_X86_64, &host_ver, &res) == 0);

    /* Host architecture mismatch */
    assert(cap_manifest_validate_against_host(&devtools, CAP_ARCH_ARM64, &host_ver, &res) == -ENOTSUP);

    /* Host OS version too old */
    app_contract_version_init(&devtools.min_os_version, 1, 5, 0);
    assert(cap_manifest_seal_digest(&devtools) == 0);
    assert(cap_manifest_validate_against_host(&devtools, CAP_ARCH_X86_64, &host_ver, &res) == -EPROTONOSUPPORT);

    /* Signed manifests and repository indexes encode the driver class as 4. */
    assert(CAP_PACK_DRIVER_EXT == 4);
    devtools.pack_class = (cap_manifest_pack_class_t)4;
    assert(cap_manifest_seal_digest(&devtools) == 0);
    assert(cap_manifest_validate(&devtools, &res) == 0);
    devtools.pack_class = (cap_manifest_pack_class_t)3;
    assert(cap_manifest_seal_digest(&devtools) == 0);
    assert(cap_manifest_validate(&devtools, &res) == -EINVAL);
    devtools.pack_class = CAP_PACK_OPTIONAL;
    devtools.permissions.scopes |= (1U << 7);
    assert(cap_manifest_seal_digest(&devtools) == 0);
    assert(cap_manifest_validate(&devtools, &res) == -EINVAL);

    /* Base pack with protected removal */
    cap_manifest_t base;
    assert(cap_manifest_init_defaults(&base, "org.zefite.base.core",
                                      "Zefite Core Base", "org.zefite.official") == 0);
    base.pack_class = CAP_PACK_BASE;
    base.installed_size_bytes = 104857600ULL;
    base.removal.behavior = CAP_REMOVAL_PROTECTED_BASE;
    fill_test_signature(&base, "zefite-release-key-2026");
    assert(cap_manifest_validate(&base, &res) == 0);

    printf("[test_cap_manifest] test_valid_manifests_and_host_compat passed.\n");
}

static void test_version_constraints(void) {
    printf("[test_cap_manifest] Running test_version_constraints...\n");

    cap_version_constraint_t vc;
    memset(&vc, 0, sizeof(vc));
    vc.has_min = true;
    vc.has_max = true;
    app_contract_version_init(&vc.min_version, 1, 2, 0);
    app_contract_version_init(&vc.max_version, 2, 0, 0);

    app_contract_version_t v;
    app_contract_version_init(&v, 1, 1, 9);
    assert(cap_manifest_check_version_constraint(&vc, &v) == false);

    app_contract_version_init(&v, 1, 2, 0);
    assert(cap_manifest_check_version_constraint(&vc, &v) == true);

    app_contract_version_init(&v, 1, 9, 5);
    assert(cap_manifest_check_version_constraint(&vc, &v) == true);

    app_contract_version_init(&v, 2, 0, 0);
    assert(cap_manifest_check_version_constraint(&vc, &v) == false);

    printf("[test_cap_manifest] test_version_constraints passed.\n");
}

static void test_malformed_identity_and_header(void) {
    printf("[test_cap_manifest] Running test_malformed_identity_and_header...\n");

    cap_manifest_t m;
    cap_manifest_validation_result_t res;
    assert(cap_manifest_validate(NULL, &res) == -EINVAL);

    build_valid_optional_manifest(&m);
    m.magic = 0xDEADBEEFU;
    assert(cap_manifest_validate(&m, &res) == -EBADMSG);

    build_valid_optional_manifest(&m);
    m.schema_version = 99;
    assert(cap_manifest_validate(&m, &res) == -EPROTONOSUPPORT);

    /* Invalid cap_id cases: no dot, consecutive dots, illegal char */
    build_valid_optional_manifest(&m);
    strncpy(m.cap_id, "devtools", sizeof(m.cap_id));
    assert(cap_manifest_validate(&m, &res) == -EINVAL);

    build_valid_optional_manifest(&m);
    strncpy(m.cap_id, "org..devtools", sizeof(m.cap_id));
    assert(cap_manifest_validate(&m, &res) == -EINVAL);

    build_valid_optional_manifest(&m);
    strncpy(m.cap_id, "org.zefite/evil", sizeof(m.cap_id));
    assert(cap_manifest_validate(&m, &res) == -EINVAL);

    /* Zero installed size */
    build_valid_optional_manifest(&m);
    m.installed_size_bytes = 0;
    assert(cap_manifest_validate(&m, &res) == -EINVAL);

    /* Empty arch mask */
    build_valid_optional_manifest(&m);
    m.supported_archs = CAP_ARCH_NONE;
    assert(cap_manifest_validate(&m, &res) == -EINVAL);

    printf("[test_cap_manifest] test_malformed_identity_and_header passed.\n");
}

static void test_malformed_dependencies_and_conflicts(void) {
    printf("[test_cap_manifest] Running test_malformed_dependencies_and_conflicts...\n");

    cap_manifest_t m;
    cap_manifest_validation_result_t res;

    /* Self dependency */
    build_valid_optional_manifest(&m);
    assert(cap_manifest_add_dependency(&m, "org.zefite.opt.devtools",
                                       CAP_DEP_REQUIRED_RUNTIME, NULL) == 0);
    assert(cap_manifest_validate(&m, &res) == -EINVAL);

    /* Duplicate dependency */
    build_valid_optional_manifest(&m);
    assert(cap_manifest_add_dependency(&m, "org.zefite.base.core",
                                       CAP_DEP_OPTIONAL_INTEGRATION, NULL) == 0);
    assert(cap_manifest_validate(&m, &res) == -EEXIST);

    /* Invalid version range min >= max */
    build_valid_optional_manifest(&m);
    m.dependencies[0].constraint.has_min = true;
    m.dependencies[0].constraint.has_max = true;
    app_contract_version_init(&m.dependencies[0].constraint.min_version, 2, 0, 0);
    app_contract_version_init(&m.dependencies[0].constraint.max_version, 1, 0, 0);
    assert(cap_manifest_validate(&m, &res) == -EINVAL);

    /* Contradiction: target in both required dependency and conflict */
    build_valid_optional_manifest(&m);
    assert(cap_manifest_add_conflict(&m, "org.zefite.base.core",
                                     NULL, "Contradictory entry") == 0);
    assert(cap_manifest_validate(&m, &res) == -EINVAL);

    /* Self conflict */
    build_valid_optional_manifest(&m);
    assert(cap_manifest_add_conflict(&m, "org.zefite.opt.devtools",
                                     NULL, "Cannot conflict with self") == 0);
    assert(cap_manifest_validate(&m, &res) == -EINVAL);

    /* Dependency array overflow */
    build_valid_optional_manifest(&m);
    m.dep_count = CAP_MANIFEST_MAX_DEPS + 1;
    assert(cap_manifest_validate(&m, &res) == -EOVERFLOW);

    printf("[test_cap_manifest] test_malformed_dependencies_and_conflicts passed.\n");
}

static void test_malformed_permissions_services_and_files(void) {
    printf("[test_cap_manifest] Running test_malformed_permissions_services_and_files...\n");

    cap_manifest_t m;
    cap_manifest_validation_result_t res;

    /* Admin permission without elevation flag */
    build_valid_optional_manifest(&m);
    m.permissions.requires_elevation = false;
    assert(cap_manifest_validate(&m, &res) == -EPERM);

    /* Unknown permission scope bits */
    build_valid_optional_manifest(&m);
    m.permissions.scopes |= 0x80000000U;
    assert(cap_manifest_validate(&m, &res) == -EINVAL);

    /* Path traversal in fs_write_paths */
    build_valid_optional_manifest(&m);
    strncpy(m.permissions.fs_write_paths, "/var/lib/../../etc", sizeof(m.permissions.fs_write_paths));
    assert(cap_manifest_validate(&m, &res) == -EINVAL);

    /* Service binary path traversal */
    build_valid_optional_manifest(&m);
    strncpy(m.services[0].binary_path, "/usr/sbin/../bin/evil", sizeof(m.services[0].binary_path));
    assert(cap_manifest_validate(&m, &res) == -EINVAL);

    /* Duplicate service name */
    build_valid_optional_manifest(&m);
    assert(cap_manifest_add_service(&m, "zefite-ids", "/usr/sbin/other",
                                    CAP_SVC_START_MANUAL, APP_RESTART_NEVER, 0, 20) == 0);
    assert(cap_manifest_validate(&m, &res) == -EEXIST);

    /* Owned file traversal and relative path */
    build_valid_optional_manifest(&m);
    strncpy(m.files[0].path, "usr/sbin/relative", sizeof(m.files[0].path));
    assert(cap_manifest_validate(&m, &res) == -EINVAL);

    build_valid_optional_manifest(&m);
    strncpy(m.files[0].path, "/usr/sbin/../etc/shadow", sizeof(m.files[0].path));
    assert(cap_manifest_validate(&m, &res) == -EINVAL);

    /* Binary file missing SHA-256 */
    build_valid_optional_manifest(&m);
    memset(m.files[0].sha256, 0, SHA256_DIGEST_SIZE);
    assert(cap_manifest_validate(&m, &res) == -EBADMSG);

    /* Duplicate owned file path */
    build_valid_optional_manifest(&m);
    uint8_t dummy_hash[SHA256_DIGEST_SIZE];
    fill_test_sha256(dummy_hash, "dup");
    assert(cap_manifest_add_file(&m, "/usr/sbin/zefite-ids", CAP_FILE_BINARY,
                                 100, 0755, dummy_hash, false) == 0);
    assert(cap_manifest_validate(&m, &res) == -EEXIST);

    /* Filesystem paths declared without CAP_PERM_FILESYSTEM */
    build_valid_optional_manifest(&m);
    m.permissions.scopes = CAP_PERM_NETWORK;
    assert(cap_manifest_validate(&m, &res) == -EINVAL);

    /* Rights declared without any permission scope */
    build_valid_optional_manifest(&m);
    m.permissions.scopes = CAP_PERM_NONE;
    m.permissions.fs_read_paths[0] = '\0';
    m.permissions.fs_write_paths[0] = '\0';
    m.permissions.cap_rights_mask = CAP_RIGHT_READ;
    assert(cap_manifest_validate(&m, &res) == -EINVAL);

    /* Invalid punctuation-only service name */
    build_valid_optional_manifest(&m);
    strncpy(m.services[0].service_name, "...", sizeof(m.services[0].service_name));
    assert(cap_manifest_validate(&m, &res) == -EINVAL);

    /* Zero-size binary file and owned-file total exceeding installed_size_bytes */
    build_valid_optional_manifest(&m);
    m.files[0].size_bytes = 0;
    assert(cap_manifest_validate(&m, &res) == -EINVAL);

    build_valid_optional_manifest(&m);
    m.files[0].size_bytes = m.installed_size_bytes + 4096ULL;
    assert(cap_manifest_validate(&m, &res) == -EINVAL);

    printf("[test_cap_manifest] test_malformed_permissions_services_and_files passed.\n");
}

static void test_malformed_removal_recovery_and_signature(void) {
    printf("[test_cap_manifest] Running test_malformed_removal_recovery_and_signature...\n");

    cap_manifest_t m;
    cap_manifest_validation_result_t res;

    /* Base pack without protected removal */
    build_valid_optional_manifest(&m);
    m.pack_class = CAP_PACK_BASE;
    m.removal.behavior = CAP_REMOVAL_STANDARD;
    assert(cap_manifest_validate(&m, &res) == -EPERM);

    /* Missing recovery instructions */
    build_valid_optional_manifest(&m);
    m.recovery.recovery_instructions[0] = '\0';
    assert(cap_manifest_validate(&m, &res) == -EINVAL);

    /* Health check with zero timeout */
    build_valid_optional_manifest(&m);
    m.recovery.health_timeout_ms = 0;
    assert(cap_manifest_validate(&m, &res) == -EINVAL);

    /* Unsigned manifest */
    build_valid_optional_manifest(&m);
    m.signature.algorithm = CAP_SIG_ALG_NONE;
    assert(cap_manifest_validate(&m, &res) == -EPERM);

    /* All-zero signature bytes */
    build_valid_optional_manifest(&m);
    memset(m.signature.signature, 0, sizeof(m.signature.signature));
    assert(cap_manifest_validate(&m, &res) == -EPERM);

    /* Tampered field after sealing causes digest mismatch */
    build_valid_optional_manifest(&m);
    m.download_size_bytes += 1;
    assert(cap_manifest_validate(&m, &res) == -EBADMSG);

    printf("[test_cap_manifest] test_malformed_removal_recovery_and_signature passed.\n");
}

static void test_kv_parser_valid_and_malformed(void) {
    printf("[test_cap_manifest] Running test_kv_parser_valid_and_malformed...\n");

    /* Build canonical digest for a manifest we will serialize as key=value text */
    cap_manifest_t expected;
    assert(cap_manifest_init_defaults(&expected,
                                      "org.zefite.media.suite",
                                      "Media Suite",
                                      "org.zefite.official") == 0);
    strncpy(expected.description, "Optional sandboxed media suite",
            sizeof(expected.description) - 1);
    app_contract_version_init(&expected.version, 1, 1, 0);
    app_contract_version_init(&expected.min_os_version, 1, 0, 0);
    expected.pack_class = CAP_PACK_OPTIONAL;
    expected.supported_archs = CAP_ARCH_X86_64 | CAP_ARCH_ARM64;
    expected.update_channel = CAP_CHANNEL_BETA;
    expected.download_size_bytes = 512000;
    expected.installed_size_bytes = 1024000;
    expected.staging_size_bytes = 512000;
    expected.permissions.scopes = CAP_PERM_IPC | CAP_PERM_DISPLAY;
    expected.permissions.cap_rights_mask = CAP_RIGHT_READ | CAP_RIGHT_WRITE;

    cap_version_constraint_t vc;
    memset(&vc, 0, sizeof(vc));
    vc.has_min = true;
    app_contract_version_init(&vc.min_version, 1, 0, 0);
    assert(cap_manifest_add_dependency(&expected, "org.zefite.base.core",
                                       CAP_DEP_REQUIRED_RUNTIME, &vc) == 0);

    uint8_t fhash[SHA256_DIGEST_SIZE];
    fill_test_sha256(fhash, "media-suite-bin");
    char fhash_hex[SHA256_HEX_STRING_SIZE];
    sha256_to_hex(fhash, fhash_hex);

    assert(cap_manifest_add_service(&expected, "zefite-mediasvc", "/usr/bin/zefite-mediasvc",
                                    CAP_SVC_START_ON_DEMAND, APP_RESTART_ON_FAILURE, 5, 5) == 0);
    assert(cap_manifest_add_file(&expected, "/usr/bin/zefite-mediasvc", CAP_FILE_BINARY,
                                 262144, 0755, fhash, false) == 0);

    expected.removal.behavior = CAP_REMOVAL_STANDARD;
    expected.removal.retain_shared_deps = true;
    expected.removal.prompt_user_data = false;
    expected.removal.require_service_stop = true;

    expected.recovery.rollback_strategy = CAP_ROLLBACK_DISABLE_FEATURE;
    expected.recovery.health_check_kind = CAP_HEALTH_IPC_ENDPOINT;
    strncpy(expected.recovery.health_target, "org.zefite.media.suite.ctl",
            sizeof(expected.recovery.health_target) - 1);
    expected.recovery.health_timeout_ms = 2500;
    expected.recovery.checkpoint_required = true;
    strncpy(expected.recovery.recovery_instructions, "Disable media suite pack",
            sizeof(expected.recovery.recovery_instructions) - 1);

    expected.signature.algorithm = CAP_SIG_ALG_ED25519;
    strncpy(expected.signature.key_id, "media-key-01", sizeof(expected.signature.key_id) - 1);
    expected.signature.timestamp_epoch = 1792400123ULL;
    expected.signature.signature_len = 8;
    for (int i = 0; i < 8; i++) expected.signature.signature[i] = (uint8_t)(0x11 * (i + 1));
    assert(cap_manifest_seal_digest(&expected) == 0);

    char digest_hex[SHA256_HEX_STRING_SIZE];
    sha256_to_hex(expected.signature.manifest_sha256, digest_hex);

    char kv_buf[4096];
    int written = snprintf(kv_buf, sizeof(kv_buf),
        "# Zefite Capability Manifest\n"
        "cap_id=org.zefite.media.suite\n"
        "display_name=Media Suite\n"
        "description=Optional sandboxed media suite\n"
        "version=1.1.0\n"
        "min_os_version=1.0.0\n"
        "pack_class=optional\n"
        "archs=x86_64,arm64\n"
        "channel=beta\n"
        "download_size=512000\n"
        "installed_size=1024000\n"
        "staging_size=512000\n"
        "perm_scopes=ipc,display\n"
        "perm_rights=0x03\n"
        "dep=required|org.zefite.base.core|>=1.0.0\n"
        "service=zefite-mediasvc|/usr/bin/zefite-mediasvc|on_demand|on_failure|5|5\n"
        "file=/usr/bin/zefite-mediasvc|binary|262144|0755|%s|0\n"
        "removal=standard|1|0|1||\n"
        "recovery=disable_feature|ipc_endpoint|org.zefite.media.suite.ctl|2500|1|Disable media suite pack\n"
        "sig=ed25519|org.zefite.official|media-key-01|1792400123|1122334455667788\n"
        "digest=%s\n",
        fhash_hex, digest_hex);
    assert(written > 0 && (size_t)written < sizeof(kv_buf));

    cap_manifest_t parsed;
    cap_manifest_validation_result_t res;
    int rc = cap_manifest_parse_kv(&parsed, kv_buf, (size_t)written, &res);
    assert(rc == 0);
    assert(strcmp(parsed.cap_id, "org.zefite.media.suite") == 0);
    assert(parsed.dep_count == 1);
    assert(parsed.service_count == 1);
    assert(parsed.file_count == 1);

    /* Malformed parser inputs */
    const char *retired_class = "pack_class=ai\n";
    assert(cap_manifest_parse_kv(&parsed, retired_class, strlen(retired_class), &res) == -EINVAL);

    const char *bad_unknown_key = "cap_id=org.zefite.x\nrogue_field=123\n";
    assert(cap_manifest_parse_kv(&parsed, bad_unknown_key, strlen(bad_unknown_key), &res) == -EINVAL);

    const char *bad_missing_digest =
        "cap_id=org.zefite.x\n"
        "display_name=X\n"
        "description=X\n"
        "version=1.0.0\n"
        "min_os_version=1.0.0\n"
        "archs=x86_64\n"
        "installed_size=1024\n";
    assert(cap_manifest_parse_kv(&parsed, bad_missing_digest, strlen(bad_missing_digest), &res) == -EBADMSG);

    const char *bad_no_eq = "just_garbage_line\n";
    assert(cap_manifest_parse_kv(&parsed, bad_no_eq, strlen(bad_no_eq), &res) == -EINVAL);

    /* Embedded NUL injection */
    char nul_buf[] = "cap_id=org.zefite.x\0extra";
    assert(cap_manifest_parse_kv(&parsed, nul_buf, sizeof(nul_buf) - 1, &res) == -EILSEQ);

    /* Duplicate singleton key smuggling */
    const char *dup_cap =
        "cap_id=org.zefite.legit\n"
        "cap_id=org.zefite.evil\n";
    assert(cap_manifest_parse_kv(&parsed, dup_cap, strlen(dup_cap), &res) == -EEXIST);

    printf("[test_cap_manifest] test_kv_parser_valid_and_malformed passed.\n");
}

int main(void) {
    printf("[test_cap_manifest] Starting Phase A02 Capability Manifest Unit Tests...\n");

    test_valid_manifests_and_host_compat();
    test_version_constraints();
    test_malformed_identity_and_header();
    test_malformed_dependencies_and_conflicts();
    test_malformed_permissions_services_and_files();
    test_malformed_removal_recovery_and_signature();
    test_kv_parser_valid_and_malformed();

    printf("[test_cap_manifest] ALL 7 PHASE A02 CAPABILITY MANIFEST TESTS PASSED.\n");
    return 0;
}
