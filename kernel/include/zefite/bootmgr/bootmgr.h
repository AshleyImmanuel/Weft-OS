#ifndef ZEFITE_BOOTMGR_BOOTMGR_H
#define ZEFITE_BOOTMGR_BOOTMGR_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/lib/sha256.h"
#include "zefite/apps/app_contract.h"

/* Protocol & Catalog Invariants (INVARIANT) */
#define BOOTMGR_STORE_MAGIC          0x5A424D52U /* "ZBMR" */
#define BOOTMGR_JOURNAL_MAGIC        0x5A424D4AU /* "ZBMJ" */
#define BOOTMGR_SCHEMA_VERSION       1U
#define BOOTMGR_MAX_ENTRIES          16U
#define BOOTMGR_LABEL_MAX            48U
#define BOOTMGR_PATH_MAX             128U
#define BOOTMGR_UUID_MAX             40U
#define BOOTMGR_ESP_ENTRY_COST_BYTES 65536U
#define BOOTMGR_ESP_MIN_FREE_BYTES   262144U

#define BOOTMGR_DEFAULT_PRIMARY_LABEL    "Zefite OS"
#define BOOTMGR_DEFAULT_PRIMARY_EFI      "\\EFI\\zefite\\bootx64.efi"
#define BOOTMGR_DEFAULT_RECOVERY_LABEL   "Zefite OS Recovery"
#define BOOTMGR_DEFAULT_RECOVERY_EFI     "\\EFI\\zefite\\recoveryx64.efi"

typedef enum bootmgr_os_kind {
    BOOTMGR_OS_EXISTING = 0,
    BOOTMGR_OS_ZEFITE_PRIMARY,
    BOOTMGR_OS_ZEFITE_RECOVERY,
    BOOTMGR_OS_FIRMWARE_RECOVERY
} bootmgr_os_kind_t;

typedef enum bootmgr_txn_state {
    BOOTMGR_TXN_IDLE = 0,
    BOOTMGR_TXN_PREPARED,
    BOOTMGR_TXN_STAGING,
    BOOTMGR_TXN_COMMITTING,
    BOOTMGR_TXN_COMMITTED,
    BOOTMGR_TXN_ROLLED_BACK
} bootmgr_txn_state_t;

typedef enum bootmgr_op_kind {
    BOOTMGR_OP_NONE = 0,
    BOOTMGR_OP_ADD_ZEFITE,
    BOOTMGR_OP_REMOVE_ZEFITE,
    BOOTMGR_OP_UPDATE_ZEFITE
} bootmgr_op_kind_t;

typedef enum bootmgr_fault_point {
    BOOTMGR_FAULT_NONE = 0,
    BOOTMGR_FAULT_AFTER_PREPARE,
    BOOTMGR_FAULT_MID_STAGING,
    BOOTMGR_FAULT_MID_COMMIT,
    BOOTMGR_FAULT_CORRUPT_ESP,
    BOOTMGR_FAULT_READONLY_ESP,
    BOOTMGR_FAULT_HEALTH_CHECK_FAIL
} bootmgr_fault_point_t;

typedef struct bootmgr_entry {
    bool active;
    bool protected_external;
    uint32_t entry_id;
    bootmgr_os_kind_t os_kind;
    char label[BOOTMGR_LABEL_MAX];
    char efi_path[BOOTMGR_PATH_MAX];
    char partition_uuid[BOOTMGR_UUID_MAX];
    app_contract_version_t os_version;
    uint32_t esp_footprint_bytes;
    uint8_t entry_sha256[SHA256_DIGEST_SIZE];
} bootmgr_entry_t;

