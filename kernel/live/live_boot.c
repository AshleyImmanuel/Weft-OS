#include "zefite/live/live_boot.h"
#include "zefite/image_builder.h"
#include "zefite/drivers/vblk.h"
#include "zefite/drivers/part.h"
#include "zefite/bcache.h"
#include "zefite/fs/ext2.h"
#include "zefite/lib/kstring.h"

static void set_diag(live_boot_ctx_t *ctx, live_boot_state_t state,
                     live_recovery_reason_t reason, int err,
                     const char *diag, const char *hint) {
    if (!ctx) return;
    ctx->state = state;
    ctx->recovery_reason = reason;
    ctx->last_error = err;
    kstrlcpy(ctx->diagnostic_msg, diag ? diag : "", sizeof(ctx->diagnostic_msg));
    kstrlcpy(ctx->recovery_hint, hint ? hint : "", sizeof(ctx->recovery_hint));
}

void live_usb_config_init_default(live_usb_config_t *cfg) {
    if (!cfg) return;
    kmemset(cfg, 0, sizeof(*cfg));
    cfg->total_sectors = LIVE_USB_DEFAULT_SECTORS;
    cfg->sector_size = LIVE_USB_DEFAULT_SECTOR_SIZE;
    cfg->esp_size_mb = LIVE_USB_DEFAULT_ESP_MB;
    cfg->block_size = LIVE_USB_DEFAULT_BLOCK_SIZE;
    cfg->volume_label = LIVE_USB_DEFAULT_LABEL;
    cfg->source_revision = "zefite-0.1.0-live";
    cfg->deterministic = true;
    cfg->fixed_timestamp = LIVE_USB_DETERMINISTIC_TIME;
    cfg->efi_payload = NULL;
    cfg->efi_payload_size = 0;
    cfg->kernel_payload = NULL;
    cfg->kernel_payload_size = 0;
    cfg->boot_cmdline = "console=ttyS0 zefite.live=1 zefite.ro_internal=1 quiet\n";
}

static int populate_ext2_file(ext2_fs_t *fs, const char *path, uint16_t mode,
                              const void *data, size_t size) {
    uint32_t ino = 0;
    int err = ext2_create(fs, path, EXT2_S_IFREG | mode, &ino);
    if (err != EOK) {
        return err;
    }
    if (data && size > 0) {
        size_t written = 0;
        err = ext2_write_file(fs, ino, 0, data, size, &written);
        if (err != EOK) return err;
        if (written != size) return -EIO;
    }
    return EOK;
}

static int build_live_root_ext2(const live_usb_config_t *cfg, uint8_t *root_slice,
                                size_t root_bytes, uint32_t timestamp) {
    int err = image_builder_format_ext2(root_slice, root_bytes, cfg->block_size,
                                        cfg->volume_label ? cfg->volume_label : LIVE_USB_DEFAULT_LABEL,
                                        cfg->deterministic, timestamp);
    if (err != EOK) {
        return err;
    }

    vblk_device_t vblk;
    err = vblk_device_create(&vblk, "mkusb_root_tmp", root_slice, root_bytes,
                             cfg->sector_size, DEV_FLAG_NONE);
    if (err != EOK) {
        return err;
    }

    ext2_fs_t fs;
    err = ext2_mount(&vblk.base, &fs);
    if (err != EOK) {
        bcache_invalidate_device(&vblk.base, true);
        vblk_device_destroy(&vblk);
        return err;
    }

    static const char *const dirs[] = {
        "/boot", "/etc", "/bin", "/dev", "/var", "/home"
    };
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        err = ext2_mkdir(&fs, dirs[i], 0755);
        if (err != EOK && err != -EEXIST) {
            goto fail;
        }
    }

    const char *hostname = "zefite-live\n";
    err = populate_ext2_file(&fs, "/etc/hostname", 0644, hostname, kstrlen(hostname));
    if (err != EOK) goto fail;

    const char *version = "0.1.0-live\n";
    err = populate_ext2_file(&fs, "/etc/version", 0644, version, kstrlen(version));
    if (err != EOK) goto fail;

    const char *os_rel = "NAME=Zefite OS Live\nVERSION=0.1.0\nID=zefite\nMODE=live-ro\n";
    err = populate_ext2_file(&fs, "/etc/os-release", 0644, os_rel, kstrlen(os_rel));
    if (err != EOK) goto fail;

    const char *cmdline = cfg->boot_cmdline
                          ? cfg->boot_cmdline
                          : "console=ttyS0 zefite.live=1 zefite.ro_internal=1 quiet\n";
    err = populate_ext2_file(&fs, "/boot/config.txt", 0644, cmdline, kstrlen(cmdline));
    if (err != EOK) goto fail;

    if (cfg->kernel_payload && cfg->kernel_payload_size > 0) {
        err = populate_ext2_file(&fs, "/boot/kernel.bin", 0644,
                                 cfg->kernel_payload, cfg->kernel_payload_size);
        if (err != EOK) goto fail;
    }

    ext2_sync(&fs);
    ext2_unmount(&fs);
    bcache_flush_device(&vblk.base);
    bcache_invalidate_device(&vblk.base, true);
    vblk_device_destroy(&vblk);

    /* Normalize ext2 superblock mount telemetry for deterministic builds */
    ext2_superblock_t *sb = (ext2_superblock_t *)(root_slice + EXT2_SUPERBLOCK_OFFSET);
    sb->s_mnt_count = 0;
    sb->s_mtime = timestamp;
    sb->s_wtime = timestamp;
    return EOK;

