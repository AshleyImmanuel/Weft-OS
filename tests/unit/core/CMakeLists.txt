# Core Primitives Test Targets
add_executable(unit_tests_kstring
    test_kstring.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_kstring PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
add_test(NAME unit_tests_kstring COMMAND unit_tests_kstring)

add_executable(unit_tests_bootinfo
    test_bootinfo.c
    ${CMAKE_SOURCE_DIR}/kernel/core/bootinfo.c
)
target_include_directories(unit_tests_bootinfo PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
add_test(NAME unit_tests_bootinfo COMMAND unit_tests_bootinfo)

add_executable(unit_tests_irq
    test_irq.c
    ${CMAKE_SOURCE_DIR}/kernel/core/irq.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
)
target_include_directories(unit_tests_irq PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_irq PRIVATE ZEFITE_HOST_TEST=1)
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads)
if(Threads_FOUND)
    # Enables the threaded wait-path coverage for the unregister quiescence
    # contract; targets without thread support run the single-threaded set.
    target_compile_definitions(unit_tests_irq PRIVATE ZEFITE_IRQ_TEST_PTHREAD=1)
    target_link_libraries(unit_tests_irq PRIVATE Threads::Threads)
endif()
add_test(NAME unit_tests_irq COMMAND unit_tests_irq)

add_executable(unit_tests_timer
    test_timer.c
    ${CMAKE_SOURCE_DIR}/kernel/core/timer.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
)
target_include_directories(unit_tests_timer PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_timer PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_timer COMMAND unit_tests_timer)

add_executable(unit_tests_sync
    test_sync.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
)
target_include_directories(unit_tests_sync PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_sync PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_sync COMMAND unit_tests_sync)

add_executable(unit_tests_panic
    test_panic.c
    ${CMAKE_SOURCE_DIR}/kernel/core/panic.c
)
target_include_directories(unit_tests_panic PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_panic PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_panic COMMAND unit_tests_panic)

add_executable(unit_tests_image_builder
    test_image_builder.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/image_builder.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/mbr.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/ext2.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/bcache.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_image_builder PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_image_builder PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_image_builder COMMAND unit_tests_image_builder)
