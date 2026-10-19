#ifndef ZEFITE_APPS_APP_CONTRACT_H
#define ZEFITE_APPS_APP_CONTRACT_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/capability.h"
#include "zefite/sched/process.h"
#include "zefite/video/app_manifest.h"

#define APP_CONTRACT_ID_MAX         64
#define APP_CONTRACT_NAME_MAX       64
#define APP_CONTRACT_PUB_MAX        64
#define APP_CONTRACT_PATH_MAX       128
#define APP_CONTRACT_ARGS_MAX       128
#define APP_CONTRACT_PRERELEASE_MAX 16

#define APP_IPC_MAGIC               0x5A415050  /* "ZAPP" in ASCII hex */
#define APP_IPC_PROTOCOL_VERSION    1
#define APP_IPC_MAX_PAYLOAD         512

/* IPC Envelope Flags */
#define APP_IPC_FLAG_REQUEST        (1 << 0)
#define APP_IPC_FLAG_RESPONSE       (1 << 1)
#define APP_IPC_FLAG_ASYNC          (1 << 2)
#define APP_IPC_FLAG_ERROR          (1 << 3)

/* Semantic Versioning Schema */
typedef struct app_contract_version {
    uint16_t major;
    uint16_t minor;
    uint16_t patch;
    char prerelease[APP_CONTRACT_PRERELEASE_MAX];
    uint32_t build_num;
} app_contract_version_t;

/* Application Execution Classification */
typedef enum app_contract_type {
    APP_TYPE_GUI = 0,
    APP_TYPE_CLI,
    APP_TYPE_DAEMON,
    APP_TYPE_SERVICE,
    APP_TYPE_CUSTOM
} app_contract_type_t;

/* Application Lifecycle States */
typedef enum app_lifecycle_state {
    APP_LIFECYCLE_UNINSTALLED = 0,
    APP_LIFECYCLE_INSTALLED,
    APP_LIFECYCLE_STARTING,
    APP_LIFECYCLE_RUNNING,
    APP_LIFECYCLE_SUSPENDED,
    APP_LIFECYCLE_STOPPING,
    APP_LIFECYCLE_STOPPED,
    APP_LIFECYCLE_CRASHED
} app_lifecycle_state_t;

/* Supervisor Restart Policies */
typedef enum app_restart_policy {
    APP_RESTART_NEVER = 0,
    APP_RESTART_ON_FAILURE,
    APP_RESTART_ALWAYS
} app_restart_policy_t;

/* Supervisor Restart Tracking */
typedef struct app_restart_tracker {
    uint32_t restart_count;
    uint32_t max_restarts;
    uint32_t backoff_delay_ms;
    uint64_t last_restart_timestamp_ms;
} app_restart_tracker_t;

/* Native Application Contract Metadata */
typedef struct app_contract_metadata {
    char app_id[APP_CONTRACT_ID_MAX];            /* Reverse-DNS identifier (e.g. "org.zefite.terminal") */
    char name[APP_CONTRACT_NAME_MAX];            /* Display name */
    char publisher_id[APP_CONTRACT_PUB_MAX];     /* Author / Publisher ID */
    app_contract_version_t version;              /* Application version */
    app_contract_version_t min_runtime_version;  /* Minimum OS runtime ABI required */
    app_contract_type_t type;                    /* Execution classification */
    char binary_path[APP_CONTRACT_PATH_MAX];     /* Executable binary path on VFS */
    char default_args[APP_CONTRACT_ARGS_MAX];    /* Default command-line arguments */
    char working_dir[APP_CONTRACT_PATH_MAX];     /* Default working directory */
    char icon_id[APP_ICON_ID_MAX];               /* Visual desktop icon asset ID */
    app_category_t category;                     /* Desktop / system category */

    /* In-kernel entry point for built-in or test execution */
    void (*entry_fn)(void *arg);
    void *entry_arg;

    /* Supervisor & Security parameters */
    app_restart_policy_t restart_policy;
    uint32_t max_restarts;
    uint32_t backoff_ms;
    uint32_t required_capabilities;              /* Capability rights bitmask (CAP_RIGHT_*) */
    uint32_t memory_limit_kb;                    /* Maximum physical memory limit (0 = default) */
} app_contract_metadata_t;

