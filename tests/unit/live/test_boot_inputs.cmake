string(RANDOM LENGTH 12 run_id)
set(dir "${CMAKE_CURRENT_BINARY_DIR}/boot-inputs-${run_id}")
file(MAKE_DIRECTORY "${dir}")
file(WRITE "${dir}/kernel.bin" "kernel fixture")

function(run_tool expected message_pattern)
    execute_process(COMMAND "${MKUSB}" ${ARGN} WORKING_DIRECTORY "${dir}"
                    RESULT_VARIABLE rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(NOT "${rc}" STREQUAL "${expected}" OR NOT "${out}${err}" MATCHES "${message_pattern}")
        message(FATAL_ERROR "${ARGN}: exit ${rc}\n${out}${err}")
    endif()
endfunction()

set(build_args --size-mb 16 --output fixture.img --manifest manifest.json
               --confirm-target CONFIRM_DISPOSABLE_TARGET)
run_tool(0 "successful" ${build_args})
run_tool(1 "no kernel payload" --check-boot-inputs fixture.img)
run_tool(0 "successful" ${build_args} --kernel kernel.bin)
run_tool(0 "integrity verified" --verify fixture.img)
run_tool(1 "BOOTX64.EFI lacks a valid file-backed executable entry point" --check-boot-inputs fixture.img)
file(REMOVE_RECURSE "${dir}")
