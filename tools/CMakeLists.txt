# ==============================================================================
# Zefite OS - Host-Side Developer and Build Tools
# ==============================================================================

# Disk image builder utility (Freestanding MBR + Ext2 raw disk generator)
add_executable(mkzefite_image
    ${CMAKE_SOURCE_DIR}/tools/mkimage/main.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/image_builder.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/mbr.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/ext2.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/bcache.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(mkzefite_image PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(mkzefite_image PRIVATE ZEFITE_HOST_TEST=1)

add_subdirectory(mkusb)