fail:
    ext2_unmount(&fs);
    bcache_flush_device(&vblk.base);
    bcache_invalidate_device(&vblk.base, true);
    vblk_device_destroy(&vblk);
    return err;
}

int live_usb_image_create(const live_usb_config_t *cfg, uint8_t *disk_buf,
                          size_t disk_buf_size, live_usb_manifest_t *out_manifest,
                          char out_image_sha256[SHA256_HEX_STRING_SIZE]) {
    if (!cfg || !disk_buf || cfg->sector_size != GPT_SECTOR_SIZE) {
        return -EINVAL;
    }
    uint64_t req_bytes = (uint64_t)cfg->total_sectors * cfg->sector_size;
    if (req_bytes == 0 || disk_buf_size < req_bytes) {
        return -ENOSPC;
    }

    uint64_t esp_sectors = ((uint64_t)cfg->esp_size_mb * 1024ULL * 1024ULL) / cfg->sector_size;
    if (esp_sectors == 0 || esp_sectors + GPT_ALIGN_LBA + 4096ULL > cfg->total_sectors) {
        /* Scale ESP proportionally for compact test images while keeping >= 4200 sectors */
        esp_sectors = (cfg->total_sectors > 10240ULL) ? 4608ULL : (cfg->total_sectors / 3ULL);
    }

    kmemset(disk_buf, 0, (size_t)req_bytes);

    gpt_layout_info_t gpt;
    int err = gpt_format_live_layout(disk_buf, (size_t)req_bytes, esp_sectors,
                                     cfg->deterministic, &gpt);
    if (err != EOK) {
        return err;
    }

    uint32_t ts = cfg->fixed_timestamp ? cfg->fixed_timestamp : LIVE_USB_DETERMINISTIC_TIME;

    /* Prepare EFI binary payload (provided or minimal PE32+ stub) */
    uint8_t default_efi[512];
    const uint8_t *efi_ptr = cfg->efi_payload;
    size_t efi_len = cfg->efi_payload_size;
    if (!efi_ptr || efi_len == 0) {
        efi_len = esp_generate_minimal_efi_stub(default_efi, sizeof(default_efi));
        efi_ptr = default_efi;
    }
    err = esp_validate_efi_pe32plus(efi_ptr, efi_len);
    if (err != EOK) {
        return err;
    }

    /* Format and populate Live Root (Ext2) first so root_fs_sha256 is finalized */
    uint8_t *root_slice = disk_buf + (gpt.root_start_lba * GPT_SECTOR_SIZE);
    size_t root_bytes = (size_t)(gpt.root_sector_count * GPT_SECTOR_SIZE);
    err = build_live_root_ext2(cfg, root_slice, root_bytes, ts);
    if (err != EOK) {
        return err;
    }

    /* Populate Live Manifest */
    live_usb_manifest_t man;
    uint32_t mflags = LIVE_MANIFEST_FLAG_RO_INTERNAL | LIVE_MANIFEST_FLAG_UEFI_ESP;
    if (cfg->deterministic) {
        mflags |= LIVE_MANIFEST_FLAG_DETERMINISTIC;
    }
    live_manifest_init(&man, cfg->source_revision, ts, mflags);
    man.image_size_bytes = req_bytes;
    man.esp_start_lba = gpt.esp_start_lba;
    man.esp_sectors = gpt.esp_sector_count;
    man.root_start_lba = gpt.root_start_lba;
    man.root_sectors = gpt.root_sector_count;
    man.efi_size_bytes = efi_len;
    sha256_hash(efi_ptr, efi_len, man.efi_sha256);
    man.kernel_size_bytes = cfg->kernel_payload_size;
    if (cfg->kernel_payload && cfg->kernel_payload_size > 0) {
        sha256_hash(cfg->kernel_payload, cfg->kernel_payload_size, man.kernel_sha256);
    }
    sha256_hash(root_slice, root_bytes, man.root_fs_sha256);
    live_manifest_finalize(&man);

    char man_text[LIVE_MANIFEST_TEXT_MAX];
    size_t man_len = 0;
    err = live_manifest_serialize(&man, man_text, sizeof(man_text), &man_len);
    if (err != EOK) {
        return err;
    }

    const char *boot_cfg = cfg->boot_cmdline
                           ? cfg->boot_cmdline
                           : "console=ttyS0 zefite.live=1 zefite.ro_internal=1 quiet\n";
    esp_file_spec_t esp_files[3] = {
        { "/EFI/BOOT/BOOTX64.EFI", efi_ptr, efi_len },
        { "/EFI/ZEFITE/LIVE.MAN", (const uint8_t *)man_text, man_len },
        { "/EFI/ZEFITE/BOOT.CFG", (const uint8_t *)boot_cfg, kstrlen(boot_cfg) }
    };

    uint8_t *esp_slice = disk_buf + (gpt.esp_start_lba * GPT_SECTOR_SIZE);
    size_t esp_bytes = (size_t)(gpt.esp_sector_count * GPT_SECTOR_SIZE);
    err = esp_format_and_populate(esp_slice, esp_bytes,
                                  cfg->volume_label ? cfg->volume_label : "ZEFITE_ESP",
                                  ts, esp_files, 3U, NULL);
    if (err != EOK) {
        return err;
    }

    if (out_image_sha256) {
        uint8_t img_hash[SHA256_DIGEST_SIZE];
        sha256_hash(disk_buf, (size_t)req_bytes, img_hash);
        sha256_to_hex(img_hash, out_image_sha256);
    }
    if (out_manifest) {
        *out_manifest = man;
    }
    return EOK;
}

