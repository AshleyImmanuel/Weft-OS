#include "zefite/drivers/virtio_net_pci.h"
#include "zefite/drivers/pci.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/heap.h"
#include "zefite/kstring.h"

#define VIRTIO_NET_PCI_TX_TIMEOUT 10000U

typedef struct virtio_net_pci_state {
    virtio_net_pci_nic_t nics[VIRTIO_NET_PCI_MAX_NICS];
    size_t               nic_count;
} virtio_net_pci_state_t;

static virtio_net_pci_state_t g_vnet_pci;

static inline void vnp_barrier(void) {
    __asm__ volatile("" ::: "memory");
}

#if !defined(ZEFITE_HOST_TEST)
static uint8_t hw_vnp_read8(void *ctx, uint16_t offset) {
    return inb((uint16_t)((uintptr_t)ctx + offset));
}

static uint16_t hw_vnp_read16(void *ctx, uint16_t offset) {
    return inw((uint16_t)((uintptr_t)ctx + offset));
}

static uint32_t hw_vnp_read32(void *ctx, uint16_t offset) {
    return inl((uint16_t)((uintptr_t)ctx + offset));
}

static void hw_vnp_write8(void *ctx, uint16_t offset, uint8_t val) {
    outb((uint16_t)((uintptr_t)ctx + offset), val);
}

static void hw_vnp_write16(void *ctx, uint16_t offset, uint16_t val) {
    outw((uint16_t)((uintptr_t)ctx + offset), val);
}

static void hw_vnp_write32(void *ctx, uint16_t offset, uint32_t val) {
    outl((uint16_t)((uintptr_t)ctx + offset), val);
}
#endif

static void *vnp_alloc_pages(size_t page_count) {
    if (page_count == 0U) {
        return NULL;
    }
#if defined(ZEFITE_HOST_TEST)
    size_t bytes = page_count * VIRTIO_NET_PCI_PAGE_SIZE;
    void *raw = kmalloc(bytes + VIRTIO_NET_PCI_PAGE_SIZE);
    if (!raw) {
        return NULL;
    }
    uintptr_t aligned = ((uintptr_t)raw + (VIRTIO_NET_PCI_PAGE_SIZE - 1U)) &
                        ~(uintptr_t)(VIRTIO_NET_PCI_PAGE_SIZE - 1U);
    kmemset((void *)aligned, 0, bytes);
    return (void *)aligned;
#else
    uint64_t phys = pmm_alloc_frames(page_count);
    if (phys == PMM_FRAME_INVALID) {
        return NULL;
    }
    kmemset((void *)(uintptr_t)phys, 0, page_count * VIRTIO_NET_PCI_PAGE_SIZE);
    return (void *)(uintptr_t)phys;
#endif
}

