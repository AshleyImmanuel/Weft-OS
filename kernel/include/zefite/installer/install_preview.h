#ifndef ZEFITE_INSTALLER_INSTALL_PREVIEW_H
#define ZEFITE_INSTALLER_INSTALL_PREVIEW_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/lib/sha256.h"
#include "zefite/installer/disk_inventory.h"

/* Plan Preview Limits (INVARIANT) */
#define INSTALLER_MAX_PLAN_STEPS       8U
#define INSTALLER_BOOT_LABEL_MAX       32U
#define INSTALLER_MIN_ROOT_BYTES       (4ULL * 1024ULL * 1024ULL)   /* 4 MiB simulator floor */
#define INSTALLER_MIN_ESP_BYTES        (2ULL * 1024ULL * 1024ULL)   /* 2 MiB simulator ESP floor */
#define INSTALLER_DEFAULT_ESP_BYTES    (4ULL * 1024ULL * 1024ULL)

/* Deterministic Plan Operation Kind */
typedef enum installer_plan_op {
    INSTALLER_OP_NONE = 0,
    INSTALLER_OP_VERIFY_EXISTING_ESP,
    INSTALLER_OP_CREATE_ESP_PARTITION,
    INSTALLER_OP_CREATE_ZEFITE_PARTITION,
    INSTALLER_OP_STAGE_EXT2_LAYOUT,
    INSTALLER_OP_REGISTER_BOOT_ENTRY
} installer_plan_op_t;

/* Plan Risk Flags */
#define INSTALLER_RISK_NONE                  0U
#define INSTALLER_RISK_PARTITION_TABLE_WRITE (1U << 0)
#define INSTALLER_RISK_ESP_MODIFICATION      (1U << 1)
#define INSTALLER_RISK_BOOT_ENTRY_ADD        (1U << 2)
#define INSTALLER_RISK_FOREIGN_OS_PRESENT    (1U << 3)
#define INSTALLER_RISK_NO_EXISTING_ESP       (1U << 4)
#define INSTALLER_RISK_AMBIGUOUS_LAYOUT      (1U << 5)
#define INSTALLER_RISK_ENCRYPTED_PRESENT     (1U << 6)
#define INSTALLER_RISK_INSUFFICIENT_SPACE    (1U << 7)

/* Caller Request for Side-Effect-Free Plan Calculation */
typedef struct installer_plan_request {
    char     target_disk_id[INSTALLER_DISK_ID_MAX];
    uint64_t requested_root_bytes;
    uint64_t requested_esp_bytes;
    bool     create_esp_if_missing;
    bool     preserve_existing_os;
    char     boot_label[INSTALLER_BOOT_LABEL_MAX];
} installer_plan_request_t;

/* Single Planned Step */
typedef struct installer_plan_step {
    installer_plan_op_t op;
    uint32_t partition_index;
    uint64_t start_lba;
    uint64_t sector_count;
    uint64_t size_bytes;
    bool     destructive_to_existing;
    char     description[96];
} installer_plan_step_t;

/* Deterministic Side-Effect-Free Install Plan Preview */
typedef struct installer_plan_preview {
    int      status_code;
    bool     feasible;
    char     target_disk_id[INSTALLER_DISK_ID_MAX];
    installer_table_kind_t table_kind;
    uint32_t sector_size;

    uint8_t  source_inventory_sha256[SHA256_DIGEST_SIZE];

    uint64_t selected_extent_start_lba;
    uint64_t selected_extent_sectors;

    bool     esp_reused;
    uint32_t esp_part_index;
    uint64_t esp_start_lba;
    uint64_t esp_sectors;

    uint32_t zefite_part_index;
    uint64_t zefite_start_lba;
    uint64_t zefite_sectors;
    uint64_t zefite_bytes;

    char     boot_entry_label[INSTALLER_BOOT_LABEL_MAX];
    uint64_t total_required_bytes;
    uint64_t available_contiguous_bytes;
    uint32_t foreign_os_part_count;

    uint32_t step_count;
    installer_plan_step_t steps[INSTALLER_MAX_PLAN_STEPS];

    uint32_t risk_flags;
    char     risk_summary[160];
    char     refusal_reason[128];

    uint8_t  plan_sha256[SHA256_DIGEST_SIZE];
} installer_plan_preview_t;

/* Read-Only Plan Calculation & Human-Readable Summary */
int installer_plan_preview_build(const installer_disk_inventory_t *inv,
                                 const installer_plan_request_t *req,
                                 installer_plan_preview_t *out_preview);

int installer_plan_preview_format(const installer_plan_preview_t *preview,
                                  char *out_buf,
                                  size_t buf_cap,
                                  size_t *out_len);

#endif /* ZEFITE_INSTALLER_INSTALL_PREVIEW_H */