static int verify_ext2_root_dev(device_t *root_dev, const live_usb_manifest_t *man) {
    ext2_fs_t fs;
    int err = ext2_mount_mode(root_dev, &fs, true);
    if (err != EOK) {
        return err;
    }

    ext2_inode_t ino;
    uint32_t ino_num = 0;
    err = ext2_resolve_path(&fs, "/boot/config.txt", &ino, &ino_num);
    if (err != EOK) {
        ext2_unmount(&fs);
        return err;
    }
    err = ext2_resolve_path(&fs, "/etc/version", &ino, &ino_num);
    if (err != EOK) {
        ext2_unmount(&fs);
        return err;
    }

    if (man->kernel_size_bytes > 0) {
        err = ext2_resolve_path(&fs, "/boot/kernel.bin", &ino, &ino_num);
        if (err != EOK) {
            ext2_unmount(&fs);
            return err;
        }
        if ((uint64_t)ino.i_size != man->kernel_size_bytes) {
            ext2_unmount(&fs);
            return -EBADMSG;
        }
        sha256_ctx_t kctx;
        sha256_init(&kctx);
        uint8_t buf[512];
        uint64_t off = 0;
        while (off < ino.i_size) {
            size_t want = (ino.i_size - off > sizeof(buf))
                          ? sizeof(buf)
                          : (size_t)(ino.i_size - off);
            size_t got = 0;
            err = ext2_read_file(&fs, &ino, off, buf, want, &got);
            if (err != EOK || got != want) {
                ext2_unmount(&fs);
                return (err != EOK) ? err : -EIO;
            }
            sha256_update(&kctx, buf, got);
            off += got;
        }
        uint8_t khash[SHA256_DIGEST_SIZE];
        sha256_final(&kctx, khash);
        if (kmemcmp(khash, man->kernel_sha256, SHA256_DIGEST_SIZE) != 0) {
            ext2_unmount(&fs);
            return -EBADMSG;
        }
    }

    ext2_unmount(&fs);
    return EOK;
}

static int verify_image(const uint8_t *disk_buf, size_t disk_buf_size, bool require_entry,
                        live_usb_manifest_t *out_manifest,
                        char out_image_sha256[SHA256_HEX_STRING_SIZE]) {
    if (!disk_buf || disk_buf_size < (4096U * GPT_SECTOR_SIZE)) {
        return -EINVAL;
    }

    gpt_layout_info_t gpt;
    int err = gpt_validate_image(disk_buf, disk_buf_size, &gpt);
    if (err != EOK) {
        return err;
    }

    const uint8_t *esp_slice = disk_buf + (gpt.esp_start_lba * GPT_SECTOR_SIZE);
    size_t esp_bytes = (size_t)(gpt.esp_sector_count * GPT_SECTOR_SIZE);
    esp_info_t esp;
    err = esp_validate(esp_slice, esp_bytes, &esp);
    if (err != EOK) {
        return err;
    }

    char man_text[LIVE_MANIFEST_TEXT_MAX];
    size_t man_sz = 0;
    err = esp_read_file(esp_slice, esp_bytes, "/EFI/ZEFITE/LIVE.MAN",
                        (uint8_t *)man_text, sizeof(man_text) - 1, &man_sz);
    if (err != EOK) {
        return err;
    }
    man_text[man_sz] = '\0';

    live_usb_manifest_t man;
    err = live_manifest_parse(man_text, man_sz, &man);
    if (err != EOK) {
        return err;
    }

    if (man.image_size_bytes != disk_buf_size ||
        man.esp_start_lba != gpt.esp_start_lba ||
        man.esp_sectors != gpt.esp_sector_count ||
        man.root_start_lba != gpt.root_start_lba ||
        man.root_sectors != gpt.root_sector_count) {
        return -EBADMSG;
    }

    if (esp.bootx64_size != man.efi_size_bytes ||
        kmemcmp(esp.bootx64_sha256, man.efi_sha256, SHA256_DIGEST_SIZE) != 0) {
        return -EBADMSG;
    }

    /* Verify Live Root Ext2 partition digest & kernel file */
    const uint8_t *root_slice = disk_buf + (gpt.root_start_lba * GPT_SECTOR_SIZE);
    size_t root_bytes = (size_t)(gpt.root_sector_count * GPT_SECTOR_SIZE);
    uint8_t root_hash[SHA256_DIGEST_SIZE];
    sha256_hash(root_slice, root_bytes, root_hash);
    if (kmemcmp(root_hash, man.root_fs_sha256, SHA256_DIGEST_SIZE) != 0) {
        return -EBADMSG;
    }

    vblk_device_t vblk;
    err = vblk_device_create(&vblk, "mkusb_verify_ro", (void *)(uintptr_t)root_slice, root_bytes,
                             GPT_SECTOR_SIZE, DEV_FLAG_READONLY);
    if (err != EOK) {
        return err;
    }
    err = verify_ext2_root_dev(&vblk.base, &man);
    bcache_invalidate_device(&vblk.base, true);
    vblk_device_destroy(&vblk);
    if (err != EOK) {
        return err;
    }

    if (require_entry && man.kernel_size_bytes == 0) return -ENODATA;
    if (require_entry && !esp.bootx64_has_entry) return -ENOEXEC;
    if (out_image_sha256) {
        uint8_t img_hash[SHA256_DIGEST_SIZE];
        sha256_hash(disk_buf, disk_buf_size, img_hash);
        sha256_to_hex(img_hash, out_image_sha256);
    }
    if (out_manifest) {
        *out_manifest = man;
    }
    return EOK;
}

