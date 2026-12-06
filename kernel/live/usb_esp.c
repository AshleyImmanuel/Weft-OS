#include "zefite/live/usb_esp.h"
#include "zefite/lib/kstring.h"

#define FAT_ATTR_READ_ONLY  0x01U
#define FAT_ATTR_ARCHIVE    0x20U
#define FAT_ATTR_DIRECTORY  0x10U
#define FAT_ATTR_VOLUME_ID  0x08U
#define FAT_ATTR_LFN        0x0FU

#define FAT_BOOT_SIGNATURE  0xAA55U
#define FAT32_FSINFO_LEAD   0x41615252U
#define FAT32_FSINFO_STRUC  0x61417272U
#define FAT32_FSINFO_TRAIL  0xAA550000U
#define FAT32_EOC           0x0FFFFFFFU
#define FAT16_EOC           0xFFFFU

typedef struct __attribute__((packed)) fat_bpb_16 {
    uint8_t  jmp_boot[3];
    uint8_t  oem_name[8];
    uint16_t bytes_per_sector;
    uint8_t  sectors_per_cluster;
    uint16_t reserved_sector_count;
    uint8_t  num_fats;
    uint16_t root_entry_count;
    uint16_t total_sectors_16;
    uint8_t  media;
    uint16_t fat_size_16;
    uint16_t sectors_per_track;
    uint16_t num_heads;
    uint32_t hidden_sectors;
    uint32_t total_sectors_32;
    uint8_t  drive_number;
    uint8_t  reserved1;
    uint8_t  boot_sig;
    uint32_t volume_id;
    uint8_t  volume_label[11];
    uint8_t  fs_type[8];
    uint8_t  boot_code[448];
    uint16_t signature;
} fat_bpb_16_t;

typedef struct __attribute__((packed)) fat_bpb_32 {
    uint8_t  jmp_boot[3];
    uint8_t  oem_name[8];
    uint16_t bytes_per_sector;
    uint8_t  sectors_per_cluster;
    uint16_t reserved_sector_count;
    uint8_t  num_fats;
    uint16_t root_entry_count;
    uint16_t total_sectors_16;
    uint8_t  media;
    uint16_t fat_size_16;
    uint16_t sectors_per_track;
    uint16_t num_heads;
    uint32_t hidden_sectors;
    uint32_t total_sectors_32;
    uint32_t fat_size_32;
    uint16_t ext_flags;
    uint16_t fs_version;
    uint32_t root_cluster;
    uint16_t fs_info;
    uint16_t bk_boot_sec;
    uint8_t  reserved[12];
    uint8_t  drive_number;
    uint8_t  reserved1;
    uint8_t  boot_sig;
    uint32_t volume_id;
    uint8_t  volume_label[11];
    uint8_t  fs_type[8];
    uint8_t  boot_code[420];
    uint16_t signature;
} fat_bpb_32_t;

typedef struct __attribute__((packed)) fat32_fsinfo {
    uint32_t lead_sig;
    uint8_t  reserved1[480];
    uint32_t struc_sig;
    uint32_t free_count;
    uint32_t nxt_free;
    uint8_t  reserved2[12];
    uint32_t trail_sig;
} fat32_fsinfo_t;

typedef struct __attribute__((packed)) fat_dir_entry {
    uint8_t  name[11];
    uint8_t  attr;
    uint8_t  nt_res;
    uint8_t  crt_time_tenth;
    uint16_t crt_time;
    uint16_t crt_date;
    uint16_t lst_acc_date;
    uint16_t fst_clus_hi;
    uint16_t wrt_time;
    uint16_t wrt_date;
    uint16_t fst_clus_lo;
    uint32_t file_size;
} fat_dir_entry_t;

_Static_assert(sizeof(fat_bpb_16_t) == 512, "fat_bpb_16_t must be 512 bytes");
_Static_assert(sizeof(fat_bpb_32_t) == 512, "fat_bpb_32_t must be 512 bytes");
_Static_assert(sizeof(fat32_fsinfo_t) == 512, "fat32_fsinfo_t must be 512 bytes");
_Static_assert(sizeof(fat_dir_entry_t) == 32, "fat_dir_entry_t must be 32 bytes");

typedef struct esp_fs_layout {
    esp_fat_type_t fat_type;
    uint32_t       total_sectors;
    uint32_t       reserved_sectors;
    uint32_t       num_fats;
    uint32_t       fat_size_sectors;
    uint32_t       root_dir_sectors;
    uint32_t       root_cluster;
    uint32_t       first_data_sector;
    uint32_t       total_clusters;
    uint32_t       next_free_cluster;
    uint16_t       fat_date;
    uint16_t       fat_time;
} esp_fs_layout_t;

static char to_upper_ascii(char c) {
    if (c >= 'a' && c <= 'z') {
        return (char)(c - ('a' - 'A'));
    }
    return c;
}

