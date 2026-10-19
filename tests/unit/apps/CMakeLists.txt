# Applications & Packaging Subsystem Test Targets
add_executable(unit_tests_app_contract
    test_app_contract.c
    ${CMAKE_SOURCE_DIR}/kernel/apps/app_contract.c
    ${CMAKE_SOURCE_DIR}/kernel/video/app_manifest.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_app_contract PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_app_contract PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_app_contract COMMAND unit_tests_app_contract)
