#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/apps/pkg_repo.h"

typedef struct mock_repo_server {
    bool has_meta;
    bool has_index;
    bool corrupt_blob;
    bool truncate_blob;
    pkg_repo_metadata_t meta;
    char index_text[PKG_REPO_INDEX_MAX_TEXT_BYTES + 1];
    size_t index_len;
    const char *blob_rel_path;
    const uint8_t *blob_data;
    size_t blob_len;
    int fetch_blob_calls;
} mock_repo_server_t;

static int mock_fetch_meta(void *ctx, const char *repo_url, pkg_repo_metadata_t *out_meta) {
    (void)repo_url;
    mock_repo_server_t *srv = (mock_repo_server_t *)ctx;
    if (!srv || !srv->has_meta) {
        return -ENOENT;
    }
    *out_meta = srv->meta;
    return 0;
}

static int mock_fetch_index(void *ctx, const char *repo_url, char *out_buf, size_t buf_cap, size_t *out_len) {
    (void)repo_url;
    mock_repo_server_t *srv = (mock_repo_server_t *)ctx;
    if (!srv || !srv->has_index) {
        return -ENOENT;
    }
    if (srv->index_len > buf_cap) {
        return -ENOSPC;
    }
    memcpy(out_buf, srv->index_text, srv->index_len);
    out_buf[srv->index_len] = '\0';
    *out_len = srv->index_len;
    return 0;
}

static int mock_fetch_blob(void *ctx,
                           const char *repo_url,
                           const char *rel_path,
                           uint8_t *out_buf,
                           size_t buf_cap,
                           size_t *out_len) {
    (void)repo_url;
    mock_repo_server_t *srv = (mock_repo_server_t *)ctx;
    if (!srv || !srv->blob_data || !srv->blob_rel_path || strcmp(rel_path, srv->blob_rel_path) != 0) {
        return -ENOENT;
    }
    srv->fetch_blob_calls++;
    size_t len = srv->truncate_blob ? (srv->blob_len - 1) : srv->blob_len;
    if (len > buf_cap) {
        return -ENOSPC;
    }
    memcpy(out_buf, srv->blob_data, len);
    if (srv->corrupt_blob && len > 0) {
        out_buf[0] ^= 0xFF;
    }
    *out_len = len;
    return 0;
}

static void init_test_keys(pkg_trust_store_t *store,
                           uint8_t seed[ED25519_SEED_SIZE],
                           uint8_t pk[ED25519_PUBLIC_KEY_SIZE]) {
    for (size_t i = 0; i < ED25519_SEED_SIZE; i++) {
        seed[i] = (uint8_t)(0x21 + i);
    }
    ed25519_public_key(seed, pk);
    assert(pkg_trust_store_init(store) == 0);
    assert(pkg_trust_store_add_key(store, "org.zefite.official", "repo-key-2026",
                                   PKG_KEY_ROLE_REPO_META, pk, 1700000000ULL, 1800000000ULL) == 0);
}

