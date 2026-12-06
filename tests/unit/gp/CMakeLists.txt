# Stage H (General Purpose Mode) Unit Test Targets

foreach(gp_test_name IN ITEMS
    gp_mode
    gp_account_ui
    gp_net_ui
    gp_display_ui
    gp_audio
    gp_updater_ui
    gp_files_ui
    gp_launcher_ui
    gp_storage_ui
    gp_recovery_ui
)
    set(target_name "unit_tests_${gp_test_name}")
    add_executable(${target_name}
        "test_${gp_test_name}.c"
        ${ZEFITE_KERNEL_FULL_CORE}
    )
    target_include_directories(${target_name} PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
    target_compile_definitions(${target_name} PRIVATE ZEFITE_HOST_TEST=1)
    target_compile_options(${target_name} PRIVATE -Wall -Wextra)
    add_test(NAME ${target_name} COMMAND ${target_name})
endforeach()
