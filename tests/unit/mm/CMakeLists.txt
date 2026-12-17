# Memory Management Test Targets
add_executable(unit_tests_mmap
    test_mmap.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/mmap.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_mmap PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
add_test(NAME unit_tests_mmap COMMAND unit_tests_mmap)

add_executable(unit_tests_pmm
    test_pmm.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/pmm.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/mmap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_pmm PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_pmm PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_pmm COMMAND unit_tests_pmm)

add_executable(unit_tests_pmm_measurement
    test_pmm_measurement.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/pmm.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/mmap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_pmm_measurement PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_pmm_measurement PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_pmm_measurement COMMAND unit_tests_pmm_measurement)

add_executable(unit_tests_vmm
    test_vmm.c
    ${ZEFITE_MM_CORE_BUNDLE}
)
target_include_directories(unit_tests_vmm PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_vmm PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_vmm COMMAND unit_tests_vmm)

add_executable(unit_tests_heap
    test_heap.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_heap PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_heap PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_heap COMMAND unit_tests_heap)

add_executable(unit_tests_heap_bench
    test_heap_bench.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_heap_bench PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_heap_bench PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_heap_bench COMMAND unit_tests_heap_bench)

add_executable(unit_tests_aspace
    test_aspace.c
    ${ZEFITE_MM_SOURCES}
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/boundary.c
    ${ZEFITE_LIB_SOURCES}
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
)
target_include_directories(unit_tests_aspace PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_aspace PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_aspace COMMAND unit_tests_aspace)

add_executable(unit_tests_page_fault
    test_page_fault.c
    ${ZEFITE_MM_SOURCES}
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/boundary.c
    ${ZEFITE_LIB_SOURCES}
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
)
target_include_directories(unit_tests_page_fault PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_page_fault PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_page_fault COMMAND unit_tests_page_fault)

add_executable(unit_tests_replacement
    test_replacement.c
    ${ZEFITE_MM_SOURCES}
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_replacement PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_replacement PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_replacement COMMAND unit_tests_replacement)

add_executable(unit_tests_pressure
    test_pressure.c
    ${ZEFITE_MM_SOURCES}
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_pressure PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_pressure PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_pressure COMMAND unit_tests_pressure)

add_executable(unit_tests_pattern_memory
    test_pattern_memory.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/pattern.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_pattern_memory PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_pattern_memory PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_pattern_memory COMMAND unit_tests_pattern_memory)

add_executable(unit_tests_adaptive_demand_paging
    test_adaptive_demand_paging.c
    ${ZEFITE_MM_SOURCES}
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_adaptive_demand_paging PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_adaptive_demand_paging PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_adaptive_demand_paging COMMAND unit_tests_adaptive_demand_paging)

add_executable(unit_tests_memory_deadlock_and_concurrency
    test_memory_deadlock_and_concurrency.c
    ${ZEFITE_MM_SOURCES}
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_memory_deadlock_and_concurrency PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_memory_deadlock_and_concurrency PRIVATE ZEFITE_HOST_TEST=1)
if(UNIX)
    target_link_libraries(unit_tests_memory_deadlock_and_concurrency PRIVATE pthread)
endif()
add_test(NAME unit_tests_memory_deadlock_and_concurrency COMMAND unit_tests_memory_deadlock_and_concurrency)

add_executable(unit_tests_opt_package
    test_opt_package.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/opt_package.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/mmap.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/pmm.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/vmm.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/replacement.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/pattern.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_opt_package PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_opt_package PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_opt_package COMMAND unit_tests_opt_package)
