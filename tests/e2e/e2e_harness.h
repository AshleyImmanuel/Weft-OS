#ifndef ZEFITE_E2E_HARNESS_H
#define ZEFITE_E2E_HARNESS_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

/* NOTE: Never include <time.h> in files that include zefite/kernel.h (MinGW struct timeval collision). */
#include "zefite/kernel.h"
#include "zefite/image_builder.h"
#include "zefite/lib/mbr.h"
#include "zefite/lib/sha256.h"

#ifndef E2E_HARNESS_NO_STUBS
void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }
#endif

static const char *g_e2e_cur_test_id = "UNSET";
static uint32_t g_e2e_cur_assertions = 0;
static uint32_t g_e2e_tests_run = 0;
static uint32_t g_e2e_tests_passed = 0;
static uint32_t g_e2e_tests_failed = 0;

static inline void e2e_fail_msg(const char *file, int line, const char *expr, const char *detail) {
    g_e2e_tests_failed++;
    fprintf(stderr, "[E2E_FAIL] %s (%s:%d): %s%s%s\n",
            g_e2e_cur_test_id ? g_e2e_cur_test_id : "UNKNOWN",
            file, line, expr,
            (detail && detail[0]) ? " -- " : "",
            (detail && detail[0]) ? detail : "");
    exit(1);
}

#define E2E_FAIL(msg) e2e_fail_msg(__FILE__, __LINE__, (msg), "")

#define E2E_ASSERT(cond) do { \
    g_e2e_cur_assertions++; \
    if (!(cond)) { \
        e2e_fail_msg(__FILE__, __LINE__, #cond, "condition evaluated false"); \
    } \
} while (0)

#define E2E_ASSERT_EQ_INT(expected, actual) do { \
    long long _e2e_exp = (long long)(expected); \
    long long _e2e_act = (long long)(actual); \
    g_e2e_cur_assertions++; \
    if (_e2e_exp != _e2e_act) { \
        char _e2e_buf[128]; \
        snprintf(_e2e_buf, sizeof(_e2e_buf), "expected %lld, got %lld", _e2e_exp, _e2e_act); \
        e2e_fail_msg(__FILE__, __LINE__, #actual " == " #expected, _e2e_buf); \
    } \
} while (0)

#define E2E_ASSERT_EQ_U64(expected, actual) do { \
    unsigned long long _e2e_exp = (unsigned long long)(expected); \
    unsigned long long _e2e_act = (unsigned long long)(actual); \
    g_e2e_cur_assertions++; \
    if (_e2e_exp != _e2e_act) { \
        char _e2e_buf[128]; \
        snprintf(_e2e_buf, sizeof(_e2e_buf), "expected %llu, got %llu", _e2e_exp, _e2e_act); \
        e2e_fail_msg(__FILE__, __LINE__, #actual " == " #expected, _e2e_buf); \
    } \
} while (0)

#define E2E_ASSERT_STR_EQ(expected, actual) do { \
    const char *_e2e_sexp = (expected); \
    const char *_e2e_sact = (actual); \
    g_e2e_cur_assertions++; \
    if (!_e2e_sexp || !_e2e_sact || strcmp(_e2e_sexp, _e2e_sact) != 0) { \
        char _e2e_buf[192]; \
        snprintf(_e2e_buf, sizeof(_e2e_buf), "expected \"%s\", got \"%s\"", \
                 _e2e_sexp ? _e2e_sexp : "(null)", \
                 _e2e_sact ? _e2e_sact : "(null)"); \
        e2e_fail_msg(__FILE__, __LINE__, #actual " == " #expected, _e2e_buf); \
    } \
} while (0)

