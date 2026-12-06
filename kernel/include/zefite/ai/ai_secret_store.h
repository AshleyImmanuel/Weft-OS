#ifndef ZEFITE_AI_AI_SECRET_STORE_H
#define ZEFITE_AI_AI_SECRET_STORE_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/lib/sha256.h"
#include "zefite/ai/ai_policy.h"

/* I09 - Secret storage integration: OS secret service or documented interim
 * secure mechanism. No plaintext secret in logs, config, or repo. */

#define AI_SECRET_MAX_ENTRIES     16U
#define AI_SECRET_KEY_MAX         64U
#define AI_SECRET_VALUE_MAX      256U
#define AI_SECRET_LABEL_MAX       64U
#define AI_SECRET_ENCRYPTED_MAX  (AI_SECRET_VALUE_MAX + 32U)

typedef enum ai_secret_state {
    AI_SECRET_STATE_EMPTY = 0,
    AI_SECRET_STATE_STORED,
    AI_SECRET_STATE_LOCKED,
    AI_SECRET_STATE_EXPIRED
} ai_secret_state_t;

typedef struct ai_secret_entry {
    bool active;
    ai_secret_state_t state;
    char key[AI_SECRET_KEY_MAX];
    char label[AI_SECRET_LABEL_MAX];
    uid_t owner_uid;
    uint64_t created_epoch;
    uint64_t expires_epoch;
    uint8_t value_encrypted[AI_SECRET_ENCRYPTED_MAX];
    uint32_t value_len;
    uint8_t value_sha256[SHA256_DIGEST_SIZE];
} ai_secret_entry_t;

typedef struct ai_secret_store {
    spinlock_t lock;
    bool initialized;
    bool unlocked;
    uint8_t store_key[32];  /* derived from user master password at unlock */
    ai_secret_entry_t entries[AI_SECRET_MAX_ENTRIES];
    uint32_t entry_count;
    uint64_t access_count;
    uint64_t denied_count;
} ai_secret_store_t;

int ai_secret_store_init(ai_secret_store_t *store);

int ai_secret_store_unlock(ai_secret_store_t *store,
                            const uint8_t derived_key[32]);

int ai_secret_store_lock(ai_secret_store_t *store);

int ai_secret_store_put(ai_secret_store_t *store,
                         const char *key,
                         const char *label,
                         uid_t owner_uid,
                         const uint8_t *plaintext_value,
                         uint32_t value_len,
                         uint64_t current_epoch,
                         uint64_t ttl_seconds);

int ai_secret_store_get(ai_secret_store_t *store,
                         const char *key,
                         uid_t caller_uid,
                         uint64_t current_epoch,
                         uint8_t *out_value,
                         uint32_t out_cap,
                         uint32_t *out_len);

int ai_secret_store_delete(ai_secret_store_t *store,
                            const char *key,
                            uid_t caller_uid);

int ai_secret_store_exists(const ai_secret_store_t *store,
                            const char *key,
                            bool *out_exists);

int ai_secret_store_list_keys(const ai_secret_store_t *store,
                               uid_t caller_uid,
                               char (*out_keys)[AI_SECRET_KEY_MAX],
                               size_t max_keys,
                               size_t *out_count);

int ai_secret_store_expire_check(ai_secret_store_t *store,
                                  uint64_t current_epoch);

#endif /* ZEFITE_AI_AI_SECRET_STORE_H */