static void write_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static void write_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static uint16_t read_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int encode_fat_83_name(const char *comp, uint8_t out11[11]) {
    if (!comp || comp[0] == '\0') {
        return -EINVAL;
    }
    kmemset(out11, ' ', 11);

    size_t i = 0;
    size_t name_len = 0;
    while (comp[i] != '\0' && comp[i] != '.') {
        if (name_len >= 8 || comp[i] == '/' || comp[i] == '\\') {
            return -EINVAL;
        }
        out11[name_len++] = (uint8_t)to_upper_ascii(comp[i]);
        i++;
    }
    if (name_len == 0) {
        return -EINVAL;
    }

    if (comp[i] == '.') {
        i++;
        size_t ext_len = 0;
        while (comp[i] != '\0') {
            if (ext_len >= 3 || comp[i] == '.' || comp[i] == '/' || comp[i] == '\\') {
                return -EINVAL;
            }
            out11[8 + ext_len++] = (uint8_t)to_upper_ascii(comp[i]);
            i++;
        }
    }
    return EOK;
}

static uint8_t *cluster_ptr(uint8_t *esp_buf, const esp_fs_layout_t *l, uint32_t clus) {
    uint32_t sec = l->first_data_sector + (clus - 2U);
    return esp_buf + ((size_t)sec * ESP_SECTOR_SIZE);
}

static uint32_t fat_get_entry(const uint8_t *esp_buf, const esp_fs_layout_t *l, uint32_t clus) {
    const uint8_t *fat = esp_buf + ((size_t)l->reserved_sectors * ESP_SECTOR_SIZE);
    if (l->fat_type == ESP_FAT_32) {
        return read_le32(fat + ((size_t)clus * 4U)) & 0x0FFFFFFFU;
    }
    return (uint32_t)read_le16(fat + ((size_t)clus * 2U));
}

static void fat_set_entry(uint8_t *esp_buf, const esp_fs_layout_t *l, uint32_t clus, uint32_t val) {
    for (uint32_t f = 0; f < l->num_fats; f++) {
        uint8_t *fat = esp_buf + ((size_t)(l->reserved_sectors + f * l->fat_size_sectors) * ESP_SECTOR_SIZE);
        if (l->fat_type == ESP_FAT_32) {
            uint32_t cur = read_le32(fat + ((size_t)clus * 4U));
            uint32_t next = (cur & 0xF0000000U) | (val & 0x0FFFFFFFU);
            write_le32(fat + ((size_t)clus * 4U), next);
        } else {
            write_le16(fat + ((size_t)clus * 2U), (uint16_t)(val & 0xFFFFU));
        }
    }
}

static bool fat_is_eoc(const esp_fs_layout_t *l, uint32_t val) {
    if (l->fat_type == ESP_FAT_32) {
        return val >= 0x0FFFFFF8U;
    }
    return val >= 0xFFF8U;
}

static int fat_alloc_cluster(uint8_t *esp_buf, esp_fs_layout_t *l, uint32_t *out_clus) {
    uint32_t max_clus = l->total_clusters + 2U;
    while (l->next_free_cluster < max_clus) {
        uint32_t c = l->next_free_cluster++;
        if (fat_get_entry(esp_buf, l, c) == 0U) {
            fat_set_entry(esp_buf, l, c, (l->fat_type == ESP_FAT_32) ? FAT32_EOC : FAT16_EOC);
            kmemset(cluster_ptr(esp_buf, l, c), 0, ESP_SECTOR_SIZE);
            *out_clus = c;
            return EOK;
        }
    }
    return -ENOSPC;
}

static void init_dir_entry(fat_dir_entry_t *ent, const uint8_t name11[11], uint8_t attr,
                           uint32_t first_clus, uint32_t file_size,
                           uint16_t fat_date, uint16_t fat_time) {
    kmemset(ent, 0, sizeof(*ent));
    kmemcpy(ent->name, name11, 11);
    ent->attr = attr;
    ent->crt_time = fat_time;
    ent->crt_date = fat_date;
    ent->lst_acc_date = fat_date;
    ent->wrt_time = fat_time;
    ent->wrt_date = fat_date;
    ent->fst_clus_hi = (uint16_t)((first_clus >> 16) & 0xFFFFU);
    ent->fst_clus_lo = (uint16_t)(first_clus & 0xFFFFU);
    ent->file_size = file_size;
}

