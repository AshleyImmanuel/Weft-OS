#ifndef ZEFITE_UEFI_LIVE_ROOT_H
#define ZEFITE_UEFI_LIVE_ROOT_H

#include "uefi_entry.h"
#include "zefite/live/root_snapshot.h"

/* Only the protocol prefixes used while boot services still own these handles. */
struct efi_loaded_image {
    uint32_t revision;
    void *parent, *system, *device;
};
struct efi_file {
    uint64_t revision;
    uint64_t (EFI_CALL *open)(struct efi_file *, struct efi_file **, const uint16_t *, uint64_t, uint64_t);
    uint64_t (EFI_CALL *close)(struct efi_file *);
    void *delete_file;
    uint64_t (EFI_CALL *read)(struct efi_file *, size_t *, void *);
};
struct efi_simple_fs {
    uint64_t revision;
    uint64_t (EFI_CALL *open_volume)(struct efi_simple_fs *, struct efi_file **);
};
struct efi_block_media {
    uint32_t id;
    uint8_t removable, present, partition, read_only, write_caching;
    uint32_t block_size, io_align;
    uint64_t last_block;
};
struct efi_block_io {
    uint64_t revision;
    struct efi_block_media *media;
    void *reset;
    uint64_t (EFI_CALL *read)(struct efi_block_io *, uint32_t, uint64_t, size_t, void *);
};

_Static_assert(offsetof(struct efi_loaded_image, device) == 24, "loaded-image device handle");
_Static_assert(offsetof(struct efi_file, read) == 32, "EFI file read");
_Static_assert(offsetof(struct efi_block_io, read) == 24, "EFI block read");
_Static_assert(offsetof(struct efi_block_media, last_block) == 24, "EFI last block");

/* allocation owns snapshot->data, which may start at a stricter device alignment. */
uint64_t uefi_snapshot_live_root(struct efi_boot_services *bs, void *image,
                                 struct live_root_snapshot *snapshot, void **allocation);
#endif
