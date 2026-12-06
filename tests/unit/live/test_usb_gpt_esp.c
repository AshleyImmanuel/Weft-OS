#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/live/live_boot.h"
#include "zefite/live/usb_gpt.h"
#include "zefite/live/usb_esp.h"
#include "zefite/live/live_manifest.h"
#include "zefite/drivers/vblk.h"

static void test_crc32_and_guids(void) {
    const char *vec = "123456789";
    assert(gpt_crc32(vec, 9) == 0xCBF43926U);

    gpt_guid_t esp, linux_d, d1, d2;
    gpt_guid_esp(&esp);
    gpt_guid_linux_data(&linux_d);
    assert(!gpt_guid_equal(&esp, &linux_d));
    assert(!gpt_guid_is_zero(&esp));

    gpt_guid_make_deterministic(&d1, 0x1234U);
    gpt_guid_make_deterministic(&d2, 0x1234U);
    assert(gpt_guid_equal(&d1, &d2));
    printf("[PASS] test_crc32_and_guids\n");
}

static void test_efi_pe32plus_validation(void) {
    uint8_t stub[512];
    size_t sz = esp_generate_minimal_efi_stub(stub, sizeof(stub));
    assert(sz == 512U);
    assert(esp_validate_efi_pe32plus(stub, sz) == EOK);

    /* Negative: corrupt MZ magic, machine arch, subsystem, or truncated */
    uint8_t bad[512];
    memcpy(bad, stub, sizeof(bad));
    bad[0] = 'X';
    assert(esp_validate_efi_pe32plus(bad, sizeof(bad)) == -ENOEXEC);

    memcpy(bad, stub, sizeof(bad));
    bad[0x44] = 0x4C; bad[0x45] = 0x01; /* i386 instead of x86_64 */
    assert(esp_validate_efi_pe32plus(bad, sizeof(bad)) == -ENOEXEC);

    memcpy(bad, stub, sizeof(bad));
    bad[0x58 + 68] = 3; /* Windows CUI instead of EFI_APPLICATION (10) */
    assert(esp_validate_efi_pe32plus(bad, sizeof(bad)) == -ENOEXEC);

    assert(esp_validate_efi_pe32plus(stub, 64) == -EINVAL);
    printf("[PASS] test_efi_pe32plus_validation\n");
}

static void test_deterministic_live_usb_16m_and_64m(void) {
    /* 1. Compact 16 MiB (FAT16 ESP + Ext2 Live Root) deterministic build x2 */
    live_usb_config_t cfg16;
    live_usb_config_init_default(&cfg16);
    cfg16.total_sectors = (16U * 1024U * 1024U) / 512U;
    cfg16.esp_size_mb = 4U;
    static const uint8_t fake_kernel[1024] = { 0x7F, 'E', 'L', 'F', 2, 1, 1, 0 };
    cfg16.kernel_payload = fake_kernel;
    cfg16.kernel_payload_size = sizeof(fake_kernel);

    size_t sz16 = (size_t)cfg16.total_sectors * 512U;
    uint8_t *img_a = (uint8_t *)malloc(sz16);
    uint8_t *img_b = (uint8_t *)malloc(sz16);
    assert(img_a && img_b);

    live_usb_manifest_t man_a, man_b;
    char sha_a[SHA256_HEX_STRING_SIZE], sha_b[SHA256_HEX_STRING_SIZE];
    assert(live_usb_image_create(&cfg16, img_a, sz16, &man_a, sha_a) == EOK);
    assert(live_usb_image_create(&cfg16, img_b, sz16, &man_b, sha_b) == EOK);
    assert(strcmp(sha_a, sha_b) == 0);
    assert(memcmp(img_a, img_b, sz16) == 0);

    char verify_sha[SHA256_HEX_STRING_SIZE];
    live_usb_manifest_t verified;
    assert(live_usb_image_verify(img_a, sz16, &verified, verify_sha) == EOK);
    assert(strcmp(sha_a, verify_sha) == 0);
    assert(verified.kernel_size_bytes == sizeof(fake_kernel));

    /* Negative: corrupt Primary GPT -> detect & recover from Backup GPT */
    gpt_layout_info_t gpt_info;
    img_a[512 + 8] ^= 0xFF; /* Corrupt Primary GPT revision */
    assert(gpt_validate_image(img_a, sz16, &gpt_info) == -EBADMSG);
    assert(gpt_info.primary_valid == false && gpt_info.backup_valid == true);
    assert(gpt_recover_primary_from_backup(img_a, sz16) == EOK);
    assert(live_usb_image_verify(img_a, sz16, NULL, verify_sha) == EOK);
    assert(strcmp(sha_a, verify_sha) == 0);

    /* Negative: corrupt FAT1 vs FAT2 consistency */
    size_t esp_off = (size_t)verified.esp_start_lba * 512U;
    esp_info_t esp_i;
    assert(esp_validate(img_a + esp_off, (size_t)verified.esp_sectors * 512U, &esp_i) == EOK);
    assert(esp_i.fat_type == ESP_FAT_16);
    img_a[esp_off + 512U + 10U] ^= 0x55U; /* Mutate FAT1 sector */
    assert(esp_validate(img_a + esp_off, (size_t)verified.esp_sectors * 512U, &esp_i) == -EBADMSG);

    free(img_a);
    free(img_b);

    /* 2. Full 64 MiB default build -> must format true FAT32 ESP (>= 65525 clusters) */
    live_usb_config_t cfg64;
    live_usb_config_init_default(&cfg64);
    cfg64.kernel_payload = fake_kernel;
    cfg64.kernel_payload_size = sizeof(fake_kernel);
    size_t sz64 = (size_t)cfg64.total_sectors * 512U;
    uint8_t *img64 = (uint8_t *)malloc(sz64);
    assert(img64 != NULL);

    char sha64[SHA256_HEX_STRING_SIZE];
    live_usb_manifest_t man64;
    assert(live_usb_image_create(&cfg64, img64, sz64, &man64, sha64) == EOK);
    assert(live_usb_image_verify(img64, sz64, &man64, NULL) == EOK);

    esp_info_t esp64;
    assert(esp_validate(img64 + (man64.esp_start_lba * 512U),
                        (size_t)(man64.esp_sectors * 512U), &esp64) == EOK);
    assert(esp64.fat_type == ESP_FAT_32);
    assert(esp64.total_clusters >= ESP_FAT32_MIN_CLUSTERS);
    assert(esp64.bootx64_present == true);

    free(img64);
    printf("[PASS] test_deterministic_live_usb_16m_and_64m\n");
}