int live_usb_image_verify(const uint8_t *disk_buf, size_t disk_buf_size,
                          live_usb_manifest_t *out_manifest,
                          char out_image_sha256[SHA256_HEX_STRING_SIZE]) {
    return verify_image(disk_buf, disk_buf_size, false, out_manifest, out_image_sha256);
}

int live_usb_image_check_boot_inputs(const uint8_t *disk_buf, size_t disk_buf_size,
                                     live_usb_manifest_t *out_manifest,
                                     char out_image_sha256[SHA256_HEX_STRING_SIZE]) {
    return verify_image(disk_buf, disk_buf_size, true, out_manifest, out_image_sha256);
}

void live_boot_ctx_init(live_boot_ctx_t *ctx) {
    if (!ctx) return;
    kmemset(ctx, 0, sizeof(*ctx));
    ctx->state = LIVE_STATE_UNINIT;
    ctx->recovery_reason = LIVE_REC_NONE;
}

static uint32_t gpt_hdr_crc_local(const gpt_header_t *hdr) {
    gpt_header_t copy = *hdr;
    copy.header_crc32 = 0;
    return gpt_crc32(&copy, GPT_HEADER_SIZE);
}

static int stream_crc32_dev(device_t *dev, uint64_t start_lba, uint32_t num_sectors, uint32_t *out_crc) {
    uint8_t sec[GPT_SECTOR_SIZE];
    uint32_t crc = 0xFFFFFFFFU;
    for (uint32_t s = 0; s < num_sectors; s++) {
        size_t nread = 0;
        int err = device_read(dev, (start_lba + s) * GPT_SECTOR_SIZE, sec, sizeof(sec), &nread);
        if (err != EOK || nread != sizeof(sec)) {
            return (err != EOK) ? err : -EIO;
        }
        for (size_t i = 0; i < sizeof(sec); i++) {
            crc ^= (uint32_t)sec[i];
            for (int b = 0; b < 8; b++) {
                uint32_t mask = (uint32_t)-(int32_t)(crc & 1U);
                crc = (crc >> 1) ^ (0xEDB88320U & mask);
            }
        }
    }
    *out_crc = ~crc;
    return EOK;
}

static int validate_gpt_header_dev(device_t *dev, uint64_t total_sectors,
                                   uint64_t exp_lba, uint64_t exp_alt,
                                   uint64_t exp_arr_lba, gpt_header_t *out_hdr) {
    uint8_t sec[GPT_SECTOR_SIZE];
    size_t nread = 0;
    int err = device_read(dev, exp_lba * GPT_SECTOR_SIZE, sec, sizeof(sec), &nread);
    if (err != EOK || nread != sizeof(sec)) {
        return (err != EOK) ? err : -EIO;
    }

    gpt_header_t hdr;
    kmemcpy(&hdr, sec, sizeof(hdr));
    if (hdr.signature != GPT_SIGNATURE_MAGIC || hdr.revision != GPT_REVISION_1_0 ||
        hdr.header_size != GPT_HEADER_SIZE || hdr.sizeof_partition_entry != GPT_ENTRY_SIZE ||
        hdr.num_partition_entries != GPT_MAX_ENTRIES ||
        hdr.my_lba != exp_lba || hdr.alternate_lba != exp_alt ||
        hdr.partition_entry_lba != exp_arr_lba ||
        hdr.first_usable_lba < GPT_FIRST_USABLE_LBA ||
        hdr.last_usable_lba >= total_sectors - (GPT_ARRAY_SECTORS + 1ULL) ||
        hdr.first_usable_lba > hdr.last_usable_lba) {
        return -EBADMSG;
    }

    if (gpt_hdr_crc_local(&hdr) != hdr.header_crc32) {
        return -EBADMSG;
    }

    uint32_t arr_crc = 0;
    err = stream_crc32_dev(dev, exp_arr_lba, GPT_ARRAY_SECTORS, &arr_crc);
    if (err != EOK) return err;
    if (arr_crc != hdr.partition_entry_array_crc32) {
        return -EBADMSG;
    }

    *out_hdr = hdr;
    return EOK;
}

