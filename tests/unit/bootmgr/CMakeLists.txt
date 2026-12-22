# Stage L (R07/R09/R10 Boot-Entry Manager) Unit Test Targets

set(_bootmgr_deps
    ${CMAKE_SOURCE_DIR}/kernel/bootmgr/bootmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/bootmgr/bootmgr_efi_var.c
    ${CMAKE_SOURCE_DIR}/kernel/bootmgr/bootmgr_uninstall.c
    ${CMAKE_SOURCE_DIR}/kernel/bootmgr/bootmgr_update.c
    ${CMAKE_SOURCE_DIR}/kernel/bootmgr/dualboot_matrix.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/app_contract.c
    ${CMAKE_SOURCE_DIR}/kernel/video/app_manifest.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)

foreach(bm_test_name IN ITEMS
    bootmgr
    bootmgr_efi_var
    bootmgr_uninstall
    bootmgr_update
)
    set(target_name "unit_tests_${bm_test_name}")
    add_executable(${target_name}
        "test_${bm_test_name}.c"
        ${_bootmgr_deps}
    )
    target_include_directories(${target_name} PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
    target_compile_definitions(${target_name} PRIVATE ZEFITE_HOST_TEST=1)
    target_compile_options(${target_name} PRIVATE -Wall -Wextra)
    add_test(NAME ${target_name} COMMAND ${target_name})
endforeach()