static void test_manifest_roundtrip_and_tamper(void) {
    live_usb_manifest_t m;
    live_manifest_init(&m, "rev-test-42", 1700000000U, LIVE_MANIFEST_FLAG_RO_INTERNAL);
    m.image_size_bytes = 64ULL * 1024ULL * 1024ULL;
    m.esp_start_lba = 2048;
    m.esp_sectors = 69632;
    m.root_start_lba = 71680;
    m.root_sectors = 59358;
    m.efi_size_bytes = 512;
    memset(m.efi_sha256, 0xAB, SHA256_DIGEST_SIZE);
    assert(live_manifest_finalize(&m) == EOK);
    assert(live_manifest_validate(&m) == EOK);

    char text[LIVE_MANIFEST_TEXT_MAX];
    size_t tlen = 0;
    assert(live_manifest_serialize(&m, text, sizeof(text), &tlen) == EOK);

    live_usb_manifest_t parsed;
    assert(live_manifest_parse(text, tlen, &parsed) == EOK);
    assert(parsed.manifest_crc32 == m.manifest_crc32);
    assert(strcmp(parsed.source_revision, "rev-test-42") == 0);

    /* Each invalid value would wrap back to the original checksummed field. */
    const char *overflow_fields[] = { "VERSION=4294967297\n", "KERNEL_BYTES=18446744073709551616\n" };
    for (size_t i = 0; i < sizeof(overflow_fields) / sizeof(overflow_fields[0]); ++i) {
        size_t n = strlen(overflow_fields[i]);
        assert(tlen + n <= sizeof(text));
        memcpy(text + tlen, overflow_fields[i], n);
        assert(live_manifest_parse(text, tlen + n, &parsed) == -EBADMSG);
    }

    /* Tamper one character -> CRC32 must fail */
    text[15] = (text[15] == '1') ? '2' : '1';
    assert(live_manifest_parse(text, tlen, &parsed) == -EBADMSG);
    printf("[PASS] test_manifest_roundtrip_and_tamper\n");
}

static void put_u32le(uint8_t *dst, uint32_t value) {
    for (unsigned i = 0; i < 4; i++) dst[i] = (uint8_t)(value >> (i * 8));
}

