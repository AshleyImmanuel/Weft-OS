#include "zefite/apps/pkg_repo.h"
#include "cap_manifest_internal.h"

int pkg_repo_cache_init(pkg_repo_cache_t *cache,
                        const char *repo_url,
                        uint64_t cache_ttl_seconds) {
    if (!cache || !repo_url) {
        return -EINVAL;
    }
    kmemset(cache, 0, sizeof(*cache));
    kstrlcpy(cache->repo_url, repo_url, sizeof(cache->repo_url));
    cache->cache_ttl_seconds = cache_ttl_seconds;
    spinlock_init(&cache->lock);
    return 0;
}

int pkg_repo_cache_check_index_freshness(const pkg_repo_cache_t *cache,
                                         uint64_t current_epoch,
                                         cap_manifest_validation_result_t *out_diag) {
    if (out_diag) {
        kmemset(out_diag, 0, sizeof(*out_diag));
    }
    if (!cache) {
        return cap_manifest_fail_validation(out_diag, -EINVAL, "cache", "null repository cache");
    }
    if (!cache->has_valid_index) {
        return cap_manifest_fail_validation(out_diag, -ENOENT, "cache.index", "repository index missing from cache");
    }
    if (current_epoch != 0) {
        if (current_epoch > cache->meta.expires_epoch) {
            return cap_manifest_fail_validation(out_diag, -ETIMEDOUT, "cache.expires_epoch",
                                                "cached repository index expired");
        }
        if (cache->cache_ttl_seconds > 0 &&
            current_epoch > cache->index_fetched_epoch &&
            (current_epoch - cache->index_fetched_epoch) > cache->cache_ttl_seconds) {
            return cap_manifest_fail_validation(out_diag, -ETIMEDOUT, "cache.ttl",
                                                "cached repository index exceeded TTL");
        }
    }
    return 0;
}

int pkg_repo_cache_refresh(pkg_repo_cache_t *cache,
                           pkg_trust_store_t *trust_store,
                           const pkg_repo_transport_t *transport,
                           uint64_t current_epoch,
                           bool enforce_anti_rollback,
                           cap_manifest_validation_result_t *out_diag) {
    if (out_diag) {
        kmemset(out_diag, 0, sizeof(*out_diag));
    }
    if (!cache || !trust_store) {
        return cap_manifest_fail_validation(out_diag, -EINVAL, "cache", "null cache or trust store");
    }
    if (!transport || !transport->fetch_meta || !transport->fetch_index) {
        return cap_manifest_fail_validation(out_diag, -ENOENT, "transport",
                                            "repository transport unavailable for index refresh");
    }

    /* Stage fetched metadata and index in temporary storage so prior valid cache stays intact on error */
    pkg_repo_metadata_t candidate_meta;
    kmemset(&candidate_meta, 0, sizeof(candidate_meta));
    int rc = transport->fetch_meta(transport->ctx, cache->repo_url, &candidate_meta);
    if (rc != 0) {
        return cap_manifest_fail_validation(out_diag, rc, "transport.fetch_meta",
                                            "failed to retrieve repository metadata");
    }

    rc = pkg_repo_meta_verify(trust_store, &candidate_meta, current_epoch,
                              enforce_anti_rollback, out_diag);
    if (rc != 0) {
        return rc;
    }

    uint64_t lock_flags = spinlock_irqsave(&cache->lock);
    size_t text_len = 0;
    rc = transport->fetch_index(transport->ctx, cache->repo_url, cache->index_scratch,
                                PKG_REPO_INDEX_MAX_TEXT_BYTES, &text_len);
    if (rc != 0) {
        spinlock_irqrestore(&cache->lock, lock_flags);
        return cap_manifest_fail_validation(out_diag, rc, "transport.fetch_index",
                                            "failed to retrieve repository index");
    }

    pkg_repo_index_t candidate_index;
    rc = pkg_repo_index_parse(&candidate_index, cache->index_scratch, text_len, out_diag);
    spinlock_irqrestore(&cache->lock, lock_flags);
    if (rc != 0) {
        return rc;
    }

    rc = pkg_repo_index_validate(&candidate_index, &candidate_meta, out_diag);
    if (rc != 0) {
        return rc;
    }

    if (enforce_anti_rollback) {
        rc = pkg_trust_store_commit_repo_serial(trust_store, candidate_meta.serial);
        if (rc != 0) {
            return cap_manifest_fail_validation(out_diag, rc, "repo.serial",
                                                "failed to commit anti-rollback serial");
        }
    }

    uint64_t flags = spinlock_irqsave(&cache->lock);
    cache->meta = candidate_meta;
    cache->index = candidate_index;
    cache->index_fetched_epoch = current_epoch;
    cache->has_valid_index = true;
    spinlock_irqrestore(&cache->lock, flags);

    return 0;
}

static pkg_cache_item_t *find_cache_slot(pkg_repo_cache_t *cache,
                                         const uint8_t sha256[SHA256_DIGEST_SIZE]) {
    for (size_t i = 0; i < PKG_CACHE_MAX_ITEMS; i++) {
        pkg_cache_item_t *it = &cache->items[i];
        if (it->in_use && crypto_ct_equal(it->archive_sha256, sha256, SHA256_DIGEST_SIZE)) {
            return it;
        }
    }
    return NULL;
}

