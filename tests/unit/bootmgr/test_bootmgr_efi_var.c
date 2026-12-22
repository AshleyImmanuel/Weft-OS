#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zefite/bootmgr/bootmgr_efi_var.h"

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while (0)

#define MAX_MOCK_VARS 24

typedef struct mock_var {
    bool active;
    char name[32];
    uint32_t attrs;
    uint8_t data[BOOTMGR_EFI_LOAD_OPT_MAX_BYTES];
    size_t len;
} mock_var_t;

typedef struct mock_efi_nvram {
    mock_var_t vars[MAX_MOCK_VARS];
    int fail_on_set_call;
    int set_calls;
    int delete_calls;
} mock_efi_nvram_t;

static mock_var_t *find_var(mock_efi_nvram_t *nv, const char *name) {
    for (size_t i = 0; i < MAX_MOCK_VARS; i++) {
        if (nv->vars[i].active && strcmp(nv->vars[i].name, name) == 0) {
            return &nv->vars[i];
        }
    }
    return NULL;
}

static int mock_get_var(void *ctx, const char *name, uint32_t *out_attrs,
                        void *out_buf, size_t buf_cap, size_t *out_len) {
    mock_efi_nvram_t *nv = (mock_efi_nvram_t *)ctx;
    mock_var_t *v = find_var(nv, name);
    if (!v) return -ENOENT;
    if (v->len > buf_cap) return -ENOSPC;
    if (out_attrs) *out_attrs = v->attrs;
    memcpy(out_buf, v->data, v->len);
    if (out_len) *out_len = v->len;
    return 0;
}

static int mock_set_var(void *ctx, const char *name, uint32_t attrs,
                        const void *data, size_t len) {
    mock_efi_nvram_t *nv = (mock_efi_nvram_t *)ctx;
    nv->set_calls++;
    if (nv->fail_on_set_call > 0 && nv->set_calls == nv->fail_on_set_call) {
        return -EIO;
    }
    if (len > BOOTMGR_EFI_LOAD_OPT_MAX_BYTES) return -ENOSPC;
    mock_var_t *v = find_var(nv, name);
    if (!v) {
        for (size_t i = 0; i < MAX_MOCK_VARS; i++) {
            if (!nv->vars[i].active) {
                v = &nv->vars[i];
                v->active = true;
                strncpy(v->name, name, sizeof(v->name) - 1U);
                v->name[sizeof(v->name) - 1U] = '\0';
                break;
            }
        }
    }
    if (!v) return -ENOSPC;
    v->attrs = attrs;
    memcpy(v->data, data, len);
    v->len = len;
    return 0;
}

static int mock_del_var(void *ctx, const char *name) {
    mock_efi_nvram_t *nv = (mock_efi_nvram_t *)ctx;
    nv->delete_calls++;
    mock_var_t *v = find_var(nv, name);
    if (!v) return -ENOENT;
    memset(v, 0, sizeof(*v));
    return 0;
}

static const bootmgr_efi_var_ops_t g_mock_ops = {
    .get_variable = mock_get_var,
    .set_variable = mock_set_var,
    .delete_variable = mock_del_var
};

static void test_boot_name_format(void) {
    char name[BOOTMGR_EFI_BOOT_NAME_LEN];
    TEST_ASSERT(bootmgr_efi_format_boot_name(0x0001U, name, sizeof(name)) == 0);
    TEST_ASSERT(strcmp(name, "Boot0001") == 0);
    TEST_ASSERT(bootmgr_efi_format_boot_name(0x01AFU, name, sizeof(name)) == 0);
    TEST_ASSERT(strcmp(name, "Boot01AF") == 0);
    TEST_ASSERT(bootmgr_efi_format_boot_name(0x10000U, name, sizeof(name)) == -EINVAL);
    TEST_ASSERT(bootmgr_efi_format_boot_name(1U, name, 4U) == -EINVAL);
    TEST_ASSERT(bootmgr_efi_format_boot_name(1U, NULL, sizeof(name)) == -EINVAL);
}

