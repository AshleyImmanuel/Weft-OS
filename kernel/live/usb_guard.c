#include "zefite/live/usb_guard.h"
#include "zefite/lib/kstring.h"

static bool str_starts_with_ci(const char *s, const char *prefix) {
    if (!s || !prefix) return false;
    while (*prefix != '\0') {
        char a = *s++;
        char b = *prefix++;
        if (a >= 'A' && a <= 'Z') a = (char)(a + ('a' - 'A'));
        if (b >= 'A' && b <= 'Z') b = (char)(b + ('a' - 'A'));
        if (a != b) return false;
    }
    return true;
}

static bool str_ends_with_ci(const char *s, const char *suffix) {
    if (!s || !suffix) return false;
    size_t slen = kstrlen(s);
    size_t xlen = kstrlen(suffix);
    if (slen < xlen) return false;
    return str_starts_with_ci(s + (slen - xlen), suffix);
}

static int set_decision(usb_guard_decision_t *out, bool allowed, int err,
                        usb_guard_reason_t reason, const char *msg) {
    if (out) {
        out->allowed = allowed;
        out->error_code = err;
        out->reason_code = reason;
        kstrlcpy(out->reason_msg, msg ? msg : "", sizeof(out->reason_msg));
    }
    return err;
}

void usb_guard_policy_init_default(usb_guard_policy_t *policy) {
    if (!policy) return;
    kmemset(policy, 0, sizeof(*policy));
    policy->require_removable = true;
    policy->allow_file_image = true;
    policy->require_disposable_or_owner_ack = true;
    policy->owner_authorized_real_usb = false;
    policy->min_capacity_bytes = 12ULL * 1024ULL * 1024ULL; /* 12 MiB minimum */
    policy->max_capacity_bytes = USB_GUARD_DEFAULT_MAX_BYTES;
}

int usb_guard_classify_device_path(const char *path, uint64_t capacity_bytes,
                                   usb_target_descriptor_t *out_desc) {
    if (!path || !out_desc || path[0] == '\0') {
        return -EINVAL;
    }

    kmemset(out_desc, 0, sizeof(*out_desc));
    kstrlcpy(out_desc->device_id, path, sizeof(out_desc->device_id));
    out_desc->capacity_bytes = capacity_bytes;
    out_desc->sector_size = 512U;

    /* Raw Windows physical disk or POSIX block paths are never auto-classified as safe file images */
    if (str_starts_with_ci(path, "\\\\.\\PhysicalDrive") ||
        str_starts_with_ci(path, "\\\\.\\GLOBALROOT") ||
        str_starts_with_ci(path, "/dev/sda") ||
        str_starts_with_ci(path, "/dev/nvme") ||
        str_starts_with_ci(path, "/dev/vd") ||
        str_starts_with_ci(path, "/dev/hd")) {
        out_desc->bus_type = str_starts_with_ci(path, "/dev/nvme") ? USB_BUS_NVME : USB_BUS_SATA;
        out_desc->is_internal = true;
        out_desc->is_removable = false;
        out_desc->is_system_or_boot_disk = true;
        out_desc->is_disposable_media = false;
        kstrlcpy(out_desc->model, "HOST_FIXED_BLOCK_DEVICE", sizeof(out_desc->model));
        return EOK;
    }

    if (str_starts_with_ci(path, "/dev/sd") || str_starts_with_ci(path, "usb:")) {
        out_desc->bus_type = USB_BUS_USB;
        out_desc->is_internal = false;
        out_desc->is_removable = true;
        out_desc->is_system_or_boot_disk = false;
        out_desc->is_disposable_media = false; /* Requires explicit disposable + owner auth */
        kstrlcpy(out_desc->model, "USB_BLOCK_CANDIDATE", sizeof(out_desc->model));
        return EOK;
    }

    if (str_ends_with_ci(path, ".img") || str_ends_with_ci(path, ".raw") ||
        str_ends_with_ci(path, ".bin") || str_starts_with_ci(path, "file:")) {
        out_desc->bus_type = USB_BUS_FILE_IMAGE;
        out_desc->is_internal = false;
        out_desc->is_removable = true;
        out_desc->is_system_or_boot_disk = false;
        out_desc->is_disposable_media = true;
        kstrlcpy(out_desc->model, "DISPOSABLE_IMAGE_FILE", sizeof(out_desc->model));
        return EOK;
    }

    out_desc->bus_type = USB_BUS_UNKNOWN;
    out_desc->is_internal = true;
    out_desc->is_removable = false;
    out_desc->is_disposable_media = false;
    kstrlcpy(out_desc->model, "UNCLASSIFIED_TARGET", sizeof(out_desc->model));
    return EOK;
}

