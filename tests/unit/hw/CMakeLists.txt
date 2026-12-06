# Phase H05-H10 Hardware Matrix, Drivers & Diagnostics Unit Test Targets

set(ZEFITE_HW_COMMON_SOURCES
    ${CMAKE_SOURCE_DIR}/kernel/hw/hw_matrix.c
    ${CMAKE_SOURCE_DIR}/kernel/hw/hw_diag_log.c
    ${CMAKE_SOURCE_DIR}/kernel/hw/hw_display_input.c
    ${CMAKE_SOURCE_DIR}/kernel/hw/hw_net_path.c
    ${CMAKE_SOURCE_DIR}/kernel/hw/hw_storage_guard.c
    ${CMAKE_SOURCE_DIR}/kernel/hw/hw_power.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/hw_probe.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/serial.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/input.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vinput.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/netdev.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/virtio_net.c
    ${CMAKE_SOURCE_DIR}/kernel/video/framebuffer.c
    ${CMAKE_SOURCE_DIR}/kernel/video/surface.c
    ${CMAKE_SOURCE_DIR}/kernel/video/damage.c
    ${CMAKE_SOURCE_DIR}/kernel/core/bootinfo.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/mbr.c
)

foreach(hw_test_name IN ITEMS
    hw_matrix
    hw_display_input
    hw_net_path
    hw_storage_guard
    hw_power
    hw_diag_log
)
    set(target_name "unit_tests_${hw_test_name}")
    add_executable(${target_name}
        "test_${hw_test_name}.c"
        ${ZEFITE_HW_COMMON_SOURCES}
    )
    target_include_directories(${target_name} PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
    target_compile_definitions(${target_name} PRIVATE ZEFITE_HOST_TEST=1)
    target_compile_options(${target_name} PRIVATE -Wall -Wextra)
    add_test(NAME ${target_name} COMMAND ${target_name})
endforeach()
