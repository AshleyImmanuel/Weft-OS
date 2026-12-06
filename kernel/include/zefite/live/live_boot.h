#ifndef ZEFITE_LIVE_BOOT_H
#define ZEFITE_LIVE_BOOT_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/drivers/device.h"
#include "zefite/live/usb_gpt.h"
#include "zefite/live/usb_esp.h"
#include "zefite/live/live_manifest.h"
#include "zefite/live/live_policy.h"

#define LIVE_USB_DEFAULT_SECTORS        131072U /* 64 MiB */
#define LIVE_USB_MAX_IMAGE_BYTES        (UINT64_C(256) * 1024 * 1024)
#define LIVE_USB_DEFAULT_ESP_MB         34U     /* >= 65525 clusters at 512B/cluster -> true FAT32 */
#define LIVE_USB_DEFAULT_SECTOR_SIZE    512U
#define LIVE_USB_DEFAULT_BLOCK_SIZE     1024U
#define LIVE_USB_DEFAULT_LABEL          "ZEFITE_LIVE"
#define LIVE_USB_DETERMINISTIC_TIME     1700000000U

typedef enum live_boot_state {
    LIVE_STATE_UNINIT               = 0,
    LIVE_STATE_PROBING_MEDIA        = 1,
    LIVE_STATE_VALIDATING_GPT_ESP   = 2,
    LIVE_STATE_VALIDATING_MANIFEST  = 3,
    LIVE_STATE_ENFORCING_RO_INTERNAL = 4,
    LIVE_STATE_MOUNTING_LIVE_ROOT   = 5,
    LIVE_STATE_READY                = 6,
    LIVE_STATE_RECOVERY_NEEDED      = 7,
    LIVE_STATE_RECOVERY_MODE        = 8,
    LIVE_STATE_FAILED               = 9
} live_boot_state_t;

typedef enum live_recovery_reason {
    LIVE_REC_NONE                = 0,
    LIVE_REC_NO_LIVE_MEDIA       = 1,
    LIVE_REC_IO_ERROR            = 2,
    LIVE_REC_CORRUPT_PRIMARY_GPT = 3,
    LIVE_REC_CORRUPT_BACKUP_GPT  = 4,
    LIVE_REC_CORRUPT_ESP         = 5,
    LIVE_REC_MISSING_EFI         = 6,
    LIVE_REC_CORRUPT_MANIFEST    = 7,
    LIVE_REC_KERNEL_HASH_MISMATCH = 8,
    LIVE_REC_ROOT_FS_INVALID     = 9
} live_recovery_reason_t;

typedef struct live_usb_config {
    uint32_t       total_sectors;
    uint32_t       sector_size;
    uint32_t       esp_size_mb;
    uint32_t       block_size;
    const char    *volume_label;
    const char    *source_revision;
    bool           deterministic;
    uint32_t       fixed_timestamp;
    const uint8_t *efi_payload;
    size_t         efi_payload_size;
    const uint8_t *kernel_payload;
    size_t         kernel_payload_size;
    const char    *boot_cmdline;
} live_usb_config_t;

typedef struct live_boot_ctx {
    live_boot_state_t      state;
    live_recovery_reason_t recovery_reason;
    int                    last_error;
    bool                   gpt_repaired_from_backup;
    bool                   ro_internal_enforced;
    bool                   live_root_verified;
    gpt_layout_info_t      gpt;
    esp_info_t             esp;
    live_usb_manifest_t    manifest;
    char                   diagnostic_msg[256];
    char                   recovery_hint[256];
} live_boot_ctx_t;

/* Initialize live USB image configuration with 64 MiB UEFI GPT+FAT32+Ext2 defaults */
void live_usb_config_init_default(live_usb_config_t *cfg);

/* Create a complete deterministic UEFI GPT + FAT32/16 ESP + Ext2 Live USB disk image in memory */
int live_usb_image_create(const live_usb_config_t *cfg, uint8_t *disk_buf,
                          size_t disk_buf_size, live_usb_manifest_t *out_manifest,
                          char out_image_sha256[SHA256_HEX_STRING_SIZE]);

/* Verify GPT, ESP, manifest CRC, BOOTX64.EFI hash, and /boot/kernel.bin hash on raw disk image */
int live_usb_image_verify(const uint8_t *disk_buf, size_t disk_buf_size,
                          live_usb_manifest_t *out_manifest,
                          char out_image_sha256[SHA256_HEX_STRING_SIZE]);

/* Image integrity plus a kernel payload and a file-backed executable EFI entry point. */
int live_usb_image_check_boot_inputs(const uint8_t *disk_buf, size_t disk_buf_size,
                                     live_usb_manifest_t *out_manifest,
                                     char out_image_sha256[SHA256_HEX_STRING_SIZE]);

/* Initialize live boot & recovery state machine context */
void live_boot_ctx_init(live_boot_ctx_t *ctx);

/* Probe live media device, verify GPT/ESP/manifest/kernel, and enforce RO internal disk policy */
int live_boot_probe_and_verify(live_boot_ctx_t *ctx, device_t *usb_dev,
                               live_policy_state_t *policy,
                               device_t **internal_disks, size_t internal_count);

/* Attempt non-destructive backup GPT recovery on writable disposable media */
int live_boot_recover_gpt_from_backup(live_boot_ctx_t *ctx, device_t *usb_dev,
                                      bool allow_disposable_repair);

/* Format secret-free diagnostic and recovery guidance string */
int live_boot_format_diagnostics(const live_boot_ctx_t *ctx, char *out_buf, size_t buf_size);

/* Human-readable state and recovery reason labels */
const char *live_boot_state_name(live_boot_state_t state);
const char *live_recovery_reason_name(live_recovery_reason_t reason);

#endif /* ZEFITE_LIVE_BOOT_H */
