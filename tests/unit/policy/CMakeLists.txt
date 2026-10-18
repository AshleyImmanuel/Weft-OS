# Policy and Invariant Test Targets
add_executable(unit_tests_arbitration
    test_arbitration.c
    ${CMAKE_SOURCE_DIR}/kernel/policy/arbitration.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_arbitration PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_arbitration PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_arbitration COMMAND unit_tests_arbitration)

add_executable(unit_tests_invariant
    test_invariant.c
    ${CMAKE_SOURCE_DIR}/kernel/policy/invariant.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_invariant PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_invariant PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_invariant COMMAND unit_tests_invariant)

add_executable(unit_tests_policy_engine
    test_policy_engine.c
    ${CMAKE_SOURCE_DIR}/kernel/policy/policy_engine.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_policy_engine PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_policy_engine PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_policy_engine COMMAND unit_tests_policy_engine)
