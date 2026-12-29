# Network Protocol Engine Test Targets
add_executable(unit_tests_netdev
    test_netdev.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/netdev.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_netdev PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_netdev PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_netdev COMMAND unit_tests_netdev)

add_executable(unit_tests_loopback
    test_loopback.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/loopback.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/netdev.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_loopback PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_loopback PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_loopback COMMAND unit_tests_loopback)

add_executable(unit_tests_ethernet
    test_ethernet.c
    ${CMAKE_SOURCE_DIR}/kernel/net/ethernet.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/loopback.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/netdev.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_ethernet PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_ethernet PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_ethernet COMMAND unit_tests_ethernet)

add_executable(unit_tests_arp
    test_arp.c
    ${CMAKE_SOURCE_DIR}/kernel/net/arp.c
    ${CMAKE_SOURCE_DIR}/kernel/net/ethernet.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/loopback.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/netdev.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_arp PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_arp PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_arp COMMAND unit_tests_arp)

add_executable(unit_tests_ipv4
    test_ipv4.c
    ${CMAKE_SOURCE_DIR}/kernel/net/ipv4.c
    ${CMAKE_SOURCE_DIR}/kernel/net/arp.c
    ${CMAKE_SOURCE_DIR}/kernel/net/ethernet.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/loopback.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/netdev.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_ipv4 PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_ipv4 PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_ipv4 COMMAND unit_tests_ipv4)

add_executable(unit_tests_icmp
    test_icmp.c
    ${CMAKE_SOURCE_DIR}/kernel/net/icmp.c
    ${CMAKE_SOURCE_DIR}/kernel/net/ipv4.c
    ${CMAKE_SOURCE_DIR}/kernel/net/arp.c
    ${CMAKE_SOURCE_DIR}/kernel/net/ethernet.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/loopback.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/net/netdev.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/device.c
    ${CMAKE_SOURCE_DIR}/kernel/drivers/devmgr.c
    ${CMAKE_SOURCE_DIR}/kernel/core/sync.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_icmp PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_icmp PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_icmp COMMAND unit_tests_icmp)

add_executable(unit_tests_udp
    test_udp.c
    ${ZEFITE_NET_FULL_STACK}
)
target_include_directories(unit_tests_udp PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_udp PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_udp COMMAND unit_tests_udp)

add_executable(unit_tests_tcp
    test_tcp.c
    ${ZEFITE_NET_FULL_STACK}
)
target_include_directories(unit_tests_tcp PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_tcp PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_tcp COMMAND unit_tests_tcp)

add_executable(unit_tests_socket
    test_socket.c
    ${ZEFITE_KERNEL_FULL_CORE}
    ${CMAKE_SOURCE_DIR}/kernel/drivers/serial.c
)
target_include_directories(unit_tests_socket PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_socket PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_socket COMMAND unit_tests_socket)

add_executable(unit_tests_net_services
    test_net_services.c
    ${ZEFITE_KERNEL_FULL_CORE}
    ${CMAKE_SOURCE_DIR}/kernel/drivers/serial.c
)
target_include_directories(unit_tests_net_services PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_net_services PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_net_services COMMAND unit_tests_net_services)

# DHCP wire self-test glue (AR04): full DORA exchange against a mock NIC.
add_executable(unit_tests_net_wire_selftest
    test_net_wire_selftest.c
    ${CMAKE_SOURCE_DIR}/kernel/net/net_wire_selftest.c
    ${ZEFITE_KERNEL_FULL_CORE}
    ${CMAKE_SOURCE_DIR}/kernel/drivers/serial.c
)
target_include_directories(unit_tests_net_wire_selftest PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_net_wire_selftest PRIVATE ZEFITE_HOST_TEST=1 ZEFITE_NET_SELFTEST=1)
target_compile_options(unit_tests_net_wire_selftest PRIVATE -Wall -Wextra)
add_test(NAME unit_tests_net_wire_selftest COMMAND unit_tests_net_wire_selftest)