#define E2E_ASSERT_STR_CONTAINS(haystack, needle) do { \
    const char *_e2e_hay = (haystack); \
    const char *_e2e_ndl = (needle); \
    g_e2e_cur_assertions++; \
    if (!_e2e_hay || !_e2e_ndl || strstr(_e2e_hay, _e2e_ndl) == NULL) { \
        char _e2e_buf[192]; \
        snprintf(_e2e_buf, sizeof(_e2e_buf), "substring \"%s\" not found in \"%s\"", \
                 _e2e_ndl ? _e2e_ndl : "(null)", \
                 _e2e_hay ? _e2e_hay : "(null)"); \
        e2e_fail_msg(__FILE__, __LINE__, "strstr(" #haystack ", " #needle ")", _e2e_buf); \
    } \
} while (0)

#define E2E_ASSERT_STR_NOT_CONTAINS(haystack, needle) do { \
    const char *_e2e_hay = (haystack); \
    const char *_e2e_ndl = (needle); \
    g_e2e_cur_assertions++; \
    if (!_e2e_hay || !_e2e_ndl || strstr(_e2e_hay, _e2e_ndl) != NULL) { \
        char _e2e_buf[192]; \
        snprintf(_e2e_buf, sizeof(_e2e_buf), "forbidden substring \"%s\" leaked", \
                 _e2e_ndl ? _e2e_ndl : "(null)"); \
        e2e_fail_msg(__FILE__, __LINE__, "!strstr(" #haystack ", " #needle ")", _e2e_buf); \
    } \
} while (0)

static inline bool e2e_str_has_emoji(const char *s) {
    if (!s) {
        return false;
    }
    const unsigned char *p = (const unsigned char *)s;
    for (size_t i = 0; p[i] != '\0'; i++) {
        unsigned char c = p[i];
        /* 4-byte UTF-8 sequences (supplementary planes, U+10000..U+10FFFF) */
        if (c >= 0xF0U && c <= 0xF4U) {
            return true;
        }
        /* BMP Misc Symbols / Dingbats U+2600..U+27BF: UTF-8 E2 (98..9E) xx */
        if (c == 0xE2U && p[i + 1] != '\0' && p[i + 2] != '\0') {
            unsigned char b1 = p[i + 1];
            if (b1 >= 0x98U && b1 <= 0x9EU) {
                return true;
            }
        }
        /* Variation selector-16 U+FE0F: EF B8 8F */
        if (c == 0xEFU && p[i + 1] == 0xB8U && p[i + 2] == 0x8FU) {
            return true;
        }
    }
    return false;
}

#define E2E_ASSERT_NO_EMOJI(str) do { \
    const char *_e2e_es = (str); \
    g_e2e_cur_assertions++; \
    if (!_e2e_es || e2e_str_has_emoji(_e2e_es)) { \
        e2e_fail_msg(__FILE__, __LINE__, "no_emoji(" #str ")", "emoji byte sequence detected or null string"); \
    } \
} while (0)

#define E2E_RUN_TEST(test_id, fn) do { \
    g_e2e_cur_test_id = (test_id); \
    g_e2e_cur_assertions = 0; \
    g_e2e_tests_run++; \
    fn(); \
    if (g_e2e_cur_assertions == 0) { \
        e2e_fail_msg(__FILE__, __LINE__, #fn, "zero assertions executed (dummy test rejected)"); \
    } \
    g_e2e_tests_passed++; \
    printf("[PASS] %s (%u assertions)\n", g_e2e_cur_test_id, g_e2e_cur_assertions); \
} while (0)

static inline int e2e_suite_summary(const char *suite_name) {
    printf("[E2E_SUMMARY] %s: %u/%u passed, %u failed\n",
           suite_name, g_e2e_tests_passed, g_e2e_tests_run, g_e2e_tests_failed);
    return (g_e2e_tests_failed == 0 && g_e2e_tests_run > 0) ? 0 : 1;
}

#define E2E_PHYS_FRAMES 512
static uint8_t g_e2e_phys_pool[E2E_PHYS_FRAMES * 4096] __attribute__((aligned(4096)));
static uint8_t g_e2e_bitmap[E2E_PHYS_FRAMES / 8];
static uint8_t g_e2e_heap_pool[8 * 1024 * 1024] __attribute__((aligned(16)));

