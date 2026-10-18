# Architecture Test Targets
add_executable(unit_tests_idt
    test_idt.c
)
target_include_directories(unit_tests_idt PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
add_test(NAME unit_tests_idt COMMAND unit_tests_idt)

add_executable(unit_tests_boundary
    test_boundary.c
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/tss.c
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/boundary.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_boundary PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_boundary PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_boundary COMMAND unit_tests_boundary)