static int extract_gpt_partitions_dev(device_t *dev, uint64_t arr_lba,
                                      const gpt_header_t *hdr, gpt_layout_info_t *info) {
    gpt_guid_t esp_type;
    gpt_guid_t root_type;
    gpt_guid_esp(&esp_type);
    gpt_guid_linux_data(&root_type);

    bool found_esp = false;
    bool found_root = false;
    uint8_t sec[GPT_SECTOR_SIZE];

    for (uint32_t s = 0; s < GPT_ARRAY_SECTORS; s++) {
        size_t nread = 0;
        int err = device_read(dev, (arr_lba + s) * GPT_SECTOR_SIZE, sec, sizeof(sec), &nread);
        if (err != EOK || nread != sizeof(sec)) {
            return (err != EOK) ? err : -EIO;
        }
        for (uint32_t e = 0; e < 4U; e++) {
            gpt_entry_t ent;
            kmemcpy(&ent, sec + ((size_t)e * GPT_ENTRY_SIZE), sizeof(ent));
            if (gpt_guid_is_zero(&ent.type_guid)) continue;
            if (ent.starting_lba < hdr->first_usable_lba ||
                ent.ending_lba > hdr->last_usable_lba ||
                ent.ending_lba < ent.starting_lba) {
                return -EBADMSG;
            }
            if (gpt_guid_equal(&ent.type_guid, &esp_type) && !found_esp) {
                info->esp_start_lba = ent.starting_lba;
                info->esp_sector_count = ent.ending_lba - ent.starting_lba + 1ULL;
                found_esp = true;
            } else if (gpt_guid_equal(&ent.type_guid, &root_type) && !found_root) {
                info->root_start_lba = ent.starting_lba;
                info->root_sector_count = ent.ending_lba - ent.starting_lba + 1ULL;
                found_root = true;
            }
        }
    }

    return (found_esp && found_root) ? EOK : -ENOENT;
}

static int stream_sha256_dev(device_t *dev, uint64_t start_lba, uint64_t num_sectors,
                             uint8_t out_hash[SHA256_DIGEST_SIZE]) {
    sha256_ctx_t ctx;
    sha256_init(&ctx);
    uint8_t sec[GPT_SECTOR_SIZE];
    for (uint64_t s = 0; s < num_sectors; s++) {
        size_t nread = 0;
        int err = device_read(dev, (start_lba + s) * GPT_SECTOR_SIZE, sec, sizeof(sec), &nread);
        if (err != EOK || nread != sizeof(sec)) {
            return (err != EOK) ? err : -EIO;
        }
        sha256_update(&ctx, sec, sizeof(sec));
    }
    sha256_final(&ctx, out_hash);
    return EOK;
}

