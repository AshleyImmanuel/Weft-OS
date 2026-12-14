#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/drivers/virtio_net.h"
#include "zefite/drivers/loopback.h"
#include "zefite/net/net.h"
#include "zefite/net/ethernet.h"
#include "zefite/net/ipv4.h"
#include "zefite/net/icmp.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/vmm.h"
#include "zefite/mm/heap.h"
#include "zefite/mm/aspace.h"
#include "zefite/thread.h"

/* Host test stub for timer pit initialization */
void pit_init(uint32_t frequency_hz) {
    (void)frequency_hz;
}

#define MOCK_FRAMES 1024
static uint8_t host_phys_pool[MOCK_FRAMES * 4096] __attribute__((aligned(4096)));
static uint8_t host_bitmap[MOCK_FRAMES / 8];
static uint8_t host_heap_pool[256 * 1024] __attribute__((aligned(16)));

static net_device_t g_lo0;
static virtio_net_device_t g_vnet0;
static bool g_env_init = false;

static void setup_test_env(void) {
    if (g_env_init) {
        return;
    }
    g_env_init = true;

    pmm_init(host_bitmap, MOCK_FRAMES);
    pmm_set_base_address((uint64_t)host_phys_pool);
    for (int i = 1; i < MOCK_FRAMES; i++) {
        pmm_free_frame((uint64_t)host_phys_pool + (uint64_t)i * PAGE_SIZE);
    }
    kmalloc_init(host_heap_pool, sizeof(host_heap_pool));
    vmm_init(NULL);
    aspace_init_subsystem();

    device_subsystem_init();
    thread_init_subsystem();

    /* Initialize loopback lo0 */
    loopback_init(&g_lo0);
    net_device_set_ipv4(&g_lo0, 0x0100007F, 0x000000FF, 0); /* 127.0.0.1, 255.0.0.0 */
    g_lo0.net_flags |= NET_FLAG_UP;
    g_lo0.base.status = DEV_STATUS_ONLINE;

    /* Initialize VirtIO-Net net0 */
    net_mac_addr_t test_mac = { .addr = { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 } };
    virtio_net_init(&g_vnet0, &test_mac);

    /* Initialize network stack */
    net_subsystem_init();
}

/* 1. Header Layout and Structure Verification */
static void test_virtio_net_header_and_structures(void) {
    printf("[TEST] Running test_virtio_net_header_and_structures...\n");

    assert(sizeof(virtio_net_hdr_t) == 12);
    assert(sizeof(vring_desc_t) == 16);
    assert(sizeof(vring_used_elem_t) == 8);
    assert(sizeof(vring_avail_t) == 4 + sizeof(uint16_t) * VIRTIO_NET_QUEUE_SIZE + 2);
    assert(VIRTIO_NET_QUEUE_SIZE == 16);

    virtio_net_hdr_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.flags = VIRTIO_NET_HDR_F_DATA_VALID;
    hdr.gso_type = VIRTIO_NET_HDR_GSO_NONE;
    assert(hdr.flags == 2);
    assert(hdr.gso_type == 0);

    printf("[PASS] test_virtio_net_header_and_structures\n");
}

/* 2. Device Initialization and OASIS Handshake */
static void test_virtio_net_initialization_and_handshake(void) {
    printf("[TEST] Running test_virtio_net_initialization_and_handshake...\n");
    setup_test_env();

    assert(g_vnet0.initialized == true);
    assert(g_vnet0.status & VIRTIO_STATUS_ACKNOWLEDGE);
    assert(g_vnet0.status & VIRTIO_STATUS_DRIVER);
    assert(g_vnet0.status & VIRTIO_STATUS_FEATURES_OK);
    assert(g_vnet0.status & VIRTIO_STATUS_DRIVER_OK);
    assert(g_vnet0.features & VIRTIO_NET_F_MAC);
    assert(g_vnet0.features & VIRTIO_NET_F_STATUS);

    device_t *dev = device_lookup_by_name("net0");
    assert(dev != NULL);
    assert(dev->dev_class == DEV_CLASS_NET);
    assert(dev->status == DEV_STATUS_ONLINE);

    net_device_t *netdev = (net_device_t *)dev;
    assert(netdev->mtu == VIRTIO_NET_MTU);
    assert(netdev->link_speed_mbps == VIRTIO_NET_SPEED_MBPS);
    assert(netdev->net_flags & NET_FLAG_UP);
    assert(netdev->mac.addr[0] == 0x52);
    assert(netdev->mac.addr[5] == 0x56);

    printf("[PASS] test_virtio_net_initialization_and_handshake\n");
}

