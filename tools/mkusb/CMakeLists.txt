# ==============================================================================
# Zefite OS - Bootable Live USB Image Builder (H01-H04, H11-H12)
# ==============================================================================

add_executable(mkzefite_usb
    ${CMAKE_SOURCE_DIR}/tools/mkusb/main.c
    ${CMAKE_SOURCE_DIR}/kernel/live/usb_gpt.c
    ${CMAKE_SOURCE_DIR}/kernel/live/usb_esp.c
    ${CMAKE_SOURCE_DIR}/kernel/live/live_manifest.c
    ${CMAKE_SOURCE_DIR}/kernel/live/usb_guard.c
    ${CMAKE_SOURCE_DIR}/kernel/live/live_policy.c
    ${CMAKE_SOURCE_DIR}/kernel/live/live_boot.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/image_builder.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/mbr.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/ext2.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/bcache.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/vfs.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/part.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(mkzefite_usb PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(mkzefite_usb PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(mkzefite_usb PRIVATE -Wall -Wextra)