static int fat_find_or_add_dir_entry(uint8_t *esp_buf, esp_fs_layout_t *l,
                                     uint32_t dir_clus, const uint8_t name11[11],
                                     bool create_dir, uint32_t *out_clus,
                                     fat_dir_entry_t **out_slot) {
    uint32_t entry_count = 0;
    fat_dir_entry_t *entries = NULL;

    if (dir_clus == 0 && l->fat_type == ESP_FAT_16) {
        uint32_t root_sec = l->reserved_sectors + (l->num_fats * l->fat_size_sectors);
        entries = (fat_dir_entry_t *)(esp_buf + ((size_t)root_sec * ESP_SECTOR_SIZE));
        entry_count = (l->root_dir_sectors * ESP_SECTOR_SIZE) / sizeof(fat_dir_entry_t);
    } else {
        uint32_t c = (dir_clus == 0) ? l->root_cluster : dir_clus;
        entries = (fat_dir_entry_t *)cluster_ptr(esp_buf, l, c);
        entry_count = ESP_SECTOR_SIZE / sizeof(fat_dir_entry_t);
    }

    for (uint32_t i = 0; i < entry_count; i++) {
        if (entries[i].name[0] == 0x00U) {
            if (!out_slot) {
                return -ENOENT;
            }
            if (create_dir) {
                uint32_t new_clus = 0;
                int err = fat_alloc_cluster(esp_buf, l, &new_clus);
                if (err != EOK) return err;

                init_dir_entry(&entries[i], name11, FAT_ATTR_DIRECTORY, new_clus, 0,
                               l->fat_date, l->fat_time);

                fat_dir_entry_t *sub = (fat_dir_entry_t *)cluster_ptr(esp_buf, l, new_clus);
                uint8_t dot[11] = {'.',' ',' ',' ',' ',' ',' ',' ',' ',' ',' '};
                uint8_t dotdot[11] = {'.','.',' ',' ',' ',' ',' ',' ',' ',' ',' '};
                init_dir_entry(&sub[0], dot, FAT_ATTR_DIRECTORY, new_clus, 0,
                               l->fat_date, l->fat_time);
                uint32_t parent_clus = (dir_clus == 0 && l->fat_type == ESP_FAT_16)
                                       ? 0U
                                       : ((dir_clus == 0) ? l->root_cluster : dir_clus);
                init_dir_entry(&sub[1], dotdot, FAT_ATTR_DIRECTORY,
                               (parent_clus == l->root_cluster && l->fat_type == ESP_FAT_32) ? 0U : parent_clus,
                               0, l->fat_date, l->fat_time);

                *out_clus = new_clus;
            }
            *out_slot = &entries[i];
            return EOK;
        }
        if (entries[i].attr != FAT_ATTR_LFN && kmemcmp(entries[i].name, name11, 11) == 0) {
            uint32_t cl = ((uint32_t)entries[i].fst_clus_hi << 16) | entries[i].fst_clus_lo;
            if (out_clus) *out_clus = cl;
            if (out_slot) *out_slot = &entries[i];
            return EOK;
        }
    }

    return -ENOSPC;
}

static int fat_write_file_path(uint8_t *esp_buf, esp_fs_layout_t *l, const esp_file_spec_t *spec) {
    if (!spec || !spec->path || spec->path[0] != '/') {
        return -EINVAL;
    }

    const char *p = spec->path;
    while (*p == '/') p++;

    uint32_t cur_dir_clus = (l->fat_type == ESP_FAT_32) ? l->root_cluster : 0U;
    char comp[32];

    while (*p != '\0') {
        size_t len = 0;
        while (p[len] != '\0' && p[len] != '/') {
            if (len >= sizeof(comp) - 1) return -ENAMETOOLONG;
            comp[len] = p[len];
            len++;
        }
        comp[len] = '\0';
        p += len;
        while (*p == '/') p++;

        uint8_t name11[11];
        int err = encode_fat_83_name(comp, name11);
        if (err != EOK) return err;

        bool is_last = (*p == '\0');
        if (!is_last) {
            uint32_t next_dir = 0;
            fat_dir_entry_t *slot = NULL;
            err = fat_find_or_add_dir_entry(esp_buf, l, cur_dir_clus, name11, true, &next_dir, &slot);
            if (err != EOK) return err;
            cur_dir_clus = next_dir;
        } else {
            uint32_t first_clus = 0;
            fat_dir_entry_t *slot = NULL;
            err = fat_find_or_add_dir_entry(esp_buf, l, cur_dir_clus, name11, false, &first_clus, &slot);
            if (err != EOK || !slot) return (err != EOK) ? err : -EIO;

            uint32_t prev_clus = 0;
            size_t remaining = spec->size;
            size_t offset = 0;

            while (remaining > 0) {
                uint32_t c = 0;
                err = fat_alloc_cluster(esp_buf, l, &c);
                if (err != EOK) return err;

                if (first_clus == 0) {
                    first_clus = c;
                } else {
                    fat_set_entry(esp_buf, l, prev_clus, c);
                }
                prev_clus = c;

                size_t chunk = (remaining > ESP_SECTOR_SIZE) ? ESP_SECTOR_SIZE : remaining;
                if (spec->data) {
                    kmemcpy(cluster_ptr(esp_buf, l, c), spec->data + offset, chunk);
                }
                offset += chunk;
                remaining -= chunk;
            }

            init_dir_entry(slot, name11, FAT_ATTR_ARCHIVE, first_clus,
                           (uint32_t)spec->size, l->fat_date, l->fat_time);
        }
    }

    return EOK;
}

size_t esp_generate_minimal_efi_stub(uint8_t *out_buf, size_t buf_size) {
    const size_t stub_size = 512U;
    if (!out_buf || buf_size < stub_size) {
        return 0;
    }

    kmemset(out_buf, 0, stub_size);
    /* DOS Header: MZ + e_lfanew = 0x40 */
    out_buf[0] = 'M';
    out_buf[1] = 'Z';
    write_le32(out_buf + 0x3CU, 0x40U);

    /* PE\0\0 signature at 0x40 */
    out_buf[0x40] = 'P';
    out_buf[0x41] = 'E';
    out_buf[0x42] = 0;
    out_buf[0x43] = 0;

    /* COFF File Header (20 bytes at 0x44): Machine=0x8664, NumberOfSections=1, SizeOfOptionalHeader=240 */
    write_le16(out_buf + 0x44U, 0x8664U);
    write_le16(out_buf + 0x46U, 1U);
    write_le16(out_buf + 0x54U, 240U);
    write_le16(out_buf + 0x56U, 0x2022U); /* Executable, Large Address Aware, DLL/System */

    /* PE32+ Optional Header at 0x58: Magic=0x020B, AddressOfEntryPoint=0x1000, Subsystem=10 (EFI_APPLICATION) */
    write_le16(out_buf + 0x58U, 0x020BU);
    write_le32(out_buf + 0x58U + 16U, 0x1000U);
    write_le16(out_buf + 0x58U + 68U, 10U); /* EFI Application */

    /* Deterministic Zefite marker tag in padding */
    kmemcpy(out_buf + 0x180U, "ZEFITE_UEFI_STUB", 16);
    return stub_size;
}