static void build_sample_repo(mock_repo_server_t *srv,
                              const uint8_t seed[ED25519_SEED_SIZE],
                              const uint8_t pk[ED25519_PUBLIC_KEY_SIZE],
                              uint64_t serial,
                              uint64_t issued,
                              uint64_t expires,
                              const uint8_t *payload,
                              size_t payload_len) {
    memset(srv, 0, sizeof(*srv));
    srv->has_meta = true;
    srv->has_index = true;
    srv->blob_rel_path = "packages/org.zefite.opt.devtools-1.2.0-x86_64.zpk";
    srv->blob_data = payload;
    srv->blob_len = payload_len;

    pkg_repo_index_t idx;
    assert(pkg_repo_index_init(&idx, "org.zefite.repo.stable", CAP_CHANNEL_STABLE,
                               serial, issued, expires) == 0);

    pkg_repo_entry_t e1;
    memset(&e1, 0, sizeof(e1));
    strncpy(e1.cap_id, "org.zefite.opt.devtools", sizeof(e1.cap_id) - 1);
    strncpy(e1.display_name, "Developer Tools Pack", sizeof(e1.display_name) - 1);
    strncpy(e1.publisher_id, "org.zefite.official", sizeof(e1.publisher_id) - 1);
    app_contract_version_init(&e1.version, 1, 2, 0);
    app_contract_version_init(&e1.min_os_version, 1, 0, 0);
    e1.pack_class = CAP_PACK_OPTIONAL;
    e1.supported_archs = CAP_ARCH_X86_64;
    e1.download_size_bytes = payload_len;
    e1.installed_size_bytes = 8388608ULL;
    e1.staging_size_bytes = 4194304ULL;
    strncpy(e1.archive_rel_path, srv->blob_rel_path, sizeof(e1.archive_rel_path) - 1);
    sha256_hash(payload, payload_len, e1.archive_sha256);
    sha256_hash("devtools-manifest-v1.2.0", 24, e1.manifest_sha256);
    assert(pkg_repo_index_add_entry(&idx, &e1) == 0);

    pkg_repo_entry_t e2 = e1;
    app_contract_version_init(&e2.version, 1, 0, 0);
    strncpy(e2.archive_rel_path, "packages/org.zefite.opt.devtools-1.0.0-x86_64.zpk",
            sizeof(e2.archive_rel_path) - 1);
    assert(pkg_repo_index_add_entry(&idx, &e2) == 0);

    assert(pkg_repo_index_serialize(&idx, srv->index_text, sizeof(srv->index_text), &srv->index_len) == 0);

    assert(pkg_repo_meta_init(&srv->meta, "org.zefite.repo.stable", "https://pkg.zefite.org/stable",
                              "org.zefite.official", CAP_CHANNEL_STABLE, serial, issued, expires) == 0);
    assert(pkg_repo_index_bind_metadata(&idx, &srv->meta) == 0);
    assert(pkg_repo_meta_sign(&srv->meta, seed, pk, "repo-key-2026") == 0);
}

static void test_index_roundtrip_and_lookup(void) {
    printf("[test_pkg_repo] Running test_index_roundtrip_and_lookup...\n");

    pkg_trust_store_t store;
    uint8_t seed[ED25519_SEED_SIZE], pk[ED25519_PUBLIC_KEY_SIZE];
    init_test_keys(&store, seed, pk);

    const uint8_t payload[] = "ZEFITE_PACKAGE_ARCHIVE_BYTES_V120";
    mock_repo_server_t srv;
    build_sample_repo(&srv, seed, pk, 5, 1750000000ULL, 1755000000ULL, payload, sizeof(payload));

    pkg_repo_index_t parsed;
    cap_manifest_validation_result_t diag;
    assert(pkg_repo_index_parse(&parsed, srv.index_text, srv.index_len, &diag) == 0);
    assert(pkg_repo_index_validate(&parsed, &srv.meta, &diag) == 0);
    assert(parsed.entry_count == 2);

    /* Lookup selects highest compatible version (1.2.0 over 1.0.0) */
    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 1, 0);
    const pkg_repo_entry_t *best = NULL;
    assert(pkg_repo_index_find_best(&parsed, "org.zefite.opt.devtools", NULL,
                                    CAP_ARCH_X86_64, &host_os, &best) == 0);
    assert(best->version.major == 1 && best->version.minor == 2 && best->version.patch == 0);

    /* Version constraint restricting < 1.2.0 selects 1.0.0 */
    cap_version_constraint_t vc;
    memset(&vc, 0, sizeof(vc));
    vc.has_max = true;
    app_contract_version_init(&vc.max_version, 1, 2, 0);
    assert(pkg_repo_index_find_best(&parsed, "org.zefite.opt.devtools", &vc,
                                    CAP_ARCH_X86_64, &host_os, &best) == 0);
    assert(best->version.major == 1 && best->version.minor == 0);

    /* Unsupported architecture returns -ENOTSUP */
    assert(pkg_repo_index_find_best(&parsed, "org.zefite.opt.devtools", NULL,
                                    CAP_ARCH_ARM64, &host_os, &best) == -ENOTSUP);

    /* Missing capability returns -ENOENT */
    assert(pkg_repo_index_find_best(&parsed, "org.zefite.missing", NULL,
                                    CAP_ARCH_X86_64, &host_os, &best) == -ENOENT);

    printf("[test_pkg_repo] test_index_roundtrip_and_lookup passed.\n");
}

