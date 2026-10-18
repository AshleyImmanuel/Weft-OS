#define ZEFITE_HOST_TEST 1

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <string.h>

#include "zefite/drivers/loopback.h"
#include "zefite/device.h"
#include "zefite/errno.h"

/* Serial stubs for host test execution */
void serial_puts(const char *str) {
    (void)str;
}

void serial_put_hex(uint64_t val) {
    (void)val;
}

static void test_loopback_initialization_and_registration(void) {
    device_subsystem_init();

    net_device_t lo;
    int rc = loopback_init(&lo);
    assert(rc == EOK);

    assert(lo.base.dev_id != DEVICE_ID_INVALID);
    assert(strcmp(lo.base.name, "lo0") == 0);
    assert(lo.base.dev_class == DEV_CLASS_NET);
    assert(lo.base.status == DEV_STATUS_ONLINE);
    assert(lo.base.flags & DEV_FLAG_VIRTUAL);
    assert(lo.net_flags & NET_FLAG_UP);
    assert(lo.net_flags & NET_FLAG_LOOPBACK);
    assert(lo.mtu == 1500);
    assert(lo.link_speed_mbps == 10000);

    /* Verify device lookup */
    device_t *found = device_lookup_by_name("lo0");
    assert(found != NULL);
    assert(found == &lo.base);

    /* Verify MAC address formatting is all zeros */
    char mac_buf[32];
    assert(net_mac_format(&lo.mac, mac_buf, sizeof(mac_buf)) == EOK);
    assert(strcmp(mac_buf, "00:00:00:00:00:00") == 0);

    printf("[PASS] test_loopback_initialization_and_registration\n");
}

static void test_loopback_transmit_and_reflect(void) {
    device_subsystem_init();

    net_device_t lo;
    assert(loopback_init(&lo) == EOK);

    const char test_payload[] = "Zefite OS Loopback Packet Reflection Test Payload 1234567890";
    size_t payload_len = strlen(test_payload);

    /* Transmit on loopback */
    int rc = loopback_transmit(&lo, test_payload, payload_len);
    assert(rc == EOK);

    /* Receive from loopback */
    char recv_buf[256];
    size_t recv_len = 0;
    rc = loopback_receive(&lo, recv_buf, sizeof(recv_buf), &recv_len);
    assert(rc == EOK);
    assert(recv_len == payload_len);
    recv_buf[recv_len] = '\0';
    assert(strcmp(recv_buf, test_payload) == 0);

    /* Verify statistics */
    net_stats_t stats;
    assert(loopback_get_stats(&lo, &stats) == EOK);
    assert(stats.tx_packets == 1);
    assert(stats.tx_bytes == payload_len);
    assert(stats.rx_packets == 1);
    assert(stats.rx_bytes == payload_len);
    assert(stats.tx_dropped == 0);
    assert(stats.rx_dropped == 0);

    /* Receiving again should return -ENODATA (queue empty) */
    rc = loopback_receive(&lo, recv_buf, sizeof(recv_buf), &recv_len);
    assert(rc == -ENODATA);

    printf("[PASS] test_loopback_transmit_and_reflect\n");
}

static void test_loopback_link_state_management(void) {
    device_subsystem_init();

    net_device_t lo;
    assert(loopback_init(&lo) == EOK);

    const char msg[] = "ping";

    /* Set link state to down */
    assert(loopback_set_link_state(&lo, false) == EOK);
    assert(!(lo.net_flags & NET_FLAG_UP));
    assert(lo.base.status == DEV_STATUS_OFFLINE);

    /* Transmit and receive must be rejected when interface is down */
    assert(loopback_transmit(&lo, msg, sizeof(msg)) == -ENETDOWN);

    char buf[64];
    size_t len = 0;
    assert(loopback_receive(&lo, buf, sizeof(buf), &len) == -ENETDOWN);

    /* Set link state back to up */
    assert(loopback_set_link_state(&lo, true) == EOK);
    assert(lo.net_flags & NET_FLAG_UP);
    assert(lo.base.status == DEV_STATUS_ONLINE);

    /* Transmit and receive now succeed */
    assert(loopback_transmit(&lo, msg, sizeof(msg)) == EOK);
    assert(loopback_receive(&lo, buf, sizeof(buf), &len) == EOK);
    assert(len == sizeof(msg));

    printf("[PASS] test_loopback_link_state_management\n");
}

