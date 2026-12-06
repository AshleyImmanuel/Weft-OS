#ifndef ZEFITE_BOOTMGR_DUALBOOT_MATRIX_H
#define ZEFITE_BOOTMGR_DUALBOOT_MATRIX_H

#include "zefite/bootmgr/bootmgr.h"

typedef enum dualboot_ptable_kind {
    DUALBOOT_PTABLE_UNKNOWN = 0,
    DUALBOOT_PTABLE_GPT,
    DUALBOOT_PTABLE_MBR,
    DUALBOOT_PTABLE_HYBRID
} dualboot_ptable_kind_t;

typedef enum dualboot_crypto_kind {
    DUALBOOT_CRYPTO_NONE = 0,
    DUALBOOT_CRYPTO_BITLOCKER,
    DUALBOOT_CRYPTO_LUKS,
    DUALBOOT_CRYPTO_FILEVAULT,
    DUALBOOT_CRYPTO_UNKNOWN_ENC
} dualboot_crypto_kind_t;

typedef struct dualboot_vm_target {
    char vm_profile_name[48];
    dualboot_ptable_kind_t ptable;
    dualboot_crypto_kind_t encryption;
    bool is_disposable_image;
    bool has_esp;
    bool esp_writable;
    uint32_t esp_capacity_bytes;
    uint32_t esp_used_bytes;
    uint64_t free_disk_bytes;
    uint64_t required_zefite_bytes;
    bool has_existing_os;
    char existing_os_label[BOOTMGR_LABEL_MAX];
    char existing_efi_path[BOOTMGR_PATH_MAX];
    bool has_firmware_recovery;
    char recovery_efi_path[BOOTMGR_PATH_MAX];
} dualboot_vm_target_t;

typedef struct dualboot_matrix_outcome {
    int status_code;
    bool refused_safely;
    bool disk_unmodified;
    bool existing_os_intact;
    bool recovery_intact;
    bool rollback_performed;
    char diagnostic[128];
} dualboot_matrix_outcome_t;

int dualboot_preflight_validate(const dualboot_vm_target_t *target,
                                dualboot_matrix_outcome_t *out_outcome);

int dualboot_execute_install_matrix(const dualboot_vm_target_t *target,
                                    bootmgr_store_t *store,
                                    const app_contract_version_t *os_ver,
                                    const bootmgr_txn_opts_t *opts,
                                    dualboot_matrix_outcome_t *out_outcome);

#endif /* ZEFITE_BOOTMGR_DUALBOOT_MATRIX_H */