static void test_corrupt_and_malformed_index(void) {
    printf("[test_pkg_repo] Running test_corrupt_and_malformed_index...\n");

    pkg_trust_store_t store;
    uint8_t seed[ED25519_SEED_SIZE], pk[ED25519_PUBLIC_KEY_SIZE];
    init_test_keys(&store, seed, pk);

    const uint8_t payload[] = "ZEFITE_PACKAGE_ARCHIVE_BYTES_V120";
    mock_repo_server_t srv;
    build_sample_repo(&srv, seed, pk, 5, 1750000000ULL, 1755000000ULL, payload, sizeof(payload));

    pkg_repo_index_t parsed;
    cap_manifest_validation_result_t diag;

    /* Empty / missing text */
    assert(pkg_repo_index_parse(&parsed, "", 0, &diag) == -EINVAL);

    /* Bad header magic */
    const char *bad_magic = "BADX|1|org.zefite.repo|stable|1|100|200|0\n";
    assert(pkg_repo_index_parse(&parsed, bad_magic, strlen(bad_magic), &diag) == -EBADMSG);

    /* Truncated entry count */
    const char *truncated = "ZRIX|1|org.zefite.repo|stable|1|100|200|1\n";
    assert(pkg_repo_index_parse(&parsed, truncated, strlen(truncated), &diag) == -EBADMSG);

    /* Embedded NUL */
    char nul_idx[] = "ZRIX|1|org.zefite.repo|stable|1|100|200|0\0extra";
    assert(pkg_repo_index_parse(&parsed, nul_idx, sizeof(nul_idx) - 1, &diag) == -EILSEQ);

    pkg_repo_index_t bad_idx;
    assert(pkg_repo_index_parse(&bad_idx, srv.index_text, srv.index_len, &diag) == 0);
    bad_idx.entries[0].pack_class = (cap_manifest_pack_class_t)4;
    assert(pkg_repo_index_validate(&bad_idx, NULL, &diag) == 0);
    bad_idx.entries[0].pack_class = (cap_manifest_pack_class_t)3;
    assert(pkg_repo_index_validate(&bad_idx, NULL, &diag) == -EINVAL);

    /* Path traversal in archive_rel_path */
    assert(pkg_repo_index_parse(&bad_idx, srv.index_text, srv.index_len, &diag) == 0);
    strncpy(bad_idx.entries[0].archive_rel_path, "packages/../../etc/passwd",
            sizeof(bad_idx.entries[0].archive_rel_path));
    assert(pkg_repo_index_validate(&bad_idx, NULL, &diag) == -EINVAL);

    /* Duplicate (cap_id, version, arch) entry rejected */
    assert(pkg_repo_index_parse(&bad_idx, srv.index_text, srv.index_len, &diag) == 0);
    bad_idx.entries[1].version = bad_idx.entries[0].version;
    assert(pkg_repo_index_validate(&bad_idx, NULL, &diag) == -EEXIST);

    /* Tampered entry fails signed metadata index_sha256 binding */
    assert(pkg_repo_index_parse(&bad_idx, srv.index_text, srv.index_len, &diag) == 0);
    bad_idx.entries[0].archive_sha256[0] ^= 0x11;
    assert(pkg_repo_index_validate(&bad_idx, &srv.meta, &diag) == -EILSEQ);

    printf("[test_pkg_repo] test_corrupt_and_malformed_index passed.\n");
}

