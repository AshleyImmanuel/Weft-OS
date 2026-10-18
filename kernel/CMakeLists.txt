# ==============================================================================
# Zefite OS - Kernel Binary Target
# ==============================================================================

set(KERNEL_SOURCES
    ${ZEFITE_ARCH_ASM_SOURCES}
    ${ZEFITE_ARCH_C_SOURCES}
    ${ZEFITE_DRIVERS_SOURCES}
    ${ZEFITE_NET_SOURCES}
    ${ZEFITE_KERNEL_FULL_CORE}
    ${CMAKE_SOURCE_DIR}/kernel/kernel_main.c
)
list(REMOVE_DUPLICATES KERNEL_SOURCES)

add_executable(zefite_kernel ${KERNEL_SOURCES})

target_compile_options(zefite_kernel PRIVATE
    $<$<COMPILE_LANGUAGE:C>:${KERNEL_C_FLAGS}>
)

target_include_directories(zefite_kernel PRIVATE
    ${CMAKE_SOURCE_DIR}/kernel/include
)

# Linker flags for bare-metal x86-64 executable
target_link_options(zefite_kernel PRIVATE
    -nostdlib
    -Wl,--image-base=0x100000
    -Wl,-T,${CMAKE_SOURCE_DIR}/kernel/arch/x86_64/linker.ld
)

# Generate flat binary and raw image alongside the PE executable
add_custom_command(TARGET zefite_kernel POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -O binary $<TARGET_FILE:zefite_kernel> ${CMAKE_BINARY_DIR}/zefite_kernel.bin
    COMMENT "Generating raw kernel binary zefite_kernel.bin"
)