static void test_streaming_boot_entry(void) {
    const size_t size = 512U * 1024U + 17U;
    /* At 8288 sectors, FAT16 requires a 33rd FAT sector for the last clusters. */
    const size_t esp_bytes = 8288U * ESP_SECTOR_SIZE;
    uint8_t *payload = calloc(1, size);
    uint8_t *esp = malloc(esp_bytes);
    assert(payload && esp);
    assert(esp_generate_minimal_efi_stub(payload, size) == 512);

    /* Force the COFF header across sectors and keep the last cluster partial. */
    const unsigned pe_offset = 0x1f0U;
    memmove(payload + pe_offset, payload + 0x40, 24U + 240U);
    put_u32le(payload + 0x3c, pe_offset);
    uint8_t *optional = payload + pe_offset + 24U;
    uint8_t *section = optional + 240U;
    put_u32le(optional + 56U, 0x3000);
    put_u32le(optional + 60U, 0x400);
    put_u32le(section + 8U, 0x200);
    put_u32le(section + 12U, 0x1000);
    put_u32le(section + 16U, 0x200);
    put_u32le(section + 20U, 0x400);
    put_u32le(section + 36U, 0x60000020);
    static const char tail[] = "EFI end sentinel";
    memcpy(payload + size - sizeof(tail), tail, sizeof(tail));
    uint8_t digest[SHA256_DIGEST_SIZE];
    sha256_hash(payload, size, digest);

    esp_info_t info;
    esp_file_spec_t file = {"/EFI/BOOT/BOOTX64.EFI", payload, size};
    assert(esp_format_and_populate(esp, esp_bytes, "fixture", 0, &file, 1, &info) == EOK);
    assert(info.bootx64_has_entry && info.bootx64_size == size);
    assert(memcmp(info.bootx64_sha256, digest, sizeof(digest)) == 0);
    vblk_device_t dev;
    assert(vblk_device_create(&dev, "efi_fixture", esp, esp_bytes, ESP_SECTOR_SIZE, DEV_FLAG_READONLY) == EOK);
    assert(esp_validate_dev(&dev.base, 0, esp_bytes / ESP_SECTOR_SIZE, &info) == EOK);
    assert(info.bootx64_has_entry && memcmp(info.bootx64_sha256, digest, sizeof(digest)) == 0);
    vblk_device_destroy(&dev);

    live_usb_config_t cfg;
    live_usb_config_init_default(&cfg);
    cfg.total_sectors = 32768U;
    cfg.esp_size_mb = 4U;
    cfg.kernel_payload = (const uint8_t *)"fixture";
    cfg.kernel_payload_size = 7U;
    cfg.efi_payload = payload;
    cfg.efi_payload_size = size;
    size_t image_size = (size_t)cfg.total_sectors * ESP_SECTOR_SIZE;
    uint8_t *image = malloc(image_size);
    assert(image);
    live_usb_manifest_t man;
    assert(live_usb_image_create(&cfg, image, image_size, &man, NULL) == EOK);
    assert(live_usb_image_check_boot_inputs(image, image_size, NULL, NULL) == EOK);
    uint8_t *start = image + man.esp_start_lba * ESP_SECTOR_SIZE;
    uint8_t *limit = start + man.esp_sectors * ESP_SECTOR_SIZE - sizeof(tail) + 1;
    while (start < limit && memcmp(start, tail, sizeof(tail)) != 0) start++;
    assert(start < limit);
    start[sizeof(tail) - 1] ^= 1;
    assert(live_usb_image_check_boot_inputs(image, image_size, NULL, NULL) == -EBADMSG);
    free(image);

    put_u32le(section + 36U, 0x40000040); /* Readable data only */
    assert(esp_format_and_populate(esp, esp_bytes, "fixture", 0, &file, 1, &info) == EOK);
    assert(!info.bootx64_has_entry);
    put_u32le(section + 36U, 0x60000020);
    put_u32le(optional + 16U, 0x1200); /* First byte beyond the file-backed extent */
    put_u32le(section + 8U, 0x1000);
    assert(esp_format_and_populate(esp, esp_bytes, "fixture", 0, &file, 1, &info) == EOK);
    assert(!info.bootx64_has_entry);
    put_u32le(optional + 16U, 0x1000);
    put_u32le(section + 20U, (uint32_t)size - 1);
    assert(esp_format_and_populate(esp, esp_bytes, "fixture", 0, &file, 1, &info) == EOK);
    assert(!info.bootx64_has_entry);
    free(esp);
    free(payload);
}

int main(void) {
    printf("[unit_tests_usb_gpt_esp] Running H01/H02 GPT, ESP, and Manifest tests...\n");
    test_crc32_and_guids();
    test_efi_pe32plus_validation();
    test_streaming_boot_entry();
    test_manifest_roundtrip_and_tamper();
    test_deterministic_live_usb_16m_and_64m();
    printf("[unit_tests_usb_gpt_esp] ALL TESTS PASSED\n");
    return 0;
}