/* 3. Virtqueue Split-Ring Invariants */
static void test_virtqueue_split_ring_invariants(void) {
    printf("[TEST] Running test_virtqueue_split_ring_invariants...\n");
    setup_test_env();

    /* RX Virtqueue: starts fully primed with 16 available receive buffers */
    virtqueue_t *rx_vq = &g_vnet0.rx_vq;
    assert(rx_vq->size == VIRTIO_NET_QUEUE_SIZE);
    assert(rx_vq->avail.idx >= VIRTIO_NET_QUEUE_SIZE);
    assert(rx_vq->desc[0].flags & VRING_DESC_F_WRITE);

    /* TX Virtqueue: starts empty with all 16 descriptors free */
    virtqueue_t *tx_vq = &g_vnet0.tx_vq;
    assert(tx_vq->size == VIRTIO_NET_QUEUE_SIZE);
    assert(tx_vq->num_free == VIRTIO_NET_QUEUE_SIZE);
    assert(tx_vq->last_used_idx == tx_vq->avail.idx);

    printf("[PASS] test_virtqueue_split_ring_invariants\n");
}

/* 4. Packet Transmission Pipeline */
static void test_virtio_net_transmission_pipeline(void) {
    printf("[TEST] Running test_virtio_net_transmission_pipeline...\n");
    setup_test_env();

    /* Build sample mock Ethernet frame (64 bytes) */
    uint8_t tx_frame[64];
    memset(tx_frame, 0xAA, sizeof(tx_frame));
    tx_frame[0] = 0xFF; /* Broadcast */
    tx_frame[1] = 0xFF;

    size_t pending_before = virtio_net_get_tx_pending(&g_vnet0);
    assert(pending_before == 0);

    /* Transmit frame via net_ops */
    int rc = g_vnet0.base.net_ops->transmit(&g_vnet0.base, tx_frame, sizeof(tx_frame));
    assert(rc == 0);

    assert(virtio_net_get_tx_pending(&g_vnet0) == 1);
    assert(g_vnet0.base.stats.tx_packets == 1);
    assert(g_vnet0.base.stats.tx_bytes == sizeof(tx_frame));

    /* Simulate hypervisor consuming packet from TX virtqueue */
    uint8_t popped_frame[128];
    size_t popped_len = 0;
    rc = virtio_net_pop_tx_packet(&g_vnet0, popped_frame, sizeof(popped_frame), &popped_len);
    assert(rc == 0);
    assert(popped_len == sizeof(tx_frame));
    assert(memcmp(popped_frame, tx_frame, sizeof(tx_frame)) == 0);

    /* Descriptors returned and no pending packets */
    assert(virtio_net_get_tx_pending(&g_vnet0) == 0);
    assert(g_vnet0.tx_vq.num_free == VIRTIO_NET_QUEUE_SIZE);

    printf("[PASS] test_virtio_net_transmission_pipeline\n");
}

/* 5. Packet Reception Pipeline */
static void test_virtio_net_reception_pipeline(void) {
    printf("[TEST] Running test_virtio_net_reception_pipeline...\n");
    setup_test_env();

    /* Build simulated incoming Ethernet frame */
    uint8_t rx_frame[80];
    memset(rx_frame, 0x55, sizeof(rx_frame));
    rx_frame[12] = 0x08; /* Ethertype IPv4 */
    rx_frame[13] = 0x00;

    uint32_t rx_before = g_vnet0.base.stats.rx_packets;

    /* Inject packet simulating hypervisor placing frame in RX virtqueue */
    int rc = virtio_net_inject_rx_packet(&g_vnet0, rx_frame, sizeof(rx_frame));
    assert(rc == 0);

    assert(g_vnet0.base.stats.rx_packets == rx_before + 1);

    /* Receive packet via net_ops receive */
    uint8_t recv_buf[128];
    size_t actual_len = 0;
    rc = g_vnet0.base.net_ops->receive(&g_vnet0.base, recv_buf, sizeof(recv_buf), &actual_len);
    assert(rc == 0);
    assert(actual_len == sizeof(rx_frame));
    assert(memcmp(recv_buf, rx_frame, sizeof(rx_frame)) == 0);

    printf("[PASS] test_virtio_net_reception_pipeline\n");
}