static int vnp_setup_queue(const virtio_net_pci_io_ops_t *ops, uint16_t q_index,
                           virtio_net_pci_queue_t *q, bool is_rx) {
    ops->write16(ops->ctx, VIRTIO_NET_PCI_REG_QUEUE_SEL, q_index);
    uint16_t qsz = ops->read16(ops->ctx, VIRTIO_NET_PCI_REG_QUEUE_NUM);
    if (qsz < 4U || qsz > VIRTIO_NET_PCI_MAX_QUEUE_SIZE || (qsz & (qsz - 1U)) != 0U) {
        return -ENOTSUP;
    }

    size_t desc_bytes  = (size_t)qsz * sizeof(virtio_net_pci_vring_desc_t);
    size_t avail_bytes = 6U + (2U * (size_t)qsz);
    size_t used_offset = (desc_bytes + avail_bytes + (VIRTIO_NET_PCI_VRING_ALIGN - 1U)) &
                         ~(size_t)(VIRTIO_NET_PCI_VRING_ALIGN - 1U);
    size_t used_bytes  = 6U + (8U * (size_t)qsz);
    size_t vring_total = (used_offset + used_bytes + (VIRTIO_NET_PCI_VRING_ALIGN - 1U)) &
                         ~(size_t)(VIRTIO_NET_PCI_VRING_ALIGN - 1U);

    uint8_t *vring_mem = (uint8_t *)vnp_alloc_pages(vring_total / VIRTIO_NET_PCI_PAGE_SIZE);
    if (!vring_mem) {
        return -ENOMEM;
    }

    uint64_t vring_pfn = ((uint64_t)(uintptr_t)vring_mem) >> 12;
    if (vring_pfn > 0xFFFFFFFFULL) {
        return -ENOTSUP;
    }

    uint16_t buf_count = (qsz < VIRTIO_NET_PCI_MAX_SLOTS) ? qsz : VIRTIO_NET_PCI_MAX_SLOTS;
    size_t buf_bytes = (size_t)buf_count * VIRTIO_NET_PCI_SLOT_BYTES;
    size_t buf_pages = (buf_bytes + VIRTIO_NET_PCI_PAGE_SIZE - 1U) / VIRTIO_NET_PCI_PAGE_SIZE;
    uint8_t *buf_mem = (uint8_t *)vnp_alloc_pages(buf_pages);
    if (!buf_mem) {
        return -ENOMEM;
    }

    kmemset(q, 0, sizeof(*q));
    q->queue_size    = qsz;
    q->buf_count     = buf_count;
    q->vring_mem     = vring_mem;
    q->buf_mem       = buf_mem;
    q->desc          = (virtio_net_pci_vring_desc_t *)vring_mem;
    q->avail_flags   = (uint16_t *)(vring_mem + desc_bytes);
    q->avail_idx_ptr = (uint16_t *)(vring_mem + desc_bytes + 2U);
    q->avail_ring    = (uint16_t *)(vring_mem + desc_bytes + 4U);
    q->used_idx_ptr  = (volatile uint16_t *)(vring_mem + used_offset + 2U);
    q->used_ring     = (volatile virtio_net_pci_vring_used_elem_t *)(vring_mem + used_offset + 4U);

    /* Suppress device interrupts for polled queue operation */
    *q->avail_flags = 1U;

    if (is_rx) {
        uint32_t rx_buf_len = (uint32_t)(sizeof(virtio_net_pci_hdr_t) + NET_PKT_BUFFER_SIZE);
        for (uint16_t i = 0; i < buf_count; i++) {
            uint8_t *slot_ptr = buf_mem + ((size_t)i * VIRTIO_NET_PCI_SLOT_BYTES);
            q->desc[i].addr  = (uint64_t)(uintptr_t)slot_ptr;
            q->desc[i].len   = rx_buf_len;
            q->desc[i].flags = VIRTIO_NET_PCI_DESC_F_WRITE;
            q->desc[i].next  = 0U;
            q->avail_ring[i] = i;
        }
        q->avail_idx      = buf_count;
        *q->avail_idx_ptr = buf_count;
    }

    vnp_barrier();
    ops->write32(ops->ctx, VIRTIO_NET_PCI_REG_QUEUE_PFN, (uint32_t)vring_pfn);
    return EOK;
}

static void vnp_reclaim_tx_unlocked(virtio_net_pci_nic_t *nic) {
    virtio_net_pci_queue_t *txq = &nic->txq;
    while (txq->last_used_idx != *txq->used_idx_ptr) {
        vnp_barrier();
        uint16_t used_slot = (uint16_t)(txq->last_used_idx % txq->queue_size);
        uint32_t desc_id = txq->used_ring[used_slot].id;
        if (desc_id < txq->buf_count) {
            txq->slot_in_use[desc_id] = false;
        }
        txq->last_used_idx++;
    }
}

static int vnp_alloc_tx_slot_unlocked(virtio_net_pci_nic_t *nic, uint16_t *slot_out) {
    virtio_net_pci_queue_t *txq = &nic->txq;
    for (uint32_t attempt = 0; attempt <= VIRTIO_NET_PCI_TX_TIMEOUT; attempt++) {
        vnp_reclaim_tx_unlocked(nic);
        for (uint16_t i = 0; i < txq->buf_count; i++) {
            if (!txq->slot_in_use[i]) {
                txq->slot_in_use[i] = true;
                *slot_out = i;
                return EOK;
            }
        }
        pause();
    }
    return -ENOBUFS;
}

