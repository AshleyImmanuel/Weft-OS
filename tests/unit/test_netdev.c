#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "zefite/net/netdev.h"
#include "zefite/device.h"
#include "zefite/devmgr.h"
#include "zefite/errno.h"

/* ========================================================================= */
/* Test 1: IEEE 802.3 MAC Address Formatting                                 */
/* ========================================================================= */
static void test_mac_address_formatting(void) {
    printf("  [TEST] MAC address formatting and validation...\n");

    net_mac_addr_t mac = {.addr = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56}};
    char buf[32];

    /* Valid formatting */
    int res = net_mac_format(&mac, buf, sizeof(buf));
    assert(res == EOK);
    assert(strcmp(buf, "52:54:00:12:34:56") == 0);

    /* Broadcast MAC */
    net_mac_addr_t bcast = {.addr = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}};
    res = net_mac_format(&bcast, buf, sizeof(buf));
    assert(res == EOK);
    assert(strcmp(buf, "ff:ff:ff:ff:ff:ff") == 0);

    /* Zero MAC */
    net_mac_addr_t zero = {.addr = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00}};
    res = net_mac_format(&zero, buf, sizeof(buf));
    assert(res == EOK);
    assert(strcmp(buf, "00:00:00:00:00:00") == 0);

    /* Null pointer check */
    res = net_mac_format(NULL, buf, sizeof(buf));
    assert(res == -EINVAL);

    res = net_mac_format(&mac, NULL, sizeof(buf));
    assert(res == -EINVAL);

    /* Buffer size too small (minimum required is 18 bytes) */
    char small_buf[17];
    res = net_mac_format(&mac, small_buf, sizeof(small_buf));
    assert(res == -EINVAL);

    printf("  [PASS] MAC address formatting verified.\n");
}

/* ========================================================================= */
/* Test 2: Bounded Packet Buffer Lifecycle (Put, Push, Pull)                 */
/* ========================================================================= */
static void test_packet_buffer_lifecycle(void) {
    printf("  [TEST] Bounded packet buffer operations...\n");

    net_pkt_t pkt;
    net_pkt_init(&pkt);

    assert(pkt.head == 0);
    assert(pkt.tail == 0);
    assert(pkt.length == 0);
    assert(pkt.flags == NET_PKT_F_NONE);

    /* Append payload */
    const char payload[] = "Zefite OS Packet Payload";
    size_t payload_len = strlen(payload);

    int res = net_pkt_put_data(&pkt, payload, payload_len);
    assert(res == EOK);
    assert(pkt.length == payload_len);
    assert(pkt.tail == payload_len);
    assert(memcmp(&pkt.data[pkt.head], payload, payload_len) == 0);

    /* Push header (e.g., 14-byte Ethernet header) */
    res = net_pkt_push_header(&pkt, 14);
    assert(res == EOK);
    assert(pkt.length == payload_len + 14);
    assert(pkt.head == 0);
    assert(pkt.tail == payload_len + 14);

    /* Populate the header space */
    memset(pkt.data, 0xAA, 14);
    assert(pkt.data[0] == 0xAA);
    assert(memcmp(&pkt.data[14], payload, payload_len) == 0);

    /* Pull header */
    res = net_pkt_pull_header(&pkt, 14);
    assert(res == EOK);
    assert(pkt.length == payload_len);
    assert(pkt.head == 14);
    assert(memcmp(&pkt.data[pkt.head], payload, payload_len) == 0);

    /* Pull more than available length should fail */
    res = net_pkt_pull_header(&pkt, payload_len + 10);
    assert(res == -EINVAL);

    /* Buffer overflow check */
    net_pkt_t overflow_pkt;
    net_pkt_init(&overflow_pkt);
    uint8_t large_block[NET_PKT_BUFFER_SIZE + 1];
    memset(large_block, 0x55, sizeof(large_block));

    res = net_pkt_put_data(&overflow_pkt, large_block, sizeof(large_block));
    assert(res == -ENOBUFS);

    printf("  [PASS] Packet buffer operations verified.\n");
}

