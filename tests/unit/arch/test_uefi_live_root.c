#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "uefi_live_root.h"
#include "zefite/fs/ext2.h"
#include "zefite/lib/sha256.h"
#include "zefite/live/live_manifest.h"
#include "zefite/live/usb_gpt.h"

struct __attribute__((packed)) test_hd_path {
    uint8_t type;
    uint8_t subtype;
    uint16_t length;
    uint32_t number;
    uint64_t start;
    uint64_t blocks;
    gpt_guid_t guid;
    uint8_t format;
    uint8_t signature_type;
};

struct test_device_path {
    uint8_t prefix[4];
    struct test_hd_path hd;
    uint8_t end[4];
};

static const struct efi_guid g_fs_id     = {0x964e5b22, 0x6459, 0x11d2, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};
static const struct efi_guid g_path_id   = {0x09576e91, 0x6d3f, 0x11d2, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};
static const struct efi_guid g_block_id  = {0x964e5b21, 0x6459, 0x11d2, {0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b}};

static bool guid_eq(const struct efi_guid *a, const struct efi_guid *b) {
    return memcmp(a, b, sizeof(*a)) == 0;
}

static bool u16_eq(const uint16_t *a, const uint16_t *b) {
    while (*a && *b) {
        if (*a != *b) return false;
        a++;
        b++;
    }
    return *a == *b;
}

typedef struct test_env {
    int esp_handle;
    int root_handle;
    int dup_root_handle;

    struct test_device_path esp_path;
    struct test_device_path root_path;
    struct test_device_path dup_root_path;

    struct efi_simple_fs fs;
    struct efi_file root_dir;
    struct efi_file zefite_dir;
    struct efi_file man_file;

    struct efi_block_media root_media;
    struct efi_block_io root_io;

    char manifest_text[LIVE_MANIFEST_TEXT_MAX];
    size_t manifest_len;
    size_t manifest_pos;

    uint8_t *root_image;
    size_t root_bytes;

    bool has_fs;
    bool has_zefite_dir;
    bool has_manifest;
    bool include_dup_root;

    void *alloc_pool_ptrs[8];
    unsigned alloc_count;
    unsigned free_count;
    void *synthetic_root_pool;
    unsigned block_reads;
} test_env_t;

static test_env_t g_env;

static uint64_t EFI_CALL mock_allocate_pool(uint32_t type, size_t size, void **out) {
    assert(type == EFI_LOADER_DATA);
    void *p;
    if (g_env.synthetic_root_pool && size == g_env.root_bytes + g_env.root_media.io_align - 1)
        p = g_env.synthetic_root_pool;
    else
        p = malloc(size ? size : 1);
    if (!p) return EFI_OUT_OF_RESOURCES;
    if (g_env.alloc_count < 8) {
        g_env.alloc_pool_ptrs[g_env.alloc_count++] = p;
    }
    *out = p;
    return 0;
}

static uint64_t EFI_CALL mock_free_pool(void *p) {
    if (p) {
        g_env.free_count++;
        if (p != g_env.synthetic_root_pool) free(p);
    }
    return 0;
}

static uint64_t EFI_CALL mock_file_close(struct efi_file *f) {
    (void)f;
    return 0;
}

static uint64_t EFI_CALL mock_file_read(struct efi_file *f, size_t *size, void *buf) {
    (void)f;
    if (g_env.manifest_pos >= g_env.manifest_len) {
        *size = 0;
        return 0;
    }
    size_t avail = g_env.manifest_len - g_env.manifest_pos;
    size_t n = *size < avail ? *size : avail;
    memcpy(buf, g_env.manifest_text + g_env.manifest_pos, n);
    g_env.manifest_pos += n;
    *size = n;
    return 0;
}

static uint64_t EFI_CALL mock_file_open(struct efi_file *dir, struct efi_file **out,
                                        const uint16_t *name, uint64_t mode, uint64_t attrs) {
    (void)mode;
    (void)attrs;
    if (dir == &g_env.root_dir && u16_eq(name, u"\\EFI\\ZEFITE") && g_env.has_zefite_dir) {
        *out = &g_env.zefite_dir;
        return 0;
    }
    if (dir == &g_env.zefite_dir && u16_eq(name, u"LIVE.MAN") && g_env.has_manifest) {
        g_env.manifest_pos = 0;
        *out = &g_env.man_file;
        return 0;
    }
    return EFI_NOT_FOUND;
}