static int vnp_transmit(struct net_device *dev, const void *frame, size_t length) {
    if (!dev || !frame || length == 0U) {
        return -EINVAL;
    }
    if (length > NET_PKT_BUFFER_SIZE ||
        (length > dev->mtu && length > NET_MAX_FRAME_LEN)) {
        return -EMSGSIZE;
    }
    if (!(dev->net_flags & NET_FLAG_UP)) {
        return -ENETDOWN;
    }

    virtio_net_pci_nic_t *nic = (virtio_net_pci_nic_t *)dev;
    spinlock_acquire(&nic->lock);
    if (!nic->present) {
        spinlock_release(&nic->lock);
        return -ENODEV;
    }

    uint16_t slot = 0U;
    if (vnp_alloc_tx_slot_unlocked(nic, &slot) != EOK) {
        dev->stats.tx_dropped++;
        spinlock_release(&nic->lock);
        return -ENOBUFS;
    }

    uint8_t *buf = nic->txq.buf_mem + ((size_t)slot * VIRTIO_NET_PCI_SLOT_BYTES);
    kmemset(buf, 0, sizeof(virtio_net_pci_hdr_t));
    kmemcpy(buf + sizeof(virtio_net_pci_hdr_t), frame, length);

    nic->txq.desc[slot].addr  = (uint64_t)(uintptr_t)buf;
    nic->txq.desc[slot].len   = (uint32_t)(sizeof(virtio_net_pci_hdr_t) + length);
    nic->txq.desc[slot].flags = 0U;
    nic->txq.desc[slot].next  = 0U;

    uint16_t avail_slot = (uint16_t)(nic->txq.avail_idx % nic->txq.queue_size);
    nic->txq.avail_ring[avail_slot] = slot;
    vnp_barrier();
    nic->txq.avail_idx++;
    *nic->txq.avail_idx_ptr = nic->txq.avail_idx;
    vnp_barrier();

    nic->io.write16(nic->io.ctx, VIRTIO_NET_PCI_REG_QUEUE_NOTIFY, VIRTIO_NET_PCI_QUEUE_TX);

    dev->stats.tx_packets++;
    dev->stats.tx_bytes += length;

    /* Reclaim immediate synchronous completions when backend finishes inline */
    vnp_reclaim_tx_unlocked(nic);
    spinlock_release(&nic->lock);
    return EOK;
}

int virtio_net_pci_poll_rx(virtio_net_pci_nic_t *nic) {
    if (!nic) {
        return -EINVAL;
    }

    spinlock_acquire(&nic->lock);
    if (!nic->present) {
        spinlock_release(&nic->lock);
        return -ENODEV;
    }

    virtio_net_pci_queue_t *rxq = &nic->rxq;
    uint16_t recycled = 0U;

    while (rxq->last_used_idx != *rxq->used_idx_ptr) {
        vnp_barrier();
        uint16_t used_slot = (uint16_t)(rxq->last_used_idx % rxq->queue_size);
        uint32_t desc_id = rxq->used_ring[used_slot].id;
        uint32_t total_len = rxq->used_ring[used_slot].len;
        rxq->last_used_idx++;

        if (desc_id >= rxq->buf_count) {
            nic->base.stats.rx_errors++;
            continue;
        }

        if (total_len > sizeof(virtio_net_pci_hdr_t)) {
            size_t frame_len = (size_t)total_len - sizeof(virtio_net_pci_hdr_t);
            if (frame_len <= NET_PKT_BUFFER_SIZE) {
                const uint8_t *frame_data = rxq->buf_mem +
                                            ((size_t)desc_id * VIRTIO_NET_PCI_SLOT_BYTES) +
                                            sizeof(virtio_net_pci_hdr_t);
                int qrc = net_queue_push(&nic->base.rx_queue, frame_data, frame_len, NET_PKT_F_NONE);
                if (qrc == EOK) {
                    nic->base.stats.rx_packets++;
                    nic->base.stats.rx_bytes += frame_len;
                } else {
                    nic->base.stats.rx_dropped++;
                }
            } else {
                nic->base.stats.rx_errors++;
            }
        } else {
            nic->base.stats.rx_errors++;
        }

        uint16_t avail_slot = (uint16_t)(rxq->avail_idx % rxq->queue_size);
        rxq->avail_ring[avail_slot] = (uint16_t)desc_id;
        vnp_barrier();
        rxq->avail_idx++;
        *rxq->avail_idx_ptr = rxq->avail_idx;
        recycled++;
    }

    if (recycled > 0U) {
        vnp_barrier();
        nic->io.write16(nic->io.ctx, VIRTIO_NET_PCI_REG_QUEUE_NOTIFY, VIRTIO_NET_PCI_QUEUE_RX);
    }

    spinlock_release(&nic->lock);
    return EOK;
}

static int vnp_receive(struct net_device *dev, void *buf, size_t max_len, size_t *actual_len) {
    if (!dev || !buf || !actual_len) {
        return -EINVAL;
    }
    if (!(dev->net_flags & NET_FLAG_UP)) {
        return -ENETDOWN;
    }

    virtio_net_pci_nic_t *nic = (virtio_net_pci_nic_t *)dev;
    int prc = virtio_net_pci_poll_rx(nic);
    if (prc != EOK) {
        return prc;
    }
    return net_queue_pop(&dev->rx_queue, buf, max_len, actual_len);
}

