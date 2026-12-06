#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zefite/hw/hw_matrix.h"

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while (0)

static void test_defaults_and_counts(void) {
    hw_matrix_t matrix;
    TEST_ASSERT(hw_matrix_init(&matrix) == EOK);
    TEST_ASSERT(hw_matrix_load_defaults(&matrix) == EOK);

    hw_matrix_counts_t counts;
    TEST_ASSERT(hw_matrix_get_counts(&matrix, &counts) == EOK);
    TEST_ASSERT(counts.total == 12);
    TEST_ASSERT(counts.tested >= 6);
    TEST_ASSERT(counts.partial >= 2);
    TEST_ASSERT(counts.unsupported >= 2);
    TEST_ASSERT(counts.unverified >= 1);

    hw_support_state_t st = HW_SUPPORT_UNVERIFIED;
    TEST_ASSERT(hw_matrix_check_supported(&matrix, "qemu-virtio-net", &st) == EOK);
    TEST_ASSERT(st == HW_SUPPORT_TESTED);

    TEST_ASSERT(hw_matrix_check_supported(&matrix, "acpi-pm-fadt", &st) == EOK);
    TEST_ASSERT(st == HW_SUPPORT_PARTIAL);

    TEST_ASSERT(hw_matrix_check_supported(&matrix, "nvme-pcie", &st) == -ENOTSUP);
    TEST_ASSERT(st == HW_SUPPORT_UNSUPPORTED);

    TEST_ASSERT(hw_matrix_check_supported(&matrix, "baremetal-laptop-x64", &st) == -EAGAIN);
    TEST_ASSERT(st == HW_SUPPORT_UNVERIFIED);

    TEST_ASSERT(hw_matrix_check_supported(&matrix, "nonexistent-hw", &st) == -ENOENT);
}

static void test_pci_lookup_and_updates(void) {
    hw_matrix_t matrix;
    TEST_ASSERT(hw_matrix_init(&matrix) == EOK);
    TEST_ASSERT(hw_matrix_load_defaults(&matrix) == EOK);

    const hw_matrix_entry_t *e = hw_matrix_find_by_pci(&matrix, 0x1AF4, 0x1000);
    TEST_ASSERT(e != NULL);
    TEST_ASSERT(strcmp(e->target_id, "qemu-virtio-net") == 0);
    TEST_ASSERT(hw_matrix_find_by_pci(&matrix, 0, 0) == NULL);

    TEST_ASSERT(hw_matrix_update_state(&matrix, "acpi-pm-fadt", HW_SUPPORT_TESTED,
                                       EOK, "Verified on QEMU q35", "None", 1234ULL) == EOK);
    e = hw_matrix_find(&matrix, "acpi-pm-fadt");
    TEST_ASSERT(e != NULL);
    TEST_ASSERT(e->state == HW_SUPPORT_TESTED);
    TEST_ASSERT(e->pass_count == 1);
    TEST_ASSERT(e->last_probe_ms == 1234ULL);

    TEST_ASSERT(hw_matrix_update_state(&matrix, "missing-id", HW_SUPPORT_TESTED,
                                       EOK, "x", NULL, 10ULL) == -ENOENT);

    char summary[128];
    TEST_ASSERT(hw_matrix_format_summary(&matrix, summary, sizeof(summary)) == EOK);
    TEST_ASSERT(strstr(summary, "hw_matrix total=12") != NULL);
}

static void test_capacity_boundary(void) {
    hw_matrix_t matrix;
    TEST_ASSERT(hw_matrix_init(&matrix) == EOK);

    hw_matrix_entry_t item;
    for (size_t i = 0; i < HW_MATRIX_MAX_ENTRIES; i++) {
        memset(&item, 0, sizeof(item));
        snprintf(item.target_id, sizeof(item.target_id), "target-%u", (unsigned int)i);
        snprintf(item.machine_name, sizeof(item.machine_name), "Machine %u", (unsigned int)i);
        item.comp_class = HW_COMP_BUS;
        item.state = HW_SUPPORT_UNVERIFIED;
        TEST_ASSERT(hw_matrix_register(&matrix, &item) == EOK);
    }

    snprintf(item.target_id, sizeof(item.target_id), "overflow-target");
    TEST_ASSERT(hw_matrix_register(&matrix, &item) == -ENOSPC);

    /* Updating an existing entry still succeeds when full */
    snprintf(item.target_id, sizeof(item.target_id), "target-0");
    item.state = HW_SUPPORT_TESTED;
    TEST_ASSERT(hw_matrix_register(&matrix, &item) == EOK);
    TEST_ASSERT(hw_matrix_find(&matrix, "target-0")->state == HW_SUPPORT_TESTED);
}

int main(void) {
    printf("[test_hw_matrix] Running H05 hardware matrix unit tests...\n");
    test_defaults_and_counts();
    test_pci_lookup_and_updates();
    test_capacity_boundary();
    printf("[test_hw_matrix] ALL TESTS PASSED.\n");
    return 0;
}
