# Live USB Boot, Non-Destructive Media, and Recovery Unit Tests (H01-H04, H11-H12)

set(ZEFITE_LIVE_UNIT_SOURCES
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

foreach(live_test_name IN ITEMS
    usb_gpt_esp
    usb_guard
    live_policy_and_recovery
)
    set(target_name "unit_tests_${live_test_name}")
    add_executable(${target_name}
        "test_${live_test_name}.c"
        ${ZEFITE_LIVE_UNIT_SOURCES}
    )
    target_include_directories(${target_name} PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
    target_compile_definitions(${target_name} PRIVATE ZEFITE_HOST_TEST=1)
    target_compile_options(${target_name} PRIVATE -Wall -Wextra)
    add_test(NAME ${target_name} COMMAND ${target_name})
endforeach()

# Boot disk write+flush self-test (AR03): exercises the scratch-device
# exemption and the write/flush/restore roundtrip against a mock device.
add_executable(unit_tests_disk_write_selftest
    test_disk_write_selftest.c
    ${ZEFITE_LIVE_UNIT_SOURCES}
    ${CMAKE_SOURCE_DIR}/kernel/hw/disk_write_selftest.c
)
target_include_directories(unit_tests_disk_write_selftest PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_disk_write_selftest PRIVATE ZEFITE_HOST_TEST=1 ZEFITE_DISK_SELFTEST=1)
target_compile_options(unit_tests_disk_write_selftest PRIVATE -Wall -Wextra)
add_test(NAME unit_tests_disk_write_selftest COMMAND unit_tests_disk_write_selftest)

add_test(NAME usb_boot_inputs
    COMMAND ${CMAKE_COMMAND} -DMKUSB=$<TARGET_FILE:mkzefite_usb>
            -P ${CMAKE_CURRENT_SOURCE_DIR}/test_boot_inputs.cmake)