/* Standard Application IPC Message Envelope */
typedef struct app_ipc_envelope {
    uint32_t magic;                              /* APP_IPC_MAGIC */
    uint16_t protocol_version;                   /* APP_IPC_PROTOCOL_VERSION */
    uint16_t msg_id;                             /* Command or event identifier */
    uint32_t flags;                              /* APP_IPC_FLAG_* */
    char sender_id[APP_CONTRACT_ID_MAX];         /* Sender application ID */
    char target_id[APP_CONTRACT_ID_MAX];         /* Destination application / service ID */
    uint32_t sequence_num;                       /* Monotonic message sequence number */
    int32_t status_code;                         /* Return code (0 = success, -errno on error) */
    uint32_t payload_size;                       /* Actual payload bytes in payload[] */
    uint8_t payload[APP_IPC_MAX_PAYLOAD];        /* Message payload body */
    uint32_t checksum;                           /* Checksum over header and payload */
} app_ipc_envelope_t;

/* Active Application Lifecycle Context */
typedef struct app_contract_lifecycle_ctx {
    app_contract_metadata_t metadata;
    app_lifecycle_state_t current_state;
    app_lifecycle_state_t previous_state;
    uint32_t instance_id;
    pid_t pid;
    int exit_code;
    bool crashed;
    uint64_t launch_time_ms;
    uint64_t last_heartbeat_ms;
    uint64_t termination_time_ms;
    app_restart_tracker_t restart_tracker;
    spinlock_t lock;
} app_contract_lifecycle_ctx_t;

/* Semantic Versioning Interfaces */
int  app_contract_version_init(app_contract_version_t *ver, uint16_t major, uint16_t minor, uint16_t patch);
int  app_contract_version_parse(app_contract_version_t *ver, const char *ver_str);
int  app_contract_version_format(const app_contract_version_t *ver, char *buf, size_t buf_len);
int  app_contract_version_compare(const app_contract_version_t *v1, const app_contract_version_t *v2);
bool app_contract_is_compatible(const app_contract_version_t *app_min_ver, const app_contract_version_t *runtime_ver);

/* Metadata Validation Interfaces */
int  app_contract_metadata_init_defaults(app_contract_metadata_t *meta, const char *app_id, const char *name, const char *publisher);
int  app_contract_metadata_validate(const app_contract_metadata_t *meta);

/* Lifecycle State Machine Interfaces */
int  app_contract_lifecycle_init(app_contract_lifecycle_ctx_t *ctx, const app_contract_metadata_t *meta, uint32_t instance_id);
bool app_contract_lifecycle_can_transition(app_lifecycle_state_t from, app_lifecycle_state_t to);
int  app_contract_lifecycle_transition(app_contract_lifecycle_ctx_t *ctx, app_lifecycle_state_t new_state);
int  app_contract_lifecycle_handle_exit(app_contract_lifecycle_ctx_t *ctx, int exit_code, bool crashed, uint64_t now_ms);
bool app_contract_lifecycle_should_restart(const app_contract_lifecycle_ctx_t *ctx);
int  app_contract_lifecycle_trigger_restart(app_contract_lifecycle_ctx_t *ctx, uint64_t now_ms);
int  app_contract_lifecycle_record_heartbeat(app_contract_lifecycle_ctx_t *ctx, uint64_t now_ms);
bool app_contract_lifecycle_is_healthy(const app_contract_lifecycle_ctx_t *ctx, uint64_t now_ms, uint64_t timeout_ms);

/* IPC Envelope Serialization & Validation */
int  app_ipc_envelope_init(app_ipc_envelope_t *env, const char *sender_id, const char *target_id, uint16_t msg_id, uint32_t flags);
int  app_ipc_envelope_pack(app_ipc_envelope_t *env, const void *data, uint32_t size);
int  app_ipc_envelope_validate(const app_ipc_envelope_t *env);
uint32_t app_ipc_calculate_checksum(const app_ipc_envelope_t *env);

#endif /* ZEFITE_APPS_APP_CONTRACT_H */
