#ifndef ZEFITE_HW_DIAG_LOG_H
#define ZEFITE_HW_DIAG_LOG_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/lib/sha256.h"

#define HW_DIAG_MAX_ENTRIES     64U
#define HW_DIAG_SUBSYS_MAX      16U
#define HW_DIAG_DEVNAME_MAX     32U
#define HW_DIAG_MSG_MAX         160U
#define HW_DIAG_PATH_MAX        128U
#define HW_DIAG_REDACT_TOKEN    "[REDACTED]"

typedef enum hw_diag_level {
    HW_DIAG_LEVEL_INFO     = 0,
    HW_DIAG_LEVEL_WARN     = 1,
    HW_DIAG_LEVEL_ERROR    = 2,
    HW_DIAG_LEVEL_CRITICAL = 3
} hw_diag_level_t;

typedef struct hw_diag_entry {
    uint64_t seq;
    uint64_t timestamp_ms;
    hw_diag_level_t level;
    char subsystem[HW_DIAG_SUBSYS_MAX];
    char device_name[HW_DIAG_DEVNAME_MAX];
    int error_code;
    char message[HW_DIAG_MSG_MAX];
    bool redacted;
} hw_diag_entry_t;

typedef struct hw_diag_log {
    bool initialized;
    hw_diag_entry_t entries[HW_DIAG_MAX_ENTRIES];
    size_t head;
    size_t count;
    uint64_t next_seq;
    uint64_t dropped_count;
    uint64_t redactions_applied;
    spinlock_t lock;
} hw_diag_log_t;

typedef struct hw_diag_export_result {
    size_t bytes_written;
    size_t entries_exported;
    uint64_t redactions_verified;
    uint8_t sha256_digest[SHA256_DIGEST_SIZE];
    char sha256_hex[SHA256_HEX_STRING_SIZE];
    char export_path[HW_DIAG_PATH_MAX];
} hw_diag_export_result_t;

typedef int (*hw_diag_export_sink_fn)(const char *path,
                                      const char *data,
                                      size_t len,
                                      void *ctx);

int hw_diag_log_init(hw_diag_log_t *log);
void hw_diag_log_clear(hw_diag_log_t *log);

/*
 * Redact sensitive key-value secrets (password, passphrase, psk, token,
 * secret, api_key, apikey, auth, bearer, private_key, privkey, credential,
 * cookie, key) in-place or into dst_buf.
 */
int hw_diag_redact_text(const char *src,
                        char *dst,
                        size_t dst_size,
                        bool *out_redacted);

int hw_diag_log_record(hw_diag_log_t *log,
                       hw_diag_level_t level,
                       const char *subsystem,
                       const char *device_name,
                       int error_code,
                       const char *message,
                       uint64_t timestamp_ms);

size_t hw_diag_log_count(const hw_diag_log_t *log);
int hw_diag_log_get_entry(const hw_diag_log_t *log,
                          size_t index,
                          hw_diag_entry_t *out_entry);

/* Validate safe export path (rejects traversal, raw block/device paths, system paths) */
int hw_diag_validate_export_path(const char *path);

/* Export redacted diagnostic bundle into caller buffer and compute SHA-256 */
int hw_diag_export_bundle(const hw_diag_log_t *log,
                          const char *export_path,
                          char *out_buf,
                          size_t out_cap,
                          hw_diag_export_sink_fn sink_opt,
                          void *sink_ctx,
                          hw_diag_export_result_t *out_res);

const char *hw_diag_level_name(hw_diag_level_t level);

hw_diag_log_t *hw_diag_log_global(void);

#endif /* ZEFITE_HW_DIAG_LOG_H */
