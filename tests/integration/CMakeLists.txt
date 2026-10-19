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