/* PE signature, COFF header, and the PE32+ fields through Subsystem. */
#define EFI_HEADER_PREFIX (24U + 70U)
static bool efi_header_matches(const uint8_t *pe) {
    return read_le32(pe) == 0x00004550U && read_le16(pe + 4U) == 0x8664U &&
           read_le16(pe + 24U) == 0x020BU && read_le16(pe + 24U + 68U) == 10U;
}

int esp_validate_efi_pe32plus(const uint8_t *efi_buf, size_t efi_size) {
    if (!efi_buf || efi_size < 160U) {
        return -EINVAL;
    }
    if (efi_buf[0] != 'M' || efi_buf[1] != 'Z') {
        return -ENOEXEC;
    }
    uint32_t pe_off = read_le32(efi_buf + 0x3CU);
    if (pe_off < 0x40U || pe_off > efi_size - EFI_HEADER_PREFIX ||
        !efi_header_matches(efi_buf + pe_off)) {
        return -ENOEXEC;
    }
    return EOK;
}

static void compute_esp_geometry(uint32_t total_sectors, esp_fs_layout_t *l) {
    kmemset(l, 0, sizeof(*l));
    l->total_sectors = total_sectors;
    l->num_fats = 2U;
    l->fat_date = 0x576EU; /* 2023-11-14 */
    l->fat_time = 0xB1AAU; /* 22:13:20 */

    if (total_sectors >= 66560U) {
        l->fat_type = ESP_FAT_32;
        l->reserved_sectors = 32U;
        l->root_dir_sectors = 0U;
        l->root_cluster = 2U;
        l->next_free_cluster = 3U;
    } else {
        l->fat_type = ESP_FAT_16;
        l->reserved_sectors = 1U;
        l->root_dir_sectors = 32U; /* 512 entries */
        l->root_cluster = 0U;
        l->next_free_cluster = 2U;
    }
    /* Each FAT sector covers its entries and consumes one sector per FAT copy.
       The first two FAT entries are reserved. */
    uint32_t entries_per_sector = ESP_SECTOR_SIZE / (l->fat_type == ESP_FAT_32 ? 4U : 2U);
    uint32_t coverage = entries_per_sector + l->num_fats;
    uint64_t entries = (uint64_t)total_sectors - l->reserved_sectors - l->root_dir_sectors + 2U;
    l->fat_size_sectors = (uint32_t)((entries + coverage - 1U) / coverage);
    l->first_data_sector = l->reserved_sectors + l->root_dir_sectors + l->num_fats * l->fat_size_sectors;
    l->total_clusters = total_sectors - l->first_data_sector;
}

