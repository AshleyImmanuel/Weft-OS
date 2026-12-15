# Stress Test Targets
add_executable(stress_tests_kernel
    test_stress.c
    ${CMAKE_SOURCE_DIR}/kernel/core/bootinfo.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/mmap.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/pmm.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/vmm.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/replacement.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/pattern.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/opt_package.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/core/irq.c
    ${CMAKE_SOURCE_DIR}/kernel/core/timer.c
    ${CMAKE_SOURCE_DIR}/kernel/sched/thread.c
    ${CMAKE_SOURCE_DIR}/kernel/sched/sched.c
    ${CMAKE_SOURCE_DIR}/kernel/sched/waitq.c
    ${CMAKE_SOURCE_DIR}/kernel/core/panic.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(stress_tests_kernel PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(stress_tests_kernel PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME stress_tests_kernel COMMAND stress_tests_kernel)