static uint64_t EFI_CALL mock_open_volume(struct efi_simple_fs *fs, struct efi_file **root) {
    (void)fs;
    *root = &g_env.root_dir;
    return 0;
}

static uint64_t EFI_CALL mock_block_read(struct efi_block_io *io, uint32_t media_id,
                                         uint64_t lba, size_t size, void *buf) {
    (void)io;
    ++g_env.block_reads;
    if (g_env.synthetic_root_pool) return EFI_INVALID_PARAMETER;
    if (media_id != g_env.root_media.id || lba != 0 || size != g_env.root_bytes) {
        return EFI_INVALID_PARAMETER;
    }
    memcpy(buf, g_env.root_image, size);
    return 0;
}

static uint64_t EFI_CALL mock_handle_protocol(void *handle, const struct efi_guid *guid, void **out) {
    if (handle == &g_env.esp_handle) {
        if (guid_eq(guid, &g_path_id)) {
            *out = &g_env.esp_path;
            return 0;
        }
        if (guid_eq(guid, &g_fs_id) && g_env.has_fs) {
            *out = &g_env.fs;
            return 0;
        }
        return EFI_UNSUPPORTED;
    }
    if (handle == &g_env.root_handle) {
        if (guid_eq(guid, &g_path_id)) {
            *out = &g_env.root_path;
            return 0;
        }
        if (guid_eq(guid, &g_block_id)) {
            *out = &g_env.root_io;
            return 0;
        }
        return EFI_UNSUPPORTED;
    }
    if (g_env.include_dup_root && handle == &g_env.dup_root_handle) {
        if (guid_eq(guid, &g_path_id)) {
            *out = &g_env.dup_root_path;
            return 0;
        }
        if (guid_eq(guid, &g_block_id)) {
            *out = &g_env.root_io;
            return 0;
        }
    }
    return EFI_NOT_FOUND;
}

static uint64_t EFI_CALL mock_locate_handle_buffer(uint32_t search_type, const struct efi_guid *guid,
                                                   void *key, size_t *count, void ***handles) {
    (void)search_type;
    (void)key;
    if (!guid_eq(guid, &g_block_id)) return EFI_NOT_FOUND;
    size_t n = g_env.include_dup_root ? 3 : 2;
    void **arr = NULL;
    uint64_t st = mock_allocate_pool(EFI_LOADER_DATA, n * sizeof(void *), (void **)&arr);
    if (st) return st;
    arr[0] = &g_env.esp_handle;
    arr[1] = &g_env.root_handle;
    if (g_env.include_dup_root) arr[2] = &g_env.dup_root_handle;
    *count = n;
    *handles = arr;
    return 0;
}

static void init_device_path(struct test_device_path *dp, uint32_t num, uint64_t start,
                             uint64_t blocks, uint32_t guid_seed) {
    dp->prefix[0] = 0x03; dp->prefix[1] = 0x05; dp->prefix[2] = 0x04; dp->prefix[3] = 0x00;
    dp->hd.type = 4;
    dp->hd.subtype = 1;
    dp->hd.length = sizeof(struct test_hd_path);
    dp->hd.number = num;
    dp->hd.start = start;
    dp->hd.blocks = blocks;
    gpt_guid_make_deterministic(&dp->hd.guid, guid_seed);
    dp->hd.format = 2;
    dp->hd.signature_type = 2;
    dp->end[0] = 0x7f; dp->end[1] = 0xff; dp->end[2] = 0x04; dp->end[3] = 0x00;
}

