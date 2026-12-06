#ifndef ZEFITE_LIVE_USB_GUARD_H
#define ZEFITE_LIVE_USB_GUARD_H

#include "zefite/types.h"
#include "zefite/errno.h"

#define USB_GUARD_CONFIRM_TOKEN     "CONFIRM_DISPOSABLE_TARGET"
#define USB_GUARD_DEFAULT_MAX_BYTES (128ULL * 1024ULL * 1024ULL * 1024ULL) /* 128 GiB */

typedef enum usb_target_bus {
    USB_BUS_UNKNOWN    = 0,
    USB_BUS_USB        = 1,
    USB_BUS_NVME       = 2,
    USB_BUS_SATA       = 3,
    USB_BUS_ATA        = 4,
    USB_BUS_VIRTIO     = 5,
    USB_BUS_FILE_IMAGE = 6
} usb_target_bus_t;

typedef enum usb_guard_reason {
    USB_GUARD_OK                = 0,
    USB_GUARD_ERR_NULL          = 1,
    USB_GUARD_ERR_INTERNAL_DISK = 2,
    USB_GUARD_ERR_NOT_REMOVABLE = 3,
    USB_GUARD_ERR_SYSTEM_DISK   = 4,
    USB_GUARD_ERR_MOUNTED       = 5,
    USB_GUARD_ERR_ID_MISMATCH   = 6,
    USB_GUARD_ERR_NO_OWNER_AUTH = 7,
    USB_GUARD_ERR_BAD_TOKEN     = 8,
    USB_GUARD_ERR_TOO_SMALL     = 9,
    USB_GUARD_ERR_TOO_LARGE     = 10,
    USB_GUARD_ERR_UNKNOWN_BUS   = 11,
    USB_GUARD_ERR_NOT_DISPOSABLE = 12
} usb_guard_reason_t;

typedef struct usb_target_descriptor {
    char             device_id[64];
    char             model[64];
    char             serial[64];
    usb_target_bus_t bus_type;
    bool             is_removable;
    bool             is_internal;
    bool             is_system_or_boot_disk;
    bool             has_mounted_partitions;
    bool             is_disposable_media;
    uint64_t         capacity_bytes;
    uint32_t         sector_size;
} usb_target_descriptor_t;

typedef struct usb_guard_policy {
    bool     require_removable;
    bool     allow_file_image;
    bool     require_disposable_or_owner_ack;
    bool     owner_authorized_real_usb;
    char     expected_target_id[64];
    char     confirm_token[32];
    uint64_t min_capacity_bytes;
    uint64_t max_capacity_bytes;
} usb_guard_policy_t;

typedef struct usb_guard_decision {
    bool               allowed;
    int                error_code;
    usb_guard_reason_t reason_code;
    char               reason_msg[128];
} usb_guard_decision_t;

/* Initialize safe fail-closed wrong-target guard defaults (disposable files ok, real USB gated) */
void usb_guard_policy_init_default(usb_guard_policy_t *policy);

/* Classify a target path string conservatively (raw physical paths flagged non-file/system-risk) */
int usb_guard_classify_device_path(const char *path, uint64_t capacity_bytes,
                                   usb_target_descriptor_t *out_desc);

/* Evaluate whether writing an image of image_bytes to target is safe under policy */
int usb_guard_evaluate_target(const usb_target_descriptor_t *target,
                              const usb_guard_policy_t *policy,
                              uint64_t image_bytes,
                              usb_guard_decision_t *out_decision);

#endif /* ZEFITE_LIVE_USB_GUARD_H */
