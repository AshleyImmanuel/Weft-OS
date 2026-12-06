# Video Subsystem Test Targets
add_executable(unit_tests_surface
    test_surface.c
    ${CMAKE_SOURCE_DIR}/kernel/video/surface.c
    ${CMAKE_SOURCE_DIR}/kernel/video/framebuffer.c
    ${CMAKE_SOURCE_DIR}/kernel/video/damage.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/bootinfo.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_surface PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_surface PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_surface COMMAND unit_tests_surface)

add_executable(unit_tests_damage
    test_damage.c
    ${CMAKE_SOURCE_DIR}/kernel/video/damage.c
    ${CMAKE_SOURCE_DIR}/kernel/video/surface.c
    ${CMAKE_SOURCE_DIR}/kernel/video/framebuffer.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/bootinfo.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_damage PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_damage PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_damage COMMAND unit_tests_damage)

add_executable(unit_tests_font
    test_font.c
    ${CMAKE_SOURCE_DIR}/kernel/video/font.c
    ${CMAKE_SOURCE_DIR}/kernel/video/surface.c
    ${CMAKE_SOURCE_DIR}/kernel/video/framebuffer.c
    ${CMAKE_SOURCE_DIR}/kernel/video/damage.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/bootinfo.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_font PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_font PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_font COMMAND unit_tests_font)

add_executable(unit_tests_input_pipeline
    test_input_pipeline.c
    ${CMAKE_SOURCE_DIR}/kernel/video/input_pipeline.c
    ${CMAKE_SOURCE_DIR}/kernel/video/surface.c
    ${CMAKE_SOURCE_DIR}/kernel/video/framebuffer.c
    ${CMAKE_SOURCE_DIR}/kernel/video/damage.c
    ${CMAKE_SOURCE_DIR}/kernel/video/font.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/input.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vinput.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/bootinfo.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_input_pipeline PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_input_pipeline PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_input_pipeline COMMAND unit_tests_input_pipeline)

add_executable(unit_tests_compositor
    test_compositor.c
    ${CMAKE_SOURCE_DIR}/kernel/video/compositor.c
    ${CMAKE_SOURCE_DIR}/kernel/video/input_pipeline.c
    ${CMAKE_SOURCE_DIR}/kernel/video/surface.c
    ${CMAKE_SOURCE_DIR}/kernel/video/framebuffer.c
    ${CMAKE_SOURCE_DIR}/kernel/video/damage.c
    ${CMAKE_SOURCE_DIR}/kernel/video/font.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/input.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vinput.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/bootinfo.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_compositor PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_compositor PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_compositor COMMAND unit_tests_compositor)

add_executable(unit_tests_winproto
    test_winproto.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_winproto PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_winproto PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_winproto COMMAND unit_tests_winproto)

add_executable(unit_tests_app_launch
    test_app_launch.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_app_launch PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_app_launch PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_app_launch COMMAND unit_tests_app_launch)

add_executable(unit_tests_shell
    test_shell.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_shell PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_shell PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_shell COMMAND unit_tests_shell)

add_executable(unit_tests_accessories
    test_accessories.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_accessories PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_accessories PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_accessories COMMAND unit_tests_accessories)

add_executable(unit_tests_settings
    test_settings.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_settings PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_settings PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_settings COMMAND unit_tests_settings)

add_executable(unit_tests_notification
    test_notification.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_notification PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_notification PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_notification COMMAND unit_tests_notification)

add_executable(unit_tests_lockscreen
    test_lockscreen.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_lockscreen PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_lockscreen PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_lockscreen COMMAND unit_tests_lockscreen)

add_executable(unit_tests_clipboard
    test_clipboard.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_clipboard PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_clipboard PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_clipboard COMMAND unit_tests_clipboard)
add_executable(unit_tests_workspace
    test_workspace.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_workspace PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_workspace PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_workspace COMMAND unit_tests_workspace)

add_executable(unit_tests_multimon
    test_multimon.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_multimon PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_multimon PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_multimon COMMAND unit_tests_multimon)

add_executable(unit_tests_desktop_session
    test_desktop_session.c
    ${ZEFITE_KERNEL_FULL_CORE}
)
target_include_directories(unit_tests_desktop_session PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_desktop_session PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_desktop_session COMMAND unit_tests_desktop_session)