static pkg_cache_item_t *alloc_cache_slot(pkg_repo_cache_t *cache) {
    pkg_cache_item_t *lru = &cache->items[0];
    for (size_t i = 0; i < PKG_CACHE_MAX_ITEMS; i++) {
        if (!cache->items[i].in_use) {
            return &cache->items[i];
        }
        if (cache->items[i].fetched_epoch < lru->fetched_epoch) {
            lru = &cache->items[i];
        }
    }
    return lru;
}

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
                              cap_manifest_validation_result_t *out_diag) {
    if (out_cache_hit) {
        *out_cache_hit = false;
    }
    int rc = pkg_repo_cache_check_index_freshness(cache, current_epoch, out_diag);
    if (rc != 0) {
        return rc;
    }
    if (!cap_id || !out_buf || !out_len) {
        return cap_manifest_fail_validation(out_diag, -EINVAL, "retrieve", "null retrieval arguments");
    }

    const pkg_repo_entry_t *entry = NULL;
    rc = pkg_repo_index_find_best(&cache->index, cap_id, constraint, host_arch, host_os_ver, &entry);
    if (rc != 0) {
        return cap_manifest_fail_validation(out_diag, rc, "index.lookup",
                                            "requested capability unavailable or incompatible");
    }
    if (entry->download_size_bytes > buf_cap) {
        return cap_manifest_fail_validation(out_diag, -ENOSPC, "retrieve.buf_cap",
                                            "caller buffer smaller than package archive");
    }

    /* Check content-addressed cache and verify integrity on hit */
    uint64_t flags = spinlock_irqsave(&cache->lock);
    pkg_cache_item_t *cached = find_cache_slot(cache, entry->archive_sha256);
    if (cached) {
        uint8_t digest[SHA256_DIGEST_SIZE];
        sha256_hash(cached->payload, cached->payload_size, digest);
        if ((uint64_t)cached->payload_size == entry->download_size_bytes &&
            crypto_ct_equal(digest, entry->archive_sha256, SHA256_DIGEST_SIZE)) {
            kmemcpy(out_buf, cached->payload, cached->payload_size);
            *out_len = cached->payload_size;
            cached->hit_count++;
            cache->cache_hits++;
            if (out_entry) *out_entry = *entry;
            if (out_cache_hit) *out_cache_hit = true;
            spinlock_irqrestore(&cache->lock, flags);
            return 0;
        }
        /* Evict corrupted cache item and fall through to transport re-fetch */
        kmemset(cached, 0, sizeof(*cached));
        cache->cache_corrupt_evictions++;
    }
    cache->cache_misses++;
    spinlock_irqrestore(&cache->lock, flags);

    if (!transport || !transport->fetch_blob) {
        return cap_manifest_fail_validation(out_diag, -ENOENT, "transport.fetch_blob",
                                            "package not cached and transport unavailable");
    }

    size_t fetched_len = 0;
    rc = transport->fetch_blob(transport->ctx, cache->repo_url, entry->archive_rel_path,
                               out_buf, buf_cap, &fetched_len);
    if (rc != 0) {
        return cap_manifest_fail_validation(out_diag, rc, "transport.fetch_blob",
                                            "failed to download package archive");
    }
    if ((uint64_t)fetched_len != entry->download_size_bytes) {
        return cap_manifest_fail_validation(out_diag, -EBADMSG, "retrieve.size",
                                            "downloaded package size mismatch");
    }

    uint8_t actual_sha256[SHA256_DIGEST_SIZE];
    sha256_hash(out_buf, fetched_len, actual_sha256);
    if (!crypto_ct_equal(actual_sha256, entry->archive_sha256, SHA256_DIGEST_SIZE)) {
        return cap_manifest_fail_validation(out_diag, -EILSEQ, "retrieve.sha256",
                                            "downloaded package archive SHA-256 mismatch");
    }

    if (fetched_len <= PKG_CACHE_MAX_PAYLOAD_BYTES) {
        flags = spinlock_irqsave(&cache->lock);
        pkg_cache_item_t *slot = alloc_cache_slot(cache);
        kmemset(slot, 0, sizeof(*slot));
        slot->in_use = true;
        kstrlcpy(slot->cap_id, entry->cap_id, sizeof(slot->cap_id));
        slot->version = entry->version;
        kmemcpy(slot->archive_sha256, entry->archive_sha256, SHA256_DIGEST_SIZE);
        kmemcpy(slot->payload, out_buf, fetched_len);
        slot->payload_size = fetched_len;
        slot->fetched_epoch = current_epoch;
        slot->hit_count = 0;
        spinlock_irqrestore(&cache->lock, flags);
    }

    if (out_entry) {
        *out_entry = *entry;
    }
    *out_len = fetched_len;
    return 0;
}

void pkg_repo_cache_invalidate_all(pkg_repo_cache_t *cache) {
    if (!cache) {
        return;
    }
    uint64_t flags = spinlock_irqsave(&cache->lock);
    cache->has_valid_index = false;
    kmemset(&cache->meta, 0, sizeof(cache->meta));
    kmemset(&cache->index, 0, sizeof(cache->index));
    kmemset(cache->items, 0, sizeof(cache->items));
    spinlock_irqrestore(&cache->lock, flags);
}