/* ========================================================================= */
/* Test 3: Thread-safe Bounded FIFO Packet Ring Queue Mechanics              */
/* ========================================================================= */
static void test_bounded_queue_fifo(void) {
    printf("  [TEST] Bounded FIFO packet queue mechanics...\n");

    net_queue_t q;
    net_queue_init(&q);

    assert(net_queue_count(&q) == 0);

    /* Pop from empty queue returns -ENODATA */
    uint8_t out_buf[NET_PKT_BUFFER_SIZE];
    size_t out_len = 0;
    int res = net_queue_pop(&q, out_buf, sizeof(out_buf), &out_len);
    assert(res == -ENODATA);

    /* Push single packet */
    uint8_t test_frame[64];
    for (size_t i = 0; i < sizeof(test_frame); i++) {
        test_frame[i] = (uint8_t)(i ^ 0x3C);
    }

    res = net_queue_push(&q, test_frame, sizeof(test_frame), NET_PKT_F_NONE);
    assert(res == EOK);
    assert(net_queue_count(&q) == 1);

    /* Pop with too small destination buffer */
    res = net_queue_pop(&q, out_buf, 32, &out_len);
    assert(res == -EMSGSIZE);
    assert(net_queue_count(&q) == 1); /* Item must not be dropped */

    /* Successful pop */
    res = net_queue_pop(&q, out_buf, sizeof(out_buf), &out_len);
    assert(res == EOK);
    assert(out_len == sizeof(test_frame));
    assert(memcmp(out_buf, test_frame, sizeof(test_frame)) == 0);
    assert(net_queue_count(&q) == 0);

    /* Fill queue up to maximum bounded capacity (NET_MAX_QUEUE_DEPTH = 64) */
    for (size_t i = 0; i < NET_MAX_QUEUE_DEPTH; i++) {
        uint8_t seq_frame[8];
        seq_frame[0] = (uint8_t)i;
        res = net_queue_push(&q, seq_frame, sizeof(seq_frame), NET_PKT_F_NONE);
        assert(res == EOK);
        assert(net_queue_count(&q) == i + 1);
    }

    /* 65th push must fail with -ENOBUFS */
    uint8_t overflow_frame[8] = {0xFF};
    res = net_queue_push(&q, overflow_frame, sizeof(overflow_frame), NET_PKT_F_NONE);
    assert(res == -ENOBUFS);
    assert(net_queue_count(&q) == NET_MAX_QUEUE_DEPTH);

    /* Drain queue and verify strict FIFO ordering */
    for (size_t i = 0; i < NET_MAX_QUEUE_DEPTH; i++) {
        res = net_queue_pop(&q, out_buf, sizeof(out_buf), &out_len);
        assert(res == EOK);
        assert(out_len == 8);
        assert(out_buf[0] == (uint8_t)i);
    }

    assert(net_queue_count(&q) == 0);
    printf("  [PASS] Bounded FIFO packet queue verified.\n");
}

/* ========================================================================= */
/* Test 4: Network Device Initialization and Registry Integration            */
/* ========================================================================= */
static void test_network_device_integration(void) {
    printf("  [TEST] Network device initialization and devmgr registration...\n");

    assert(device_subsystem_init() == EOK);

    net_device_t net0;
    net_mac_addr_t mac = {.addr = {0x00, 0x1A, 0x2B, 0x3C, 0x4D, 0x5E}};

    int res = net_device_init(&net0, "net0", &mac, 1500, 1000,
                              NET_FLAG_UP | NET_FLAG_BROADCAST, NULL);
    assert(res == EOK);
    assert(strcmp(net0.base.name, "net0") == 0);
    assert(net0.base.dev_class == DEV_CLASS_NET);
    assert(net0.base.status == DEV_STATUS_ONLINE);
    assert(net0.mtu == 1500);
    assert(net0.link_speed_mbps == 1000);
    assert(net0.net_flags & NET_FLAG_UP);
    assert(net_queue_count(&net0.rx_queue) == 0);
    assert(net_queue_count(&net0.tx_queue) == 0);

    /* Register network device into device manager */
    res = device_register(&net0.base);
    assert(res == EOK);
    assert(net0.base.dev_id != DEVICE_ID_INVALID);

    /* Lookup by name */
    device_t* found = device_lookup_by_name("net0");
    assert(found != NULL);
    assert(found->dev_id == net0.base.dev_id);
    assert(found->dev_class == DEV_CLASS_NET);

    /* Lookup by ID */
    device_t* found_id = device_lookup_by_id(net0.base.dev_id);
    assert(found_id == found);

    /* Unregister device */
    res = device_unregister(&net0.base);
    assert(res == EOK);

    found = device_lookup_by_name("net0");
    assert(found == NULL);

    printf("  [PASS] Network device integration verified.\n");
}

int main(void) {
    printf("=== Zefite OS Unit Test Suite: Network Device Interface Contract (Phase N01) ===\n");
    test_mac_address_formatting();
    test_packet_buffer_lifecycle();
    test_bounded_queue_fifo();
    test_network_device_integration();
    printf("All Network Device Interface Contract tests passed successfully.\n");
    return 0;
}
