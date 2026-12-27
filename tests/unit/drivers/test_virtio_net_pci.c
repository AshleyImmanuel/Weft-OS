#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif defined(__unix__) || defined(__APPLE__)
#include <sys/mman.h>
#endif

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/mm/heap.h"
#include "zefite/drivers/device.h"
#include "zefite/drivers/virtio_net_pci.h"

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while (0)

void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }

static uint8_t g_heap_pool[1024 * 1024];

static void *alloc_host_heap_pool(size_t size) {
#if defined(_WIN32)
    void *p = VirtualAlloc(NULL, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (p != NULL && (((uint64_t)(uintptr_t)p) >> 12) <= 0xFFFFFFFFULL) {
        return p;
    }
#elif defined(__unix__) || defined(__APPLE__)
#if defined(MAP_32BIT)
    void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
#else
    void *p = mmap((void *)(uintptr_t)0x20000000ULL, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
#endif
    if (p != MAP_FAILED && (((uint64_t)(uintptr_t)p) >> 12) <= 0xFFFFFFFFULL) {
        return p;
    }
#endif
    return g_heap_pool;
}

typedef struct mock_vnp_queue {
    uint32_t queue_pfn;
    uint16_t queue_size;
    uint16_t last_avail_idx;
    uint16_t used_idx;
    uint32_t notify_count;
} mock_vnp_queue_t;

typedef struct mock_virtio_net_pci {
    uint32_t host_features;
    uint32_t guest_features;
    uint16_t queue_sel;
    uint8_t  status;
    uint8_t  mac[NET_MAC_ADDR_LEN];
    uint16_t link_status;
    mock_vnp_queue_t queues[2];
    bool     auto_complete_tx;
    uint32_t tx_count;
    uint8_t  last_tx_frame[NET_PKT_BUFFER_SIZE];
    size_t   last_tx_len;
    virtio_net_pci_hdr_t last_tx_hdr;
} mock_virtio_net_pci_t;

static void mock_get_vring_ptrs(const mock_vnp_queue_t *mq,
                                const virtio_net_pci_vring_desc_t **desc_out,
                                const uint16_t **avail_idx_out,
                                const uint16_t **avail_ring_out,
                                uint16_t **used_idx_out,
                                virtio_net_pci_vring_used_elem_t **used_ring_out) {
    uint8_t *base = (uint8_t *)(uintptr_t)((uint64_t)mq->queue_pfn << 12);
    size_t desc_bytes  = (size_t)mq->queue_size * sizeof(virtio_net_pci_vring_desc_t);
    size_t avail_bytes = 6U + (2U * (size_t)mq->queue_size);
    size_t used_offset = (desc_bytes + avail_bytes + (VIRTIO_NET_PCI_VRING_ALIGN - 1U)) &
                         ~(size_t)(VIRTIO_NET_PCI_VRING_ALIGN - 1U);

    *desc_out       = (const virtio_net_pci_vring_desc_t *)base;
    *avail_idx_out  = (const uint16_t *)(base + desc_bytes + 2U);
    *avail_ring_out = (const uint16_t *)(base + desc_bytes + 4U);
    *used_idx_out   = (uint16_t *)(base + used_offset + 2U);
    *used_ring_out  = (virtio_net_pci_vring_used_elem_t *)(base + used_offset + 4U);
}

static void mock_process_tx(mock_virtio_net_pci_t *m) {
    mock_vnp_queue_t *tx = &m->queues[VIRTIO_NET_PCI_QUEUE_TX];
    if (tx->queue_pfn == 0U || tx->queue_size == 0U || !m->auto_complete_tx) {
        return;
    }

    const virtio_net_pci_vring_desc_t *desc = NULL;
    const uint16_t *avail_idx_ptr = NULL;
    const uint16_t *avail_ring = NULL;
    uint16_t *used_idx_ptr = NULL;
    virtio_net_pci_vring_used_elem_t *used_ring = NULL;
    mock_get_vring_ptrs(tx, &desc, &avail_idx_ptr, &avail_ring, &used_idx_ptr, &used_ring);

    while (tx->last_avail_idx != *avail_idx_ptr) {
        uint16_t head = avail_ring[tx->last_avail_idx % tx->queue_size];
        tx->last_avail_idx++;
        m->tx_count++;

        TEST_ASSERT((desc[head].flags & VIRTIO_NET_PCI_DESC_F_WRITE) == 0U);
        TEST_ASSERT(desc[head].len > sizeof(virtio_net_pci_hdr_t));

        const uint8_t *buf = (const uint8_t *)(uintptr_t)desc[head].addr;
        memcpy(&m->last_tx_hdr, buf, sizeof(virtio_net_pci_hdr_t));
        m->last_tx_len = desc[head].len - sizeof(virtio_net_pci_hdr_t);
        TEST_ASSERT(m->last_tx_len <= sizeof(m->last_tx_frame));
        memcpy(m->last_tx_frame, buf + sizeof(virtio_net_pci_hdr_t), m->last_tx_len);

        uint16_t used_slot = (uint16_t)(tx->used_idx % tx->queue_size);
        used_ring[used_slot].id  = head;
        used_ring[used_slot].len = 0U;
        tx->used_idx++;
        *used_idx_ptr = tx->used_idx;
    }
}

static void mock_deliver_rx(mock_virtio_net_pci_t *m, const void *frame, size_t len) {
    mock_vnp_queue_t *rx = &m->queues[VIRTIO_NET_PCI_QUEUE_RX];
    const virtio_net_pci_vring_desc_t *desc = NULL;
    const uint16_t *avail_idx_ptr = NULL;
    const uint16_t *avail_ring = NULL;
    uint16_t *used_idx_ptr = NULL;
    virtio_net_pci_vring_used_elem_t *used_ring = NULL;
    mock_get_vring_ptrs(rx, &desc, &avail_idx_ptr, &avail_ring, &used_idx_ptr, &used_ring);

    TEST_ASSERT(rx->last_avail_idx != *avail_idx_ptr);
    uint16_t head = avail_ring[rx->last_avail_idx % rx->queue_size];
    rx->last_avail_idx++;

    TEST_ASSERT((desc[head].flags & VIRTIO_NET_PCI_DESC_F_WRITE) != 0U);
    TEST_ASSERT(desc[head].len >= sizeof(virtio_net_pci_hdr_t) + len);

    uint8_t *buf = (uint8_t *)(uintptr_t)desc[head].addr;
    memset(buf, 0, sizeof(virtio_net_pci_hdr_t));
    memcpy(buf + sizeof(virtio_net_pci_hdr_t), frame, len);

    uint16_t used_slot = (uint16_t)(rx->used_idx % rx->queue_size);
    used_ring[used_slot].id  = head;
    used_ring[used_slot].len = (uint32_t)(sizeof(virtio_net_pci_hdr_t) + len);
    rx->used_idx++;
    *used_idx_ptr = rx->used_idx;
}

static uint8_t mock_read8(void *ctx, uint16_t offset) {
    const mock_virtio_net_pci_t *m = (const mock_virtio_net_pci_t *)ctx;
    if (offset == VIRTIO_NET_PCI_REG_STATUS) {
        return m->status;
    }
    if (offset >= VIRTIO_NET_PCI_REG_MAC0 &&
        offset < VIRTIO_NET_PCI_REG_MAC0 + NET_MAC_ADDR_LEN) {
        return m->mac[offset - VIRTIO_NET_PCI_REG_MAC0];
    }
    return 0U;
}

static uint16_t mock_read16(void *ctx, uint16_t offset) {
    const mock_virtio_net_pci_t *m = (const mock_virtio_net_pci_t *)ctx;
    if (offset == VIRTIO_NET_PCI_REG_QUEUE_NUM) {
        return (m->queue_sel < 2U) ? m->queues[m->queue_sel].queue_size : 0U;
    }
    if (offset == VIRTIO_NET_PCI_REG_QUEUE_SEL) {
        return m->queue_sel;
    }
    if (offset == VIRTIO_NET_PCI_REG_LINK_STATUS) {
        return m->link_status;
    }
    return 0U;
}

static uint32_t mock_read32(void *ctx, uint16_t offset) {
    const mock_virtio_net_pci_t *m = (const mock_virtio_net_pci_t *)ctx;
    if (offset == VIRTIO_NET_PCI_REG_HOST_FEATURES) {
        return m->host_features;
    }
    if (offset == VIRTIO_NET_PCI_REG_GUEST_FEATURES) {
        return m->guest_features;
    }
    if (offset == VIRTIO_NET_PCI_REG_QUEUE_PFN) {
        return (m->queue_sel < 2U) ? m->queues[m->queue_sel].queue_pfn : 0U;
    }
    return 0U;
}

static void mock_write8(void *ctx, uint16_t offset, uint8_t val) {
    mock_virtio_net_pci_t *m = (mock_virtio_net_pci_t *)ctx;
    if (offset == VIRTIO_NET_PCI_REG_STATUS) {
        m->status = val;
    }
}

static void mock_write16(void *ctx, uint16_t offset, uint16_t val) {
    mock_virtio_net_pci_t *m = (mock_virtio_net_pci_t *)ctx;
    if (offset == VIRTIO_NET_PCI_REG_QUEUE_SEL) {
        m->queue_sel = val;
    } else if (offset == VIRTIO_NET_PCI_REG_QUEUE_NOTIFY) {
        if (val < 2U) {
            m->queues[val].notify_count++;
            if (val == VIRTIO_NET_PCI_QUEUE_TX) {
                mock_process_tx(m);
            }
        }
    }
}

static void mock_write32(void *ctx, uint16_t offset, uint32_t val) {
    mock_virtio_net_pci_t *m = (mock_virtio_net_pci_t *)ctx;
    if (offset == VIRTIO_NET_PCI_REG_GUEST_FEATURES) {
        m->guest_features = val;
    } else if (offset == VIRTIO_NET_PCI_REG_QUEUE_PFN) {
        if (m->queue_sel < 2U) {
            m->queues[m->queue_sel].queue_pfn = val;
        }
    }
}

static void reset_env(mock_virtio_net_pci_t *m, virtio_net_pci_io_ops_t *ops) {
    static void *arena = NULL;
    static const size_t arena_size = 1024U * 1024U;
    if (!arena) {
        arena = alloc_host_heap_pool(arena_size);
    }
    kmalloc_init(arena, arena_size);
    device_subsystem_init();
    virtio_net_pci_reset();

    memset(m, 0, sizeof(*m));
    m->host_features = VIRTIO_NET_PCI_F_MAC | VIRTIO_NET_PCI_F_STATUS | (1U << 15) | (1U << 0);
    m->mac[0] = 0x52U;
    m->mac[1] = 0x54U;
    m->mac[2] = 0x00U;
    m->mac[3] = 0xABU;
    m->mac[4] = 0xCDU;
    m->mac[5] = 0xEFU;
    m->link_status = VIRTIO_NET_PCI_S_LINK_UP;
    m->queues[0].queue_size = 64U;
    m->queues[1].queue_size = 64U;
    m->auto_complete_tx = true;

    ops->read8   = mock_read8;
    ops->read16  = mock_read16;
    ops->read32  = mock_read32;
    ops->write8  = mock_write8;
    ops->write16 = mock_write16;
    ops->write32 = mock_write32;
    ops->ctx     = m;
}

static void test_invalid_and_probe_errors(void) {
    mock_virtio_net_pci_t m;
    virtio_net_pci_io_ops_t ops;
    reset_env(&m, &ops);

    TEST_ASSERT(sizeof(virtio_net_pci_hdr_t) == 10U);
    TEST_ASSERT(virtio_net_pci_init_with_ops(0U, &ops) == -EINVAL);
    TEST_ASSERT(virtio_net_pci_init_with_ops(0xC000U, NULL) == -EINVAL);

    virtio_net_pci_io_ops_t bad_ops = ops;
    bad_ops.write16 = NULL;
    TEST_ASSERT(virtio_net_pci_init_with_ops(0xC000U, &bad_ops) == -EINVAL);

    /* Non-power-of-two RX queue size */
    m.queues[0].queue_size = 12U;
    TEST_ASSERT(virtio_net_pci_init_with_ops(0xC000U, &ops) == -ENOTSUP);
    TEST_ASSERT((m.status & VIRTIO_NET_PCI_STATUS_FAILED) != 0U);

    /* Bad TX queue size (< 4) */
    reset_env(&m, &ops);
    m.queues[1].queue_size = 2U;
    TEST_ASSERT(virtio_net_pci_init_with_ops(0xC000U, &ops) == -ENOTSUP);
    TEST_ASSERT((m.status & VIRTIO_NET_PCI_STATUS_FAILED) != 0U);
}

static void test_probe_handshake_mac_and_link_state(void) {
    mock_virtio_net_pci_t m;
    virtio_net_pci_io_ops_t ops;
    reset_env(&m, &ops);

    TEST_ASSERT(virtio_net_pci_init_with_ops(0xC000U, &ops) == EOK);
    TEST_ASSERT(virtio_net_pci_get_nic_count() == 1U);
    TEST_ASSERT(m.status == (VIRTIO_NET_PCI_STATUS_ACK |
                             VIRTIO_NET_PCI_STATUS_DRIVER |
                             VIRTIO_NET_PCI_STATUS_DRIVER_OK));
    TEST_ASSERT(m.guest_features == (VIRTIO_NET_PCI_F_MAC | VIRTIO_NET_PCI_F_STATUS));
    TEST_ASSERT(m.queues[0].queue_pfn != 0U);
    TEST_ASSERT(m.queues[1].queue_pfn != 0U);
    TEST_ASSERT(m.queues[0].notify_count == 1U);

    virtio_net_pci_nic_t *nic = virtio_net_pci_get_nic(0U);
    TEST_ASSERT(nic != NULL);
    TEST_ASSERT(memcmp(nic->base.mac.addr, m.mac, NET_MAC_ADDR_LEN) == 0);
    TEST_ASSERT((nic->base.net_flags & NET_FLAG_UP) != 0U);

    device_t *dev = device_lookup_by_name("net0");
    TEST_ASSERT(dev == &nic->base.base);
    TEST_ASSERT(dev->dev_class == DEV_CLASS_NET);
    TEST_ASSERT(dev->status == DEV_STATUS_ONLINE);

    /* Link-down initial state */
    reset_env(&m, &ops);
    m.link_status = 0U;
    TEST_ASSERT(virtio_net_pci_init_with_ops(0xC000U, &ops) == EOK);
    nic = virtio_net_pci_get_nic(0U);
    TEST_ASSERT(nic != NULL);
    TEST_ASSERT((nic->base.net_flags & NET_FLAG_UP) == 0U);
    TEST_ASSERT(nic->base.base.status == DEV_STATUS_OFFLINE);
    uint8_t frame[60] = { 0xFF };
    TEST_ASSERT(nic->base.net_ops->transmit(&nic->base, frame, sizeof(frame)) == -ENETDOWN);
}

static void test_tx_rx_wraparound_and_errors(void) {
    mock_virtio_net_pci_t m;
    virtio_net_pci_io_ops_t ops;
    reset_env(&m, &ops);
    TEST_ASSERT(virtio_net_pci_init_with_ops(0xC000U, &ops) == EOK);

    virtio_net_pci_nic_t *nic = virtio_net_pci_get_nic(0U);
    const net_device_ops_t *nops = virtio_net_pci_get_ops();
    TEST_ASSERT(nic != NULL && nops != NULL);

    /* Boundary checks on transmit/receive */
    uint8_t tx_frame[64];
    for (size_t i = 0; i < sizeof(tx_frame); i++) {
        tx_frame[i] = (uint8_t)(i ^ 0x5AU);
    }
    TEST_ASSERT(nops->transmit(NULL, tx_frame, sizeof(tx_frame)) == -EINVAL);
    TEST_ASSERT(nops->transmit(&nic->base, NULL, sizeof(tx_frame)) == -EINVAL);
    TEST_ASSERT(nops->transmit(&nic->base, tx_frame, 0U) == -EINVAL);
    TEST_ASSERT(nops->transmit(&nic->base, tx_frame, NET_PKT_BUFFER_SIZE + 1U) == -EMSGSIZE);

    /* Send 32 frames (> 16 TX slots) to prove descriptor reclamation */
    for (uint32_t i = 0; i < 32U; i++) {
        tx_frame[0] = (uint8_t)i;
        TEST_ASSERT(nops->transmit(&nic->base, tx_frame, sizeof(tx_frame)) == EOK);
        TEST_ASSERT(m.tx_count == i + 1U);
        TEST_ASSERT(m.last_tx_len == sizeof(tx_frame));
        TEST_ASSERT(memcmp(m.last_tx_frame, tx_frame, sizeof(tx_frame)) == 0);
        TEST_ASSERT(m.last_tx_hdr.flags == 0U);
        TEST_ASSERT(m.last_tx_hdr.gso_type == 0U);
    }

    net_stats_t stats;
    TEST_ASSERT(nops->get_stats(&nic->base, &stats) == EOK);
    TEST_ASSERT(stats.tx_packets == 32ULL);
    TEST_ASSERT(stats.tx_bytes == 32ULL * sizeof(tx_frame));

    /* Deliver 24 RX frames (> 16 RX slots) to prove RX ring recycling */
    uint8_t rx_buf[NET_PKT_BUFFER_SIZE];
    size_t rx_len = 0U;
    for (uint32_t i = 0; i < 24U; i++) {
        uint8_t pkt[72];
        for (size_t j = 0; j < sizeof(pkt); j++) {
            pkt[j] = (uint8_t)(i + j);
        }
        mock_deliver_rx(&m, pkt, sizeof(pkt));
        TEST_ASSERT(nops->receive(&nic->base, rx_buf, sizeof(rx_buf), &rx_len) == EOK);
        TEST_ASSERT(rx_len == sizeof(pkt));
        TEST_ASSERT(memcmp(rx_buf, pkt, sizeof(pkt)) == 0);
    }
    TEST_ASSERT(nops->receive(&nic->base, rx_buf, sizeof(rx_buf), &rx_len) == -ENODATA);
    TEST_ASSERT(nops->get_stats(&nic->base, &stats) == EOK);
    TEST_ASSERT(stats.rx_packets == 24ULL);
    TEST_ASSERT(stats.rx_bytes == 24ULL * 72ULL);

    /* Malformed RX completion: len <= header size */
    mock_vnp_queue_t *rxq = &m.queues[VIRTIO_NET_PCI_QUEUE_RX];
    const virtio_net_pci_vring_desc_t *desc = NULL;
    const uint16_t *avail_idx_ptr = NULL;
    const uint16_t *avail_ring = NULL;
    uint16_t *used_idx_ptr = NULL;
    virtio_net_pci_vring_used_elem_t *used_ring = NULL;
    mock_get_vring_ptrs(rxq, &desc, &avail_idx_ptr, &avail_ring, &used_idx_ptr, &used_ring);
    uint16_t bad_head = avail_ring[rxq->last_avail_idx % rxq->queue_size];
    rxq->last_avail_idx++;
    used_ring[rxq->used_idx % rxq->queue_size].id  = bad_head;
    used_ring[rxq->used_idx % rxq->queue_size].len = 4U;
    rxq->used_idx++;
    *used_idx_ptr = rxq->used_idx;

    TEST_ASSERT(nops->receive(&nic->base, rx_buf, sizeof(rx_buf), &rx_len) == -ENODATA);
    TEST_ASSERT(nops->get_stats(&nic->base, &stats) == EOK);
    TEST_ASSERT(stats.rx_errors == 1ULL);

    /* Link state toggle */
    TEST_ASSERT(nops->set_link_state(&nic->base, false) == EOK);
    TEST_ASSERT(nops->receive(&nic->base, rx_buf, sizeof(rx_buf), &rx_len) == -ENETDOWN);
    TEST_ASSERT(nops->set_link_state(&nic->base, true) == EOK);

    /* TX queue exhaustion when backend stops completing */
    m.auto_complete_tx = false;
    for (uint32_t i = 0; i < VIRTIO_NET_PCI_MAX_SLOTS; i++) {
        TEST_ASSERT(nops->transmit(&nic->base, tx_frame, sizeof(tx_frame)) == EOK);
    }
    TEST_ASSERT(nops->transmit(&nic->base, tx_frame, sizeof(tx_frame)) == -ENOBUFS);
    TEST_ASSERT(nops->get_stats(&nic->base, &stats) == EOK);
    TEST_ASSERT(stats.tx_dropped == 1ULL);
}

typedef struct mock_modern_net_q {
    uint16_t queue_size;
    uint16_t queue_enable;
    uint16_t notify_off;
    uint64_t desc_addr;
    uint64_t avail_addr;
    uint64_t used_addr;
    uint16_t last_avail_idx;
    uint16_t used_idx;
} mock_modern_net_q_t;

typedef struct mock_modern_net {
    uint32_t dev_feat_sel;
    uint32_t dev_feat[2];
    uint32_t drv_feat_sel;
    uint32_t drv_feat[2];
    uint16_t queue_sel;
    uint8_t  status;
    uint8_t  mac[NET_MAC_ADDR_LEN];
    uint16_t link_status;
    mock_modern_net_q_t q[2];
    uint32_t tx_count;
    uint32_t last_tx_desc_len;
    uint8_t  last_tx_hdr[VIRTIO_NET_PCI_HDR_LEN_MODERN];
    uint8_t  last_tx_frame[NET_PKT_BUFFER_SIZE];
    size_t   last_tx_len;
} mock_modern_net_t;

static void mn_process_tx(mock_modern_net_t *m) {
    mock_modern_net_q_t *txq = &m->q[VIRTIO_NET_PCI_QUEUE_TX];
    if (!txq->queue_enable || txq->queue_size == 0U) {
        return;
    }
    const virtio_net_pci_vring_desc_t *desc = (const virtio_net_pci_vring_desc_t *)(uintptr_t)txq->desc_addr;
    const uint16_t *avail_idx_ptr = (const uint16_t *)(uintptr_t)(txq->avail_addr + 2ULL);
    const uint16_t *avail_ring    = (const uint16_t *)(uintptr_t)(txq->avail_addr + 4ULL);
    uint16_t *used_idx_ptr        = (uint16_t *)(uintptr_t)(txq->used_addr + 2ULL);
    virtio_net_pci_vring_used_elem_t *used_ring =
        (virtio_net_pci_vring_used_elem_t *)(uintptr_t)(txq->used_addr + 4ULL);

    while (txq->last_avail_idx != *avail_idx_ptr) {
        uint16_t head = avail_ring[txq->last_avail_idx % txq->queue_size];
        txq->last_avail_idx++;
        const uint8_t *buf = (const uint8_t *)(uintptr_t)desc[head].addr;
        uint32_t len = desc[head].len;
        m->last_tx_desc_len = len;
        if (len >= VIRTIO_NET_PCI_HDR_LEN_MODERN) {
            memcpy(m->last_tx_hdr, buf, VIRTIO_NET_PCI_HDR_LEN_MODERN);
            m->last_tx_len = len - VIRTIO_NET_PCI_HDR_LEN_MODERN;
            memcpy(m->last_tx_frame, buf + VIRTIO_NET_PCI_HDR_LEN_MODERN, m->last_tx_len);
        }
        m->tx_count++;
        used_ring[txq->used_idx % txq->queue_size].id  = head;
        used_ring[txq->used_idx % txq->queue_size].len = len;
        txq->used_idx++;
        *used_idx_ptr = txq->used_idx;
    }
}

static void mn_deliver_rx(mock_modern_net_t *m, const uint8_t *frame, size_t len) {
    mock_modern_net_q_t *rxq = &m->q[VIRTIO_NET_PCI_QUEUE_RX];
    const virtio_net_pci_vring_desc_t *desc = (const virtio_net_pci_vring_desc_t *)(uintptr_t)rxq->desc_addr;
    const uint16_t *avail_idx_ptr = (const uint16_t *)(uintptr_t)(rxq->avail_addr + 2ULL);
    const uint16_t *avail_ring    = (const uint16_t *)(uintptr_t)(rxq->avail_addr + 4ULL);
    uint16_t *used_idx_ptr        = (uint16_t *)(uintptr_t)(rxq->used_addr + 2ULL);
    virtio_net_pci_vring_used_elem_t *used_ring =
        (virtio_net_pci_vring_used_elem_t *)(uintptr_t)(rxq->used_addr + 4ULL);

    TEST_ASSERT(rxq->last_avail_idx != *avail_idx_ptr);
    uint16_t head = avail_ring[rxq->last_avail_idx % rxq->queue_size];
    rxq->last_avail_idx++;
    uint8_t *dst = (uint8_t *)(uintptr_t)desc[head].addr;
    memset(dst, 0, VIRTIO_NET_PCI_HDR_LEN_MODERN);
    dst[10] = 1U; /* num_buffers = 1 */
    if (len > 0U) {
        memcpy(dst + VIRTIO_NET_PCI_HDR_LEN_MODERN, frame, len);
    }
    used_ring[rxq->used_idx % rxq->queue_size].id  = head;
    used_ring[rxq->used_idx % rxq->queue_size].len = (uint32_t)(VIRTIO_NET_PCI_HDR_LEN_MODERN + len);
    rxq->used_idx++;
    *used_idx_ptr = rxq->used_idx;
}

static uint8_t mn_c_r8(void *ctx, uint64_t off) {
    mock_modern_net_t *m = (mock_modern_net_t *)ctx;
    return (off == VIRTIO_COMMON_DEV_STATUS) ? m->status : 0U;
}
static uint16_t mn_c_r16(void *ctx, uint64_t off) {
    mock_modern_net_t *m = (mock_modern_net_t *)ctx;
    mock_modern_net_q_t *q = &m->q[(m->queue_sel < 2U) ? m->queue_sel : 0U];
    if (off == VIRTIO_COMMON_QUEUE_SIZE) { return q->queue_size; }
    if (off == VIRTIO_COMMON_QUEUE_ENABLE) { return q->queue_enable; }
    if (off == VIRTIO_COMMON_QUEUE_NOTIFY_OFF) { return q->notify_off; }
    return 0U;
}
static uint32_t mn_c_r32(void *ctx, uint64_t off) {
    mock_modern_net_t *m = (mock_modern_net_t *)ctx;
    return (off == VIRTIO_COMMON_DEV_FEAT && m->dev_feat_sel < 2U) ? m->dev_feat[m->dev_feat_sel] : 0U;
}
static void mn_c_w8(void *ctx, uint64_t off, uint8_t val) {
    mock_modern_net_t *m = (mock_modern_net_t *)ctx;
    if (off == VIRTIO_COMMON_DEV_STATUS) { m->status = val; }
}
static void mn_c_w16(void *ctx, uint64_t off, uint16_t val) {
    mock_modern_net_t *m = (mock_modern_net_t *)ctx;
    mock_modern_net_q_t *q = &m->q[(m->queue_sel < 2U) ? m->queue_sel : 0U];
    if (off == VIRTIO_COMMON_QUEUE_SEL) { m->queue_sel = val; }
    else if (off == VIRTIO_COMMON_QUEUE_SIZE) { q->queue_size = val; }
    else if (off == VIRTIO_COMMON_QUEUE_ENABLE) { q->queue_enable = val; }
}
static void mn_c_w32(void *ctx, uint64_t off, uint32_t val) {
    mock_modern_net_t *m = (mock_modern_net_t *)ctx;
    mock_modern_net_q_t *q = &m->q[(m->queue_sel < 2U) ? m->queue_sel : 0U];
    switch (off) {
    case VIRTIO_COMMON_DEV_FEAT_SEL: m->dev_feat_sel = val; break;
    case VIRTIO_COMMON_DRV_FEAT_SEL: m->drv_feat_sel = val; break;
    case VIRTIO_COMMON_DRV_FEAT:
        if (m->drv_feat_sel < 2U) { m->drv_feat[m->drv_feat_sel] = val; }
        break;
    case VIRTIO_COMMON_QUEUE_DESC_LO:
        q->desc_addr = (q->desc_addr & 0xFFFFFFFF00000000ULL) | val; break;
    case VIRTIO_COMMON_QUEUE_DESC_HI:
        q->desc_addr = (q->desc_addr & 0xFFFFFFFFULL) | ((uint64_t)val << 32); break;
    case VIRTIO_COMMON_QUEUE_DRV_LO:
        q->avail_addr = (q->avail_addr & 0xFFFFFFFF00000000ULL) | val; break;
    case VIRTIO_COMMON_QUEUE_DRV_HI:
        q->avail_addr = (q->avail_addr & 0xFFFFFFFFULL) | ((uint64_t)val << 32); break;
    case VIRTIO_COMMON_QUEUE_DEV_LO:
        q->used_addr = (q->used_addr & 0xFFFFFFFF00000000ULL) | val; break;
    case VIRTIO_COMMON_QUEUE_DEV_HI:
        q->used_addr = (q->used_addr & 0xFFFFFFFFULL) | ((uint64_t)val << 32); break;
    default: break;
    }
}
static void mn_n_w16(void *ctx, uint64_t off, uint16_t val) {
    (void)off;
    if (val == VIRTIO_NET_PCI_QUEUE_TX) {
        mn_process_tx((mock_modern_net_t *)ctx);
    }
}
static uint8_t mn_d_r8(void *ctx, uint64_t off) {
    mock_modern_net_t *m = (mock_modern_net_t *)ctx;
    return (off < NET_MAC_ADDR_LEN) ? m->mac[off] : 0U;
}
static uint16_t mn_d_r16(void *ctx, uint64_t off) {
    mock_modern_net_t *m = (mock_modern_net_t *)ctx;
    return (off == VIRTIO_NET_DEV_CFG_STATUS) ? m->link_status : 0U;
}

static virtio_modern_dev_t make_modern_net_dev(mock_modern_net_t *m) {
    virtio_modern_dev_t d;
    memset(&d, 0, sizeof(d));
    d.caps.common.present = true;
    d.caps.common.length = VIRTIO_COMMON_MIN_LEN;
    d.caps.notify.present = true;
    d.caps.notify.offset = 0x1000U;
    d.caps.notify.length = 0x100U;
    d.caps.notify_off_multiplier = 4U;
    d.caps.isr.present = true;
    d.caps.isr.length = 4U;
    d.caps.device.present = true;
    d.caps.device.length = VIRTIO_NET_DEV_CFG_STATUS_LEN;
    d.has_device_io = true;
    d.common_io = (virtio_modern_io_ops_t){
        .read8 = mn_c_r8, .read16 = mn_c_r16, .read32 = mn_c_r32,
        .write8 = mn_c_w8, .write16 = mn_c_w16, .write32 = mn_c_w32, .ctx = m
    };
    d.notify_io = (virtio_modern_io_ops_t){
        .read8 = mn_c_r8, .read16 = mn_c_r16, .read32 = mn_c_r32,
        .write8 = mn_c_w8, .write16 = mn_n_w16, .write32 = mn_c_w32, .ctx = m
    };
    d.device_io = (virtio_modern_io_ops_t){
        .read8 = mn_d_r8, .read16 = mn_d_r16, .read32 = mn_c_r32,
        .write8 = mn_c_w8, .write16 = mn_c_w16, .write32 = mn_c_w32, .ctx = m
    };
    return d;
}

static void test_modern_12byte_hdr_tx_rx_and_errors(void) {
    mock_modern_net_t m;
    memset(&m, 0, sizeof(m));
    m.dev_feat[0] = VIRTIO_NET_PCI_F_MAC | VIRTIO_NET_PCI_F_STATUS;
    m.dev_feat[1] = VIRTIO_F_VERSION_1_HI;
    m.mac[0] = 0x52U; m.mac[1] = 0x54U; m.mac[2] = 0x00U;
    m.mac[3] = 0xABU; m.mac[4] = 0xCDU; m.mac[5] = 0xEFU;
    m.link_status = VIRTIO_NET_PCI_S_LINK_UP;
    m.q[0].queue_size = 256U; m.q[0].notify_off = 0U;
    m.q[1].queue_size = 256U; m.q[1].notify_off = 1U;

    kmalloc_init(alloc_host_heap_pool(sizeof(g_heap_pool)), sizeof(g_heap_pool));
    device_subsystem_init();
    virtio_modern_dev_t mdev = make_modern_net_dev(&m);
    TEST_ASSERT(virtio_net_pci_modern_init_with_dev(&mdev) == EOK);
    TEST_ASSERT(m.q[0].queue_size == 64U && m.q[1].queue_size == 64U);
    TEST_ASSERT((m.status & VIRTIO_STATUS_DRIVER_OK) != 0U);
    TEST_ASSERT((m.drv_feat[1] & VIRTIO_F_VERSION_1_HI) != 0U);

    virtio_net_pci_nic_t *nic = virtio_net_pci_get_nic(0U);
    const net_device_ops_t *nops = virtio_net_pci_get_ops();
    TEST_ASSERT(nic != NULL && nic->is_modern && nic->hdr_len == VIRTIO_NET_PCI_HDR_LEN_MODERN);
    TEST_ASSERT(memcmp(nic->base.mac.addr, m.mac, NET_MAC_ADDR_LEN) == 0);

    /* TX carries 12-byte modern header with num_buffers == 0. */
    uint8_t frame[60];
    for (size_t i = 0; i < sizeof(frame); i++) { frame[i] = (uint8_t)(i + 0x10U); }
    TEST_ASSERT(nops->transmit(&nic->base, frame, sizeof(frame)) == EOK);
    TEST_ASSERT(m.tx_count == 1U);
    TEST_ASSERT(m.last_tx_desc_len == VIRTIO_NET_PCI_HDR_LEN_MODERN + sizeof(frame));
    TEST_ASSERT(m.last_tx_hdr[10] == 0U && m.last_tx_hdr[11] == 0U);
    TEST_ASSERT(m.last_tx_len == sizeof(frame) && memcmp(m.last_tx_frame, frame, sizeof(frame)) == 0);

    /* RX strips 12-byte modern header and rejects header-only completion. */
    uint8_t rx_buf[NET_PKT_BUFFER_SIZE];
    size_t rx_len = 0U;
    mn_deliver_rx(&m, frame, sizeof(frame));
    TEST_ASSERT(nops->receive(&nic->base, rx_buf, sizeof(rx_buf), &rx_len) == EOK);
    TEST_ASSERT(rx_len == sizeof(frame) && memcmp(rx_buf, frame, sizeof(frame)) == 0);

    mn_deliver_rx(&m, NULL, 0U);
    TEST_ASSERT(nops->receive(&nic->base, rx_buf, sizeof(rx_buf), &rx_len) == -ENODATA);
    net_stats_t stats;
    TEST_ASSERT(nops->get_stats(&nic->base, &stats) == EOK && stats.rx_errors == 1ULL);

    /* Reject missing VIRTIO_F_VERSION_1 and NULL dev. */
    m.dev_feat[1] = 0U;
    device_subsystem_init();
    TEST_ASSERT(virtio_net_pci_modern_init_with_dev(&mdev) == -ENOTSUP);
    TEST_ASSERT(virtio_net_pci_modern_init_with_dev(NULL) == -EINVAL);
}

int main(void) {
    printf("[TEST] unit_tests_virtio_net_pci starting...\n");
    test_invalid_and_probe_errors();
    test_probe_handshake_mac_and_link_state();
    test_tx_rx_wraparound_and_errors();
    test_modern_12byte_hdr_tx_rx_and_errors();
    printf("[PASS] unit_tests_virtio_net_pci (4/4 suites)\n");
    return 0;
}