int esp_format_and_populate(uint8_t *esp_buf, size_t esp_bytes,
                            const char *volume_label, uint32_t timestamp,
                            const esp_file_spec_t *files, size_t file_count,
                            esp_info_t *out_info) {
    if (!esp_buf || (esp_bytes % ESP_SECTOR_SIZE) != 0) {
        return -EINVAL;
    }
    uint32_t total_sectors = (uint32_t)(esp_bytes / ESP_SECTOR_SIZE);
    if (total_sectors < 4200U) {
        return -ENOSPC;
    }

    kmemset(esp_buf, 0, esp_bytes);

    esp_fs_layout_t l;
    compute_esp_geometry(total_sectors, &l);
    if (l.fat_type == ESP_FAT_32 && l.total_clusters < ESP_FAT32_MIN_CLUSTERS) {
        return -ENOSPC;
    }
    if (l.fat_type == ESP_FAT_16 && l.total_clusters < ESP_FAT16_MIN_CLUSTERS) {
        return -ENOSPC;
    }

    uint8_t label11[11];
    kmemset(label11, ' ', 11);
    if (volume_label) {
        for (size_t i = 0; i < 11 && volume_label[i] != '\0'; i++) {
            label11[i] = (uint8_t)to_upper_ascii(volume_label[i]);
        }
    } else {
        kmemcpy(label11, "ZEFITE_ESP ", 11);
    }

    uint32_t vol_id = (timestamp != 0U) ? (timestamp ^ 0x5A454601U) : 0x5A454601U;

    if (l.fat_type == ESP_FAT_32) {
        fat_bpb_32_t bpb;
        kmemset(&bpb, 0, sizeof(bpb));
        bpb.jmp_boot[0] = 0xEB;
        bpb.jmp_boot[1] = 0x58;
        bpb.jmp_boot[2] = 0x90;
        kmemcpy(bpb.oem_name, "ZEFITEOS", 8);
        bpb.bytes_per_sector = ESP_SECTOR_SIZE;
        bpb.sectors_per_cluster = 1;
        bpb.reserved_sector_count = (uint16_t)l.reserved_sectors;
        bpb.num_fats = (uint8_t)l.num_fats;
        bpb.media = 0xF8U;
        bpb.sectors_per_track = 63;
        bpb.num_heads = 255;
        bpb.total_sectors_32 = total_sectors;
        bpb.fat_size_32 = l.fat_size_sectors;
        bpb.root_cluster = l.root_cluster;
        bpb.fs_info = 1;
        bpb.bk_boot_sec = 6;
        bpb.drive_number = 0x80;
        bpb.boot_sig = 0x29;
        bpb.volume_id = vol_id;
        kmemcpy(bpb.volume_label, label11, 11);
        kmemcpy(bpb.fs_type, "FAT32   ", 8);
        bpb.signature = FAT_BOOT_SIGNATURE;

        kmemcpy(esp_buf, &bpb, sizeof(bpb));
        kmemcpy(esp_buf + (6U * ESP_SECTOR_SIZE), &bpb, sizeof(bpb));

        fat32_fsinfo_t fsi;
        kmemset(&fsi, 0, sizeof(fsi));
        fsi.lead_sig = FAT32_FSINFO_LEAD;
        fsi.struc_sig = FAT32_FSINFO_STRUC;
        fsi.free_count = l.total_clusters - 1U;
        fsi.nxt_free = 3U;
        fsi.trail_sig = FAT32_FSINFO_TRAIL;
        kmemcpy(esp_buf + ESP_SECTOR_SIZE, &fsi, sizeof(fsi));

        /* Reserved FAT entries + Root Cluster 2 EOC */
        fat_set_entry(esp_buf, &l, 0U, 0x0FFFFFF8U);
        fat_set_entry(esp_buf, &l, 1U, FAT32_EOC);
        fat_set_entry(esp_buf, &l, l.root_cluster, FAT32_EOC);
    } else {
        fat_bpb_16_t bpb;
        kmemset(&bpb, 0, sizeof(bpb));
        bpb.jmp_boot[0] = 0xEB;
        bpb.jmp_boot[1] = 0x3C;
        bpb.jmp_boot[2] = 0x90;
        kmemcpy(bpb.oem_name, "ZEFITEOS", 8);
        bpb.bytes_per_sector = ESP_SECTOR_SIZE;
        bpb.sectors_per_cluster = 1;
        bpb.reserved_sector_count = (uint16_t)l.reserved_sectors;
        bpb.num_fats = (uint8_t)l.num_fats;
        bpb.root_entry_count = 512;
        if (total_sectors < 65536U) {
            bpb.total_sectors_16 = (uint16_t)total_sectors;
        } else {
            bpb.total_sectors_32 = total_sectors;
        }
        bpb.media = 0xF8U;
        bpb.fat_size_16 = (uint16_t)l.fat_size_sectors;
        bpb.sectors_per_track = 63;
        bpb.num_heads = 255;
        bpb.drive_number = 0x80;
        bpb.boot_sig = 0x29;
        bpb.volume_id = vol_id;
        kmemcpy(bpb.volume_label, label11, 11);
        kmemcpy(bpb.fs_type, "FAT16   ", 8);
        bpb.signature = FAT_BOOT_SIGNATURE;

        kmemcpy(esp_buf, &bpb, sizeof(bpb));

        fat_set_entry(esp_buf, &l, 0U, 0xFFF8U);
        fat_set_entry(esp_buf, &l, 1U, FAT16_EOC);
    }

    for (size_t i = 0; i < file_count; i++) {
        int err = fat_write_file_path(esp_buf, &l, &files[i]);
        if (err != EOK) {
            return err;
        }
    }

    if (l.fat_type == ESP_FAT_32) {
        fat32_fsinfo_t fsi;
        kmemcpy(&fsi, esp_buf + ESP_SECTOR_SIZE, sizeof(fsi));
        fsi.nxt_free = l.next_free_cluster;
        fsi.free_count = (l.total_clusters + 2U > l.next_free_cluster)
                         ? (l.total_clusters + 2U - l.next_free_cluster)
                         : 0U;
        kmemcpy(esp_buf + ESP_SECTOR_SIZE, &fsi, sizeof(fsi));
    }

    return esp_validate(esp_buf, esp_bytes, out_info);
}

typedef struct esp_source {
    const uint8_t *mem;
    device_t      *dev;
    uint64_t       base_lba;
    uint64_t       total_sectors;
} esp_source_t;

static int esp_src_read_sector(const esp_source_t *src, uint32_t rel_sector, uint8_t out_sec[ESP_SECTOR_SIZE]) {
    if (!src || (uint64_t)rel_sector >= src->total_sectors) {
        return -EINVAL;
    }
    if (src->mem) {
        kmemcpy(out_sec, src->mem + ((size_t)rel_sector * ESP_SECTOR_SIZE), ESP_SECTOR_SIZE);
        return EOK;
    }
    if (!src->dev) {
        return -EINVAL;
    }
    uint64_t off = (src->base_lba + (uint64_t)rel_sector) * ESP_SECTOR_SIZE;
    size_t nread = 0;
    int err = device_read(src->dev, off, out_sec, ESP_SECTOR_SIZE, &nread);
    if (err != EOK) {
        return err;
    }
    return (nread == ESP_SECTOR_SIZE) ? EOK : -EIO;
}