static void test_load_option_roundtrip_and_errors(void) {
    bootmgr_efi_load_option_t in;
    memset(&in, 0, sizeof(in));
    in.attributes = BOOTMGR_EFI_LOAD_OPT_ACTIVE;
    strcpy(in.label, "Zefite OS");
    strcpy(in.efi_path, "\\EFI\\zefite\\bootx64.efi");

    uint8_t buf[BOOTMGR_EFI_LOAD_OPT_MAX_BYTES];
    size_t len = 0U;
    TEST_ASSERT(bootmgr_efi_encode_load_option(&in, buf, sizeof(buf), &len) == 0);
    TEST_ASSERT(len > 12U);

    bootmgr_efi_load_option_t out;
    TEST_ASSERT(bootmgr_efi_decode_load_option(buf, len, &out) == 0);
    TEST_ASSERT(out.attributes == BOOTMGR_EFI_LOAD_OPT_ACTIVE);
    TEST_ASSERT(strcmp(out.label, in.label) == 0);
    TEST_ASSERT(strcmp(out.efi_path, in.efi_path) == 0);

    /* Short buffer on encode. */
    TEST_ASSERT(bootmgr_efi_encode_load_option(&in, buf, len - 1U, &len) == -ENOSPC);

    /* Truncated decode. */
    TEST_ASSERT(bootmgr_efi_decode_load_option(buf, len - 1U, &out) == -EINVAL);

    /* Corrupt end-node marker. */
    buf[len - 4U] = 0x00U;
    TEST_ASSERT(bootmgr_efi_decode_load_option(buf, len, &out) == -EINVAL);

    /* Non-ASCII label rejected. */
    in.label[0] = (char)0xC3;
    TEST_ASSERT(bootmgr_efi_encode_load_option(&in, buf, sizeof(buf), &len) == -EINVAL);
}

static void test_boot_order_roundtrip_and_errors(void) {
    uint32_t order_in[3] = { 0x0100U, 0x0001U, 0x0101U };
    uint8_t buf[16];
    size_t len = 0U;
    TEST_ASSERT(bootmgr_efi_encode_boot_order(order_in, 3U, buf, sizeof(buf), &len) == 0);
    TEST_ASSERT(len == 6U);

    uint32_t order_out[BOOTMGR_MAX_ENTRIES];
    uint32_t count_out = 0U;
    TEST_ASSERT(bootmgr_efi_decode_boot_order(buf, len, order_out, BOOTMGR_MAX_ENTRIES, &count_out) == 0);
    TEST_ASSERT(count_out == 3U);
    TEST_ASSERT(memcmp(order_in, order_out, sizeof(order_in)) == 0);

    /* Odd length rejected. */
    TEST_ASSERT(bootmgr_efi_decode_boot_order(buf, 5U, order_out, BOOTMGR_MAX_ENTRIES, &count_out) == -EINVAL);
    /* Out-of-range ID rejected. */
    order_in[0] = 0x10000U;
    TEST_ASSERT(bootmgr_efi_encode_boot_order(order_in, 1U, buf, sizeof(buf), &len) == -EINVAL);
}

static void init_sample_store(bootmgr_store_t *s) {
    TEST_ASSERT(bootmgr_store_init(s, 64U * 1024U * 1024U, 1024U * 1024U) == 0);
    TEST_ASSERT(bootmgr_store_register_existing(s, 0x0001U, BOOTMGR_OS_EXISTING,
                                                "Windows", "\\EFI\\Microsoft\\Boot\\bootmgfw.efi",
                                                "ext-uuid-1", true) == 0);
    bootmgr_txn_result_t res;
    app_contract_version_t ver = { .major = 0, .minor = 1, .patch = 0 };
    TEST_ASSERT(bootmgr_add_zefite_entries(s,
                                           BOOTMGR_DEFAULT_PRIMARY_LABEL,
                                           BOOTMGR_DEFAULT_PRIMARY_EFI,
                                           BOOTMGR_DEFAULT_RECOVERY_LABEL,
                                           BOOTMGR_DEFAULT_RECOVERY_EFI,
                                           "zef-uuid-1", &ver,
                                           true, NULL, &res) == 0);
}