static void setup_valid_env(struct efi_boot_services *bs, uint8_t *root_buf, size_t root_bytes) {
    memset(&g_env, 0, sizeof(g_env));
    memset(bs, 0, sizeof(*bs));
    bs->header.signature = EFI_BOOT_SIGNATURE;
    bs->header.header_size = sizeof(*bs);
    bs->allocate_pool = mock_allocate_pool;
    bs->free_pool = mock_free_pool;
    bs->handle_protocol = mock_handle_protocol;
    bs->locate_handle_buffer = mock_locate_handle_buffer;

    g_env.has_fs = true;
    g_env.has_zefite_dir = true;
    g_env.has_manifest = true;

    const uint64_t esp_start = 2048;
    const uint64_t esp_sectors = 1024;
    const uint64_t root_start = 4096;
    const uint64_t root_sectors = root_bytes / GPT_SECTOR_SIZE;
    const uint64_t image_bytes = (root_start + root_sectors + GPT_ARRAY_SECTORS + 8) * GPT_SECTOR_SIZE;

    init_device_path(&g_env.esp_path, 1, esp_start, esp_sectors, 0x1001);
    init_device_path(&g_env.root_path, 2, root_start, root_sectors, 0x1002);
    init_device_path(&g_env.dup_root_path, 3, root_start, root_sectors, 0x1003);

    g_env.fs.open_volume = mock_open_volume;
    g_env.root_dir.open = mock_file_open;
    g_env.root_dir.close = mock_file_close;
    g_env.zefite_dir.open = mock_file_open;
    g_env.zefite_dir.close = mock_file_close;
    g_env.man_file.read = mock_file_read;
    g_env.man_file.close = mock_file_close;

    memset(root_buf, 0, root_bytes);
    ext2_superblock_t *sb = (ext2_superblock_t *)(root_buf + EXT2_SUPERBLOCK_OFFSET);
    sb->s_magic = EXT2_SUPER_MAGIC;
    sb->s_inodes_count = 64;
    sb->s_blocks_count = (uint32_t)(root_bytes / 1024);

    g_env.root_image = root_buf;
    g_env.root_bytes = root_bytes;
    g_env.root_media.id = 7;
    g_env.root_media.present = 1;
    g_env.root_media.partition = 1;
    g_env.root_media.read_only = 1;
    g_env.root_media.block_size = GPT_SECTOR_SIZE;
    g_env.root_media.io_align = 64;
    g_env.root_media.last_block = root_sectors - 1;
    g_env.root_io.media = &g_env.root_media;
    g_env.root_io.read = mock_block_read;

    live_usb_manifest_t m;
    live_manifest_init(&m, "test-rev", 1,
                       LIVE_MANIFEST_FLAG_UEFI_ESP | LIVE_MANIFEST_FLAG_RO_INTERNAL);
    m.image_size_bytes = image_bytes;
    m.esp_start_lba = esp_start;
    m.esp_sectors = esp_sectors;
    m.root_start_lba = root_start;
    m.root_sectors = root_sectors;
    m.efi_size_bytes = 512;
    m.kernel_size_bytes = 512;
    sha256_hash("efi", 3, m.efi_sha256);
    sha256_hash("krn", 3, m.kernel_sha256);
    sha256_hash(root_buf, root_bytes, m.root_fs_sha256);
    assert(live_manifest_finalize(&m) == EOK);
    assert(live_manifest_serialize(&m, g_env.manifest_text, sizeof(g_env.manifest_text),
                                   &g_env.manifest_len) == EOK);
}

static void test_missing_and_non_live_fallbacks(void) {
    struct efi_boot_services bs;
    uint8_t root_buf[4096];
    struct live_root_snapshot snap;
    void *alloc = NULL;

    setup_valid_env(&bs, root_buf, sizeof(root_buf));
    bs.handle_protocol = NULL;
    assert(uefi_snapshot_live_root(&bs, &g_env.esp_handle, &snap, &alloc) == 0);
    assert(snap.data == NULL && snap.bytes == 0 && alloc == NULL);

    setup_valid_env(&bs, root_buf, sizeof(root_buf));
    assert(uefi_snapshot_live_root(&bs, NULL, &snap, &alloc) == 0);
    assert(snap.data == NULL && alloc == NULL);

    /* Non-generated ESP without \EFI\ZEFITE falls back cleanly to non-live boot */
    setup_valid_env(&bs, root_buf, sizeof(root_buf));
    gpt_guid_make_deterministic(&g_env.esp_path.hd.guid, 0x9999);
    g_env.has_zefite_dir = false;
    g_env.has_manifest = false;
    assert(uefi_snapshot_live_root(&bs, &g_env.esp_handle, &snap, &alloc) == 0);
    assert(snap.data == NULL);

    /* Generated live ESP missing \EFI\ZEFITE must fail closed */
    setup_valid_env(&bs, root_buf, sizeof(root_buf));
    g_env.has_zefite_dir = false;
    g_env.has_manifest = false;
    assert(uefi_snapshot_live_root(&bs, &g_env.esp_handle, &snap, &alloc) == EFI_VOLUME_CORRUPTED);

    /* Any ESP with \EFI\ZEFITE directory present but missing LIVE.MAN must fail closed */
    setup_valid_env(&bs, root_buf, sizeof(root_buf));
    gpt_guid_make_deterministic(&g_env.esp_path.hd.guid, 0x9999);
    g_env.has_zefite_dir = true;
    g_env.has_manifest = false;
    assert(uefi_snapshot_live_root(&bs, &g_env.esp_handle, &snap, &alloc) == EFI_VOLUME_CORRUPTED);
}

