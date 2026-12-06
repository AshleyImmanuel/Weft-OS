# Stage I (AI Platform) Unit Test Targets

foreach(ai_test_name IN ITEMS
    ai_policy
    ai_tool_registry
    ai_perm_engine
    ai_audit
    ai_provider
    ai_cloud_adapter
    ai_local_adapter
    ai_model_select
    ai_secret_store
    ai_gui_controls
    ai_usability
    ai_milestone
)
    set(target_name "unit_tests_${ai_test_name}")
    add_executable(${target_name}
        "test_${ai_test_name}.c"
        ${ZEFITE_KERNEL_FULL_CORE}
    )
    target_include_directories(${target_name} PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
    target_compile_definitions(${target_name} PRIVATE ZEFITE_HOST_TEST=1)
    target_compile_options(${target_name} PRIVATE -Wall -Wextra)
    add_test(NAME ${target_name} COMMAND ${target_name})
endforeach()