int live_boot_probe_and_verify(live_boot_ctx_t *ctx, device_t *usb_dev,
                               live_policy_state_t *policy,
                               device_t **internal_disks, size_t internal_count) {
    if (!ctx) {
        return -EINVAL;
    }
    live_boot_ctx_init(ctx);
    ctx->state = LIVE_STATE_PROBING_MEDIA;

    /* Enforce RO internal disk policy immediately before any storage probe/mount */
    ctx->state = LIVE_STATE_ENFORCING_RO_INTERNAL;
    if (policy) {
        live_policy_activate(policy, true);
        if (usb_dev) {
            live_policy_register_device(policy, usb_dev, LIVE_MEDIA_BOOT_USB);
        }
        if (internal_disks) {
            for (size_t i = 0; i < internal_count; i++) {
                if (internal_disks[i]) {
                    live_policy_register_device(policy, internal_disks[i], LIVE_MEDIA_INTERNAL_FIXED);
                }
            }
        }
        ctx->ro_internal_enforced = true;
    }

    if (!usb_dev || usb_dev->dev_class != DEV_CLASS_BLOCK ||
        usb_dev->block_info.sector_size != GPT_SECTOR_SIZE ||
        usb_dev->block_info.total_sectors < 4096ULL) {
        set_diag(ctx, LIVE_STATE_RECOVERY_MODE, LIVE_REC_NO_LIVE_MEDIA, -ENODEV,
                 "No valid live USB block device found",
                 "Attach a verified Zefite Live USB image or recreate media with mkzefite_usb");
        return -ENODEV;
    }

    ctx->state = LIVE_STATE_VALIDATING_GPT_ESP;
    uint64_t total_sectors = usb_dev->block_info.total_sectors;
    ctx->gpt.total_sectors = total_sectors;

    /* Read and validate Protective MBR */
    uint8_t mbr_sec[GPT_SECTOR_SIZE];
    size_t nread = 0;
    int err = device_read(usb_dev, 0, mbr_sec, sizeof(mbr_sec), &nread);
    if (err != EOK || nread != sizeof(mbr_sec)) {
        set_diag(ctx, LIVE_STATE_RECOVERY_MODE, LIVE_REC_IO_ERROR,
                 (err != EOK) ? err : -EIO,
                 "I/O error reading sector 0 on live media",
                 "Check USB port/media health and rebuild image on disposable media");
        return ctx->last_error;
    }

    mbr_sector_t pmbr;
    kmemcpy(&pmbr, mbr_sec, sizeof(pmbr));
    mbr_partition_entry_t p0;
    bool pmbr_ok = (mbr_validate(&pmbr) == EOK &&
                    mbr_get_partition(&pmbr, 0, &p0) == EOK &&
                    p0.type == GPT_PROTECTIVE_MBR_TYPE);

    gpt_header_t pri_hdr;
    gpt_header_t bak_hdr;
    uint64_t bak_hdr_lba = total_sectors - 1ULL;
    uint64_t bak_arr_lba = total_sectors - (GPT_ARRAY_SECTORS + 1ULL);

    int pri_err = validate_gpt_header_dev(usb_dev, total_sectors, 1ULL, bak_hdr_lba, 2ULL, &pri_hdr);
    int bak_err = validate_gpt_header_dev(usb_dev, total_sectors, bak_hdr_lba, 1ULL, bak_arr_lba, &bak_hdr);
    ctx->gpt.primary_valid = (pri_err == EOK) && pmbr_ok;
    ctx->gpt.backup_valid = (bak_err == EOK);

    if (!ctx->gpt.primary_valid) {
        if (ctx->gpt.backup_valid) {
            set_diag(ctx, LIVE_STATE_RECOVERY_NEEDED, LIVE_REC_CORRUPT_PRIMARY_GPT, -EBADMSG,
                     "Primary GPT or Protective MBR corrupted; valid Backup GPT available",
                     "Run live_boot_recover_gpt_from_backup on disposable media or recreate USB");
            return -EBADMSG;
        }
        set_diag(ctx, LIVE_STATE_RECOVERY_MODE, LIVE_REC_CORRUPT_BACKUP_GPT, -EBADMSG,
                 "Both Primary and Backup GPT headers are invalid",
                 "Recreate live USB image using mkzefite_usb onto a verified disposable target");
        return -EBADMSG;
    }
    if (!ctx->gpt.backup_valid) {
        set_diag(ctx, LIVE_STATE_RECOVERY_MODE, LIVE_REC_CORRUPT_BACKUP_GPT, -EBADMSG,
                 "Backup GPT header/array CRC mismatch",
                 "Recreate live USB image using mkzefite_usb");
        return -EBADMSG;
    }

    err = extract_gpt_partitions_dev(usb_dev, 2ULL, &pri_hdr, &ctx->gpt);
    if (err != EOK) {
        set_diag(ctx, LIVE_STATE_RECOVERY_MODE, LIVE_REC_CORRUPT_PRIMARY_GPT, err,
                 "Missing or overlapping ESP/LiveRoot GPT partitions",
                 "Recreate live USB image using mkzefite_usb");
        return err;
    }
    ctx->gpt.disk_guid = pri_hdr.disk_guid;

    /* Validate ESP & BOOTX64.EFI */
    err = esp_validate_dev(usb_dev, ctx->gpt.esp_start_lba, ctx->gpt.esp_sector_count, &ctx->esp);
    if (err != EOK) {
        live_recovery_reason_t rr = (err == -ENOENT) ? LIVE_REC_MISSING_EFI : LIVE_REC_CORRUPT_ESP;
        set_diag(ctx, LIVE_STATE_RECOVERY_MODE, rr, err,
                 (rr == LIVE_REC_MISSING_EFI) ? "Missing /EFI/BOOT/BOOTX64.EFI on ESP"
                                              : "Corrupt FAT ESP metadata or FAT mismatch",
                 "Recreate live USB ESP and verify SHA-256 checksum");
        return err;
    }

    /* Validate Live Manifest & EFI payload */
    ctx->state = LIVE_STATE_VALIDATING_MANIFEST;
    char man_text[LIVE_MANIFEST_TEXT_MAX];
    size_t man_sz = 0;
    err = esp_read_file_dev(usb_dev, ctx->gpt.esp_start_lba, ctx->gpt.esp_sector_count,
                            "/EFI/ZEFITE/LIVE.MAN", (uint8_t *)man_text, sizeof(man_text) - 1, &man_sz);
    if (err != EOK) {
        set_diag(ctx, LIVE_STATE_RECOVERY_MODE, LIVE_REC_CORRUPT_MANIFEST, err,
                 "Missing or unreadable /EFI/ZEFITE/LIVE.MAN on ESP",
                 "Recreate live USB image with valid LIVE.MAN");
        return err;
    }
    man_text[man_sz] = '\0';

    err = live_manifest_parse(man_text, man_sz, &ctx->manifest);
    if (err != EOK) {
        set_diag(ctx, LIVE_STATE_RECOVERY_MODE, LIVE_REC_CORRUPT_MANIFEST, err,
                 "Live manifest failed CRC32 or schema validation",
                 "Refusing unverified boot; recreate live USB image");
        return err;
    }

    if (ctx->esp.bootx64_size != ctx->manifest.efi_size_bytes) {
        set_diag(ctx, LIVE_STATE_RECOVERY_MODE, LIVE_REC_CORRUPT_MANIFEST, -EBADMSG,
                 "BOOTX64.EFI size does not match live manifest",
                 "Recreate live USB image");
        return -EBADMSG;
    }

    if (kmemcmp(ctx->esp.bootx64_sha256, ctx->manifest.efi_sha256, SHA256_DIGEST_SIZE) != 0) {
        set_diag(ctx, LIVE_STATE_RECOVERY_MODE, LIVE_REC_CORRUPT_MANIFEST, -EBADMSG,
                 "BOOTX64.EFI SHA-256 mismatch against live manifest",
                 "Media may be tampered or corrupted; recreate live USB image");
        return -EBADMSG;
    }

    /* Validate Live Root Ext2 partition & kernel payload */
    ctx->state = LIVE_STATE_MOUNTING_LIVE_ROOT;
    uint8_t root_hash[SHA256_DIGEST_SIZE];
    err = stream_sha256_dev(usb_dev, ctx->gpt.root_start_lba, ctx->gpt.root_sector_count, root_hash);
    if (err != EOK) {
        set_diag(ctx, LIVE_STATE_RECOVERY_MODE, LIVE_REC_IO_ERROR, err,
                 "I/O error hashing live root partition",
                 "Check live media and recreate image");
        return err;
    }
    if (kmemcmp(root_hash, ctx->manifest.root_fs_sha256, SHA256_DIGEST_SIZE) != 0) {
        set_diag(ctx, LIVE_STATE_RECOVERY_MODE, LIVE_REC_ROOT_FS_INVALID, -EBADMSG,
                 "Live root filesystem SHA-256 mismatch",
                 "Live root image is corrupted; recreate live USB media");
        return -EBADMSG;
    }

    part_device_t root_part;
    err = part_device_create(&root_part, "live_p2_ro", usb_dev,
                             ctx->gpt.root_start_lba, ctx->gpt.root_sector_count,
                             MBR_PARTITION_TYPE_EXT2, 2);
    if (err != EOK) {
        set_diag(ctx, LIVE_STATE_RECOVERY_MODE, LIVE_REC_ROOT_FS_INVALID, err,
                 "Failed creating read-only partition wrapper for live root",
                 "Inspect device registry capacity and retry boot");
        return err;
    }
    root_part.base.flags |= DEV_FLAG_READONLY;

    err = verify_ext2_root_dev(&root_part.base, &ctx->manifest);
    bcache_invalidate_device(&root_part.base, true);
    device_unregister(&root_part.base);

    if (err != EOK) {
        set_diag(ctx, LIVE_STATE_RECOVERY_MODE, LIVE_REC_KERNEL_HASH_MISMATCH, err,
                 "Live root kernel/config validation failed",
                 "Recreate live USB image and verify SHA-256");
        return err;
    }

    ctx->live_root_verified = true;
    set_diag(ctx, LIVE_STATE_READY, LIVE_REC_NONE, EOK,
             "Live USB GPT, ESP, manifest, and read-only root verified; internal disks protected RO",
             "");
    return EOK;
}

