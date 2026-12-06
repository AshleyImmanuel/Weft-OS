#ifndef ZEFITE_LIVE_MANIFEST_H
#define ZEFITE_LIVE_MANIFEST_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/lib/sha256.h"

#define LIVE_MANIFEST_MAGIC             0x5A464C4DU /* "ZFLM" */
#define LIVE_MANIFEST_VERSION           1U
#define LIVE_MANIFEST_REV_MAX           48U
#define LIVE_MANIFEST_TEXT_MAX          1024U

#define LIVE_MANIFEST_FLAG_DETERMINISTIC 0x00000001U
#define LIVE_MANIFEST_FLAG_RO_INTERNAL   0x00000002U
#define LIVE_MANIFEST_FLAG_UEFI_ESP      0x00000004U

typedef struct live_usb_manifest {
    uint32_t magic;
    uint32_t version;
    uint32_t flags;
    uint32_t build_timestamp;
    char     source_revision[LIVE_MANIFEST_REV_MAX];
    uint64_t image_size_bytes;
    uint64_t esp_start_lba;
    uint64_t esp_sectors;
    uint64_t root_start_lba;
    uint64_t root_sectors;
    uint64_t efi_size_bytes;
    uint8_t  efi_sha256[SHA256_DIGEST_SIZE];
    uint64_t kernel_size_bytes;
    uint8_t  kernel_sha256[SHA256_DIGEST_SIZE];
    uint8_t  root_fs_sha256[SHA256_DIGEST_SIZE];
    uint32_t manifest_crc32;
} live_usb_manifest_t;

/* Initialize manifest structure with defaults and revision string */
void live_manifest_init(live_usb_manifest_t *m, const char *source_revision,
                        uint32_t timestamp, uint32_t flags);

/* Compute and store manifest_crc32 */
int live_manifest_finalize(live_usb_manifest_t *m);

/* Validate magic, version, geometry invariants, and CRC32 */
int live_manifest_validate(const live_usb_manifest_t *m);

/* Serialize manifest into deterministic KEY=VALUE text form */
int live_manifest_serialize(const live_usb_manifest_t *m, char *buf,
                            size_t buf_size, size_t *out_len);

/* Parse KEY=VALUE manifest text and validate CRC32 */
int live_manifest_parse(const char *text, size_t len, live_usb_manifest_t *out);

/* Verify EFI stub and kernel payloads against SHA-256 digests in manifest */
int live_manifest_verify_payloads(const live_usb_manifest_t *m,
                                  const uint8_t *efi_buf, size_t efi_size,
                                  const uint8_t *kernel_buf, size_t kernel_size);

#endif /* ZEFITE_LIVE_MANIFEST_H */
