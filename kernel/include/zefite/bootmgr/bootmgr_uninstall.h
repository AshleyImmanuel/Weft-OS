#ifndef ZEFITE_BOOTMGR_UNINSTALL_H
#define ZEFITE_BOOTMGR_UNINSTALL_H

#include "zefite/bootmgr/bootmgr.h"

#define BOOTMGR_UNINSTALL_CONFIRM_TOKEN "CONFIRM_UNINSTALL_ZEFITE"

typedef struct bootmgr_uninstall_plan {
    bool zefite_present;
    uint32_t entries_to_remove;
    uint32_t external_entries_preserved;
    uint32_t restored_default_id;
    uint32_t reclaimed_esp_bytes;
    bool recovery_route_intact;
    char summary[128];
} bootmgr_uninstall_plan_t;

int bootmgr_uninstall_preview(const bootmgr_store_t *store,
                              bootmgr_uninstall_plan_t *out_plan);

int bootmgr_uninstall_execute(bootmgr_store_t *store,
                              bool explicit_confirmed,
                              const char *confirm_token,
                              const bootmgr_txn_opts_t *opts,
                              bootmgr_txn_result_t *out_res);

#endif /* ZEFITE_BOOTMGR_UNINSTALL_H */
