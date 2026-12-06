#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "zefite/live/live_boot.h"
#include "zefite/live/usb_guard.h"
#include "zefite/lib/sha256.h"
#include "zefite/errno.h"

static void print_usage(const char *prog) {
    printf("Zefite OS Bootable Live USB Image Builder (H01-H04, H11-H12)\n");
    printf("Usage: %s [options]\n", prog);
    printf("Options:\n");
    printf("  --kernel <file>          Path to freestanding kernel binary\n");
    printf("  --efi <file>             Path to PE32+ BOOTX64.EFI payload (optional stub used if omitted)\n");
    printf("  --output <file>          Destination raw USB image path (default: build/zefite_live_usb.img)\n");
    printf("  --manifest <file>        Destination JSON metadata path (default: build/live_usb_manifest.json)\n");
    printf("  --size-mb <size>         Total USB image size in MiB (16..256, default: 64)\n");
    printf("  --esp-mb <size>          ESP size in MiB (default: 34 for >=48 MiB images)\n");
    printf("  --revision <rev>         Source revision identifier (default: zefite-0.1.0-live)\n");
    printf("  --label <label>          Volume label (default: ZEFITE_LIVE)\n");
    printf("  --deterministic          Use pinned timestamp and zeroed padding (default)\n");
    printf("  --non-deterministic      Use current wall-clock timestamp\n");
    printf("  --confirm-target <tok>   Required target safety token (%s)\n", USB_GUARD_CONFIRM_TOKEN);
    printf("  --allow-real-usb         Explicit owner override for removable physical USB targets\n");
    printf("  --verify <file>          Verify an existing live USB image (GPT/ESP/manifest/hashes)\n");
    printf("  --check-boot-inputs <file>  Also require a kernel and a file-backed executable EFI entry point\n");
    printf("  --help                   Display this help message\n");
}

static int read_host_file(const char *path, uint8_t **out_buf, size_t *out_size) {
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        return -ENOENT;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return -EIO;
    }
    long sz = ftell(fp);
    if (sz < 0) {
        fclose(fp);
        return -EIO;
    }
    if (fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return -EIO;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz + 1U);
    if (!buf) {
        fclose(fp);
        return -ENOMEM;
    }
    if (sz > 0 && fread(buf, 1, (size_t)sz, fp) != (size_t)sz) {
        free(buf);
        fclose(fp);
        return -EIO;
    }
    fclose(fp);
    *out_buf = buf;
    *out_size = (size_t)sz;
    return EOK;
}

static void write_json_escaped(FILE *fp, const char *s) {
    for (const char *p = s; *p; p++) {
        if (*p == '\\') {
            fputc('/', fp);
        } else if (*p == '"') {
            fputs("\\\"", fp);
        } else {
            fputc(*p, fp);
        }
    }
}

