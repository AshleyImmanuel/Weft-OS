# Filesystem and Block Cache Test Targets
add_executable(unit_tests_bcache
    test_bcache.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/bcache.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_bcache PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_bcache PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_bcache COMMAND unit_tests_bcache)

add_executable(unit_tests_fs_decision
    test_fs_decision.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/ext2.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/bcache.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_fs_decision PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_fs_decision PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_fs_decision COMMAND unit_tests_fs_decision)

add_executable(unit_tests_ext2_read
    test_ext2_read.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/ext2.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/bcache.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_ext2_read PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_ext2_read PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_ext2_read COMMAND unit_tests_ext2_read)

add_executable(unit_tests_ext2_write
    test_ext2_write.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/ext2.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/bcache.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_ext2_write PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_ext2_write PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_ext2_write COMMAND unit_tests_ext2_write)

add_executable(unit_tests_vfs
    test_vfs.c
    ${ZEFITE_KERNEL_FULL_CORE}
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
)
target_include_directories(unit_tests_vfs PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_vfs PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_vfs COMMAND unit_tests_vfs)

add_executable(unit_tests_vfs_mount
    test_vfs_mount.c
    ${ZEFITE_KERNEL_FULL_CORE}
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
)
target_include_directories(unit_tests_vfs_mount PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_vfs_mount PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_vfs_mount COMMAND unit_tests_vfs_mount)

add_executable(unit_tests_persistence
    test_persistence.c
    ${ZEFITE_KERNEL_FULL_CORE}
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
)
target_include_directories(unit_tests_persistence PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_persistence PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_persistence COMMAND unit_tests_persistence)
