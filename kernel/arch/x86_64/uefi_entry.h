#ifndef ZEFITE_ARCH_X86_64_UEFI_ENTRY_H
#define ZEFITE_ARCH_X86_64_UEFI_ENTRY_H

#include <stddef.h>
#include <stdint.h>

/* x64 UEFI uses the Microsoft x64 calling convention, including on SysV hosts. */
#define EFI_CALL __attribute__((ms_abi))
#define EFI_ERROR_CODE(n) (UINT64_C(0x8000000000000000) | (n))
#define EFI_INVALID_PARAMETER EFI_ERROR_CODE(2)
#define EFI_UNSUPPORTED EFI_ERROR_CODE(3)
#define EFI_BUFFER_TOO_SMALL EFI_ERROR_CODE(5)
#define EFI_OUT_OF_RESOURCES EFI_ERROR_CODE(9)
#define EFI_NOT_FOUND EFI_ERROR_CODE(14)
#define EFI_VOLUME_CORRUPTED EFI_ERROR_CODE(10)

#define EFI_SYSTEM_SIGNATURE UINT64_C(0x5453595320494249)
#define EFI_BOOT_SIGNATURE   UINT64_C(0x56524553544f4f42)
#define EFI_PAGE_BYTES UINT64_C(4096)
/* Exclusive upper bound for identity pointers during four-level x86-64 boot. */
#define EFI_IDENTITY_LIMIT (UINT64_C(1) << 47)
#define EFI_MEMORY_RUNTIME (UINT64_C(1) << 63)

enum efi_memory_type {
    EFI_LOADER_CODE = 1,
    EFI_LOADER_DATA = 2,
    EFI_CONVENTIONAL_MEMORY = 7,
    EFI_UNUSABLE_MEMORY = 8,
    EFI_ACPI_RECLAIM_MEMORY = 9,
    EFI_ACPI_MEMORY_NVS = 10
};

struct efi_memory_descriptor {
    uint32_t type;
    uint32_t padding;
    uint64_t physical_start;
    uint64_t virtual_start;
    uint64_t pages;
    uint64_t attributes;
};

struct efi_table_header {
    uint64_t signature;
    uint32_t revision;
    uint32_t header_size;
    uint32_t crc32;
    uint32_t reserved;
};

struct efi_guid {
    uint32_t first;
    uint16_t second, third;
    uint8_t tail[8];
};

/* UEFI Loaded Image Protocol, through ImageSize. */
struct efi_loaded_image {
    uint32_t revision;
    void *parent, *system, *device, *file_path, *reserved;
    uint32_t load_options_size;
    void *load_options, *image_base;
    uint64_t image_size;
};

_Static_assert(offsetof(struct efi_loaded_image, device) == 24, "loaded-image device handle");
_Static_assert(offsetof(struct efi_loaded_image, image_base) == 64, "loaded-image base");
_Static_assert(offsetof(struct efi_loaded_image, image_size) == 72, "loaded-image size");

/* UEFI 2.10 section 12.9.2, the currently active graphics mode. */
enum efi_pixel_format {
    EFI_PIXEL_BGRX = 1,
    EFI_PIXEL_BIT_MASK = 2
};

struct efi_graphics_info {
    uint32_t version, width, height, pixel_format;
    uint32_t red_mask, green_mask, blue_mask, reserved_mask;
    uint32_t pixels_per_line;
};

struct efi_graphics_mode {
    uint32_t max_mode, active_mode;
    struct efi_graphics_info *info;
    size_t info_size;
    uint64_t fb_base;
    size_t fb_size;
};

struct efi_graphics_output {
    void *operations[3];
    struct efi_graphics_mode *mode;
};

/* UEFI 2.10 sections 4.3 and 4.4. Unused slots retain their ABI positions. */
struct efi_boot_services {
    struct efi_table_header header;
    void *before_memory_map[4];
    uint64_t (EFI_CALL *get_memory_map)(size_t *, void *, size_t *, size_t *, uint32_t *);
    uint64_t (EFI_CALL *allocate_pool)(uint32_t, size_t, void **);
    uint64_t (EFI_CALL *free_pool)(void *);
    void *before_handle_protocol[9];
    uint64_t (EFI_CALL *handle_protocol)(void *, const struct efi_guid *, void **);
    void *before_exit_boot_services[9];
    uint64_t (EFI_CALL *exit_boot_services)(void *, size_t);
    void *before_locate_protocol[9];
    uint64_t (EFI_CALL *locate_handle_buffer)(uint32_t, const struct efi_guid *, void *, size_t *, void ***);
    uint64_t (EFI_CALL *locate_protocol)(const struct efi_guid *, void *, void **);
};

struct efi_system_table {
    struct efi_table_header header;
    void *firmware_vendor;
    uint32_t firmware_revision;
    void *console_and_runtime[7];
    struct efi_boot_services *boot_services;
};

_Static_assert(sizeof(struct efi_memory_descriptor) == 40, "UEFI descriptor prefix");
_Static_assert(offsetof(struct efi_system_table, boot_services) == 96, "UEFI system table layout");
_Static_assert(offsetof(struct efi_boot_services, get_memory_map) == 56, "UEFI memory map service");
_Static_assert(offsetof(struct efi_boot_services, exit_boot_services) == 232, "UEFI exit service");
_Static_assert(offsetof(struct efi_boot_services, handle_protocol) == 152, "UEFI handle protocol");
_Static_assert(offsetof(struct efi_boot_services, locate_handle_buffer) == 312, "UEFI handle enumeration");
_Static_assert(offsetof(struct efi_boot_services, locate_protocol) == 320, "UEFI protocol lookup");
_Static_assert(offsetof(struct efi_graphics_output, mode) == 24, "GOP mode pointer");
_Static_assert(offsetof(struct efi_graphics_mode, fb_base) == 24, "GOP framebuffer base");
_Static_assert(sizeof(struct efi_graphics_info) == 36, "GOP mode information prefix");

uint64_t EFI_CALL zefite_efi_main(void *image, struct efi_system_table *system);

#endif
