# Syscall, Capabilities, and Security Test Targets
add_executable(unit_tests_syscall_abi
    test_syscall_abi.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_syscall_abi PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_syscall_abi PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_syscall_abi COMMAND unit_tests_syscall_abi)

add_executable(unit_tests_syscall_dispatch
    test_syscall_dispatch.c
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/tss.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_syscall_dispatch PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_syscall_dispatch PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_syscall_dispatch COMMAND unit_tests_syscall_dispatch)

add_executable(unit_tests_capability
    test_capability.c
    ${CMAKE_SOURCE_DIR}/kernel/syscall/capability.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_capability PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_capability PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_capability COMMAND unit_tests_capability)

add_executable(unit_tests_ipc_channel
    test_ipc_channel.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_ipc_channel PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_ipc_channel PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_ipc_channel COMMAND unit_tests_ipc_channel)

add_executable(unit_tests_security_adversarial
    test_security_adversarial.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_security_adversarial PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_security_adversarial PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_security_adversarial COMMAND unit_tests_security_adversarial)

add_executable(unit_tests_uaccess_fault
    test_uaccess_fault.c
    ${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/exceptions.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_uaccess_fault PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_uaccess_fault PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_uaccess_fault COMMAND unit_tests_uaccess_fault)