static int vnp_set_link_state(struct net_device *dev, bool up) {
    if (!dev) {
        return -EINVAL;
    }
    if (up) {
        dev->net_flags |= NET_FLAG_UP;
        dev->base.status = DEV_STATUS_ONLINE;
    } else {
        dev->net_flags &= ~NET_FLAG_UP;
        dev->base.status = DEV_STATUS_OFFLINE;
    }
    return EOK;
}

static int vnp_get_stats(struct net_device *dev, net_stats_t *stats_out) {
    if (!dev || !stats_out) {
        return -EINVAL;
    }
    *stats_out = dev->stats;
    return EOK;
}

static const net_device_ops_t g_virtio_net_pci_ops = {
    .transmit       = vnp_transmit,
    .receive        = vnp_receive,
    .set_link_state = vnp_set_link_state,
    .get_stats      = vnp_get_stats
};

static int virtio_net_pci_probe_controller(const virtio_net_pci_io_ops_t *ops) {
    if (g_vnet_pci.nic_count >= VIRTIO_NET_PCI_MAX_NICS) {
        return -ENOSPC;
    }
    if (!ops || !ops->read8 || !ops->read16 || !ops->read32 ||
        !ops->write8 || !ops->write16 || !ops->write32) {
        return -EINVAL;
    }

    /* Reset device and begin OASIS Legacy handshake */
    ops->write8(ops->ctx, VIRTIO_NET_PCI_REG_STATUS, 0U);
    ops->write8(ops->ctx, VIRTIO_NET_PCI_REG_STATUS, VIRTIO_NET_PCI_STATUS_ACK);
    ops->write8(ops->ctx, VIRTIO_NET_PCI_REG_STATUS,
                VIRTIO_NET_PCI_STATUS_ACK | VIRTIO_NET_PCI_STATUS_DRIVER);

    uint32_t host_feat = ops->read32(ops->ctx, VIRTIO_NET_PCI_REG_HOST_FEATURES);
    uint32_t guest_feat = host_feat & (VIRTIO_NET_PCI_F_MAC | VIRTIO_NET_PCI_F_STATUS);
    ops->write32(ops->ctx, VIRTIO_NET_PCI_REG_GUEST_FEATURES, guest_feat);

    net_mac_addr_t mac;
    if ((guest_feat & VIRTIO_NET_PCI_F_MAC) != 0U) {
        for (uint16_t i = 0; i < NET_MAC_ADDR_LEN; i++) {
            mac.addr[i] = ops->read8(ops->ctx, (uint16_t)(VIRTIO_NET_PCI_REG_MAC0 + i));
        }
    } else {
        mac.addr[0] = 0x52U;
        mac.addr[1] = 0x54U;
        mac.addr[2] = 0x00U;
        mac.addr[3] = 0x12U;
        mac.addr[4] = 0x34U;
        mac.addr[5] = (uint8_t)(0x56U + g_vnet_pci.nic_count);
    }

    bool link_up = true;
    if ((guest_feat & VIRTIO_NET_PCI_F_STATUS) != 0U) {
        uint16_t link_st = ops->read16(ops->ctx, VIRTIO_NET_PCI_REG_LINK_STATUS);
        link_up = ((link_st & VIRTIO_NET_PCI_S_LINK_UP) != 0U);
    }

    virtio_net_pci_nic_t *nic = &g_vnet_pci.nics[g_vnet_pci.nic_count];
    kmemset(nic, 0, sizeof(*nic));

    char ifname[DEVICE_NAME_MAX_LEN];
    ksnprintf(ifname, sizeof(ifname), "net%u", (unsigned int)g_vnet_pci.nic_count);

    int rc = net_device_init(&nic->base, ifname, &mac, NET_DEFAULT_MTU,
                             VIRTIO_NET_PCI_SPEED_MBPS,
                             link_up ? NET_FLAG_UP : NET_FLAG_NONE,
                             &g_virtio_net_pci_ops);
    if (rc != EOK) {
        ops->write8(ops->ctx, VIRTIO_NET_PCI_REG_STATUS, VIRTIO_NET_PCI_STATUS_FAILED);
        return rc;
    }

    rc = vnp_setup_queue(ops, VIRTIO_NET_PCI_QUEUE_RX, &nic->rxq, true);
    if (rc != EOK) {
        ops->write8(ops->ctx, VIRTIO_NET_PCI_REG_STATUS, VIRTIO_NET_PCI_STATUS_FAILED);
        return rc;
    }

    rc = vnp_setup_queue(ops, VIRTIO_NET_PCI_QUEUE_TX, &nic->txq, false);
    if (rc != EOK) {
        ops->write8(ops->ctx, VIRTIO_NET_PCI_REG_STATUS, VIRTIO_NET_PCI_STATUS_FAILED);
        return rc;
    }

    nic->io       = *ops;
    nic->features = guest_feat;
    nic->link_up  = link_up;
    nic->present  = true;
    spinlock_init(&nic->lock);

    ops->write8(ops->ctx, VIRTIO_NET_PCI_REG_STATUS,
                VIRTIO_NET_PCI_STATUS_ACK |
                VIRTIO_NET_PCI_STATUS_DRIVER |
                VIRTIO_NET_PCI_STATUS_DRIVER_OK);

    /* Notify device that RX buffers are available in Queue 0 */
    vnp_barrier();
    ops->write16(ops->ctx, VIRTIO_NET_PCI_REG_QUEUE_NOTIFY, VIRTIO_NET_PCI_QUEUE_RX);

    rc = device_register(&nic->base.base);
    if (rc != EOK) {
        nic->present = false;
        ops->write8(ops->ctx, VIRTIO_NET_PCI_REG_STATUS, VIRTIO_NET_PCI_STATUS_FAILED);
        return rc;
    }
    if (!link_up) {
        nic->base.base.status = DEV_STATUS_OFFLINE;
    }

    g_vnet_pci.nic_count++;
    return EOK;
}