static void test_sync_protects_external_and_handles_readonly(void) {
    bootmgr_store_t store;
    init_sample_store(&store);

    mock_efi_nvram_t nv;
    memset(&nv, 0, sizeof(nv));
    uint8_t prior_order[2] = { 0x01U, 0x00U };
    TEST_ASSERT(mock_set_var(&nv, "BootOrder", BOOTMGR_EFI_VAR_ATTR_BOOT, prior_order, 2U) == 0);
    nv.set_calls = 0;

    bootmgr_efi_sync_result_t sres;
    TEST_ASSERT(bootmgr_efi_sync_store(&store, &g_mock_ops, &nv, &sres) == 0);
    TEST_ASSERT(sres.external_skipped == 1U);
    TEST_ASSERT(sres.entries_written >= 1U);
    TEST_ASSERT(sres.boot_order_written);
    TEST_ASSERT(!sres.rolled_back);
    /* External Boot0001 must not be overwritten. */
    TEST_ASSERT(find_var(&nv, "Boot0001") == NULL);
    /* Zefite Boot0100 must decode back cleanly. */
    mock_var_t *v100 = find_var(&nv, "Boot0100");
    TEST_ASSERT(v100 != NULL);
    TEST_ASSERT(v100->attrs == BOOTMGR_EFI_VAR_ATTR_BOOT);
    bootmgr_efi_load_option_t dec;
    TEST_ASSERT(bootmgr_efi_decode_load_option(v100->data, v100->len, &dec) == 0);
    TEST_ASSERT(strcmp(dec.efi_path, BOOTMGR_DEFAULT_PRIMARY_EFI) == 0);

    /* Read-only store must fail with -EROFS and write nothing. */
    TEST_ASSERT(bootmgr_store_set_esp_readonly(&store, true) == 0);
    int prev_calls = nv.set_calls;
    TEST_ASSERT(bootmgr_efi_sync_store(&store, &g_mock_ops, &nv, &sres) == -EROFS);
    TEST_ASSERT(nv.set_calls == prev_calls);
}

static void test_sync_rollback_on_boot_order_failure(void) {
    bootmgr_store_t store;
    init_sample_store(&store);

    mock_efi_nvram_t nv;
    memset(&nv, 0, sizeof(nv));
    uint8_t prior_order[2] = { 0x01U, 0x00U };
    TEST_ASSERT(mock_set_var(&nv, "BootOrder", BOOTMGR_EFI_VAR_ATTR_BOOT, prior_order, 2U) == 0);
    nv.set_calls = 0;

    /* Fail on the final BootOrder write (after Boot0100 and recovery entry). */
    nv.fail_on_set_call = (int)store.entry_count; /* external skipped => entries_written = entry_count - 1; +1 = BootOrder */
    bootmgr_efi_sync_result_t sres;
    TEST_ASSERT(bootmgr_efi_sync_store(&store, &g_mock_ops, &nv, &sres) == -EIO);
    TEST_ASSERT(sres.rolled_back);
    TEST_ASSERT(nv.delete_calls >= 1);
    TEST_ASSERT(find_var(&nv, "Boot0100") == NULL);

    /* Prior BootOrder preserved. */
    mock_var_t *bo = find_var(&nv, "BootOrder");
    TEST_ASSERT(bo != NULL && bo->len == 2U && bo->data[0] == 0x01U && bo->data[1] == 0x00U);
}

int main(void) {
    test_boot_name_format();
    test_load_option_roundtrip_and_errors();
    test_boot_order_roundtrip_and_errors();
    test_sync_protects_external_and_handles_readonly();
    test_sync_rollback_on_boot_order_failure();
    printf("unit_tests_bootmgr_efi_var: all tests passed\n");
    return 0;
}
