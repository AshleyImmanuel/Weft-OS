if(NOT DEFINED ZEFITE_ROOT_DIR)
    set(ZEFITE_ROOT_DIR "${CMAKE_SOURCE_DIR}")
endif()

function(zefite_add_e2e_test target_name src_file)
    set(_e2e_sources
        "${src_file}"
        "${ZEFITE_ROOT_DIR}/kernel/lib/image_builder.c"
        "${ZEFITE_ROOT_DIR}/kernel/drivers/vblk.c"
        "${ZEFITE_ROOT_DIR}/kernel/drivers/part.c"
        ${ZEFITE_KERNEL_FULL_CORE}
        ${ARGN}
    )
    list(REMOVE_DUPLICATES _e2e_sources)

    add_executable(${target_name} ${_e2e_sources})
    target_include_directories(${target_name} PRIVATE "${ZEFITE_ROOT_DIR}/kernel/include")
    target_compile_definitions(${target_name} PRIVATE ZEFITE_HOST_TEST=1)
    target_compile_options(${target_name} PRIVATE -Wall -Wextra)
    add_test(NAME ${target_name} COMMAND ${target_name})
endfunction()

# Always-on U14 foundation E2E suite
zefite_add_e2e_test(
    e2e_tests_u14_foundation
    "${CMAKE_CURRENT_SOURCE_DIR}/e2e_tests_u14_foundation.c"
)

# Header-gated Stage I (I01-I12) AI Platform E2E suite
set(_e2e_stage_i_headers
    ai_policy.h
    ai_tool_registry.h
    ai_perm_engine.h
    ai_audit.h
    ai_provider.h
    ai_cloud_adapter.h
    ai_local_adapter.h
    ai_task_router.h
    ai_secret_store.h
    ai_settings_ui.h
    ai_actions.h
)

set(_e2e_missing_ai_headers "")
foreach(_hdr IN LISTS _e2e_stage_i_headers)
    if(NOT EXISTS "${ZEFITE_ROOT_DIR}/kernel/include/zefite/ai/${_hdr}")
        list(APPEND _e2e_missing_ai_headers "${_hdr}")
    endif()
endforeach()

file(GLOB _e2e_ai_sources "${ZEFITE_ROOT_DIR}/kernel/ai/*.c")

if(NOT _e2e_missing_ai_headers AND _e2e_ai_sources)
    zefite_add_e2e_test(
        e2e_tests_stage_i_ai
        "${CMAKE_CURRENT_SOURCE_DIR}/e2e_tests_stage_i.c"
        ${_e2e_ai_sources}
    )
else()
    message(STATUS "[e2e] Stage I target e2e_tests_stage_i_ai gated; missing headers: ${_e2e_missing_ai_headers}")
endif()

# Header-gated Stage K/L (H01-H12, R01-R14) Live USB, HW Matrix, Installer & BootMgr E2E suite
set(_e2e_stage_kl_headers
    "live/live_boot.h"
    "live/usb_guard.h"
    "hw/hw_matrix.h"
    "hw/hw_display_input.h"
    "hw/hw_net_path.h"
    "hw/hw_storage_guard.h"
    "hw/hw_power.h"
    "hw/hw_diag_log.h"
    "hw/hw_probe.h"
    "installer/installer.h"
    "bootmgr/bootmgr.h"
    "bootmgr/bootmgr_uninstall.h"
    "bootmgr/bootmgr_update.h"
    "bootmgr/dualboot_matrix.h"
)

set(_e2e_missing_kl_headers "")
foreach(_hdr IN LISTS _e2e_stage_kl_headers)
    if(NOT EXISTS "${ZEFITE_ROOT_DIR}/kernel/include/zefite/${_hdr}")
        list(APPEND _e2e_missing_kl_headers "${_hdr}")
    endif()
endforeach()

file(GLOB _e2e_live_sources "${ZEFITE_ROOT_DIR}/kernel/live/*.c")
file(GLOB _e2e_hw_sources "${ZEFITE_ROOT_DIR}/kernel/hw/*.c")
file(GLOB _e2e_installer_sources "${ZEFITE_ROOT_DIR}/kernel/installer/*.c")
file(GLOB _e2e_bootmgr_sources "${ZEFITE_ROOT_DIR}/kernel/bootmgr/*.c")

if(NOT _e2e_missing_kl_headers AND _e2e_live_sources AND _e2e_hw_sources AND _e2e_installer_sources AND _e2e_bootmgr_sources)
    zefite_add_e2e_test(
        e2e_tests_stage_kl
        "${CMAKE_CURRENT_SOURCE_DIR}/e2e_tests_stage_kl.c"
        ${_e2e_live_sources}
        ${_e2e_hw_sources}
        ${_e2e_installer_sources}
        ${_e2e_bootmgr_sources}
        "${ZEFITE_ROOT_DIR}/kernel/drivers/hw_probe.c"
        "${ZEFITE_ROOT_DIR}/kernel/drivers/vinput.c"
    )
else()
    message(STATUS "[e2e] Stage K/L target e2e_tests_stage_kl gated; missing headers: ${_e2e_missing_kl_headers}")
endif()