typedef struct bootmgr_snapshot {
    uint32_t entry_count;
    bootmgr_entry_t entries[BOOTMGR_MAX_ENTRIES];
    uint32_t boot_order[BOOTMGR_MAX_ENTRIES];
    uint32_t boot_order_count;
    uint32_t default_entry_id;
    uint32_t recovery_entry_id;
    uint32_t prior_default_entry_id;
    uint32_t prior_boot_order[BOOTMGR_MAX_ENTRIES];
    uint32_t prior_boot_order_count;
    uint32_t esp_used_bytes;
    uint8_t catalog_sha256[SHA256_DIGEST_SIZE];
} bootmgr_snapshot_t;

typedef struct bootmgr_journal {
    uint32_t magic;
    uint64_t txn_id;
    bootmgr_txn_state_t state;
    bootmgr_op_kind_t operation;
    bool has_backup;
    bootmgr_snapshot_t backup;
    uint8_t journal_sha256[SHA256_DIGEST_SIZE];
} bootmgr_journal_t;

typedef struct bootmgr_store {
    uint32_t magic;
    uint16_t schema_version;
    bool esp_mounted;
    bool esp_readonly;
    uint32_t esp_capacity_bytes;
    uint32_t esp_used_bytes;
    uint32_t entry_count;
    bootmgr_entry_t entries[BOOTMGR_MAX_ENTRIES];
    uint32_t boot_order[BOOTMGR_MAX_ENTRIES];
    uint32_t boot_order_count;
    uint32_t default_entry_id;
    uint32_t recovery_entry_id;
    uint32_t prior_default_entry_id;
    uint32_t prior_boot_order[BOOTMGR_MAX_ENTRIES];
    uint32_t prior_boot_order_count;
    uint64_t next_txn_id;
    uint8_t catalog_sha256[SHA256_DIGEST_SIZE];
    bootmgr_journal_t journal;
    spinlock_t lock;
} bootmgr_store_t;

typedef struct bootmgr_txn_opts {
    bootmgr_fault_point_t fault_point;
    bool auto_recover_on_failure;
    uint32_t reserved_esp_bytes;
} bootmgr_txn_opts_t;

typedef struct bootmgr_txn_result {
    uint64_t txn_id;
    int status_code;
    bootmgr_txn_state_t final_state;
    bool rolled_back;
    bool existing_entries_preserved;
    bool recovery_route_preserved;
    char summary[128];
} bootmgr_txn_result_t;

int bootmgr_store_init(bootmgr_store_t *store,
                       uint32_t esp_capacity_bytes,
                       uint32_t esp_used_bytes);

int bootmgr_store_set_esp_readonly(bootmgr_store_t *store, bool readonly);

int bootmgr_store_register_existing(bootmgr_store_t *store,
                                    uint32_t entry_id,
                                    bootmgr_os_kind_t os_kind,
                                    const char *label,
                                    const char *efi_path,
                                    const char *part_uuid,
                                    bool make_default);

int bootmgr_store_verify_integrity(const bootmgr_store_t *store);

const bootmgr_entry_t *bootmgr_find_entry(const bootmgr_store_t *store, uint32_t entry_id);

const bootmgr_entry_t *bootmgr_find_by_kind(const bootmgr_store_t *store,
                                            bootmgr_os_kind_t os_kind);

int bootmgr_capture_snapshot(const bootmgr_store_t *store,
                             bootmgr_snapshot_t *out_snap);

int bootmgr_verify_external_preserved(const bootmgr_store_t *store,
                                      const bootmgr_snapshot_t *baseline);

int bootmgr_add_zefite_entries(bootmgr_store_t *store,
                               const char *primary_label,
                               const char *primary_efi_path,
                               const char *recovery_label,
                               const char *recovery_efi_path,
                               const char *zefite_part_uuid,
                               const app_contract_version_t *os_ver,
                               bool set_zefite_first,
                               const bootmgr_txn_opts_t *opts,
                               bootmgr_txn_result_t *out_res);

int bootmgr_recover_on_boot(bootmgr_store_t *store, bootmgr_txn_result_t *out_res);

#endif /* ZEFITE_BOOTMGR_BOOTMGR_H */
