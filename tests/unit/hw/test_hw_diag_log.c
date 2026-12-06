#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zefite/hw/hw_diag_log.h"

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while (0)

static void test_secret_redaction_patterns(void) {
    char out[256];
    bool redacted = false;

    TEST_ASSERT(hw_diag_redact_text(
        "wifi connect ssid=HomeNet psk=SuperSecret99 token=tok_abc_123",
        out, sizeof(out), &redacted) == EOK);
    TEST_ASSERT(redacted == true);
    TEST_ASSERT(strstr(out, "SuperSecret99") == NULL);
    TEST_ASSERT(strstr(out, "tok_abc_123") == NULL);
    TEST_ASSERT(strstr(out, "ssid=HomeNet") != NULL);
    TEST_ASSERT(strstr(out, "psk=[REDACTED]") != NULL);
    TEST_ASSERT(strstr(out, "token=[REDACTED]") != NULL);

    /* Quoted secrets with spaces and Authorization: Bearer */
    TEST_ASSERT(hw_diag_redact_text(
        "password=\"my space pass\" Authorization: Bearer eyJ123.456.789 api_key: AKIA9988",
        out, sizeof(out), &redacted) == EOK);
    TEST_ASSERT(redacted == true);
    TEST_ASSERT(strstr(out, "my space pass") == NULL);
    TEST_ASSERT(strstr(out, "eyJ123.456.789") == NULL);
    TEST_ASSERT(strstr(out, "AKIA9988") == NULL);

    /* Non-secret words containing 'key' substring must NOT be mangled */
    redacted = false;
    TEST_ASSERT(hw_diag_redact_text(
        "keyboard=kbd0 key_repeat=250 status=ok",
        out, sizeof(out), &redacted) == EOK);
    TEST_ASSERT(redacted == false);
    TEST_ASSERT(strcmp(out, "keyboard=kbd0 key_repeat=250 status=ok") == 0);
}

static int mock_sink_capture(const char *path, const char *data, size_t len, void *ctx) {
    (void)path;
    (void)data;
    size_t *captured_len = (size_t *)ctx;
    *captured_len = len;
    return EOK;
}

static void test_ring_wrap_and_safe_export(void) {
    hw_diag_log_t log;
    TEST_ASSERT(hw_diag_log_init(&log) == EOK);

    /* Push 70 entries to verify ring wrap around HW_DIAG_MAX_ENTRIES (64) */
    for (uint32_t i = 0; i < 70; i++) {
        char msg[128];
        if (i == 68) {
            snprintf(msg, sizeof(msg), "NIC auth failed secret=TopSecretValue%u", i);
        } else {
            snprintf(msg, sizeof(msg), "Probe ok index=%u", i);
        }
        TEST_ASSERT(hw_diag_log_record(&log, HW_DIAG_LEVEL_INFO, "hw", "dev0",
                                       EOK, msg, 1000ULL + i) == EOK);
    }

    TEST_ASSERT(hw_diag_log_count(&log) == HW_DIAG_MAX_ENTRIES);
    TEST_ASSERT(log.dropped_count == 6);
    TEST_ASSERT(log.redactions_applied == 1);

    /* Unsafe export paths must be rejected */
    TEST_ASSERT(hw_diag_validate_export_path("") == -EINVAL);
    TEST_ASSERT(hw_diag_validate_export_path("/var/log/zefite/../etc/shadow") == -EACCES);
    TEST_ASSERT(hw_diag_validate_export_path("/dev/hda") == -EACCES);
    TEST_ASSERT(hw_diag_validate_export_path("/boot/vmlinuz") == -EACCES);
    TEST_ASSERT(hw_diag_validate_export_path("/efi/boot/bootx64.efi") == -EACCES);
    TEST_ASSERT(hw_diag_validate_export_path("hda") == -EACCES);

    /* Safe export path succeeds and produces SHA-256 checksum */
    char bundle[16384];
    hw_diag_export_result_t res;
    size_t sink_len = 0;
    TEST_ASSERT(hw_diag_export_bundle(&log, "/var/log/zefite/hw_diag.txt",
                                      bundle, sizeof(bundle),
                                      mock_sink_capture, &sink_len, &res) == EOK);
    TEST_ASSERT(res.entries_exported == HW_DIAG_MAX_ENTRIES);
    TEST_ASSERT(res.redactions_verified >= 1);
    TEST_ASSERT(res.bytes_written == sink_len);
    TEST_ASSERT(strlen(res.sha256_hex) == 64);
    TEST_ASSERT(strstr(bundle, "TopSecretValue68") == NULL);
    TEST_ASSERT(strstr(bundle, "secret=[REDACTED]") != NULL);
}

int main(void) {
    printf("[test_hw_diag_log] Running H10 redacted diagnostic log & safe export tests...\n");
    test_secret_redaction_patterns();
    test_ring_wrap_and_safe_export();
    printf("[test_hw_diag_log] ALL TESTS PASSED.\n");
    return 0;
}
