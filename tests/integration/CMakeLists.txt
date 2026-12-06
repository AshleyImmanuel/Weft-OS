# Integration Test Targets
add_executable(integration_tests_kernel_baseline
    test_kernel_baseline.c
    ${CMAKE_SOURCE_DIR}/kernel/core/bootinfo.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/mmap.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/pmm.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/vmm.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/replacement.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/pattern.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/opt_package.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/core/timer.c
    ${CMAKE_SOURCE_DIR}/kernel/sched/thread.c
    ${CMAKE_SOURCE_DIR}/kernel/sched/sched.c
    ${CMAKE_SOURCE_DIR}/kernel/core/panic.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(integration_tests_kernel_baseline PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(integration_tests_kernel_baseline PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME integration_tests_kernel_baseline COMMAND integration_tests_kernel_baseline)

add_executable(integration_tests_stage_g
    test_stage_g_integration.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(integration_tests_stage_g PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(integration_tests_stage_g PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME integration_tests_stage_g COMMAND integration_tests_stage_g)

add_executable(integration_tests_stage_a_recovery
    test_stage_a_recovery.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(integration_tests_stage_a_recovery PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(integration_tests_stage_a_recovery PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(integration_tests_stage_a_recovery PRIVATE -Wall -Wextra)
add_test(NAME integration_tests_stage_a_recovery COMMAND integration_tests_stage_a_recovery)

add_executable(integration_tests_stage_a_milestone
    test_stage_a_milestone.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(integration_tests_stage_a_milestone PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(integration_tests_stage_a_milestone PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(integration_tests_stage_a_milestone PRIVATE -Wall -Wextra)
add_test(NAME integration_tests_stage_a_milestone COMMAND integration_tests_stage_a_milestone)

foreach(gp_int_name IN ITEMS
    gp_usability
    gp_clean_install
    gp_baseline_metrics
    gp_milestone
)
    set(int_target "integration_tests_${gp_int_name}")
    add_executable(${int_target}
        "test_${gp_int_name}.c"
        ${ZEFITE_KERNEL_FULL_CORE}
    )
    target_include_directories(${int_target} PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
    target_compile_definitions(${int_target} PRIVATE ZEFITE_HOST_TEST=1)
    target_compile_options(${int_target} PRIVATE -Wall -Wextra)
    add_test(NAME ${int_target} COMMAND ${int_target})
endforeach()

# Stage I (AI Platform) integration tests
foreach(ai_int_name IN ITEMS
    ai_usability
    ai_milestone
)
    set(ai_int_target "integration_tests_${ai_int_name}")
    add_executable(${ai_int_target}
        "test_${ai_int_name}.c"
        ${ZEFITE_KERNEL_FULL_CORE}
    )
    target_include_directories(${ai_int_target} PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
    target_compile_definitions(${ai_int_target} PRIVATE ZEFITE_HOST_TEST=1)
    target_compile_options(${ai_int_target} PRIVATE -Wall -Wextra)
    add_test(NAME ${ai_int_target} COMMAND ${ai_int_target})
endforeach()

# Stage K/L (Live USB, Hardware Matrix, Installer Simulator, Dual-Boot Matrix) integration tests
add_executable(integration_tests_live_usb
    test_live_usb.c
    ${CMAKE_SOURCE_DIR}/kernel/live/root_snapshot.c
    ${ZEFITE_LIVE_SOURCES}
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
target_include_directories(integration_tests_live_usb PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(integration_tests_live_usb PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(integration_tests_live_usb PRIVATE -Wall -Wextra)
add_test(NAME integration_tests_live_usb COMMAND integration_tests_live_usb)

set(_hw_int_sources
    test_hw_matrix.c
    ${ZEFITE_HW_SOURCES}
    ${ZEFITE_KERNEL_FULL_CORE}
)
list(REMOVE_DUPLICATES _hw_int_sources)
add_executable(integration_tests_hw_matrix ${_hw_int_sources})
target_include_directories(integration_tests_hw_matrix PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(integration_tests_hw_matrix PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(integration_tests_hw_matrix PRIVATE -Wall -Wextra)
add_test(NAME integration_tests_hw_matrix COMMAND integration_tests_hw_matrix)

add_executable(integration_tests_installer_sim
    test_installer_sim.c
    ${ZEFITE_INSTALLER_SOURCES}
    ${CMAKE_SOURCE_DIR}/kernel/lib/mbr.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha512.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/ed25519.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(integration_tests_installer_sim PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(integration_tests_installer_sim PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(integration_tests_installer_sim PRIVATE -Wall -Wextra)
add_test(NAME integration_tests_installer_sim COMMAND integration_tests_installer_sim)

add_executable(integration_tests_dualboot_matrix
    test_dualboot_matrix.c
    ${ZEFITE_BOOTMGR_SOURCES}
    ${CMAKE_SOURCE_DIR}/kernel/apps/app_contract.c
    ${CMAKE_SOURCE_DIR}/kernel/video/app_manifest.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(integration_tests_dualboot_matrix PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(integration_tests_dualboot_matrix PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(integration_tests_dualboot_matrix PRIVATE -Wall -Wextra)
add_test(NAME integration_tests_dualboot_matrix COMMAND integration_tests_dualboot_matrix)

