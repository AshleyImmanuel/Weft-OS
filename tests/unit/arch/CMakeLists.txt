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

foreach(test_name IN ITEMS uefi_entry uefi_live_root)
    add_executable(unit_tests_${test_name} test_${test_name}.c)
    target_include_directories(unit_tests_${test_name} PRIVATE
        ${CMAKE_SOURCE_DIR}/kernel/include ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64)
    target_compile_definitions(unit_tests_${test_name} PRIVATE ZEFITE_HOST_TEST=1)
    add_test(NAME unit_tests_${test_name} COMMAND unit_tests_${test_name})
endforeach()
target_sources(unit_tests_uefi_live_root PRIVATE
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/uefi_live_root.c
    ${CMAKE_SOURCE_DIR}/kernel/live/live_manifest.c
    ${CMAKE_SOURCE_DIR}/kernel/live/usb_gpt.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/mbr.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c)
target_sources(unit_tests_uefi_entry PRIVATE
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/uefi_entry.c
    ${CMAKE_SOURCE_DIR}/kernel/core/bootinfo.c
    ${CMAKE_SOURCE_DIR}/kernel/core/ssp.c)
