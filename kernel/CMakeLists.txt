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

# ADR-0137 Stage 1 severability: ZEFITE_KERNEL_FULL_CORE aggregates every
# subsystem, so component exclusion runs on the merged image list, after
# deduplication. The compile definitions below must agree with these filters;
# kernel_main.c guards its call sites with them.
if(NOT ZEFITE_COMPONENT_INSTALLER)
    list(FILTER KERNEL_SOURCES EXCLUDE REGEX "/kernel/installer/")
endif()
if(NOT ZEFITE_COMPONENT_BOOTMGR)
    list(FILTER KERNEL_SOURCES EXCLUDE REGEX "/kernel/bootmgr/")
endif()
if(NOT ZEFITE_COMPONENT_DESKTOP)
    list(FILTER KERNEL_SOURCES EXCLUDE REGEX "/kernel/video/(desktop_session|compositor|compositor_service|app_launch|shell|settings|notification|lockscreen|winclient|accessories|clipboard|workspace|multimon)[.]c$")
    list(FILTER KERNEL_SOURCES EXCLUDE REGEX "/kernel/gp/(gp_display_ui|gp_account_ui|gp_files_ui|gp_launcher_ui|gp_recovery_ui|gp_storage_ui)[.]c$")
    list(FILTER KERNEL_SOURCES EXCLUDE REGEX "/kernel/apps/cap_ui[.]c$")
endif()
if(NOT ZEFITE_COMPONENT_NET)
    list(FILTER KERNEL_SOURCES EXCLUDE REGEX "/kernel/net/")
    # The drivers/net/* devices (netdev, loopback, virtio_net) are only wired
    # by init_network, which is compiled out with the component; gp_net_ui is
    # the network settings surface and calls into the protocol stack. Keep
    # all of them out of the image.
    list(FILTER KERNEL_SOURCES EXCLUDE REGEX "/kernel/drivers/net/")
    list(FILTER KERNEL_SOURCES EXCLUDE REGEX "/kernel/gp/gp_net_ui[.]c$")
endif()

add_library(zefite_kernel_objects OBJECT ${KERNEL_SOURCES})

target_compile_definitions(zefite_kernel_objects PRIVATE
    ZEFITE_COMPONENT_INSTALLER=$<BOOL:${ZEFITE_COMPONENT_INSTALLER}>
    ZEFITE_COMPONENT_DESKTOP=$<BOOL:${ZEFITE_COMPONENT_DESKTOP}>
    ZEFITE_COMPONENT_BOOTMGR=$<BOOL:${ZEFITE_COMPONENT_BOOTMGR}>
    ZEFITE_COMPONENT_NET=$<BOOL:${ZEFITE_COMPONENT_NET}>
)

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

if(ZEFITE_DISK_SELFTEST)
    target_compile_definitions(zefite_kernel_objects PRIVATE ZEFITE_DISK_SELFTEST=1)
endif()

if(ZEFITE_NET_SELFTEST)
    target_compile_definitions(zefite_kernel_objects PRIVATE ZEFITE_NET_SELFTEST=1)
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