static void test_loopback_queue_saturation_and_drop(void) {
    device_subsystem_init();

    net_device_t lo;
    assert(loopback_init(&lo) == EOK);

    uint8_t dummy_frame[64];
    memset(dummy_frame, 0xAB, sizeof(dummy_frame));

    /* Push exactly NET_MAX_QUEUE_DEPTH (64) frames */
    for (size_t i = 0; i < NET_MAX_QUEUE_DEPTH; i++) {
        assert(loopback_transmit(&lo, dummy_frame, sizeof(dummy_frame)) == EOK);
    }

    assert(net_queue_count(&lo.rx_queue) == NET_MAX_QUEUE_DEPTH);

    /* 65th frame must be dropped with -ENOBUFS */
    int rc = loopback_transmit(&lo, dummy_frame, sizeof(dummy_frame));
    assert(rc == -ENOBUFS);

    /* Verify dropped stats */
    net_stats_t stats;
    assert(loopback_get_stats(&lo, &stats) == EOK);
    assert(stats.tx_packets == NET_MAX_QUEUE_DEPTH);
    assert(stats.rx_packets == NET_MAX_QUEUE_DEPTH);
    assert(stats.tx_dropped == 1);
    assert(stats.rx_dropped == 1);

    /* Pop one frame to create space */
    uint8_t out_frame[64];
    size_t out_len = 0;
    assert(loopback_receive(&lo, out_frame, sizeof(out_frame), &out_len) == EOK);
    assert(out_len == sizeof(dummy_frame));

    /* Transmit should now succeed again */
    assert(loopback_transmit(&lo, dummy_frame, sizeof(dummy_frame)) == EOK);

    printf("[PASS] test_loopback_queue_saturation_and_drop\n");
}

static void test_loopback_oversized_payload_rejection(void) {
    device_subsystem_init();

    net_device_t lo;
    assert(loopback_init(&lo) == EOK);

    uint8_t oversized[2000];
    memset(oversized, 0xCD, sizeof(oversized));

    /* Payload exceeding MTU and max frame must return -EMSGSIZE */
    assert(loopback_transmit(&lo, oversized, sizeof(oversized)) == -EMSGSIZE);

    /* Zero length payload returns -EINVAL */
    assert(loopback_transmit(&lo, oversized, 0) == -EINVAL);

    /* Max frame (1518 bytes) must succeed */
    uint8_t max_valid_frame[LOOPBACK_MAX_FRAME];
    memset(max_valid_frame, 0xEE, sizeof(max_valid_frame));
    assert(loopback_transmit(&lo, max_valid_frame, sizeof(max_valid_frame)) == EOK);

    printf("[PASS] test_loopback_oversized_payload_rejection\n");
}

static void test_loopback_edge_cases(void) {
    device_subsystem_init();

    /* NULL device pointers */
    assert(loopback_init(NULL) == -EINVAL);
    assert(loopback_transmit(NULL, "data", 4) == -EINVAL);
    assert(loopback_receive(NULL, NULL, 0, NULL) == -EINVAL);
    assert(loopback_set_link_state(NULL, true) == -EINVAL);
    assert(loopback_get_stats(NULL, NULL) == -EINVAL);

    /* Ops table verification */
    const net_device_ops_t *ops = loopback_get_ops();
    assert(ops != NULL);
    assert(ops->transmit == loopback_transmit);
    assert(ops->receive == loopback_receive);
    assert(ops->set_link_state == loopback_set_link_state);
    assert(ops->get_stats == loopback_get_stats);

    printf("[PASS] test_loopback_edge_cases\n");
}

int main(void) {
    printf("=== Zefite OS Phase N02: Universal Software Loopback Network Driver (lo0) Unit Tests ===\n");

    test_loopback_initialization_and_registration();
    test_loopback_transmit_and_reflect();
    test_loopback_link_state_management();
    test_loopback_queue_saturation_and_drop();
    test_loopback_oversized_payload_rejection();
    test_loopback_edge_cases();

    printf("All Phase N02 Loopback Driver tests passed successfully.\n");
    return 0;
}