static void test_valid_snapshot_and_integrity_failures(void) {
    struct efi_boot_services bs;
    uint8_t root_buf[4096];
    struct live_root_snapshot snap;
    void *alloc = NULL;

    /* Valid snapshot with 64-byte alignment */
    setup_valid_env(&bs, root_buf, sizeof(root_buf));
    uint64_t rc = uefi_snapshot_live_root(&bs, &g_env.esp_handle, &snap, &alloc);
    if (rc != 0) {
        fprintf(stderr, "uefi_snapshot_live_root failed with rc=0x%llx\n", (unsigned long long)rc);
    }
    assert(rc == 0);
    assert(snap.data != NULL && alloc != NULL);
    assert(snap.bytes == sizeof(root_buf));
    assert(((uintptr_t)snap.data & 63U) == 0U);
    assert(memcmp(snap.data, root_buf, sizeof(root_buf)) == 0);
    free(alloc);
    g_env.free_count++;
    assert(g_env.alloc_count == g_env.free_count);

    /* Tampered ext2 root payload SHA-256 fails closed and frees pool */
    setup_valid_env(&bs, root_buf, sizeof(root_buf));
    root_buf[sizeof(root_buf) - 1] ^= 0x5AU;
    assert(uefi_snapshot_live_root(&bs, &g_env.esp_handle, &snap, &alloc) == EFI_VOLUME_CORRUPTED);
    assert(snap.data == NULL && alloc == NULL);
    assert(g_env.alloc_count == g_env.free_count);

    /* Duplicate root partition handle on same device path fails closed */
    setup_valid_env(&bs, root_buf, sizeof(root_buf));
    g_env.include_dup_root = true;
    assert(uefi_snapshot_live_root(&bs, &g_env.esp_handle, &snap, &alloc) == EFI_VOLUME_CORRUPTED);
    assert(g_env.alloc_count == g_env.free_count);
}

static void test_snapshot_address_window(void) {
    uint8_t root_buf[4096];
    struct efi_boot_services bs;
    struct live_root_snapshot snap;
    void *allocation;
    setup_valid_env(&bs, root_buf, sizeof(root_buf));
    g_env.synthetic_root_pool = (void *)(EFI_IDENTITY_LIMIT - sizeof(root_buf) + 1);
    assert(uefi_snapshot_live_root(&bs, &g_env.esp_handle, &snap, &allocation) == EFI_UNSUPPORTED);
    assert(!g_env.block_reads && !snap.data && !allocation && g_env.free_count == g_env.alloc_count);

    setup_valid_env(&bs, root_buf, sizeof(root_buf));
    g_env.synthetic_root_pool = (void *)(UINTPTR_MAX - 7);
    assert(uefi_snapshot_live_root(&bs, &g_env.esp_handle, &snap, &allocation) == EFI_UNSUPPORTED);
    assert(!g_env.block_reads && !snap.data && !allocation && g_env.free_count == g_env.alloc_count);

    setup_valid_env(&bs, root_buf, sizeof(root_buf));
    g_env.synthetic_root_pool = (void *)(EFI_IDENTITY_LIMIT - sizeof(root_buf) - 1);
    /* The aligned read ends exactly at the limit. The mock returns an I/O error. */
    assert(uefi_snapshot_live_root(&bs, &g_env.esp_handle, &snap, &allocation) == EFI_INVALID_PARAMETER);
    assert(g_env.block_reads == 1 && !snap.data && !allocation && g_env.free_count == g_env.alloc_count);
}

int main(void) {
    test_snapshot_address_window();
    test_missing_and_non_live_fallbacks();
    test_valid_snapshot_and_integrity_failures();
    printf("[PASS] unit_tests_uefi_live_root\n");
    return 0;
}
