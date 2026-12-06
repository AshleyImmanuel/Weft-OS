#ifndef ZEFITE_INSTALLER_INSTALLER_TXN_H
#define ZEFITE_INSTALLER_INSTALLER_TXN_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/lib/sha256.h"
#include "zefite/installer/disk_inventory.h"
#include "zefite/installer/install_preview.h"
#include "zefite/installer/backup_gate.h"
#include "zefite/installer/part_simulator.h"

/* Installer Transaction Protocol Invariants (INVARIANT) */
#define INSTALLER_TXN_CTX_MAGIC          0x5A495443U /* "ZITC" */
#define INSTALLER_TXN_JOURNAL_MAGIC      0x5A495458U /* "ZITX" */
#define INSTALLER_TXN_MAX_UNDO_SECTORS   96U
#define INSTALLER_CONFIRM_TOKEN          "CONFIRM_ZEFITE_INSTALL"

/* Installer Transaction Lifecycle States */
typedef enum installer_txn_state {
    INSTALLER_TXN_IDLE = 0,
    INSTALLER_TXN_PREPARED,
    INSTALLER_TXN_WRITING_PARTITIONS,
    INSTALLER_TXN_STAGING_BOOT,
    INSTALLER_TXN_VERIFYING,
    INSTALLER_TXN_COMMITTED,
    INSTALLER_TXN_ROLLED_BACK
} installer_txn_state_t;

/* Deterministic Interruption / Fault Injection Points */
typedef enum installer_txn_fault {
    INSTALLER_TXN_FAULT_NONE = 0,
    INSTALLER_TXN_FAULT_AFTER_PREPARE,
    INSTALLER_TXN_FAULT_MID_PTABLE_WRITE,
    INSTALLER_TXN_FAULT_MID_BOOT_STAGE,
    INSTALLER_TXN_FAULT_VERIFY_FAIL,
    INSTALLER_TXN_FAULT_USER_CANCEL
} installer_txn_fault_t;

/* Pre-Image Sector Snapshot for Atomic Rollback */
typedef struct installer_txn_undo_sector {
    uint64_t lba;
    uint8_t  data[INSTALLER_SECTOR_SIZE];
} installer_txn_undo_sector_t;

/* SHA-256-Sealed Write-Ahead Recovery Journal */
typedef struct installer_txn_journal {
    uint32_t magic;
    uint64_t txn_id;
    installer_txn_state_t state;
    installer_table_kind_t table_kind;
    uint32_t sector_size;
    uint64_t total_sectors;
    uint32_t undo_count;
    uint32_t sectors_restored;
    uint8_t  plan_sha256[SHA256_DIGEST_SIZE];
    uint8_t  pre_image_sha256[SHA256_DIGEST_SIZE];
    uint8_t  post_image_sha256[SHA256_DIGEST_SIZE];
    installer_txn_undo_sector_t undo_sectors[INSTALLER_TXN_MAX_UNDO_SECTORS];
    uint8_t  journal_sha256[SHA256_DIGEST_SIZE];
} installer_txn_journal_t;

/* Transaction Execution Request (Explicit Confirmation + TOCTOU Binding) */
typedef struct installer_txn_request {
    bool     design_security_approved;
    bool     user_confirmed;
    char     confirm_token[32];
    uint8_t  expected_plan_sha256[SHA256_DIGEST_SIZE];
    installer_txn_fault_t fault_point;
    bool     auto_recover_on_failure;
} installer_txn_request_t;

/* Transaction Execution & Recovery Result */
typedef struct installer_txn_result {
    uint64_t txn_id;
    int      status_code;
    installer_txn_state_t final_state;
    bool     rolled_back;
    bool     image_restored_byte_exact;
    uint32_t undo_sectors_captured;
    uint32_t undo_sectors_restored;
    uint8_t  final_image_sha256[SHA256_DIGEST_SIZE];
    char     detail[128];
} installer_txn_result_t;

/* Installer Transaction Engine Context */
typedef struct installer_txn_ctx {
    uint32_t magic;
    uint64_t next_txn_id;
    installer_txn_journal_t journal;
    spinlock_t lock;
} installer_txn_ctx_t;

/* Transaction Lifecycle & Crash Recovery API */
int installer_txn_ctx_init(installer_txn_ctx_t *ctx);

int installer_txn_verify_journal(const installer_txn_journal_t *journal);

int installer_txn_execute(installer_txn_ctx_t *ctx,
                          installer_part_sim_t *sim,
                          const installer_plan_preview_t *preview,
                          const installer_backup_gate_verdict_t *gate,
                          const installer_txn_request_t *req,
                          installer_txn_result_t *out_result);

int installer_txn_recover(installer_txn_ctx_t *ctx,
                          installer_part_sim_t *sim,
                          installer_txn_result_t *out_result);

#endif /* ZEFITE_INSTALLER_INSTALLER_TXN_H */