int live_boot_recover_gpt_from_backup(live_boot_ctx_t *ctx, device_t *usb_dev,
                                      bool allow_disposable_repair) {
    if (!ctx || !usb_dev || usb_dev->dev_class != DEV_CLASS_BLOCK ||
        usb_dev->block_info.sector_size != GPT_SECTOR_SIZE) {
        return -EINVAL;
    }
    if (!allow_disposable_repair) {
        set_diag(ctx, LIVE_STATE_RECOVERY_MODE, LIVE_REC_CORRUPT_PRIMARY_GPT, -EPERM,
                 "Primary GPT repair refused without disposable media confirmation",
                 "Confirm disposable media or recreate USB image cleanly");
        return -EPERM;
    }
    if (usb_dev->flags & DEV_FLAG_READONLY) {
        set_diag(ctx, LIVE_STATE_RECOVERY_MODE, LIVE_REC_CORRUPT_PRIMARY_GPT, -EROFS,
                 "Cannot repair Primary GPT on read-only media",
                 "Recreate live USB image on writable disposable media");
        return -EROFS;
    }

    uint64_t total_sectors = usb_dev->block_info.total_sectors;
    if (total_sectors < GPT_FIRST_USABLE_LBA + GPT_ARRAY_SECTORS + 4ULL) {
        return -EINVAL;
    }
    uint64_t bak_hdr_lba = total_sectors - 1ULL;
    uint64_t bak_arr_lba = total_sectors - (GPT_ARRAY_SECTORS + 1ULL);

    gpt_header_t bak_hdr;
    int err = validate_gpt_header_dev(usb_dev, total_sectors, bak_hdr_lba, 1ULL, bak_arr_lba, &bak_hdr);
    if (err != EOK) {
        set_diag(ctx, LIVE_STATE_RECOVERY_MODE, LIVE_REC_CORRUPT_BACKUP_GPT, err,
                 "Backup GPT is invalid; cannot recover Primary GPT",
                 "Recreate live USB image from verified build");
        return err;
    }

    /* Restore Protective MBR at LBA 0 */
    mbr_sector_t pmbr;
    mbr_init(&pmbr);
    uint32_t pmbr_sectors = (total_sectors - 1ULL > 0xFFFFFFFFULL)
                            ? 0xFFFFFFFFU
                            : (uint32_t)(total_sectors - 1ULL);
    mbr_set_partition(&pmbr, 0, MBR_PARTITION_STATUS_INACTIVE,
                      GPT_PROTECTIVE_MBR_TYPE, 1U, pmbr_sectors);
    size_t nwritten = 0;
    err = device_write(usb_dev, 0, &pmbr, sizeof(pmbr), &nwritten);
    if (err != EOK || nwritten != sizeof(pmbr)) {
        return (err != EOK) ? err : -EIO;
    }

    /* Copy Backup GPT Array -> Primary GPT Array (LBA 2..33) */
    uint8_t sec[GPT_SECTOR_SIZE];
    for (uint32_t s = 0; s < GPT_ARRAY_SECTORS; s++) {
        size_t nread = 0;
        err = device_read(usb_dev, (bak_arr_lba + s) * GPT_SECTOR_SIZE, sec, sizeof(sec), &nread);
        if (err != EOK || nread != sizeof(sec)) {
            return (err != EOK) ? err : -EIO;
        }
        err = device_write(usb_dev, (2ULL + s) * GPT_SECTOR_SIZE, sec, sizeof(sec), &nwritten);
        if (err != EOK || nwritten != sizeof(sec)) {
            return (err != EOK) ? err : -EIO;
        }
    }

    /* Rebuild Primary GPT Header at LBA 1 */
    gpt_header_t pri_hdr = bak_hdr;
    pri_hdr.my_lba = 1ULL;
    pri_hdr.alternate_lba = bak_hdr_lba;
    pri_hdr.partition_entry_lba = 2ULL;
    pri_hdr.header_crc32 = gpt_hdr_crc_local(&pri_hdr);

    kmemset(sec, 0, sizeof(sec));
    kmemcpy(sec, &pri_hdr, sizeof(pri_hdr));
    err = device_write(usb_dev, GPT_SECTOR_SIZE, sec, sizeof(sec), &nwritten);
    if (err != EOK || nwritten != sizeof(sec)) {
        return (err != EOK) ? err : -EIO;
    }
    device_flush(usb_dev);

    ctx->gpt_repaired_from_backup = true;
    ctx->gpt.primary_valid = true;
    ctx->recovery_reason = LIVE_REC_NONE;
    ctx->state = LIVE_STATE_VALIDATING_GPT_ESP;
    kstrlcpy(ctx->diagnostic_msg, "Primary GPT restored from verified Backup GPT",
             sizeof(ctx->diagnostic_msg));
    return EOK;
}