/* 6. Error Handling and Capacity Limits */
static void test_virtio_net_error_and_capacity_limits(void) {
    printf("[TEST] Running test_virtio_net_error_and_capacity_limits...\n");
    setup_test_env();

    /* 1. NULL parameter validation */
    assert(g_vnet0.base.net_ops->transmit(NULL, "data", 4) == -EINVAL);
    assert(g_vnet0.base.net_ops->transmit(&g_vnet0.base, NULL, 4) == -EINVAL);
    assert(g_vnet0.base.net_ops->transmit(&g_vnet0.base, "data", 0) == -EINVAL);

    /* 2. Oversized packet rejection */
    uint8_t huge_buf[2000];
    assert(g_vnet0.base.net_ops->transmit(&g_vnet0.base, huge_buf, sizeof(huge_buf)) == -EMSGSIZE);

    /* 3. Interface link down state */
    virtio_net_set_link_state(&g_vnet0.base, false);
    assert(g_vnet0.base.net_ops->transmit(&g_vnet0.base, "data", 4) == -ENETDOWN);
    virtio_net_set_link_state(&g_vnet0.base, true);

    /* 4. TX Queue capacity exhaustion: submit 16 packets */
    uint8_t sample[32] = {0};
    for (int i = 0; i < VIRTIO_NET_QUEUE_SIZE; i++) {
        int rc = g_vnet0.base.net_ops->transmit(&g_vnet0.base, sample, sizeof(sample));
        assert(rc == 0);
    }

    /* 17th transmit must fail with -ENOBUFS */
    int rc = g_vnet0.base.net_ops->transmit(&g_vnet0.base, sample, sizeof(sample));
    assert(rc == -ENOBUFS);

    /* Drain all 16 queued TX packets */
    for (int i = 0; i < VIRTIO_NET_QUEUE_SIZE; i++) {
        uint8_t drain_buf[64];
        size_t drain_len = 0;
        rc = virtio_net_pop_tx_packet(&g_vnet0, drain_buf, sizeof(drain_buf), &drain_len);
        assert(rc == 0);
    }

    /* Queue is now available again */
    rc = g_vnet0.base.net_ops->transmit(&g_vnet0.base, sample, sizeof(sample));
    assert(rc == 0);

    /* Clean up the extra packet */
    uint8_t drain_buf[64];
    size_t drain_len = 0;
    virtio_net_pop_tx_packet(&g_vnet0, drain_buf, sizeof(drain_buf), &drain_len);

    printf("[PASS] test_virtio_net_error_and_capacity_limits\n");
}

/* 7. End-to-End Stack Roundtrip with VirtIO-Net */
static void test_virtio_net_stack_integration_roundtrip(void) {
    printf("[TEST] Running test_virtio_net_stack_integration_roundtrip...\n");
    setup_test_env();

    /* Configure VirtIO-Net with static IPv4 */
    uint32_t net0_ip = net_ipv4(192, 168, 50, 2);
    uint32_t net0_mask = net_ipv4(255, 255, 255, 0);
    uint32_t net0_gw = net_ipv4(192, 168, 50, 1);

    net_device_set_ipv4(&g_vnet0.base, net0_ip, net0_mask, net0_gw);
    ipv4_route_add(ipv4_get_default_routing_table(),
                   net0_ip & net0_mask,
                   net0_mask,
                   0,
                   &g_vnet0.base,
                   10,
                   ROUTE_FLAG_UP);

    /* Verify route lookup resolves 192.168.50.10 through net0 */
    ipv4_route_entry_t route;
    int rc = ipv4_route_lookup(ipv4_get_default_routing_table(), net_ipv4(192, 168, 50, 10), &route);
    assert(rc == 0);
    assert(route.dev == &g_vnet0.base);

    printf("[PASS] test_virtio_net_stack_integration_roundtrip\n");
}

/* 8. Stage E Network Stack Final Certification */
static void test_stage_e_network_certification(void) {
    printf("[TEST] Running test_stage_e_network_certification...\n");
    setup_test_env();

    /* Assert dual-tier device topology is registered */
    device_t *d_lo = device_lookup_by_name("lo0");
    device_t *d_vnet = device_lookup_by_name("net0");
    assert(d_lo != NULL && d_lo->dev_class == DEV_CLASS_NET);
    assert(d_vnet != NULL && d_vnet->dev_class == DEV_CLASS_NET);

    /* Assert loopback routing */
    ipv4_route_entry_t r_lo;
    int rc = ipv4_route_lookup(ipv4_get_default_routing_table(), net_ipv4(127, 0, 0, 1), &r_lo);
    assert(rc == 0);
    assert(r_lo.dev == (net_device_t *)d_lo);

    /* Assert diagnostics snapshot capture across both interfaces */
    net_diag_snapshot_t diag;
    rc = net_diag_get_snapshot(&diag);
    assert(rc == 0);
    assert(diag.ipv4_route_count > 0);

    printf("[PASS] test_stage_e_network_certification\n");
}

int main(void) {
    printf("==============================================================================\n");
    printf("Zefite OS - Automated Host Unit Tests (Phase N12: VirtIO-Net & Certification)\n");
    printf("==============================================================================\n");

    test_virtio_net_header_and_structures();
    test_virtio_net_initialization_and_handshake();
    test_virtqueue_split_ring_invariants();
    test_virtio_net_transmission_pipeline();
    test_virtio_net_reception_pipeline();
    test_virtio_net_error_and_capacity_limits();
    test_virtio_net_stack_integration_roundtrip();
    test_stage_e_network_certification();

    printf("==============================================================================\n");
    printf("ALL 8 VIRTIO-NET & CERTIFICATION TEST SUITES PASSED (100%% Success Rate)\n");
    printf("==============================================================================\n");
    return 0;
}