static int parse_bpb_src(const esp_source_t *src, esp_fs_layout_t *out_l, bool *out_fats_eq) {
    if (!src || src->total_sectors < 1U) {
        return -EINVAL;
    }

    uint8_t sec0[ESP_SECTOR_SIZE];
    int err = esp_src_read_sector(src, 0U, sec0);
    if (err != EOK) {
        return err;
    }

    fat_bpb_32_t bpb;
    kmemcpy(&bpb, sec0, sizeof(bpb));

    if (bpb.signature != FAT_BOOT_SIGNATURE ||
        bpb.bytes_per_sector != ESP_SECTOR_SIZE ||
        bpb.sectors_per_cluster != 1 ||
        bpb.num_fats < 1 ||
        bpb.reserved_sector_count == 0) {
        return -EBADMSG;
    }

    uint32_t total_sec = (bpb.total_sectors_16 != 0) ? bpb.total_sectors_16 : bpb.total_sectors_32;
    if (total_sec == 0 || (uint64_t)total_sec > src->total_sectors) {
        return -EBADMSG;
    }

    uint32_t root_dir_sec = ((uint32_t)bpb.root_entry_count * 32U + (ESP_SECTOR_SIZE - 1U)) / ESP_SECTOR_SIZE;
    uint32_t fat_sec = (bpb.fat_size_16 != 0) ? bpb.fat_size_16 : bpb.fat_size_32;
    if (fat_sec == 0) {
        return -EBADMSG;
    }

    uint64_t first_data = bpb.reserved_sector_count + ((uint64_t)bpb.num_fats * fat_sec) + root_dir_sec;
    if (first_data >= total_sec) {
        return -EBADMSG;
    }

    uint32_t data_sec = total_sec - first_data;
    uint32_t clusters = data_sec / bpb.sectors_per_cluster;

    kmemset(out_l, 0, sizeof(*out_l));
    out_l->total_sectors = total_sec;
    out_l->reserved_sectors = bpb.reserved_sector_count;
    out_l->num_fats = bpb.num_fats;
    out_l->fat_size_sectors = fat_sec;
    out_l->root_dir_sectors = root_dir_sec;
    out_l->first_data_sector = first_data;
    out_l->total_clusters = clusters;

    if (clusters >= ESP_FAT32_MIN_CLUSTERS) {
        out_l->fat_type = ESP_FAT_32;
        out_l->root_cluster = bpb.root_cluster;
        if (out_l->root_cluster < 2U) {
            return -EBADMSG;
        }
    } else if (clusters >= ESP_FAT16_MIN_CLUSTERS) {
        out_l->fat_type = ESP_FAT_16;
        out_l->root_cluster = 0U;
    } else {
        return -EBADMSG;
    }

    uint32_t fat_entry_bytes = (out_l->fat_type == ESP_FAT_32) ? 4U : 2U;
    if (((uint64_t)clusters + 2U) * fat_entry_bytes > (uint64_t)fat_sec * ESP_SECTOR_SIZE) {
        return -EBADMSG;
    }

    bool fats_eq = true;
    if (bpb.num_fats >= 2) {
        uint8_t s1[ESP_SECTOR_SIZE];
        uint8_t s2[ESP_SECTOR_SIZE];
        for (uint32_t s = 0; s < out_l->fat_size_sectors; s++) {
            err = esp_src_read_sector(src, out_l->reserved_sectors + s, s1);
            if (err != EOK) return err;
            err = esp_src_read_sector(src, out_l->reserved_sectors + out_l->fat_size_sectors + s, s2);
            if (err != EOK) return err;
            if (kmemcmp(s1, s2, ESP_SECTOR_SIZE) != 0) {
                fats_eq = false;
                break;
            }
        }
    }
    if (out_fats_eq) {
        *out_fats_eq = fats_eq;
    }
    return EOK;
}

static int fat_get_entry_src(const esp_source_t *src, const esp_fs_layout_t *l,
                             uint32_t clus, uint32_t *out_next) {
    uint64_t byte_off = (uint64_t)clus * ((l->fat_type == ESP_FAT_32) ? 4U : 2U);
    uint32_t sec_idx = l->reserved_sectors + (byte_off / ESP_SECTOR_SIZE);
    uint32_t in_sec = byte_off % ESP_SECTOR_SIZE;
    uint8_t sec[ESP_SECTOR_SIZE];
    int err = esp_src_read_sector(src, sec_idx, sec);
    if (err != EOK) return err;
    if (l->fat_type == ESP_FAT_32) {
        *out_next = read_le32(sec + in_sec) & 0x0FFFFFFFU;
    } else {
        *out_next = (uint32_t)read_le16(sec + in_sec);
    }
    return EOK;
}