static inline void e2e_init_kernel_env(void) {
    memset(g_e2e_bitmap, 0, sizeof(g_e2e_bitmap));
    pmm_init(g_e2e_bitmap, E2E_PHYS_FRAMES);
    pmm_set_base_address((uint64_t)(uintptr_t)g_e2e_phys_pool);
    for (int i = 1; i < E2E_PHYS_FRAMES; i++) {
        pmm_free_frame((uint64_t)(uintptr_t)g_e2e_phys_pool + (uint64_t)i * PAGE_SIZE);
    }
    kmalloc_init(g_e2e_heap_pool, sizeof(g_e2e_heap_pool));
    vmm_init(NULL);
    aspace_init_subsystem();
    timer_init(100);
    thread_init_subsystem();
    process_init_subsystem();
    part_subsystem_reset();
    device_subsystem_init();
    devmgr_init();
    bcache_init();
    vfs_init();
    net_subsystem_init();
    identity_init();
    app_registry_init();
}

static inline void e2e_reset_part_env(void) {
    part_subsystem_reset();
    device_subsystem_init();
    bcache_init();
    vfs_init();
}

static inline void e2e_gen_test_keypair(uint8_t tag,
                                        uint8_t seed_out[ED25519_SEED_SIZE],
                                        uint8_t pk_out[ED25519_PUBLIC_KEY_SIZE]) {
    for (size_t i = 0; i < ED25519_SEED_SIZE; i++) {
        seed_out[i] = (uint8_t)(tag ^ (uint8_t)(i * 7U + 0x13U));
    }
    ed25519_public_key(seed_out, pk_out);
}

static inline int e2e_build_signed_bundle(pkg_archive_bundle_t *b,
                                          const char *cap_id,
                                          const char *display_name,
                                          const char *publisher_id,
                                          cap_manifest_pack_class_t pclass,
                                          uint16_t ver_major,
                                          uint64_t declared_installed_bytes,
                                          const char *bin_path,
                                          const uint8_t *bin_data,
                                          size_t bin_len,
                                          const char *data_path,
                                          const uint8_t *data_bytes,
                                          size_t data_len,
                                          const uint8_t seed[ED25519_SEED_SIZE],
                                          const uint8_t pk[ED25519_PUBLIC_KEY_SIZE],
                                          const char *key_id,
                                          uint64_t sig_epoch) {
    if (!b || !cap_id || !display_name || !publisher_id || !bin_path || !bin_data) {
        return -EINVAL;
    }
    memset(b, 0, sizeof(*b));
    int rc = cap_manifest_init_defaults(&b->manifest, cap_id, display_name, publisher_id);
    if (rc != 0) {
        return rc;
    }
    app_contract_version_init(&b->manifest.version, ver_major, 0, 0);
    b->manifest.pack_class = pclass;
    b->manifest.permissions.scopes = CAP_PERM_FILESYSTEM | CAP_PERM_NETWORK;
    b->manifest.permissions.cap_rights_mask = CAP_RIGHT_READ | CAP_RIGHT_WRITE;
    kstrlcpy(b->manifest.permissions.fs_read_paths, "/etc/zefite",
             sizeof(b->manifest.permissions.fs_read_paths));
    kstrlcpy(b->manifest.permissions.fs_write_paths, "/var/lib/zefite",
             sizeof(b->manifest.permissions.fs_write_paths));

    b->manifest.download_size_bytes = bin_len + data_len;
    b->manifest.installed_size_bytes = declared_installed_bytes
                                       ? declared_installed_bytes
                                       : (uint64_t)((bin_len + data_len) * 2U);
    b->manifest.staging_size_bytes = bin_len + data_len + 64U;

    if (pclass == CAP_PACK_BASE) {
        b->manifest.removal.behavior = CAP_REMOVAL_PROTECTED_BASE;
    } else if (data_path && data_bytes) {
        b->manifest.removal.behavior = CAP_REMOVAL_KEEP_USER_DATA;
        b->manifest.removal.prompt_user_data = true;
        kstrlcpy(b->manifest.removal.user_data_path, "/var/lib/zefite",
                 sizeof(b->manifest.removal.user_data_path));
    } else {
        b->manifest.removal.behavior = CAP_REMOVAL_STANDARD;
    }

    uint8_t h1[SHA256_DIGEST_SIZE];
    sha256_hash(bin_data, bin_len, h1);
    rc = cap_manifest_add_file(&b->manifest, bin_path, CAP_FILE_BINARY, bin_len, 0755, h1, false);
    if (rc != 0) {
        return rc;
    }
    b->files[0].data = bin_data;
    b->files[0].size = bin_len;
    kstrlcpy(b->files[0].path, bin_path, sizeof(b->files[0].path));
    b->file_count = 1;

    if (data_path && data_bytes) {
        uint8_t h2[SHA256_DIGEST_SIZE];
        sha256_hash(data_bytes, data_len, h2);
        rc = cap_manifest_add_file(&b->manifest, data_path, CAP_FILE_DATA, data_len, 0644, h2, true);
        if (rc != 0) {
            return rc;
        }
        b->files[1].data = data_bytes;
        b->files[1].size = data_len;
        kstrlcpy(b->files[1].path, data_path, sizeof(b->files[1].path));
        b->file_count = 2;
    }

    return pkg_sig_sign_manifest(&b->manifest, seed, pk, key_id, sig_epoch);
}