static void test_missing_stale_and_atomic_refresh(void) {
    printf("[test_pkg_repo] Running test_missing_stale_and_atomic_refresh...\n");

    pkg_trust_store_t store;
    uint8_t seed[ED25519_SEED_SIZE], pk[ED25519_PUBLIC_KEY_SIZE];
    init_test_keys(&store, seed, pk);

    pkg_repo_cache_t *cache = (pkg_repo_cache_t *)calloc(1, sizeof(pkg_repo_cache_t));
    assert(cache != NULL);
    assert(pkg_repo_cache_init(cache, "https://pkg.zefite.org/stable", 3600) == 0);

    cap_manifest_validation_result_t diag;

    /* Missing index before any refresh */
    assert(pkg_repo_cache_check_index_freshness(cache, 1750000100ULL, &diag) == -ENOENT);

    /* Refresh with missing index on server returns -ENOENT */
    mock_repo_server_t srv;
    memset(&srv, 0, sizeof(srv));
    pkg_repo_transport_t transport = { &srv, mock_fetch_meta, mock_fetch_index, mock_fetch_blob };
    assert(pkg_repo_cache_refresh(cache, &store, &transport, 1750000100ULL, true, &diag) == -ENOENT);

    /* Valid refresh populates cache */
    const uint8_t payload[] = "ZEFITE_PACKAGE_ARCHIVE_BYTES_V120";
    build_sample_repo(&srv, seed, pk, 10, 1750000000ULL, 1755000000ULL, payload, sizeof(payload));
    assert(pkg_repo_cache_refresh(cache, &store, &transport, 1750000100ULL, true, &diag) == 0);
    assert(cache->has_valid_index == true);
    assert(cache->meta.serial == 10);

    /* Stale via TTL (> 3600s) and via expires_epoch */
    assert(pkg_repo_cache_check_index_freshness(cache, 1750001000ULL, &diag) == 0);
    assert(pkg_repo_cache_check_index_freshness(cache, 1750004000ULL, &diag) == -ETIMEDOUT);
    assert(pkg_repo_cache_check_index_freshness(cache, 1756000000ULL, &diag) == -ETIMEDOUT);

    /* Corrupt index refresh fails and preserves previous valid cached serial=10 */
    mock_repo_server_t bad_srv = srv;
    bad_srv.index_text[0] = 'X';
    transport.ctx = &bad_srv;
    assert(pkg_repo_cache_refresh(cache, &store, &transport, 1750000200ULL, true, &diag) == -EBADMSG);
    assert(cache->has_valid_index == true);
    assert(cache->meta.serial == 10);

    /* Rolled-back serial=9 refresh fails and preserves serial=10 */
    build_sample_repo(&bad_srv, seed, pk, 9, 1750000000ULL, 1755000000ULL, payload, sizeof(payload));
    assert(pkg_repo_cache_refresh(cache, &store, &transport, 1750000200ULL, true, &diag) == -EPERM);
    assert(cache->meta.serial == 10);

    free(cache);
    printf("[test_pkg_repo] test_missing_stale_and_atomic_refresh passed.\n");
}

