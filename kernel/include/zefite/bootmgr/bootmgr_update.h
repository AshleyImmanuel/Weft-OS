#ifndef ZEFITE_BOOTMGR_UPDATE_H
#define ZEFITE_BOOTMGR_UPDATE_H

#include "zefite/bootmgr/bootmgr.h"

typedef struct bootmgr_update_request {
    app_contract_version_t target_version;
    char new_primary_efi_path[BOOTMGR_PATH_MAX];
    char new_recovery_efi_path[BOOTMGR_PATH_MAX];
    uint32_t esp_delta_bytes;
    bool touches_external_entries;
    bool allow_downgrade;
} bootmgr_update_request_t;

typedef struct bootmgr_update_compat_report {
    bool compatible;
    bool zefite_present;
    bool preserves_external_entries;
    bool preserves_recovery_route;
    bool sufficient_esp_space;
    uint32_t required_esp_bytes;
    uint32_t available_esp_bytes;
    int denial_code;
    char reason[128];
} bootmgr_update_compat_report_t;

int bootmgr_update_check_compat(const bootmgr_store_t *store,
                                const bootmgr_update_request_t *req,
                                bootmgr_update_compat_report_t *out_report);

int bootmgr_update_apply_safe(bootmgr_store_t *store,
                              const bootmgr_update_request_t *req,
                              const bootmgr_txn_opts_t *opts,
                              bootmgr_txn_result_t *out_res);

#endif /* ZEFITE_BOOTMGR_UPDATE_H */