int virtio_net_pci_init_with_ops(uint16_t io_base, const virtio_net_pci_io_ops_t *ops) {
    if (io_base == 0U || !ops) {
        return -EINVAL;
    }
    virtio_net_pci_reset();
    return virtio_net_pci_probe_controller(ops);
}

int virtio_net_pci_init(void) {
#if defined(ZEFITE_HOST_TEST)
    return -ENODEV;
#else
    virtio_net_pci_reset();
    size_t pci_cnt = pci_get_device_count();
    for (size_t i = 0; i < pci_cnt && g_vnet_pci.nic_count < VIRTIO_NET_PCI_MAX_NICS; i++) {
        const pci_device_t *pdev = pci_find_by_id(VIRTIO_NET_PCI_VENDOR_ID,
                                                  VIRTIO_NET_PCI_DEV_LEGACY, i);
        if (!pdev) {
            break;
        }
        while (i < pci_cnt && pci_get_device(i) != pdev) {
            i++;
        }
        if (!pdev->bars[0].valid || !pdev->bars[0].is_io ||
            pdev->bars[0].base == 0ULL || pdev->bars[0].base > 0xFFFFULL ||
            pdev->bars[0].size < 0x14U) {
            continue;
        }

        (void)pci_enable_io(pdev);
        (void)pci_enable_bus_master(pdev);

        virtio_net_pci_io_ops_t hw_ops = {
            .read8   = hw_vnp_read8,
            .read16  = hw_vnp_read16,
            .read32  = hw_vnp_read32,
            .write8  = hw_vnp_write8,
            .write16 = hw_vnp_write16,
            .write32 = hw_vnp_write32,
            .ctx     = (void *)(uintptr_t)pdev->bars[0].base
        };
        (void)virtio_net_pci_probe_controller(&hw_ops);
    }

    return (g_vnet_pci.nic_count > 0U) ? EOK : -ENODEV;
#endif
}

void virtio_net_pci_reset(void) {
    kmemset(&g_vnet_pci, 0, sizeof(g_vnet_pci));
}

size_t virtio_net_pci_get_nic_count(void) {
    return g_vnet_pci.nic_count;
}

virtio_net_pci_nic_t *virtio_net_pci_get_nic(size_t index) {
    if (index >= g_vnet_pci.nic_count) {
        return NULL;
    }
    return &g_vnet_pci.nics[index];
}

void virtio_net_pci_poll_all(void) {
    for (size_t i = 0; i < g_vnet_pci.nic_count; i++) {
        if (g_vnet_pci.nics[i].present) {
            (void)virtio_net_pci_poll_rx(&g_vnet_pci.nics[i]);
        }
    }
}

const net_device_ops_t *virtio_net_pci_get_ops(void) {
    return &g_virtio_net_pci_ops;
}