static int lookup_dir_entry_src(const esp_source_t *src, const esp_fs_layout_t *l,
                                uint32_t dir_clus, const uint8_t name11[11],
                                fat_dir_entry_t *out_ent) {
    uint32_t start_sec = 0;
    uint32_t num_secs = 0;

    if (dir_clus == 0 && l->fat_type == ESP_FAT_16) {
        start_sec = l->reserved_sectors + (l->num_fats * l->fat_size_sectors);
        num_secs = l->root_dir_sectors;
    } else {
        uint32_t c = (dir_clus == 0) ? l->root_cluster : dir_clus;
        if (c < 2U || c >= l->total_clusters + 2U) {
            return -EBADMSG;
        }
        start_sec = l->first_data_sector + (c - 2U);
        num_secs = 1U;
    }

    uint8_t sec[ESP_SECTOR_SIZE];
    for (uint32_t s = 0; s < num_secs; s++) {
        int err = esp_src_read_sector(src, start_sec + s, sec);
        if (err != EOK) return err;

        const fat_dir_entry_t *entries = (const fat_dir_entry_t *)sec;
        uint32_t per_sec = ESP_SECTOR_SIZE / sizeof(fat_dir_entry_t);
        for (uint32_t i = 0; i < per_sec; i++) {
            if (entries[i].name[0] == 0x00U) {
                return -ENOENT;
            }
            if (entries[i].name[0] == 0xE5U || entries[i].attr == FAT_ATTR_LFN) {
                continue;
            }
            if (kmemcmp(entries[i].name, name11, 11) == 0) {
                *out_ent = entries[i];
                return EOK;
            }
        }
    }
    return -ENOENT;
}

typedef struct esp_reader {
    const esp_source_t *src;
    const esp_fs_layout_t *layout;
    uint32_t cluster;
    size_t size;
    size_t offset;
    uint8_t sector[ESP_SECTOR_SIZE];
} esp_reader_t;

static int esp_open_file(const esp_source_t *src, const esp_fs_layout_t *layout,
                         const char *path, esp_reader_t *file) {
    if (!src || !path || path[0] != '/') {
        return -EINVAL;
    }

    const char *p = path;
    while (*p == '/') p++;
    if (*p == '\0') {
        return -EISDIR;
    }

    uint32_t cur_clus = layout->root_cluster;
    fat_dir_entry_t found;
    kmemset(&found, 0, sizeof(found));
    char comp[32];

    while (*p != '\0') {
        size_t len = 0;
        while (p[len] != '\0' && p[len] != '/') {
            if (len >= sizeof(comp) - 1) return -ENAMETOOLONG;
            comp[len] = p[len];
            len++;
        }
        comp[len] = '\0';
        p += len;
        while (*p == '/') p++;

        uint8_t name11[11];
        int err = encode_fat_83_name(comp, name11);
        if (err != EOK) return err;

        err = lookup_dir_entry_src(src, layout, cur_clus, name11, &found);
        if (err != EOK) return err;

        bool is_last = (*p == '\0');
        uint32_t cl = ((uint32_t)found.fst_clus_hi << 16) | found.fst_clus_lo;
        if (!is_last) {
            if (!(found.attr & FAT_ATTR_DIRECTORY)) return -ENOTDIR;
            cur_clus = cl;
        } else {
            if (found.attr & FAT_ATTR_DIRECTORY) return -EISDIR;
            cur_clus = cl;
        }
    }

    if (found.file_size > (uint64_t)layout->total_clusters * ESP_SECTOR_SIZE) {
        return -EBADMSG;
    }
    file->src = src;
    file->layout = layout;
    file->cluster = cur_clus;
    file->size = found.file_size;
    file->offset = 0;
    return EOK;
}

static int esp_take(esp_reader_t *file, size_t count, uint8_t *out, sha256_ctx_t *hash) {
    if (count > file->size - file->offset) return -EBADMSG;
    while (count) {
        size_t within = file->offset % ESP_SECTOR_SIZE;
        if (within == 0) {
            const esp_fs_layout_t *layout = file->layout;
            uint32_t c = file->cluster;
            if (c < 2U || c - 2U >= layout->total_clusters) return -EBADMSG;
            int err = esp_src_read_sector(file->src, layout->first_data_sector + (c - 2U),
                                          file->sector);
            if (err != EOK) return err;
            err = fat_get_entry_src(file->src, layout, c, &file->cluster);
            if (err != EOK) return err;
            bool last_sector = file->size - file->offset <= ESP_SECTOR_SIZE;
            if (last_sector != fat_is_eoc(layout, file->cluster)) return -EBADMSG;
        }
        size_t chunk = ESP_SECTOR_SIZE - within;
        if (chunk > count) chunk = count;
        if (out) {
            kmemcpy(out, file->sector + within, chunk);
            out += chunk;
        }
        if (hash) sha256_update(hash, file->sector + within, chunk);
        file->offset += chunk;
        count -= chunk;
    }
    return EOK;
}

static int esp_read_file_src(const esp_source_t *src, const char *path,
                             uint8_t *out_buf, size_t out_cap, size_t *out_size) {
    if (!out_size) return -EINVAL;
    esp_fs_layout_t layout;
    bool fats_eq;
    int err = parse_bpb_src(src, &layout, &fats_eq);
    if (err != EOK) return err;
    if (!fats_eq) return -EBADMSG;
    esp_reader_t file;
    err = esp_open_file(src, &layout, path, &file);
    if (err != EOK) return err;
    *out_size = file.size;
    if (!out_buf) return EOK;
    if (file.size > out_cap) return -ENOSPC;
    return esp_take(&file, file.size, out_buf, NULL);
}