add_executable(unit_tests_dhcp_auto
    test_dhcp_auto.c
    ${ZEFITE_KERNEL_FULL_CORE}
    ${CMAKE_SOURCE_DIR}/kernel/drivers/serial.c
)
target_include_directories(unit_tests_dhcp_auto PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_dhcp_auto PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(unit_tests_dhcp_auto PRIVATE -Wall -Wextra)
add_test(NAME unit_tests_dhcp_auto COMMAND unit_tests_dhcp_auto)

add_executable(unit_tests_http
    test_http.c
    ${CMAKE_SOURCE_DIR}/kernel/net/http.c
    ${CMAKE_SOURCE_DIR}/kernel/lib/kstring.c
)
target_include_directories(unit_tests_http PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_http PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(unit_tests_http PRIVATE -Wall -Wextra)
add_test(NAME unit_tests_http COMMAND unit_tests_http)

add_executable(unit_tests_http_client
    test_http_client.c
    ${ZEFITE_KERNEL_FULL_CORE}
    ${CMAKE_SOURCE_DIR}/kernel/drivers/serial.c
)
target_include_directories(unit_tests_http_client PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_http_client PRIVATE ZEFITE_HOST_TEST=1)
target_compile_options(unit_tests_http_client PRIVATE -Wall -Wextra)
add_test(NAME unit_tests_http_client COMMAND unit_tests_http_client)

add_executable(unit_tests_fuzz_net
    test_net_fuzz.c
    ${ZEFITE_KERNEL_FULL_CORE}
    ${CMAKE_SOURCE_DIR}/kernel/drivers/serial.c
)
target_include_directories(unit_tests_fuzz_net PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_fuzz_net PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_fuzz_net COMMAND unit_tests_fuzz_net)

add_executable(unit_tests_fuzz_dispatch
    test_net_fuzz_dispatch.c
    ${ZEFITE_KERNEL_FULL_CORE}
    ${CMAKE_SOURCE_DIR}/kernel/drivers/serial.c
)
target_include_directories(unit_tests_fuzz_dispatch PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_fuzz_dispatch PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_fuzz_dispatch COMMAND unit_tests_fuzz_dispatch)

# Standalone driver for the libFuzzer dispatch harness: the same per-input
# entry point the engine drives, run deterministically in the host suite.
add_executable(fuzz_dispatch_standalone
    fuzz_net_dispatch_libfuzzer.c
    ${ZEFITE_KERNEL_FULL_CORE}
    ${CMAKE_SOURCE_DIR}/kernel/drivers/serial.c
)
target_include_directories(fuzz_dispatch_standalone PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(fuzz_dispatch_standalone PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME fuzz_dispatch_standalone COMMAND fuzz_dispatch_standalone)

# Coverage-guided engine build (ZEFITE_ENABLE_LIBFUZZER, used by the CI
# libFuzzer job with clang): the fuzzer runtime owns main(), so only this
# target is built and ctest-filtered in that configuration. -fsanitize=fuzzer
# must stay target-scoped: in the global C flags it would break CMake's own
# compiler check with a duplicate-main link.
if(ZEFITE_ENABLE_LIBFUZZER)
    add_executable(fuzz_dispatch_libfuzzer
        fuzz_net_dispatch_libfuzzer.c
        ${ZEFITE_KERNEL_FULL_CORE}
        ${CMAKE_SOURCE_DIR}/kernel/drivers/serial.c
    )
    target_include_directories(fuzz_dispatch_libfuzzer PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
    target_compile_definitions(fuzz_dispatch_libfuzzer PRIVATE ZEFITE_HOST_TEST=1 ZEFITE_LIBFUZZER=1)
    target_compile_options(fuzz_dispatch_libfuzzer PRIVATE -fsanitize=fuzzer)
    target_link_options(fuzz_dispatch_libfuzzer PRIVATE -fsanitize=fuzzer)
    add_test(NAME fuzz_dispatch_libfuzzer
        COMMAND fuzz_dispatch_libfuzzer -runs=200000 -max_total_time=180 -max_len=640 -print_final_stats=1)
endif()

add_executable(unit_tests_net_cli
    test_net_cli.c
    ${ZEFITE_KERNEL_FULL_CORE}
    ${CMAKE_SOURCE_DIR}/kernel/drivers/serial.c
)
target_include_directories(unit_tests_net_cli PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_net_cli PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_net_cli COMMAND unit_tests_net_cli)

add_executable(unit_tests_virtio_net
    test_virtio_net.c
    ${ZEFITE_KERNEL_FULL_CORE}
    ${CMAKE_SOURCE_DIR}/kernel/drivers/serial.c
)
target_include_directories(unit_tests_virtio_net PRIVATE ${CMAKE_SOURCE_DIR}/kernel/include)
target_compile_definitions(unit_tests_virtio_net PRIVATE ZEFITE_HOST_TEST=1)
add_test(NAME unit_tests_virtio_net COMMAND unit_tests_virtio_net)