static int write_json_manifest(const char *path, const char *image_path,
                               const live_usb_manifest_t *man, const char *img_sha) {
    FILE *fp = fopen(path, "w");
    if (!fp) {
        return -EIO;
    }

    char efi_hex[SHA256_HEX_STRING_SIZE];
    char krn_hex[SHA256_HEX_STRING_SIZE];
    char root_hex[SHA256_HEX_STRING_SIZE];
    sha256_to_hex(man->efi_sha256, efi_hex);
    sha256_to_hex(man->kernel_sha256, krn_hex);
    sha256_to_hex(man->root_fs_sha256, root_hex);

    fprintf(fp, "{\n");
    fprintf(fp, "  \"format\": \"gpt_esp_ext2_live\",\n");
    fprintf(fp, "  \"image_file\": \"");
    write_json_escaped(fp, image_path);
    fprintf(fp, "\",\n");
    fprintf(fp, "  \"image_size_bytes\": %llu,\n", (unsigned long long)man->image_size_bytes);
    fprintf(fp, "  \"total_sectors\": %llu,\n", (unsigned long long)(man->image_size_bytes / 512ULL));
    fprintf(fp, "  \"sector_size\": 512,\n");
    fprintf(fp, "  \"esp_start_lba\": %llu,\n", (unsigned long long)man->esp_start_lba);
    fprintf(fp, "  \"esp_sectors\": %llu,\n", (unsigned long long)man->esp_sectors);
    fprintf(fp, "  \"root_start_lba\": %llu,\n", (unsigned long long)man->root_start_lba);
    fprintf(fp, "  \"root_sectors\": %llu,\n", (unsigned long long)man->root_sectors);
    fprintf(fp, "  \"source_revision\": \"");
    write_json_escaped(fp, man->source_revision);
    fprintf(fp, "\",\n");
    fprintf(fp, "  \"deterministic\": %s,\n",
            (man->flags & LIVE_MANIFEST_FLAG_DETERMINISTIC) ? "true" : "false");
    fprintf(fp, "  \"ro_internal_policy\": %s,\n",
            (man->flags & LIVE_MANIFEST_FLAG_RO_INTERNAL) ? "true" : "false");
    fprintf(fp, "  \"timestamp\": %u,\n", man->build_timestamp);
    fprintf(fp, "  \"efi_size_bytes\": %llu,\n", (unsigned long long)man->efi_size_bytes);
    fprintf(fp, "  \"efi_sha256\": \"%s\",\n", efi_hex);
    fprintf(fp, "  \"kernel_size_bytes\": %llu,\n", (unsigned long long)man->kernel_size_bytes);
    fprintf(fp, "  \"kernel_sha256\": \"%s\",\n", krn_hex);
    fprintf(fp, "  \"root_fs_sha256\": \"%s\",\n", root_hex);
    fprintf(fp, "  \"image_sha256\": \"%s\",\n", img_sha);
    fprintf(fp, "  \"manifest_crc32\": \"0x%08X\"\n", man->manifest_crc32);
    fprintf(fp, "}\n");

    fclose(fp);
    return EOK;
}

static int run_verify_mode(const char *image_path, bool check_boot_inputs) {
    uint8_t *buf = NULL;
    size_t sz = 0;
    int err = read_host_file(image_path, &buf, &sz);
    if (err != EOK) {
        fprintf(stderr, "Error: Cannot read image file %s (code %d)\n", image_path, err);
        return 1;
    }

    live_usb_manifest_t man;
    char img_sha[SHA256_HEX_STRING_SIZE];
    err = check_boot_inputs ? live_usb_image_check_boot_inputs(buf, sz, &man, img_sha)
                            : live_usb_image_verify(buf, sz, &man, img_sha);
    free(buf);

    if (check_boot_inputs && err == -ENODATA) {
        fprintf(stderr, "Boot preflight failed: image has no kernel payload.\n");
        return 1;
    }
    if (check_boot_inputs && err == -ENOEXEC) {
        fprintf(stderr, "Boot preflight failed: BOOTX64.EFI lacks a valid file-backed executable entry point.\n");
        return 1;
    }
    if (err != EOK) {
        fprintf(stderr, "Error: Live USB verification failed for %s (code %d)\n", image_path, err);
        return 1;
    }

    printf("Live USB image integrity verified:\n");
    printf("  Image File:      %s (%llu bytes)\n", image_path, (unsigned long long)man.image_size_bytes);
    printf("  Revision:        %s\n", man.source_revision);
    printf("  ESP LBA/Sectors: %llu / %llu\n",
           (unsigned long long)man.esp_start_lba, (unsigned long long)man.esp_sectors);
    printf("  Root LBA/Sectors:%llu / %llu\n",
           (unsigned long long)man.root_start_lba, (unsigned long long)man.root_sectors);
    printf("  Image SHA-256:   %s\n", img_sha);
    return 0;
}

