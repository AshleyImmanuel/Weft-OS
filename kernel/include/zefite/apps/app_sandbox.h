#ifndef ZEFITE_APPS_APP_SANDBOX_H
#define ZEFITE_APPS_APP_SANDBOX_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/syscall/capability.h"
#include "zefite/apps/cap_manifest.h"

#define APP_SANDBOX_MAX_GRANTS 32U
#define APP_SANDBOX_TARGET_MAX 128U

/* Resource Domains Brokered by the App Sandbox */
typedef enum app_sandbox_domain {
    APP_SANDBOX_FS = 0,
    APP_SANDBOX_DEVICE,
    APP_SANDBOX_NET,
    APP_SANDBOX_IPC
} app_sandbox_domain_t;

/* Explicit Handle-Backed Capability Grant */
typedef struct app_sandbox_grant {
    bool active;
    bool revoked;
    uint64_t grant_id;
    handle_t cap_handle;
    app_sandbox_domain_t domain;
    uint32_t rights;
    char target[APP_SANDBOX_TARGET_MAX];
} app_sandbox_grant_t;

/* Per-App Sandbox Broker Context (Zero Dynamic Allocation) */
typedef struct app_sandbox_ctx {
    spinlock_t lock;
    bool initialized;
    bool sealed;
    uint32_t sandbox_id;
    char cap_id[CAP_MANIFEST_ID_MAX];
    uint32_t allowed_scopes;
    uint32_t max_cap_rights;
    bool requires_elevation;
    handle_table_t handles;
    app_sandbox_grant_t grants[APP_SANDBOX_MAX_GRANTS];
    uint64_t next_grant_id;
    uint32_t granted_count;
    uint32_t denied_count;
    uint32_t escape_attempt_count;
} app_sandbox_ctx_t;

/* Lifecycle */
int app_sandbox_create(app_sandbox_ctx_t *ctx,
                       uint32_t sandbox_id,
                       const cap_manifest_t *manifest);

int app_sandbox_seal(app_sandbox_ctx_t *ctx);
int app_sandbox_destroy(app_sandbox_ctx_t *ctx);

/* Grant Management & Kernel Handle Binding */
int app_sandbox_grant_explicit(app_sandbox_ctx_t *ctx,
                               app_sandbox_domain_t domain,
                               const char *target,
                               uint32_t rights,
                               handle_t *out_handle);

int app_sandbox_attenuate(app_sandbox_ctx_t *ctx,
                          handle_t grant_handle,
                          uint32_t rights_to_strip);

int app_sandbox_revoke(app_sandbox_ctx_t *ctx, handle_t grant_handle);

/* Mediated Resource Broker Checks */
int app_sandbox_broker_fs(app_sandbox_ctx_t *ctx,
                          const char *path,
                          uint32_t requested_rights,
                          handle_t *out_handle);

int app_sandbox_broker_device(app_sandbox_ctx_t *ctx,
                              const char *dev_path,
                              uint32_t requested_rights,
                              handle_t *out_handle);

int app_sandbox_broker_network(app_sandbox_ctx_t *ctx,
                               const char *endpoint,
                               uint32_t requested_rights,
                               handle_t *out_handle);

int app_sandbox_broker_ipc(app_sandbox_ctx_t *ctx,
                           const char *channel_name,
                           uint32_t requested_rights,
                           handle_t *out_handle);

/* Raw Physical/Kernel Address Escape Rejection */
int app_sandbox_broker_raw_kernel_addr(app_sandbox_ctx_t *ctx, uint64_t addr);

#endif /* ZEFITE_APPS_APP_SANDBOX_H */
