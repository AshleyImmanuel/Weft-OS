# ==============================================================================
# Zefite OS - Kernel Binary Target
# ==============================================================================

set(KERNEL_SOURCES
    ${ZEFITE_ARCH_ASM_SOURCES}
    ${ZEFITE_ARCH_C_SOURCES}
    ${ZEFITE_DRIVERS_SOURCES}
    ${ZEFITE_NET_SOURCES}
    ${ZEFITE_LIVE_SOURCES}
    ${CMAKE_SOURCE_DIR}/kernel/live/root_snapshot.c
    ${ZEFITE_HW_SOURCES}
    ${ZEFITE_INSTALLER_SOURCES}
    ${ZEFITE_BOOTMGR_SOURCES}
    ${ZEFITE_KERNEL_FULL_CORE}
    ${CMAKE_SOURCE_DIR}/kernel/kernel_main.c
)
list(REMOVE_DUPLICATES KERNEL_SOURCES)

add_library(zefite_kernel_objects OBJECT ${KERNEL_SOURCES})

target_compile_options(zefite_kernel_objects PRIVATE
    $<$<COMPILE_LANGUAGE:C>:${KERNEL_C_FLAGS}>
)

target_include_directories(zefite_kernel_objects PRIVATE
    ${CMAKE_SOURCE_DIR}/kernel/include
)

# Linker flags for bare-metal x86-64 executable
add_executable(zefite_kernel $<TARGET_OBJECTS:zefite_kernel_objects>)
target_link_options(zefite_kernel PRIVATE
    -nostdlib
    -Wl,--image-base=0x100000
    -Wl,-T,${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/linker.ld
)

# Generate flat binary and raw image alongside the PE executable
add_custom_command(TARGET zefite_kernel POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:zefite_kernel> ${CMAKE_BINARY_DIR}/zefite_kernel.bin
    COMMENT "Generating raw kernel binary zefite_kernel.bin"
)

# Firmware relocates the complete kernel PE and zeroes its uninitialized sections.
add_executable(zefite_efi
    arch/x86_64/uefi_entry.c
    arch/x86_64/uefi_live_root.c
    $<TARGET_OBJECTS:zefite_kernel_objects>
)
target_compile_options(zefite_efi PRIVATE ${KERNEL_C_FLAGS})
target_include_directories(zefite_efi PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_link_options(zefite_efi PRIVATE
    -nostdlib -s
    -Wl,--subsystem,10,--entry,zefite_efi_main,--enable-reloc-section,--no-insert-timestamp
    "-Wl,--image-base,0x100000,--defsym,__kernel_start=__image_base__,--defsym,__kernel_end=ADDR(.reloc)+SIZEOF(.reloc)"
)
set_target_properties(zefite_efi PROPERTIES OUTPUT_NAME BOOTX64 SUFFIX ".EFI")