const char *live_boot_state_name(live_boot_state_t state) {
    switch (state) {
        case LIVE_STATE_UNINIT:                return "UNINIT";
        case LIVE_STATE_PROBING_MEDIA:         return "PROBING_MEDIA";
        case LIVE_STATE_VALIDATING_GPT_ESP:    return "VALIDATING_GPT_ESP";
        case LIVE_STATE_VALIDATING_MANIFEST:   return "VALIDATING_MANIFEST";
        case LIVE_STATE_ENFORCING_RO_INTERNAL: return "ENFORCING_RO_INTERNAL";
        case LIVE_STATE_MOUNTING_LIVE_ROOT:    return "MOUNTING_LIVE_ROOT";
        case LIVE_STATE_READY:                 return "READY";
        case LIVE_STATE_RECOVERY_NEEDED:       return "RECOVERY_NEEDED";
        case LIVE_STATE_RECOVERY_MODE:         return "RECOVERY_MODE";
        case LIVE_STATE_FAILED:                return "FAILED";
        default:                               return "UNKNOWN";
    }
}

const char *live_recovery_reason_name(live_recovery_reason_t reason) {
    switch (reason) {
        case LIVE_REC_NONE:                return "NONE";
        case LIVE_REC_NO_LIVE_MEDIA:       return "NO_LIVE_MEDIA";
        case LIVE_REC_IO_ERROR:            return "IO_ERROR";
        case LIVE_REC_CORRUPT_PRIMARY_GPT: return "CORRUPT_PRIMARY_GPT";
        case LIVE_REC_CORRUPT_BACKUP_GPT:  return "CORRUPT_BACKUP_GPT";
        case LIVE_REC_CORRUPT_ESP:         return "CORRUPT_ESP";
        case LIVE_REC_MISSING_EFI:         return "MISSING_EFI";
        case LIVE_REC_CORRUPT_MANIFEST:    return "CORRUPT_MANIFEST";
        case LIVE_REC_KERNEL_HASH_MISMATCH:return "KERNEL_HASH_MISMATCH";
        case LIVE_REC_ROOT_FS_INVALID:     return "ROOT_FS_INVALID";
        default:                           return "UNKNOWN";
    }
}

int live_boot_format_diagnostics(const live_boot_ctx_t *ctx, char *out_buf, size_t buf_size) {
    if (!ctx || !out_buf || buf_size == 0) {
        return -EINVAL;
    }
    int n = ksnprintf(out_buf, buf_size,
                      "STATE=%s REASON=%s ERR=%d RO_INTERNAL=%s REPAIRED=%s DIAG=%s HINT=%s\n",
                      live_boot_state_name(ctx->state),
                      live_recovery_reason_name(ctx->recovery_reason),
                      ctx->last_error,
                      ctx->ro_internal_enforced ? "true" : "false",
                      ctx->gpt_repaired_from_backup ? "true" : "false",
                      ctx->diagnostic_msg,
                      ctx->recovery_hint);
    if (n < 0 || (size_t)n >= buf_size) {
        return -ENOSPC;
    }
    return EOK;
}