static int inspect_boot_file(esp_reader_t *file, esp_info_t *info) {
    uint8_t dos[64], pe[EFI_HEADER_PREFIX];
    sha256_ctx_t hash;
    sha256_init(&hash);
    if (file->size < 160U) return -ENOEXEC;
    int err = esp_take(file, sizeof(dos), dos, &hash);
    if (err != EOK) return err;
    size_t pe_off = read_le32(dos + 0x3CU);
    if (dos[0] != 'M' || dos[1] != 'Z' || pe_off < sizeof(dos) ||
        pe_off > file->size - sizeof(pe)) return -ENOEXEC;
    err = esp_take(file, pe_off - file->offset, NULL, &hash);
    if (err != EOK) return err;
    err = esp_take(file, sizeof(pe), pe, &hash);
    if (err != EOK) return err;
    if (!efi_header_matches(pe)) return -ENOEXEC;

    uint32_t entry = read_le32(pe + 24U + 16U);
    uint32_t image_size = read_le32(pe + 24U + 56U);
    uint32_t headers = read_le32(pe + 24U + 60U);
    size_t table = pe_off + 24U + read_le16(pe + 20U);
    unsigned sections = read_le16(pe + 6U);
    uint8_t section[40];
    if (table >= file->offset && headers <= file->size && table <= headers &&
        sections <= (headers - table) / sizeof(section) && entry >= headers &&
        entry < image_size && (read_le16(pe + 22U) & 0x0002U)) {
        err = esp_take(file, table - file->offset, NULL, &hash);
        if (err != EOK) return err;
        for (unsigned i = 0; i < sections; i++) {
            err = esp_take(file, sizeof(section), section, &hash);
            if (err != EOK) return err;
            uint32_t virtual_size = read_le32(section + 8U);
            uint32_t rva = read_le32(section + 12U);
            uint32_t raw_size = read_le32(section + 16U);
            uint32_t raw_ptr = read_le32(section + 20U);
            if ((read_le32(section + 36U) & 0x20000000U) && entry >= rva &&
                entry - rva < virtual_size && entry - rva < raw_size &&
                raw_ptr >= headers && raw_ptr <= file->size && raw_size <= file->size - raw_ptr) {
                info->bootx64_has_entry = true;
            }
        }
    }
    err = esp_take(file, file->size - file->offset, NULL, &hash);
    if (err == EOK) sha256_final(&hash, info->bootx64_sha256);
    return err;
}

static int esp_validate_src(const esp_source_t *src, esp_info_t *out_info) {
    esp_fs_layout_t l;
    bool fats_eq = false;
    int err = parse_bpb_src(src, &l, &fats_eq);
    if (err != EOK) {
        return err;
    }

    esp_reader_t file;
    int efi_err = fats_eq ? esp_open_file(src, &l, "/EFI/BOOT/BOOTX64.EFI", &file) : -EBADMSG;

    esp_info_t info = {
        .fat_type = l.fat_type,
        .total_sectors = l.total_sectors,
        .sectors_per_fat = l.fat_size_sectors,
        .total_clusters = l.total_clusters,
        .root_dir_sectors = l.root_dir_sectors,
        .first_data_sector = l.first_data_sector,
        .fats_consistent = fats_eq,
    };
    if (efi_err == EOK) {
        info.bootx64_present = file.size > 0;
        info.bootx64_size = file.size;
        efi_err = inspect_boot_file(&file, &info);
    }
    if (out_info) *out_info = info;
    return efi_err;
}

int esp_read_file(const uint8_t *esp_buf, size_t esp_bytes,
                  const char *path, uint8_t *out_buf, size_t out_cap,
                  size_t *out_size) {
    if (!esp_buf || (esp_bytes % ESP_SECTOR_SIZE) != 0) {
        return -EINVAL;
    }
    esp_source_t src = {
        .mem = esp_buf,
        .dev = NULL,
        .base_lba = 0,
        .total_sectors = esp_bytes / ESP_SECTOR_SIZE
    };
    return esp_read_file_src(&src, path, out_buf, out_cap, out_size);
}

int esp_read_file_dev(device_t *dev, uint64_t esp_start_lba, uint64_t esp_sectors,
                      const char *path, uint8_t *out_buf, size_t out_cap,
                      size_t *out_size) {
    if (!dev || esp_sectors == 0) {
        return -EINVAL;
    }
    esp_source_t src = {
        .mem = NULL,
        .dev = dev,
        .base_lba = esp_start_lba,
        .total_sectors = esp_sectors
    };
    return esp_read_file_src(&src, path, out_buf, out_cap, out_size);
}

int esp_validate(const uint8_t *esp_buf, size_t esp_bytes, esp_info_t *out_info) {
    if (!esp_buf || (esp_bytes % ESP_SECTOR_SIZE) != 0) {
        return -EINVAL;
    }
    esp_source_t src = {
        .mem = esp_buf,
        .dev = NULL,
        .base_lba = 0,
        .total_sectors = esp_bytes / ESP_SECTOR_SIZE
    };
    return esp_validate_src(&src, out_info);
}

int esp_validate_dev(device_t *dev, uint64_t esp_start_lba, uint64_t esp_sectors,
                     esp_info_t *out_info) {
    if (!dev || esp_sectors == 0) {
        return -EINVAL;
    }
    esp_source_t src = {
        .mem = NULL,
        .dev = dev,
        .base_lba = esp_start_lba,
        .total_sectors = esp_sectors
    };
    return esp_validate_src(&src, out_info);
}
