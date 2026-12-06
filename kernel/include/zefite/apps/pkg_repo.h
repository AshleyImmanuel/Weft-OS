#ifndef ZEFITE_APPS_PKG_REPO_H
#define ZEFITE_APPS_PKG_REPO_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/lib/sha256.h"
#include "zefite/apps/app_contract.h"
#include "zefite/apps/cap_manifest.h"
#include "zefite/apps/pkg_signature.h"

/* Protocol & ABI Invariants (INVARIANT) */
#define PKG_REPO_INDEX_MAGIC          0x5A524958U /* "ZRIX" */
#define PKG_REPO_INDEX_SCHEMA_VERSION 1U
#define PKG_REPO_INDEX_MAX_TEXT_BYTES 16384U

/* Repository & Cache Capacity Bounds (MANIFEST) */
#define PKG_REPO_MAX_ENTRIES          64U
#define PKG_CACHE_MAX_ITEMS           8U
#define PKG_CACHE_MAX_PAYLOAD_BYTES   4096U

/* Repository Package Index Entry */
typedef struct pkg_repo_entry {
    char cap_id[CAP_MANIFEST_ID_MAX];
    char display_name[CAP_MANIFEST_NAME_MAX];
    char publisher_id[CAP_MANIFEST_PUB_MAX];
    app_contract_version_t version;
    app_contract_version_t min_os_version;
    cap_manifest_pack_class_t pack_class;
    uint32_t supported_archs;
    uint64_t download_size_bytes;
    uint64_t installed_size_bytes;
    uint64_t staging_size_bytes;
    char archive_rel_path[CAP_MANIFEST_PATH_MAX];
    uint8_t archive_sha256[SHA256_DIGEST_SIZE];
    uint8_t manifest_sha256[SHA256_DIGEST_SIZE];
} pkg_repo_entry_t;

/* Canonical Repository Index */
typedef struct pkg_repo_index {
    uint32_t magic;
    uint16_t schema_version;
    char repo_id[CAP_MANIFEST_ID_MAX];
    cap_update_channel_t channel;
    uint64_t serial;
    uint64_t issued_epoch;
    uint64_t expires_epoch;
    pkg_repo_entry_t entries[PKG_REPO_MAX_ENTRIES];
    uint32_t entry_count;
} pkg_repo_index_t;

/* Pluggable Retrieval Transport Contract */
typedef int (*pkg_repo_fetch_meta_fn)(void *ctx,
                                      const char *repo_url,
                                      pkg_repo_metadata_t *out_meta);

typedef int (*pkg_repo_fetch_index_fn)(void *ctx,
                                       const char *repo_url,
                                       char *out_buf,
                                       size_t buf_cap,
                                       size_t *out_len);

typedef int (*pkg_repo_fetch_blob_fn)(void *ctx,
                                      const char *repo_url,
                                      const char *rel_path,
                                      uint8_t *out_buf,
                                      size_t buf_cap,
                                      size_t *out_len);

typedef struct pkg_repo_transport {
    void *ctx;
    pkg_repo_fetch_meta_fn fetch_meta;
    pkg_repo_fetch_index_fn fetch_index;
    pkg_repo_fetch_blob_fn fetch_blob;
} pkg_repo_transport_t;

/* Cached Package Payload Entry */
typedef struct pkg_cache_item {
    bool in_use;
    char cap_id[CAP_MANIFEST_ID_MAX];
    app_contract_version_t version;
    uint8_t archive_sha256[SHA256_DIGEST_SIZE];
    uint8_t payload[PKG_CACHE_MAX_PAYLOAD_BYTES];
    size_t payload_size;
    uint64_t fetched_epoch;
    uint32_t hit_count;
} pkg_cache_item_t;

/* Repository Cache & Retrieval State */
typedef struct pkg_repo_cache {
    bool has_valid_index;
    char repo_url[CAP_MANIFEST_PATH_MAX];
    pkg_repo_metadata_t meta;
    pkg_repo_index_t index;
    uint64_t index_fetched_epoch;
    uint64_t cache_ttl_seconds;
    uint64_t cache_hits;
    uint64_t cache_misses;
    uint64_t cache_corrupt_evictions;
    pkg_cache_item_t items[PKG_CACHE_MAX_ITEMS];
    char index_scratch[PKG_REPO_INDEX_MAX_TEXT_BYTES + 1];
    spinlock_t lock;
} pkg_repo_cache_t;

/* Index Lifecycle, Digest, Serialization & Parsing */
int pkg_repo_index_init(pkg_repo_index_t *index,
                        const char *repo_id,
                        cap_update_channel_t channel,
                        uint64_t serial,
                        uint64_t issued_epoch,
                        uint64_t expires_epoch);

int pkg_repo_index_add_entry(pkg_repo_index_t *index, const pkg_repo_entry_t *entry);

int pkg_repo_index_compute_digest(const pkg_repo_index_t *index,
                                  uint8_t out_sha256[SHA256_DIGEST_SIZE]);

int pkg_repo_index_bind_metadata(const pkg_repo_index_t *index,
                                 pkg_repo_metadata_t *meta);

int pkg_repo_index_validate(const pkg_repo_index_t *index,
                            const pkg_repo_metadata_t *meta,
                            cap_manifest_validation_result_t *out_diag);

int pkg_repo_index_serialize(const pkg_repo_index_t *index,
                             char *out_buf,
                             size_t buf_cap,
                             size_t *out_len);

int pkg_repo_index_parse(pkg_repo_index_t *index,
                         const char *text,
                         size_t text_len,
                         cap_manifest_validation_result_t *out_diag);

/* Index Lookup & Resolution Helpers */
int pkg_repo_index_find_best(const pkg_repo_index_t *index,
                             const char *cap_id,
                             const cap_version_constraint_t *constraint,
                             cap_manifest_arch_t host_arch,
                             const app_contract_version_t *host_os_ver,
                             const pkg_repo_entry_t **out_entry);

/* Repository Cache & Retrieval API */
int pkg_repo_cache_init(pkg_repo_cache_t *cache,
                        const char *repo_url,
                        uint64_t cache_ttl_seconds);

int pkg_repo_cache_refresh(pkg_repo_cache_t *cache,
                           pkg_trust_store_t *trust_store,
                           const pkg_repo_transport_t *transport,
                           uint64_t current_epoch,
                           bool enforce_anti_rollback,
                           cap_manifest_validation_result_t *out_diag);

int pkg_repo_cache_check_index_freshness(const pkg_repo_cache_t *cache,
                                         uint64_t current_epoch,
                                         cap_manifest_validation_result_t *out_diag);

int pkg_repo_retrieve_package(pkg_repo_cache_t *cache,
                              const pkg_repo_transport_t *transport,
                              const char *cap_id,
                              const cap_version_constraint_t *constraint,
                              cap_manifest_arch_t host_arch,
                              const app_contract_version_t *host_os_ver,
                              uint64_t current_epoch,
                              pkg_repo_entry_t *out_entry,
                              uint8_t *out_buf,
                              size_t buf_cap,
                              size_t *out_len,
                              bool *out_cache_hit,
                              cap_manifest_validation_result_t *out_diag);

void pkg_repo_cache_invalidate_all(pkg_repo_cache_t *cache);

#endif /* ZEFITE_APPS_PKG_REPO_H */
