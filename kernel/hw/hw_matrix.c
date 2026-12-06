#include "zefite/hw/hw_matrix.h"
#include "zefite/lib/kstring.h"

static hw_matrix_t g_hw_matrix;

static void matrix_copy_str(char *dst, size_t dst_sz, const char *src) {
    if (!dst || dst_sz == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    kstrlcpy(dst, src, dst_sz);
}

static const hw_matrix_entry_t *find_entry_unlocked(const hw_matrix_t *matrix, const char *target_id) {
    if (!matrix || !target_id || target_id[0] == '\0') {
        return NULL;
    }
    for (size_t i = 0; i < HW_MATRIX_MAX_ENTRIES; i++) {
        if (matrix->entries[i].in_use &&
            kstrcmp(matrix->entries[i].target_id, target_id) == 0) {
            return &matrix->entries[i];
        }
    }
    return NULL;
}

int hw_matrix_init(hw_matrix_t *matrix) {
    if (!matrix) {
        return -EINVAL;
    }
    kmemset(matrix, 0, sizeof(*matrix));
    spinlock_init(&matrix->lock);
    matrix->initialized = true;
    return EOK;
}

int hw_matrix_register(hw_matrix_t *matrix, const hw_matrix_entry_t *entry) {
    if (!matrix || !matrix->initialized || !entry || entry->target_id[0] == '\0') {
        return -EINVAL;
    }

    spinlock_acquire(&matrix->lock);

    int existing_idx = -1;
    int free_idx = -1;
    for (size_t i = 0; i < HW_MATRIX_MAX_ENTRIES; i++) {
        if (matrix->entries[i].in_use) {
            if (kstrcmp(matrix->entries[i].target_id, entry->target_id) == 0) {
                existing_idx = (int)i;
                break;
            }
        } else if (free_idx < 0) {
            free_idx = (int)i;
        }
    }

    int slot = (existing_idx >= 0) ? existing_idx : free_idx;
    if (slot < 0) {
        spinlock_release(&matrix->lock);
        return -ENOSPC;
    }

    bool was_in_use = matrix->entries[slot].in_use;
    matrix->entries[slot] = *entry;
    matrix->entries[slot].target_id[HW_MATRIX_ID_MAX - 1] = '\0';
    matrix->entries[slot].machine_name[HW_MATRIX_NAME_MAX - 1] = '\0';
    matrix->entries[slot].driver_name[HW_MATRIX_DRIVER_MAX - 1] = '\0';
    matrix->entries[slot].evidence[HW_MATRIX_TEXT_MAX - 1] = '\0';
    matrix->entries[slot].known_issue[HW_MATRIX_TEXT_MAX - 1] = '\0';
    matrix->entries[slot].in_use = true;

    if (!was_in_use) {
        matrix->count++;
    }

    spinlock_release(&matrix->lock);
    return EOK;
}

int hw_matrix_update_state(hw_matrix_t *matrix,
                           const char *target_id,
                           hw_support_state_t state,
                           int last_err,
                           const char *evidence,
                           const char *known_issue,
                           uint64_t timestamp_ms) {
    if (!matrix || !matrix->initialized || !target_id || target_id[0] == '\0') {
        return -EINVAL;
    }

    spinlock_acquire(&matrix->lock);
    hw_matrix_entry_t *found = NULL;
    for (size_t i = 0; i < HW_MATRIX_MAX_ENTRIES; i++) {
        if (matrix->entries[i].in_use &&
            kstrcmp(matrix->entries[i].target_id, target_id) == 0) {
            found = &matrix->entries[i];
            break;
        }
    }
    if (!found) {
        spinlock_release(&matrix->lock);
        return -ENOENT;
    }

    found->state = state;
    found->last_err = last_err;
    found->last_probe_ms = timestamp_ms;
    if (evidence) {
        matrix_copy_str(found->evidence, HW_MATRIX_TEXT_MAX, evidence);
    }
    if (known_issue) {
        matrix_copy_str(found->known_issue, HW_MATRIX_TEXT_MAX, known_issue);
    }
    if (last_err == EOK && (state == HW_SUPPORT_TESTED || state == HW_SUPPORT_PARTIAL)) {
        found->pass_count++;
    } else if (last_err != EOK || state == HW_SUPPORT_UNSUPPORTED) {
        found->fail_count++;
    }

    spinlock_release(&matrix->lock);
    return EOK;
}

const hw_matrix_entry_t *hw_matrix_find(const hw_matrix_t *matrix, const char *target_id) {
    return find_entry_unlocked(matrix, target_id);
}

const hw_matrix_entry_t *hw_matrix_find_by_pci(const hw_matrix_t *matrix,
                                               uint16_t vendor_id,
                                               uint16_t device_id) {
    if (!matrix || vendor_id == 0 || device_id == 0) {
        return NULL;
    }
    for (size_t i = 0; i < HW_MATRIX_MAX_ENTRIES; i++) {
        const hw_matrix_entry_t *e = &matrix->entries[i];
        if (e->in_use && e->vendor_id == vendor_id && e->device_id == device_id) {
            return e;
        }
    }
    return NULL;
}

int hw_matrix_check_supported(const hw_matrix_t *matrix,
                              const char *target_id,
                              hw_support_state_t *out_state) {
    if (!matrix || !matrix->initialized || !target_id) {
        return -EINVAL;
    }
    const hw_matrix_entry_t *entry = find_entry_unlocked(matrix, target_id);
    if (!entry) {
        if (out_state) {
            *out_state = HW_SUPPORT_UNVERIFIED;
        }
        return -ENOENT;
    }
    if (out_state) {
        *out_state = entry->state;
    }
    switch (entry->state) {
        case HW_SUPPORT_TESTED:
        case HW_SUPPORT_PARTIAL:
            return EOK;
        case HW_SUPPORT_UNSUPPORTED:
            return -ENOTSUP;
        case HW_SUPPORT_UNVERIFIED:
        default:
            return -EAGAIN;
    }
}

int hw_matrix_get_counts(const hw_matrix_t *matrix, hw_matrix_counts_t *out_counts) {
    if (!matrix || !matrix->initialized || !out_counts) {
        return -EINVAL;
    }
    kmemset(out_counts, 0, sizeof(*out_counts));
    for (size_t i = 0; i < HW_MATRIX_MAX_ENTRIES; i++) {
        const hw_matrix_entry_t *e = &matrix->entries[i];
        if (!e->in_use) {
            continue;
        }
        out_counts->total++;
        switch (e->state) {
            case HW_SUPPORT_TESTED:
                out_counts->tested++;
                break;
            case HW_SUPPORT_PARTIAL:
                out_counts->partial++;
                break;
            case HW_SUPPORT_UNSUPPORTED:
                out_counts->unsupported++;
                break;
            case HW_SUPPORT_UNVERIFIED:
            default:
                out_counts->unverified++;
                break;
        }
    }
    return EOK;
}

int hw_matrix_format_summary(const hw_matrix_t *matrix, char *buf, size_t max_len) {
    if (!matrix || !buf || max_len == 0) {
        return -EINVAL;
    }
    hw_matrix_counts_t counts;
    int rc = hw_matrix_get_counts(matrix, &counts);
    if (rc != EOK) {
        return rc;
    }
    ksnprintf(buf, max_len,
              "hw_matrix total=%u tested=%u partial=%u unsupported=%u unverified=%u",
              (unsigned int)counts.total,
              (unsigned int)counts.tested,
              (unsigned int)counts.partial,
              (unsigned int)counts.unsupported,
              (unsigned int)counts.unverified);
    return EOK;
}

static int reg_default_entry(hw_matrix_t *matrix,
                             const char *id,
                             const char *machine,
                             hw_component_class_t cls,
                             hw_support_state_t state,
                             uint16_t vid,
                             uint16_t did,
                             const char *driver,
                             const char *evidence,
                             const char *issue) {
    hw_matrix_entry_t e;
    kmemset(&e, 0, sizeof(e));
    matrix_copy_str(e.target_id, sizeof(e.target_id), id);
    matrix_copy_str(e.machine_name, sizeof(e.machine_name), machine);
    e.comp_class = cls;
    e.state = state;
    e.vendor_id = vid;
    e.device_id = did;
    matrix_copy_str(e.driver_name, sizeof(e.driver_name), driver);
    matrix_copy_str(e.evidence, sizeof(e.evidence), evidence);
    matrix_copy_str(e.known_issue, sizeof(e.known_issue), issue);
    e.last_err = (state == HW_SUPPORT_UNSUPPORTED) ? -ENOTSUP : EOK;
    return hw_matrix_register(matrix, &e);
}

int hw_matrix_load_defaults(hw_matrix_t *matrix) {
    if (!matrix || !matrix->initialized) {
        return -EINVAL;
    }

    int rc = EOK;
    rc |= reg_default_entry(matrix, "host-test-env", "Host C17 Unit/Integration Harness",
                            HW_COMP_PLATFORM, HW_SUPPORT_TESTED, 0, 0, "host_test",
                            "ZEFITE_HOST_TEST unit/integration suites", "None");
    rc |= reg_default_entry(matrix, "qemu-fb0", "QEMU x86_64 Standard VGA/GOP Framebuffer",
                            HW_COMP_DISPLAY, HW_SUPPORT_TESTED, 0x1234, 0x1111, "fb0",
                            "Double-buffered BGRA8888 surface & damage flush", "No HDR/VRR");
    rc |= reg_default_entry(matrix, "qemu-vinput-kbd", "QEMU Virtual/PS2 Keyboard",
                            HW_COMP_INPUT, HW_SUPPORT_TESTED, 0, 0, "vinput",
                            "Bounded 64-event ring buffer + PS/2 decoder", "No USB HID boot");
    rc |= reg_default_entry(matrix, "qemu-vinput-mouse", "QEMU Virtual/PS2 Mouse",
                            HW_COMP_INPUT, HW_SUPPORT_TESTED, 0, 0, "vinput",
                            "Relative motion + 3-byte PS/2 packet decoder", "No multitouch");
    rc |= reg_default_entry(matrix, "qemu-virtio-net", "QEMU VirtIO-Net Paravirtual NIC",
                            HW_COMP_NET, HW_SUPPORT_TESTED, 0x1AF4, 0x1000, "virtio_net",
                            "Single-path virtqueue TX/RX + link state", "Single active path");
    rc |= reg_default_entry(matrix, "qemu-ata-pio", "QEMU IDE/ATA PIO Primary Disk",
                            HW_COMP_STORAGE, HW_SUPPORT_TESTED, 0x8086, 0x7010, "ata",
                            "RO identification + bcache + MBR probe", "PIO mode only");
    rc |= reg_default_entry(matrix, "qemu-vblk-ram", "Virtual Block Device (vblk)",
                            HW_COMP_STORAGE, HW_SUPPORT_TESTED, 0, 0, "vblk",
                            "Fault injection + RO/write guard verified", "In-memory only");
    rc |= reg_default_entry(matrix, "acpi-pm-fadt", "QEMU/PC ACPI S5 & 8042 Reset",
                            HW_COMP_POWER, HW_SUPPORT_PARTIAL, 0, 0, "hw_power",
                            "Crash-safe flush + marker verified in host sim", "QEMU hardware run pending");
    rc |= reg_default_entry(matrix, "virt-pcm-audio", "Virtual PCM Audio Sink",
                            HW_COMP_AUDIO, HW_SUPPORT_PARTIAL, 0, 0, "gp_audio",
                            "Virtual PCM ring validated in Stage H", "AC97/HDA/virtio-snd deferred");
    rc |= reg_default_entry(matrix, "nvme-pcie", "NVMe PCIe Storage Controller",
                            HW_COMP_STORAGE, HW_SUPPORT_UNSUPPORTED, 0x1B36, 0x0010, "none",
                            "Explicit refusal; no NVMe queue driver", "NVMe unsupported");
    rc |= reg_default_entry(matrix, "wifi-generic", "Generic 802.11 Wi-Fi Adapter",
                            HW_COMP_NET, HW_SUPPORT_UNSUPPORTED, 0x8086, 0x2723, "none",
                            "Explicit refusal; no firmware/802.11 stack", "Wi-Fi hardware unsupported");
    rc |= reg_default_entry(matrix, "baremetal-laptop-x64", "Physical x86_64 UEFI Reference Laptop",
                            HW_COMP_PLATFORM, HW_SUPPORT_UNVERIFIED, 0, 0, "none",
                            "Not yet run on bare metal", "Awaiting H02/H03/H12 gate");

    return (rc == EOK) ? EOK : -EIO;
}

const char *hw_support_state_name(hw_support_state_t state) {
    switch (state) {
        case HW_SUPPORT_TESTED:      return "TESTED";
        case HW_SUPPORT_PARTIAL:     return "PARTIAL";
        case HW_SUPPORT_UNSUPPORTED: return "UNSUPPORTED";
        case HW_SUPPORT_UNVERIFIED:
        default:                     return "UNVERIFIED";
    }
}

const char *hw_component_class_name(hw_component_class_t comp_class) {
    switch (comp_class) {
        case HW_COMP_PLATFORM: return "PLATFORM";
        case HW_COMP_DISPLAY:  return "DISPLAY";
        case HW_COMP_INPUT:    return "INPUT";
        case HW_COMP_NET:      return "NET";
        case HW_COMP_STORAGE:  return "STORAGE";
        case HW_COMP_POWER:    return "POWER";
        case HW_COMP_AUDIO:    return "AUDIO";
        case HW_COMP_BUS:      return "BUS";
        default:               return "UNKNOWN";
    }
}

hw_matrix_t *hw_matrix_global(void) {
    if (!g_hw_matrix.initialized) {
        hw_matrix_init(&g_hw_matrix);
        hw_matrix_load_defaults(&g_hw_matrix);
    }
    return &g_hw_matrix;
}
