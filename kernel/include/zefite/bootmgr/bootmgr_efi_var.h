#ifndef ZEFITE_BOOTMGR_EFI_VAR_H
#define ZEFITE_BOOTMGR_EFI_VAR_H

#include "zefite/bootmgr/bootmgr.h"

/* UEFI 2.10 Boot Variable Constants (ABI INVARIANT) */
#define BOOTMGR_EFI_VAR_ATTR_NV         0x00000001U
#define BOOTMGR_EFI_VAR_ATTR_BS         0x00000002U
#define BOOTMGR_EFI_VAR_ATTR_RT         0x00000004U
#define BOOTMGR_EFI_VAR_ATTR_BOOT       (BOOTMGR_EFI_VAR_ATTR_NV | \
                                         BOOTMGR_EFI_VAR_ATTR_BS | \
                                         BOOTMGR_EFI_VAR_ATTR_RT)

#define BOOTMGR_EFI_LOAD_OPT_ACTIVE     0x00000001U
#define BOOTMGR_EFI_DP_TYPE_MEDIA       0x04U
#define BOOTMGR_EFI_DP_SUBTYPE_FILEPATH 0x04U
#define BOOTMGR_EFI_DP_TYPE_END         0x7FU
#define BOOTMGR_EFI_DP_SUBTYPE_END_ALL  0xFFU

#define BOOTMGR_EFI_BOOT_NAME_LEN       9U   /* "BootXXXX\0" */
#define BOOTMGR_EFI_LOAD_OPT_MAX_BYTES  512U

typedef struct bootmgr_efi_load_option {
    uint32_t attributes;
    char label[BOOTMGR_LABEL_MAX];
    char efi_path[BOOTMGR_PATH_MAX];
} bootmgr_efi_load_option_t;

typedef struct bootmgr_efi_var_ops {
    int (*get_variable)(void *ctx,
                        const char *name,
                        uint32_t *out_attrs,
                        void *out_buf,
                        size_t buf_cap,
                        size_t *out_len);
    int (*set_variable)(void *ctx,
                        const char *name,
                        uint32_t attrs,
                        const void *data,
                        size_t len);
    int (*delete_variable)(void *ctx, const char *name);
} bootmgr_efi_var_ops_t;

typedef struct bootmgr_efi_sync_result {
    uint32_t entries_written;
    uint32_t external_skipped;
    bool boot_order_written;
    bool rolled_back;
    int status;
} bootmgr_efi_sync_result_t;

int bootmgr_efi_format_boot_name(uint32_t entry_id, char *out, size_t cap);

int bootmgr_efi_encode_load_option(const bootmgr_efi_load_option_t *opt,
                                   uint8_t *out_buf,
                                   size_t buf_cap,
                                   size_t *out_len);

int bootmgr_efi_decode_load_option(const uint8_t *buf,
                                   size_t len,
                                   bootmgr_efi_load_option_t *out_opt);

int bootmgr_efi_encode_boot_order(const uint32_t *order,
                                  uint32_t count,
                                  uint8_t *out_buf,
                                  size_t buf_cap,
                                  size_t *out_len);

int bootmgr_efi_decode_boot_order(const uint8_t *buf,
                                  size_t len,
                                  uint32_t *out_order,
                                  uint32_t max_count,
                                  uint32_t *out_count);

int bootmgr_efi_sync_store(bootmgr_store_t *store,
                           const bootmgr_efi_var_ops_t *ops,
                           void *ctx,
                           bootmgr_efi_sync_result_t *out_res);

#endif /* ZEFITE_BOOTMGR_EFI_VAR_H */