int usb_guard_evaluate_target(const usb_target_descriptor_t *target,
                              const usb_guard_policy_t *policy,
                              uint64_t image_bytes,
                              usb_guard_decision_t *out_decision) {
    if (!target || !policy) {
        return set_decision(out_decision, false, -EINVAL, USB_GUARD_ERR_NULL,
                            "Refused: NULL target or guard policy");
    }

    if (target->device_id[0] == '\0') {
        return set_decision(out_decision, false, -EINVAL, USB_GUARD_ERR_ID_MISMATCH,
                            "Refused: empty target device identifier");
    }

    if (policy->expected_target_id[0] == '\0' ||
        kstrcmp(target->device_id, policy->expected_target_id) != 0) {
        return set_decision(out_decision, false, -EACCES, USB_GUARD_ERR_ID_MISMATCH,
                            "Refused: target device_id does not match expected target");
    }

    if (kstrcmp(policy->confirm_token, USB_GUARD_CONFIRM_TOKEN) != 0) {
        return set_decision(out_decision, false, -EPERM, USB_GUARD_ERR_BAD_TOKEN,
                            "Refused: missing or invalid target confirmation token");
    }

    if (target->bus_type == USB_BUS_UNKNOWN) {
        return set_decision(out_decision, false, -ENODEV, USB_GUARD_ERR_UNKNOWN_BUS,
                            "Refused: unknown target bus type");
    }

    if (target->is_system_or_boot_disk) {
        return set_decision(out_decision, false, -EPERM, USB_GUARD_ERR_SYSTEM_DISK,
                            "Refused: target is flagged as host/system boot disk");
    }

    if (target->is_internal ||
        target->bus_type == USB_BUS_NVME ||
        target->bus_type == USB_BUS_SATA ||
        target->bus_type == USB_BUS_ATA) {
        return set_decision(out_decision, false, -EPERM, USB_GUARD_ERR_INTERNAL_DISK,
                            "Refused: target is an internal fixed disk");
    }

    if (target->has_mounted_partitions) {
        return set_decision(out_decision, false, -EBUSY, USB_GUARD_ERR_MOUNTED,
                            "Refused: target has active mounted partitions");
    }

    if (target->bus_type == USB_BUS_FILE_IMAGE) {
        if (!policy->allow_file_image) {
            return set_decision(out_decision, false, -EPERM, USB_GUARD_ERR_NOT_REMOVABLE,
                                "Refused: file-image targets disallowed by policy");
        }
    } else {
        if (policy->require_removable && !target->is_removable) {
            return set_decision(out_decision, false, -EPERM, USB_GUARD_ERR_NOT_REMOVABLE,
                                "Refused: target is not marked removable");
        }
        if (target->bus_type == USB_BUS_USB && !policy->owner_authorized_real_usb) {
            return set_decision(out_decision, false, -EPERM, USB_GUARD_ERR_NO_OWNER_AUTH,
                                "Refused: physical USB write requires explicit owner authorization");
        }
    }

    if (policy->require_disposable_or_owner_ack && !target->is_disposable_media) {
        return set_decision(out_decision, false, -EPERM, USB_GUARD_ERR_NOT_DISPOSABLE,
                            "Refused: target media is not verified disposable");
    }

    if (target->capacity_bytes < image_bytes || target->capacity_bytes < policy->min_capacity_bytes) {
        return set_decision(out_decision, false, -ENOSPC, USB_GUARD_ERR_TOO_SMALL,
                            "Refused: target capacity smaller than required image size");
    }

    if (policy->max_capacity_bytes > 0 && target->capacity_bytes > policy->max_capacity_bytes) {
        return set_decision(out_decision, false, -EFBIG, USB_GUARD_ERR_TOO_LARGE,
                            "Refused: target capacity exceeds removable safety ceiling");
    }

    return set_decision(out_decision, true, EOK, USB_GUARD_OK,
                        "Target verified safe for disposable live image write");
}
