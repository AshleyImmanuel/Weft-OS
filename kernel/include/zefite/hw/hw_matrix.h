#ifndef ZEFITE_HW_MATRIX_H
#define ZEFITE_HW_MATRIX_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"

#define HW_MATRIX_MAX_ENTRIES   32U
#define HW_MATRIX_ID_MAX        32U
#define HW_MATRIX_NAME_MAX      48U
#define HW_MATRIX_DRIVER_MAX    24U
#define HW_MATRIX_TEXT_MAX      96U

typedef enum hw_support_state {
    HW_SUPPORT_UNVERIFIED  = 0,
    HW_SUPPORT_TESTED      = 1,
    HW_SUPPORT_PARTIAL     = 2,
    HW_SUPPORT_UNSUPPORTED = 3
} hw_support_state_t;

typedef enum hw_component_class {
    HW_COMP_PLATFORM = 0,
    HW_COMP_DISPLAY  = 1,
    HW_COMP_INPUT    = 2,
    HW_COMP_NET      = 3,
    HW_COMP_STORAGE  = 4,
    HW_COMP_POWER    = 5,
    HW_COMP_AUDIO    = 6,
    HW_COMP_BUS      = 7
} hw_component_class_t;

typedef struct hw_matrix_entry {
    char target_id[HW_MATRIX_ID_MAX];
    char machine_name[HW_MATRIX_NAME_MAX];
    hw_component_class_t comp_class;
    hw_support_state_t state;
    uint16_t vendor_id;
    uint16_t device_id;
    char driver_name[HW_MATRIX_DRIVER_MAX];
    char evidence[HW_MATRIX_TEXT_MAX];
    char known_issue[HW_MATRIX_TEXT_MAX];
    int last_err;
    uint64_t last_probe_ms;
    uint32_t pass_count;
    uint32_t fail_count;
    bool in_use;
} hw_matrix_entry_t;

typedef struct hw_matrix_counts {
    size_t total;
    size_t tested;
    size_t partial;
    size_t unsupported;
    size_t unverified;
} hw_matrix_counts_t;

typedef struct hw_matrix {
    bool initialized;
    hw_matrix_entry_t entries[HW_MATRIX_MAX_ENTRIES];
    size_t count;
    spinlock_t lock;
} hw_matrix_t;

int hw_matrix_init(hw_matrix_t *matrix);
int hw_matrix_load_defaults(hw_matrix_t *matrix);
int hw_matrix_register(hw_matrix_t *matrix, const hw_matrix_entry_t *entry);
int hw_matrix_update_state(hw_matrix_t *matrix,
                           const char *target_id,
                           hw_support_state_t state,
                           int last_err,
                           const char *evidence,
                           const char *known_issue,
                           uint64_t timestamp_ms);

const hw_matrix_entry_t *hw_matrix_find(const hw_matrix_t *matrix, const char *target_id);
const hw_matrix_entry_t *hw_matrix_find_by_pci(const hw_matrix_t *matrix,
                                               uint16_t vendor_id,
                                               uint16_t device_id);

/*
 * Check whether a target hardware entry is usable.
 * Returns EOK for TESTED/PARTIAL, -ENOTSUP for UNSUPPORTED,
 * -EAGAIN for UNVERIFIED, and -ENOENT if not registered.
 */
int hw_matrix_check_supported(const hw_matrix_t *matrix,
                              const char *target_id,
                              hw_support_state_t *out_state);

int hw_matrix_get_counts(const hw_matrix_t *matrix, hw_matrix_counts_t *out_counts);
int hw_matrix_format_summary(const hw_matrix_t *matrix, char *buf, size_t max_len);

const char *hw_support_state_name(hw_support_state_t state);
const char *hw_component_class_name(hw_component_class_t comp_class);

/* Global matrix instance used by kernel hardware probe */
hw_matrix_t *hw_matrix_global(void);

#endif /* ZEFITE_HW_MATRIX_H */
