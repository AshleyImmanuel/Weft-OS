# Process and Scheduling Test Targets
add_executable(unit_tests_thread
    test_thread.c
    ${CMAKE_SOURCE_DIR}/kernel/sched/thread.c
    ${CMAKE_SOURCE_DIR}/kernel/sched/sched.c
    ${CMAKE_SOURCE_DIR}/kernel/sched/waitq.c
    ${CMAKE_SOURCE_DIR}/kernel/core/timer.c
    ${CMAKE_SOURCE_DIR}/kernel/core/irq.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_thread PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_thread PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_thread COMMAND unit_tests_thread)

add_executable(unit_tests_sched
    test_sched.c
    ${CMAKE_SOURCE_DIR}/kernel/sched/sched.c
    ${CMAKE_SOURCE_DIR}/kernel/sched/thread.c
    ${CMAKE_SOURCE_DIR}/kernel/sched/waitq.c
    ${CMAKE_SOURCE_DIR}/kernel/core/timer.c
    ${CMAKE_SOURCE_DIR}/kernel/core/irq.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_sched PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_sched PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_sched COMMAND unit_tests_sched)

add_executable(unit_tests_preempt
    test_preempt.c
    ${CMAKE_SOURCE_DIR}/kernel/sched/sched.c
    ${CMAKE_SOURCE_DIR}/kernel/sched/thread.c
    ${CMAKE_SOURCE_DIR}/kernel/sched/waitq.c
    ${CMAKE_SOURCE_DIR}/kernel/core/timer.c
    ${CMAKE_SOURCE_DIR}/kernel/core/irq.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_preempt PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_preempt PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_preempt COMMAND unit_tests_preempt)

add_executable(unit_tests_waitq
    test_waitq.c
    ${CMAKE_SOURCE_DIR}/kernel/sched/sched.c
    ${CMAKE_SOURCE_DIR}/kernel/sched/thread.c
    ${CMAKE_SOURCE_DIR}/kernel/sched/waitq.c
    ${CMAKE_SOURCE_DIR}/kernel/core/timer.c
    ${CMAKE_SOURCE_DIR}/kernel/core/irq.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_waitq PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_waitq PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_waitq COMMAND unit_tests_waitq)

add_executable(unit_tests_process
    test_process.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_process PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_process PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_process COMMAND unit_tests_process)

add_executable(unit_tests_service_supervisor
    test_service_supervisor.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_service_supervisor PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_service_supervisor PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_service_supervisor COMMAND unit_tests_service_supervisor)
