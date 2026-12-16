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

if(ZEFITE_RING3_SELFTEST)
    target_compile_definitions(zefite_kernel_objects PRIVATE ZEFITE_RING3_SELFTEST=1)
endif()

if(ZEFITE_TIMER_DRIFT_SELFTEST)
    target_compile_definitions(zefite_kernel_objects PRIVATE ZEFITE_TIMER_DRIFT_SELFTEST=1)
endif()

if(ZEFITE_SSP_SELFTEST)
    target_compile_definitions(zefite_kernel_objects PRIVATE ZEFITE_SSP_SELFTEST=1)
endif()

# Linker flags for bare-metal x86-64 executable
add_executable(zefite_kernel $<TARGET_OBJECTS:zefite_kernel_objects>)
target_link_options(zefite_kernel PRIVATE
    -nostdlib
    -Wl,--image-base=0x100000
    -Wl,-T,${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/linker.ld
    # The kernel loads at its fixed preferred base and nothing processes its
    # base relocations; an auto-generated .reloc would only trail the image
    # (past any debug sections, which breaks flat-binary generation).
    -Wl,--disable-reloc-section
)

# Generate flat binary and raw image alongside the PE executable.
# --strip-debug keeps DWARF sections out of the flat image: PE places them at
# high VMAs, which would otherwise inflate the binary to multi-GiB spans when
# a Debug build feeds the image pipeline. The .bss span is included explicitly
# so the payload stays a zeroed, self-contained image; previously that only
# held because an auto-generated .reloc trailed the address space.
add_custom_command(TARGET zefite_kernel POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary --strip-debug --set-section-flags .bss=alloc,load,contents $<TARGET_FILE:zefite_kernel> ${CMAKE_BINARY_DIR}/zefite_kernel.bin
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
