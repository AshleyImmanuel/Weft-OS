# Phase R (R02-R06 Installer Core) Unit Test Targets

set(ZEFITE_INSTALLER_TEST_DEPS
    ${CMAKE_SOURCE_DIR}/kernel/installer/disk_inventory.c
    ${CMAKE_SOURCE_DIR}/kernel/installer/install_preview.c
    ${CMAKE_SOURCE_DIR}/kernel/installer/backup_gate.c
    ${CMAKE_SOURCE_DIR}/kernel/installer/part_simulator.c
    ${CMAKE_SOURCE_DIR}/kernel/installer/installer_txn.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/mbr.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha512.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/ed25519.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)

foreach(inst_test_name IN ITEMS
    disk_inventory
    install_preview
    backup_gate
    part_simulator
    installer_txn
)
    set(target_name "unit_tests_${inst_test_name}")
    add_executable(${target_name}
        "test_${inst_test_name}.c"
        ${ZEFITE_INSTALLER_TEST_DEPS}
    )
    target_include_directories(${target_name} PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
    target_compile_definitions(${target_name} PRIVATE ZEFITE_HOST_TEST=1)
    target_compile_options(${target_name} PRIVATE -Wall -Wextra)
    add_test(NAME ${target_name} COMMAND ${target_name})
endforeach()