int main(int argc, char *argv[]) {
    const char *kernel_path = NULL;
    const char *efi_path = NULL;
    const char *output_path = "build/zefite_live_usb.img";
    const char *manifest_path = "build/live_usb_manifest.json";
    const char *revision = "zefite-0.1.0-live";
    const char *volume_label = LIVE_USB_DEFAULT_LABEL;
    const char *confirm_token = "";
    const char *verify_path = NULL;
    bool check_boot_inputs = false;
    uint32_t size_mb = 64;
    uint32_t esp_mb = 0;
    bool deterministic = true;
    bool allow_real_usb = false;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--kernel") == 0 && i + 1 < argc) {
            kernel_path = argv[++i];
        } else if (strcmp(argv[i], "--efi") == 0 && i + 1 < argc) {
            efi_path = argv[++i];
        } else if (strcmp(argv[i], "--output") == 0 && i + 1 < argc) {
            output_path = argv[++i];
        } else if (strcmp(argv[i], "--manifest") == 0 && i + 1 < argc) {
            manifest_path = argv[++i];
        } else if (strcmp(argv[i], "--size-mb") == 0 && i + 1 < argc) {
            size_mb = (uint32_t)atoi(argv[++i]);
        } else if (strcmp(argv[i], "--esp-mb") == 0 && i + 1 < argc) {
            esp_mb = (uint32_t)atoi(argv[++i]);
        } else if (strcmp(argv[i], "--revision") == 0 && i + 1 < argc) {
            revision = argv[++i];
        } else if (strcmp(argv[i], "--label") == 0 && i + 1 < argc) {
            volume_label = argv[++i];
        } else if (strcmp(argv[i], "--deterministic") == 0) {
            deterministic = true;
        } else if (strcmp(argv[i], "--non-deterministic") == 0) {
            deterministic = false;
        } else if (strcmp(argv[i], "--confirm-target") == 0 && i + 1 < argc) {
            confirm_token = argv[++i];
        } else if (strcmp(argv[i], "--allow-real-usb") == 0) {
            allow_real_usb = true;
        } else if ((strcmp(argv[i], "--verify") == 0 || strcmp(argv[i], "--check-boot-inputs") == 0) && i + 1 < argc) {
            check_boot_inputs = check_boot_inputs || strcmp(argv[i], "--check-boot-inputs") == 0;
            verify_path = argv[++i];
        } else if (strcmp(argv[i], "--help") == 0) {
            print_usage(argv[0]);
            return 0;
        } else {
            fprintf(stderr, "Error: Unknown or incomplete argument: %s\n", argv[i]);
            print_usage(argv[0]);
            return 1;
        }
    }

    if (verify_path) {
        return run_verify_mode(verify_path, check_boot_inputs);
    }

    if (size_mb < 16 || (uint64_t)size_mb * 1024 * 1024 > LIVE_USB_MAX_IMAGE_BYTES) {
        fprintf(stderr, "Error: Invalid image size %u MiB (must be 16..256 MiB)\n", size_mb);
        return 1;
    }

    uint64_t image_bytes = (uint64_t)size_mb * 1024ULL * 1024ULL;

    /* H03 Wrong-Target Guard Evaluation */
    usb_target_descriptor_t target;
    int err = usb_guard_classify_device_path(output_path, image_bytes, &target);
    if (err != EOK) {
        fprintf(stderr, "Error: Cannot classify target path %s\n", output_path);
        return 1;
    }
    usb_guard_policy_t guard;
    usb_guard_policy_init_default(&guard);
    guard.owner_authorized_real_usb = allow_real_usb;
    snprintf(guard.expected_target_id, sizeof(guard.expected_target_id), "%s", output_path);
    snprintf(guard.confirm_token, sizeof(guard.confirm_token), "%s", confirm_token);

    usb_guard_decision_t decision;
    usb_guard_evaluate_target(&target, &guard, image_bytes, &decision);
    if (!decision.allowed) {
        fprintf(stderr, "Wrong-Target Guard BLOCKED write to '%s': %s (reason=%d, err=%d)\n",
                output_path, decision.reason_msg, (int)decision.reason_code, decision.error_code);
        return 2;
    }

    uint8_t *kbuf = NULL;
    size_t ksize = 0;
    if (kernel_path) {
        err = read_host_file(kernel_path, &kbuf, &ksize);
        if (err != EOK) {
            fprintf(stderr, "Error: Cannot read kernel binary %s (code %d)\n", kernel_path, err);
            return 1;
        }
    }

    uint8_t *ebuf = NULL;
    size_t esize = 0;
    if (efi_path) {
        err = read_host_file(efi_path, &ebuf, &esize);
        if (err != EOK) {
            free(kbuf);
            fprintf(stderr, "Error: Cannot read EFI binary %s (code %d)\n", efi_path, err);
            return 1;
        }
    }

    live_usb_config_t cfg;
    live_usb_config_init_default(&cfg);
    cfg.total_sectors = (uint32_t)(image_bytes / LIVE_USB_DEFAULT_SECTOR_SIZE);
    cfg.esp_size_mb = (esp_mb > 0) ? esp_mb : ((size_mb >= 48) ? LIVE_USB_DEFAULT_ESP_MB : (size_mb / 3));
    cfg.volume_label = volume_label;
    cfg.source_revision = revision;
    cfg.deterministic = deterministic;
    cfg.fixed_timestamp = deterministic ? LIVE_USB_DETERMINISTIC_TIME : (uint32_t)time(NULL);
    cfg.efi_payload = ebuf;
    cfg.efi_payload_size = esize;
    cfg.kernel_payload = kbuf;
    cfg.kernel_payload_size = ksize;

    uint8_t *disk_buf = (uint8_t *)malloc((size_t)image_bytes);
    if (!disk_buf) {
        free(kbuf);
        free(ebuf);
        fprintf(stderr, "Error: Failed to allocate %llu bytes\n", (unsigned long long)image_bytes);
        return 1;
    }

    live_usb_manifest_t man;
    char img_sha[SHA256_HEX_STRING_SIZE];
    err = live_usb_image_create(&cfg, disk_buf, (size_t)image_bytes, &man, img_sha);
    free(kbuf);
    free(ebuf);

    if (err != EOK) {
        free(disk_buf);
        fprintf(stderr, "Error: live_usb_image_create failed with code %d\n", err);
        return 1;
    }

    /* Self-verify generated buffer before writing to disk */
    char verify_sha[SHA256_HEX_STRING_SIZE];
    err = live_usb_image_verify(disk_buf, (size_t)image_bytes, NULL, verify_sha);
    if (err != EOK || strcmp(img_sha, verify_sha) != 0) {
        free(disk_buf);
        fprintf(stderr, "Error: Post-build self-verification failed (code %d)\n", err);
        return 1;
    }

    FILE *ofp = fopen(output_path, "wb");
    if (!ofp) {
        free(disk_buf);
        fprintf(stderr, "Error: Cannot open output image %s for writing\n", output_path);
        return 1;
    }
    size_t written = fwrite(disk_buf, 1, (size_t)image_bytes, ofp);
    fclose(ofp);
    free(disk_buf);

    if (written != (size_t)image_bytes) {
        fprintf(stderr, "Error: Short write to %s (%zu of %llu bytes)\n",
                output_path, written, (unsigned long long)image_bytes);
        return 1;
    }

    if (manifest_path) {
        if (write_json_manifest(manifest_path, output_path, &man, img_sha) != EOK) {
            fprintf(stderr, "Warning: Failed to write JSON manifest %s\n", manifest_path);
        }
    }

    printf("Live USB image build successful:\n");
    printf("  Output Image:    %s (%llu bytes)\n", output_path, (unsigned long long)man.image_size_bytes);
    printf("  Revision:        %s\n", man.source_revision);
    printf("  Deterministic:   %s\n", deterministic ? "true" : "false");
    printf("  ESP Partition:   LBA %llu (%llu sectors)\n",
           (unsigned long long)man.esp_start_lba, (unsigned long long)man.esp_sectors);
    printf("  Root Partition:  LBA %llu (%llu sectors)\n",
           (unsigned long long)man.root_start_lba, (unsigned long long)man.root_sectors);
    printf("  Image SHA-256:   %s\n", img_sha);
    if (manifest_path) {
        printf("  Manifest File:   %s\n", manifest_path);
    }
    return 0;
}