static void test_package_retrieval_and_cache_integrity(void) {
    printf("[test_pkg_repo] Running test_package_retrieval_and_cache_integrity...\n");

    pkg_trust_store_t store;
    uint8_t seed[ED25519_SEED_SIZE], pk[ED25519_PUBLIC_KEY_SIZE];
    init_test_keys(&store, seed, pk);

    const uint8_t payload[] = "ZEFITE_VERIFIED_DEVTOOLS_PACKAGE_CONTENT";
    mock_repo_server_t srv;
    build_sample_repo(&srv, seed, pk, 1, 1750000000ULL, 1755000000ULL, payload, sizeof(payload));
    pkg_repo_transport_t transport = { &srv, mock_fetch_meta, mock_fetch_index, mock_fetch_blob };

    pkg_repo_cache_t *cache = (pkg_repo_cache_t *)calloc(1, sizeof(pkg_repo_cache_t));
    assert(cache != NULL);
    assert(pkg_repo_cache_init(cache, "https://pkg.zefite.org/stable", 3600) == 0);

    cap_manifest_validation_result_t diag;
    assert(pkg_repo_cache_refresh(cache, &store, &transport, 1750000100ULL, true, &diag) == 0);

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);

    uint8_t out_buf[256];
    size_t out_len = 0;
    bool hit = true;
    pkg_repo_entry_t retrieved;

    /* First retrieval misses cache, fetches via transport, verifies SHA-256, and caches */
    assert(pkg_repo_retrieve_package(cache, &transport, "org.zefite.opt.devtools", NULL,
                                     CAP_ARCH_X86_64, &host_os, 1750000200ULL,
                                     &retrieved, out_buf, sizeof(out_buf), &out_len, &hit, &diag) == 0);
    assert(hit == false);
    assert(srv.fetch_blob_calls == 1);
    assert(out_len == sizeof(payload));
    assert(memcmp(out_buf, payload, sizeof(payload)) == 0);

    /* Second retrieval hits verified cache without touching transport */
    memset(out_buf, 0, sizeof(out_buf));
    assert(pkg_repo_retrieve_package(cache, &transport, "org.zefite.opt.devtools", NULL,
                                     CAP_ARCH_X86_64, &host_os, 1750000300ULL,
                                     &retrieved, out_buf, sizeof(out_buf), &out_len, &hit, &diag) == 0);
    assert(hit == true);
    assert(srv.fetch_blob_calls == 1);
    assert(memcmp(out_buf, payload, sizeof(payload)) == 0);

    /* Simulate on-cache bit corruption: self-heals by evicting and re-fetching */
    cache->items[0].payload[3] ^= 0xFF;
    assert(pkg_repo_retrieve_package(cache, &transport, "org.zefite.opt.devtools", NULL,
                                     CAP_ARCH_X86_64, &host_os, 1750000400ULL,
                                     &retrieved, out_buf, sizeof(out_buf), &out_len, &hit, &diag) == 0);
    assert(hit == false);
    assert(cache->cache_corrupt_evictions == 1);
    assert(srv.fetch_blob_calls == 2);
    assert(memcmp(out_buf, payload, sizeof(payload)) == 0);

    /* Invalidate cache and test corrupt / truncated transport downloads */
    pkg_repo_cache_invalidate_all(cache);
    assert(pkg_repo_cache_refresh(cache, &store, &transport, 1750000500ULL, true, &diag) == 0);

    srv.corrupt_blob = true;
    assert(pkg_repo_retrieve_package(cache, &transport, "org.zefite.opt.devtools", NULL,
                                     CAP_ARCH_X86_64, &host_os, 1750000600ULL,
                                     &retrieved, out_buf, sizeof(out_buf), &out_len, &hit, &diag) == -EILSEQ);

    srv.corrupt_blob = false;
    srv.truncate_blob = true;
    assert(pkg_repo_retrieve_package(cache, &transport, "org.zefite.opt.devtools", NULL,
                                     CAP_ARCH_X86_64, &host_os, 1750000600ULL,
                                     &retrieved, out_buf, sizeof(out_buf), &out_len, &hit, &diag) == -EBADMSG);

    free(cache);
    printf("[test_pkg_repo] test_package_retrieval_and_cache_integrity passed.\n");
}

int main(void) {
    printf("[test_pkg_repo] Starting Phase A04 Package Repository Unit Tests...\n");

    test_index_roundtrip_and_lookup();
    test_corrupt_and_malformed_index();
    test_missing_stale_and_atomic_refresh();
    test_package_retrieval_and_cache_integrity();

    printf("[test_pkg_repo] ALL 4 PHASE A04 PACKAGE REPOSITORY SUITES PASSED.\n");
    return 0;
}
