# Hardware Driver Test Targets
add_executable(unit_tests_device
    test_device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_device PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_device PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_device COMMAND unit_tests_device)

add_executable(unit_tests_vblk
    test_vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/ata.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_vblk PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_vblk PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_vblk COMMAND unit_tests_vblk)

add_executable(unit_tests_input
    test_input.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/input.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vinput.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_input PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_input PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_input COMMAND unit_tests_input)

add_executable(unit_tests_devmgr
    test_devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_devmgr PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_devmgr PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_devmgr COMMAND unit_tests_devmgr)

add_executable(unit_tests_storage_fault
    test_storage_fault.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/ext2.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/bcache.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_storage_fault PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_storage_fault PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_storage_fault COMMAND unit_tests_storage_fault)

add_executable(unit_tests_part
    test_part.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/part.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vblk.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/ata.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/mbr.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/image_builder.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/bcache.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
    ${CMAKE_SOURCE_DIR}/kernel/fs/ext2.c
)
target_include_directories(unit_tests_part PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_part PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_part COMMAND unit_tests_part)

add_executable(unit_tests_ps2
    test_ps2.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/ps2.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/vinput.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/input.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/timer.c
    ${CMAKE_SOURCE_DIR}/kernel/core/irq.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_ps2 PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_ps2 PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_ps2 COMMAND unit_tests_ps2)

add_executable(unit_tests_pci
    test_pci.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/pci.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_pci PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_pci PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_pci COMMAND unit_tests_pci)

add_executable(unit_tests_ahci
    test_ahci.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/ahci.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/pci.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/live/live_policy.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_ahci PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_ahci PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_ahci COMMAND unit_tests_ahci)

add_executable(unit_tests_nvme
    test_nvme.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/nvme.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/pci.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/live/live_policy.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_nvme PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_nvme PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_nvme COMMAND unit_tests_nvme)

add_executable(unit_tests_virtio_blk
    test_virtio_blk.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/virtio_blk.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/virtio_modern.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/pci.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/live/live_policy.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/sha256.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_virtio_blk PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_virtio_blk PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_virtio_blk COMMAND unit_tests_virtio_blk)

add_executable(unit_tests_virtio_net_pci
    test_virtio_net_pci.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/virtio_net_pci.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/virtio_modern.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/netdev.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/pci.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_virtio_net_pci PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_virtio_net_pci PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(unit_tests_virtio_net_pci PRIVATE -Wall -Wextra)
add_test(NAME unit_tests_virtio_net_pci COMMAND unit_tests_virtio_net_pci)

add_executable(unit_tests_e1000_pci
    test_e1000_pci.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/e1000_pci.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/netdev.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/pci.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/mm/heap.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_e1000_pci PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_e1000_pci PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(unit_tests_e1000_pci PRIVATE -Wall -Wextra)
add_test(NAME unit_tests_e1000_pci COMMAND unit_tests_e1000_pci)

add_executable(unit_tests_virtio_modern
    test_virtio_modern.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/virtio_modern.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/pci.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_virtio_modern PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_virtio_modern PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(unit_tests_virtio_modern PRIVATE -Wall -Wextra)
add_test(NAME unit_tests_virtio_modern COMMAND unit_tests_virtio_modern)

add_executable(unit_tests_usb_hid_boot
    test_usb_hid_boot.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/usb_hid_boot.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/input.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_usb_hid_boot PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_usb_hid_boot PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(unit_tests_usb_hid_boot PRIVATE -Wall -Wextra)
add_test(NAME unit_tests_usb_hid_boot COMMAND unit_tests_usb_hid_boot)
