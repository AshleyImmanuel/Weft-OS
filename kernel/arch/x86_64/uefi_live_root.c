#include "uefi_live_root.h"
#include "zefite/fs/ext2.h"
#include "zefite/kstring.h"
#include "zefite/live/live_boot.h"

static const struct efi_guid loaded_id = {0x5b1b31a1,0x9562,0x11d2,{0x8e,0x3f,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
static const struct efi_guid fs_id = {0x964e5b22,0x6459,0x11d2,{0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
static const struct efi_guid path_id = {0x09576e91,0x6d3f,0x11d2,{0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b}};
static const struct efi_guid block_id = {0x964e5b21,0x6459,0x11d2,{0x8e,0x39,0x00,0xa0,0xc9,0x69,0x72,0x3b}};

struct __attribute__((packed)) hd_path {
    uint8_t type, subtype;
    uint16_t length;
    uint32_t number;
    uint64_t start, blocks;
    gpt_guid_t guid;
    uint8_t format, signature_type;
};
_Static_assert(sizeof(struct hd_path) == 42, "UEFI hard drive device path");

/* A hard drive node must be the final node of this single-instance device path.
   Match the complete prefix: different USB devices may have identical cloned GPT GUIDs. */
static const struct hd_path *partition_path(const uint8_t *path, size_t *prefix) {
    size_t pos = 0;
    if (!path) return NULL;
    while (pos <= UINT16_MAX - 4U) {
        const uint8_t *p = path + pos;
        size_t length = p[2] | ((size_t)p[3] << 8);
        if (p[0] == 0x7f || length < 4 || length > UINT16_MAX - pos - 4U) return NULL;
        if (p[0] == 4 && p[1] == 1) {
            if (!pos || length != sizeof(struct hd_path) ||
                kmemcmp(p + length, "\x7f\xff\x04\x00", 4)) return NULL;
            const struct hd_path *hd = (const void *)p;
            if (hd->format != 2 || hd->signature_type != 2 || !hd->number ||
                !hd->blocks || gpt_guid_is_zero(&hd->guid)) return NULL;
            *prefix = pos;
            return hd;
        }
        pos += length;
    }
    return NULL;
}

static bool generated_esp(const struct hd_path *esp) {
    if (!esp) return false;
    gpt_guid_t guid;
    gpt_guid_make_deterministic(&guid, 0x1001);
    if (gpt_guid_equal(&guid, &esp->guid)) return true;
    gpt_guid_make_deterministic(&guid, 0x2001);
    return gpt_guid_equal(&guid, &esp->guid);
}

static uint64_t read_manifest(struct efi_simple_fs *fs, live_usb_manifest_t *manifest) {
    struct efi_file *root = NULL, *dir = NULL, *file = NULL;
    uint64_t status = fs->open_volume(fs, &root);
    if (status) return status == EFI_NOT_FOUND ? EFI_VOLUME_CORRUPTED : status;
    if (!root || !root->open || !root->close) return EFI_VOLUME_CORRUPTED;
    status = root->open(root, &dir, u"\\EFI\\ZEFITE", 1, 0);
    root->close(root);
    if (status) return status;
    if (!dir || !dir->open || !dir->close) return EFI_VOLUME_CORRUPTED;
    status = dir->open(dir, &file, u"LIVE.MAN", 1, 0);
    dir->close(dir);
    if (status) return status == EFI_NOT_FOUND ? EFI_VOLUME_CORRUPTED : status;
    if (!file || !file->close || !file->read) return EFI_VOLUME_CORRUPTED;

    char text[LIVE_MANIFEST_TEXT_MAX + 1];
    size_t used = 0;
    while (used < sizeof(text)) {
        size_t n = sizeof(text) - used;
        status = file->read(file, &n, text + used);
        if (status || n == 0) break;
        if (n > sizeof(text) - used) { status = EFI_VOLUME_CORRUPTED; break; }
        used += n;
    }
    file->close(file);
    if (status) return status == EFI_NOT_FOUND ? EFI_VOLUME_CORRUPTED : status;
    if (used > LIVE_MANIFEST_TEXT_MAX || live_manifest_parse(text, used, manifest) != EOK)
        return EFI_VOLUME_CORRUPTED;
    return 0;
}

static bool valid_layout(const live_usb_manifest_t *m, const struct hd_path *esp) {
    uint32_t required = LIVE_MANIFEST_FLAG_UEFI_ESP | LIVE_MANIFEST_FLAG_RO_INTERNAL;
    uint64_t sectors = m->image_size_bytes / GPT_SECTOR_SIZE;
    return esp && esp->start == m->esp_start_lba && esp->blocks == m->esp_sectors &&
           (m->flags & required) == required && m->image_size_bytes <= LIVE_USB_MAX_IMAGE_BYTES &&
           m->image_size_bytes % GPT_SECTOR_SIZE == 0 && m->root_start_lba > m->esp_start_lba &&
           m->esp_sectors <= m->root_start_lba - m->esp_start_lba &&
           m->root_start_lba < sectors && m->root_sectors <= sectors - m->root_start_lba &&
           sectors - m->root_start_lba - m->root_sectors >= GPT_ARRAY_SECTORS + 1;
}

static uint64_t find_root(struct efi_boot_services *bs, const uint8_t *esp_path, size_t parent,
                          const live_usb_manifest_t *m, struct efi_block_io **found) {
    if (bs->header.header_size < offsetof(struct efi_boot_services, locate_protocol) ||
        !bs->locate_handle_buffer) return EFI_UNSUPPORTED;
    size_t count = 0;
    void **handles = NULL;
    /* ByProtocol enumerates block handles; only a matched sibling is read. */
    uint64_t status = bs->locate_handle_buffer(2, &block_id, NULL, &count, &handles);
    if (status) return status;
    if (!handles) return EFI_VOLUME_CORRUPTED;
    void *match = NULL;
    const struct hd_path *esp = (const void *)(esp_path + parent);
    for (size_t i = 0; i < count; ++i) {
        void *path = NULL;
        if (bs->handle_protocol(handles[i], &path_id, &path)) continue;
        size_t n = 0;
        const struct hd_path *hd = partition_path(path, &n);
        if (!hd || n != parent || kmemcmp(path, esp_path, n) || hd->start != m->root_start_lba)
            continue;
        if (match || hd->blocks != m->root_sectors || hd->number == esp->number ||
            gpt_guid_equal(&hd->guid, &esp->guid)) {
            status = EFI_VOLUME_CORRUPTED;
            break;
        }
        match = handles[i];
    }
    if (!status) {
        void *block = NULL;
        status = match ? bs->handle_protocol(match, &block_id, &block) : EFI_NOT_FOUND;
        *found = block;
    }
    bs->free_pool(handles);
    return status;
}

static uint64_t read_root(struct efi_boot_services *bs, struct efi_block_io *io,
                          const live_usb_manifest_t *m, struct live_root_snapshot *result, void **owner) {
    const struct efi_block_media *media = io ? io->media : NULL;
    if (!media || !io->read || !media->present || !media->partition ||
        media->block_size != GPT_SECTOR_SIZE || media->last_block != m->root_sectors - 1)
        return EFI_VOLUME_CORRUPTED;
    size_t bytes = (size_t)m->root_sectors * GPT_SECTOR_SIZE;
    size_t align = media->io_align ? media->io_align : 1;
    if (bytes < EXT2_SUPERBLOCK_OFFSET + sizeof(ext2_superblock_t) ||
        (align & (align - 1)) || align > LIVE_USB_MAX_IMAGE_BYTES) return EFI_UNSUPPORTED;
    void *raw = NULL;
    uint64_t status = bs->allocate_pool(EFI_LOADER_DATA, bytes + align - 1, &raw);
    if (status) return status;
    if (!raw) return EFI_OUT_OF_RESOURCES;
    uint8_t *data = (uint8_t *)raw + ((-(uintptr_t)raw) & (align - 1));
    status = io->read(io, media->id, 0, bytes, data);
    if (!status) {
        uint8_t hash[SHA256_DIGEST_SIZE];
        const ext2_superblock_t *sb = (const void *)(data + EXT2_SUPERBLOCK_OFFSET);
        sha256_hash(data, bytes, hash);
        if (sb->s_magic != EXT2_SUPER_MAGIC || kmemcmp(hash, m->root_fs_sha256, sizeof(hash)))
            status = EFI_VOLUME_CORRUPTED;
    }
    if (status) { bs->free_pool(raw); return status; }
    *result = (struct live_root_snapshot){data, bytes};
    *owner = raw;
    return 0;
}

uint64_t uefi_snapshot_live_root(struct efi_boot_services *bs, void *image,
                                 struct live_root_snapshot *snapshot, void **allocation) {
    *snapshot = (struct live_root_snapshot){0};
    *allocation = NULL;
    if (!bs->handle_protocol) return 0;
    void *protocol = NULL;
    uint64_t status = bs->handle_protocol(image, &loaded_id, &protocol);
    if (status) return status;
    const struct efi_loaded_image *loaded = protocol;
    if (!loaded) return EFI_VOLUME_CORRUPTED;
    if (!loaded->device) return 0;
    void *path = NULL;
    status = bs->handle_protocol(loaded->device, &path_id, &path);
    if (status && status != EFI_UNSUPPORTED && status != EFI_NOT_FOUND) return status;
    size_t parent = 0;
    const struct hd_path *esp = status ? NULL : partition_path(path, &parent);
    protocol = NULL;
    status = bs->handle_protocol(loaded->device, &fs_id, &protocol);
    if (status == EFI_UNSUPPORTED || status == EFI_NOT_FOUND)
        return generated_esp(esp) ? EFI_VOLUME_CORRUPTED : 0;
    if (status) return status;
    struct efi_simple_fs *fs = protocol;
    if (!fs || !fs->open_volume) return EFI_VOLUME_CORRUPTED;
    live_usb_manifest_t manifest;
    status = read_manifest(fs, &manifest);
    if (status == EFI_NOT_FOUND) return generated_esp(esp) ? EFI_VOLUME_CORRUPTED : 0;
    if (status) return status;
    if (!valid_layout(&manifest, esp)) return EFI_VOLUME_CORRUPTED;
    struct efi_block_io *root = NULL;
    status = find_root(bs, path, parent, &manifest, &root);
    return status ? status : read_root(bs, root, &manifest, snapshot, allocation);
}