static inline void e2e_sha256_bytes(const void *buf, size_t len, uint8_t out[SHA256_DIGEST_SIZE]) {
    sha256_hash(buf ? buf : "", len, out);
}

static inline bool e2e_mem_contains(const void *hay, size_t hay_len,
                                    const void *needle, size_t needle_len) {
    if (!hay || !needle || needle_len == 0 || hay_len < needle_len) {
        return false;
    }
    const uint8_t *h = (const uint8_t *)hay;
    const uint8_t *n = (const uint8_t *)needle;
    for (size_t i = 0; i <= hay_len - needle_len; i++) {
        if (memcmp(h + i, n, needle_len) == 0) {
            return true;
        }
    }
    return false;
}

static inline int e2e_create_disposable_disk(uint32_t sectors,
                                             bool deterministic,
                                             uint8_t **out_buf,
                                             size_t *out_bytes,
                                             image_manifest_info_t *out_info) {
    if (!out_buf || !out_bytes) {
        return -EINVAL;
    }
    image_builder_config_t cfg;
    image_builder_config_init_default(&cfg);
    if (sectors > 0) {
        cfg.total_sectors = sectors;
    }
    cfg.deterministic = deterministic;
    cfg.fixed_timestamp = IMAGE_DETERMINISTIC_TIME;

    static const uint8_t kern_stub[4096] = { 0x7F, 'E', 'L', 'F', 0x02, 0x01, 0x01, 0x00 };
    cfg.kernel_payload = kern_stub;
    cfg.kernel_payload_size = sizeof(kern_stub);
    cfg.config_payload = "console=ttyS0 root=/dev/vblk01 ro\n";

    size_t total_bytes = (size_t)cfg.total_sectors * (size_t)cfg.sector_size;
    uint8_t *buf = (uint8_t *)calloc(1, total_bytes);
    if (!buf) {
        return -ENOMEM;
    }

    int rc = image_builder_create(&cfg, buf, total_bytes, out_info);
    if (rc != 0) {
        free(buf);
        return rc;
    }

    *out_buf = buf;
    *out_bytes = total_bytes;
    return 0;
}

#endif /* ZEFITE_E2E_HARNESS_H */
