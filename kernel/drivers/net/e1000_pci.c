#include "zefite/drivers/e1000_pci.h"
#include "zefite/drivers/dma_io.h"
#include "zefite/drivers/pci.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/mm/vmm.h"
#include "zefite/kstring.h"

_Static_assert(NET_PKT_BUFFER_SIZE <= E1000_BUFFER_SIZE,
               "e1000 RX/TX descriptor buffers must hold a full NET_PKT_BUFFER_SIZE frame");
_Static_assert((E1000_RX_RING_BYTES % 128U) == 0U && (E1000_TX_RING_BYTES % 128U) == 0U,
               "e1000 RDLEN/TDLEN must be multiples of 128 bytes");

#define E1000_TX_BUF_PAGES \
    (((size_t)E1000_NUM_TX_DESC * E1000_BUFFER_SIZE + E1000_PAGE_SIZE - 1U) / E1000_PAGE_SIZE)
#define E1000_RX_BUF_PAGES \
    (((size_t)E1000_NUM_RX_DESC * E1000_BUFFER_SIZE + E1000_PAGE_SIZE - 1U) / E1000_PAGE_SIZE)

typedef struct e1000_pci_state {
    e1000_pci_nic_t nics[E1000_MAX_NICS];
    size_t          nic_count;
} e1000_pci_state_t;

static e1000_pci_state_t g_e1000_pci;

static inline void e1k_barrier(void) {
    driver_io_barrier();
}

static inline uint32_t e1k_read(const e1000_pci_nic_t *nic, uint32_t offset) {
    return nic->io.read32(nic->io.ctx, offset);
}

static inline void e1k_write(const e1000_pci_nic_t *nic, uint32_t offset, uint32_t val) {
    nic->io.write32(nic->io.ctx, offset, val);
}

static void e1k_free_rings(e1000_pci_nic_t *nic) {
    if (nic->tx_buf) {
        driver_dma_free_pages(nic->tx_buf, E1000_TX_BUF_PAGES);
        nic->tx_buf = NULL;
    }
    if (nic->tx_ring) {
        driver_dma_free_pages(nic->tx_ring, 1U);
        nic->tx_ring = NULL;
    }
    if (nic->rx_buf) {
        driver_dma_free_pages(nic->rx_buf, E1000_RX_BUF_PAGES);
        nic->rx_buf = NULL;
    }
    if (nic->rx_ring) {
        driver_dma_free_pages(nic->rx_ring, 1U);
        nic->rx_ring = NULL;
    }
}

static int e1k_alloc_ring_page(e1000_pci_nic_t *nic, bool is_tx) {
    void *ring = driver_dma_alloc_pages(1U);
    if (!ring) {
        return -ENOMEM;
    }
    if (is_tx) {
        uint8_t *buf = (uint8_t *)driver_dma_alloc_pages(E1000_TX_BUF_PAGES);
        if (!buf) {
            driver_dma_free_pages(ring, 1U);
            return -ENOMEM;
        }
        nic->tx_ring = (e1000_pci_tx_desc_t *)ring;
        nic->tx_buf  = buf;
    } else {
        uint8_t *buf = (uint8_t *)driver_dma_alloc_pages(E1000_RX_BUF_PAGES);
        if (!buf) {
            driver_dma_free_pages(ring, 1U);
            return -ENOMEM;
        }
        nic->rx_ring = (e1000_pci_rx_desc_t *)ring;
        nic->rx_buf  = buf;
    }
    return EOK;
}

static bool e1k_read_eerd(e1000_pci_nic_t *nic, uint16_t word, uint16_t *data_out) {
    uint32_t req = E1000_EERD_START |
                   ((uint32_t)word << E1000_EERD_ADDR_SHIFT);
    e1k_write(nic, E1000_REG_EERD, req);
    for (uint32_t i = 0; i < E1000_EERD_POLLS; i++) {
        uint32_t val = e1k_read(nic, E1000_REG_EERD);
        if ((val & E1000_EERD_DONE) != 0U) {
            *data_out = (uint16_t)(val >> E1000_EERD_DATA_SHIFT);
            return true;
        }
        pause();
    }
    return false;
}

static bool e1k_read_mac_from_eerd(e1000_pci_nic_t *nic, net_mac_addr_t *mac) {
    uint16_t words[3];
    for (uint16_t w = 0; w < 3U; w++) {
        if (!e1k_read_eerd(nic, w, &words[w])) {
            return false;
        }
    }
    mac->addr[0] = (uint8_t)(words[0] & 0xFFU);
    mac->addr[1] = (uint8_t)(words[0] >> 8);
    mac->addr[2] = (uint8_t)(words[1] & 0xFFU);
    mac->addr[3] = (uint8_t)(words[1] >> 8);
    mac->addr[4] = (uint8_t)(words[2] & 0xFFU);
    mac->addr[5] = (uint8_t)(words[2] >> 8);
    /* All-zero EEPROM readout is not a usable station address */
    return (words[0] != 0U || words[1] != 0U || words[2] != 0U);
}

static void e1k_read_mac_from_ral(e1000_pci_nic_t *nic, net_mac_addr_t *mac) {
    uint32_t ral = e1k_read(nic, E1000_REG_RAL0);
    uint32_t rah = e1k_read(nic, E1000_REG_RAH0);
    mac->addr[0] = (uint8_t)(ral & 0xFFU);
    mac->addr[1] = (uint8_t)((ral >> 8) & 0xFFU);
    mac->addr[2] = (uint8_t)((ral >> 16) & 0xFFU);
    mac->addr[3] = (uint8_t)((ral >> 24) & 0xFFU);
    mac->addr[4] = (uint8_t)(rah & 0xFFU);
    mac->addr[5] = (uint8_t)((rah >> 8) & 0xFFU);
}

static void e1k_program_station_addr(e1000_pci_nic_t *nic, const net_mac_addr_t *mac) {
    uint32_t ral = (uint32_t)mac->addr[0] |
                   ((uint32_t)mac->addr[1] << 8) |
                   ((uint32_t)mac->addr[2] << 16) |
                   ((uint32_t)mac->addr[3] << 24);
    uint32_t rah = (uint32_t)mac->addr[4] |
                   ((uint32_t)mac->addr[5] << 8) |
                   E1000_RAH_AV;
    e1k_write(nic, E1000_REG_RAL0, ral);
    e1k_write(nic, E1000_REG_RAH0, rah);
}

static void e1k_clear_mta(e1000_pci_nic_t *nic) {
    for (uint32_t i = 0; i < E1000_MTA_WORDS; i++) {
        e1k_write(nic, E1000_REG_MTA + (i * 4U), 0U);
    }
}

static void e1k_setup_rx_ring(e1000_pci_nic_t *nic) {
    uint64_t ring_phys = driver_dma_phys(nic->rx_ring);
    for (uint16_t i = 0; i < E1000_NUM_RX_DESC; i++) {
        nic->rx_ring[i].addr    = driver_dma_phys(nic->rx_buf + ((size_t)i * E1000_BUFFER_SIZE));
        nic->rx_ring[i].length  = 0U;
        nic->rx_ring[i].csum    = 0U;
        nic->rx_ring[i].status  = 0U;
        nic->rx_ring[i].errors  = 0U;
        nic->rx_ring[i].special = 0U;
    }
    nic->rx_tail = 0U;

    e1k_barrier();
    e1k_write(nic, E1000_REG_RDBAL, (uint32_t)(ring_phys & 0xFFFFFFFFULL));
    e1k_write(nic, E1000_REG_RDBAH, (uint32_t)(ring_phys >> 32));
    e1k_write(nic, E1000_REG_RDLEN, E1000_RX_RING_BYTES);
    e1k_write(nic, E1000_REG_RDH, 0U);
    e1k_write(nic, E1000_REG_RDT, (uint32_t)(E1000_NUM_RX_DESC - 1U));
}

static void e1k_setup_tx_ring(e1000_pci_nic_t *nic) {
    uint64_t ring_phys = driver_dma_phys(nic->tx_ring);
    for (uint16_t i = 0; i < E1000_NUM_TX_DESC; i++) {
        nic->tx_ring[i].addr    = 0U;
        nic->tx_ring[i].length  = 0U;
        nic->tx_ring[i].cso     = 0U;
        nic->tx_ring[i].cmd     = 0U;
        nic->tx_ring[i].status  = 0U;
        nic->tx_ring[i].css     = 0U;
        nic->tx_ring[i].special = 0U;
        nic->tx_in_use[i]       = false;
    }
    nic->tx_tail    = 0U;
    nic->tx_reclaim = 0U;

    e1k_barrier();
    e1k_write(nic, E1000_REG_TDBAL, (uint32_t)(ring_phys & 0xFFFFFFFFULL));
    e1k_write(nic, E1000_REG_TDBAH, (uint32_t)(ring_phys >> 32));
    e1k_write(nic, E1000_REG_TDLEN, E1000_TX_RING_BYTES);
    e1k_write(nic, E1000_REG_TDH, 0U);
    e1k_write(nic, E1000_REG_TDT, 0U);
}

static void e1k_reclaim_tx_unlocked(e1000_pci_nic_t *nic) {
    /* Advance while the slot was posted and hardware marked it done; the
     * reclaim pointer may pass tx_tail when the whole ring completes. */
    for (;;) {
        uint16_t idx = nic->tx_reclaim;
        if (!nic->tx_in_use[idx]) {
            break;
        }
        e1k_barrier();
        if ((nic->tx_ring[idx].status & E1000_TXD_STAT_DD) == 0U) {
            break;
        }
        nic->tx_ring[idx].status = 0U;
        nic->tx_ring[idx].cmd    = 0U;
        nic->tx_in_use[idx] = false;
        nic->tx_reclaim = (uint16_t)((idx + 1U) % E1000_NUM_TX_DESC);
    }
}

static int e1000_pci_transmit(struct net_device *dev, const void *frame, size_t length) {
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

    e1000_pci_nic_t *nic = (e1000_pci_nic_t *)dev;
    spinlock_acquire(&nic->lock);
    if (!nic->present) {
        spinlock_release(&nic->lock);
        return -ENODEV;
    }

    for (uint32_t attempt = 0; attempt <= E1000_TX_POLLS; attempt++) {
        e1k_reclaim_tx_unlocked(nic);
        if (!nic->tx_in_use[nic->tx_tail]) {
            break;
        }
        if (attempt == E1000_TX_POLLS) {
            dev->stats.tx_dropped++;
            spinlock_release(&nic->lock);
            return -ENOBUFS;
        }
        pause();
    }

    uint16_t slot = nic->tx_tail;
    uint8_t *buf = nic->tx_buf + ((size_t)slot * E1000_BUFFER_SIZE);
    kmemcpy(buf, frame, length);

    e1000_pci_tx_desc_t *desc = &nic->tx_ring[slot];
    desc->addr    = driver_dma_phys(buf);
    desc->length  = (uint16_t)length;
    desc->cso     = 0U;
    desc->cmd     = (uint8_t)(E1000_TXD_CMD_EOP | E1000_TXD_CMD_IFCS | E1000_TXD_CMD_RS);
    desc->status  = 0U;
    desc->css     = 0U;
    desc->special = 0U;
    nic->tx_in_use[slot] = true;

    e1k_barrier();
    uint16_t next_tail = (uint16_t)((slot + 1U) % E1000_NUM_TX_DESC);
    nic->tx_tail = next_tail;
    e1k_write(nic, E1000_REG_TDT, next_tail);

    dev->stats.tx_packets++;
    dev->stats.tx_bytes += length;

    /* Reclaim immediate synchronous completions when the backend finishes inline */
    e1k_reclaim_tx_unlocked(nic);
    spinlock_release(&nic->lock);
    return EOK;
}

int e1000_pci_poll_rx(e1000_pci_nic_t *nic) {
    if (!nic) {
        return -EINVAL;
    }

    spinlock_acquire(&nic->lock);
    if (!nic->present) {
        spinlock_release(&nic->lock);
        return -ENODEV;
    }

    uint32_t hw_head_raw = e1k_read(nic, E1000_REG_RDH);
    if (hw_head_raw >= E1000_NUM_RX_DESC) {
        spinlock_release(&nic->lock);
        return -EIO;
    }
    uint16_t hw_head = (uint16_t)hw_head_raw;
    uint16_t processed = 0U;

    while (nic->rx_tail != hw_head) {
        e1k_barrier();
        e1000_pci_rx_desc_t *desc = &nic->rx_ring[nic->rx_tail];

        if ((desc->status & E1000_RXD_STAT_DD) != 0U &&
            (desc->status & E1000_RXD_STAT_EOP) != 0U &&
            desc->errors == 0U) {
            uint16_t frame_len = desc->length;
            if (frame_len > 0U && frame_len <= NET_PKT_BUFFER_SIZE) {
                const uint8_t *frame_data = nic->rx_buf +
                                            ((size_t)nic->rx_tail * E1000_BUFFER_SIZE);
                int qrc = net_queue_push(&nic->base.rx_queue, frame_data, frame_len,
                                         NET_PKT_F_NONE);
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

        /* Re-arm the buffer and hand the descriptor back via RDT */
        desc->length  = 0U;
        desc->csum    = 0U;
        desc->status  = 0U;
        desc->errors  = 0U;
        desc->special = 0U;
        desc->addr    = driver_dma_phys(nic->rx_buf +
                                        ((size_t)nic->rx_tail * E1000_BUFFER_SIZE));
        e1k_barrier();
        e1k_write(nic, E1000_REG_RDT, nic->rx_tail);
        nic->rx_tail = (uint16_t)((nic->rx_tail + 1U) % E1000_NUM_RX_DESC);
        processed++;
    }

    spinlock_release(&nic->lock);
    return (processed > 0U) ? processed : EOK;
}

static int e1000_pci_receive(struct net_device *dev, void *buf, size_t max_len,
                             size_t *actual_len) {
    if (!dev || !buf || !actual_len) {
        return -EINVAL;
    }
    if (!(dev->net_flags & NET_FLAG_UP)) {
        return -ENETDOWN;
    }

    e1000_pci_nic_t *nic = (e1000_pci_nic_t *)dev;
    int prc = e1000_pci_poll_rx(nic);
    if (prc < 0) {
        return prc;
    }
    return net_queue_pop(&dev->rx_queue, buf, max_len, actual_len);
}

static int e1000_pci_set_link_state(struct net_device *dev, bool up) {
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

static int e1000_pci_get_stats(struct net_device *dev, net_stats_t *stats_out) {
    if (!dev || !stats_out) {
        return -EINVAL;
    }
    *stats_out = dev->stats;
    return EOK;
}

static const net_device_ops_t g_e1000_pci_ops = {
    .transmit       = e1000_pci_transmit,
    .receive        = e1000_pci_receive,
    .set_link_state = e1000_pci_set_link_state,
    .get_stats      = e1000_pci_get_stats
};

static int e1000_pci_probe_controller(const e1000_pci_io_ops_t *ops) {
    if (g_e1000_pci.nic_count >= E1000_MAX_NICS) {
        return -ENOSPC;
    }
    if (!ops || !ops->read32 || !ops->write32) {
        return -EINVAL;
    }

    /* Use the reserved static BSS slot directly; e1000_pci_nic_t embeds two
     * packet queues (~198 KiB) and must never be allocated on the kernel stack. */
    e1000_pci_nic_t *nic = &g_e1000_pci.nics[g_e1000_pci.nic_count];
    kmemset(nic, 0, sizeof(*nic));
    nic->io = *ops;

    /* Mask all interrupts and clear pending status for polled operation */
    e1k_write(nic, E1000_REG_IMC, 0xFFFFFFFFU);
    e1k_write(nic, E1000_REG_ICR, 0xFFFFFFFFU);

    /* Soft reset and wait for CTRL.RST to self-clear, then enable link-up */
    e1k_write(nic, E1000_REG_CTRL, E1000_CTRL_RST);
    e1k_barrier();
    bool reset_done = false;
    for (uint32_t i = 0; i < E1000_RESET_POLLS; i++) {
        if ((e1k_read(nic, E1000_REG_CTRL) & E1000_CTRL_RST) == 0U) {
            reset_done = true;
            break;
        }
        pause();
    }
    if (!reset_done) {
        kmemset(nic, 0, sizeof(*nic));
        return -ETIMEDOUT;
    }
    /* Re-mask interrupts cleared back to defaults by reset */
    e1k_write(nic, E1000_REG_IMC, 0xFFFFFFFFU);
    e1k_write(nic, E1000_REG_ICR, 0xFFFFFFFFU);
    e1k_write(nic, E1000_REG_CTRL, E1000_CTRL_SLU);

    uint32_t status = e1k_read(nic, E1000_REG_STATUS);
    bool link_up = (status & E1000_STATUS_LU) != 0U;

    net_mac_addr_t mac;
    bool have_mac = e1k_read_mac_from_eerd(nic, &mac);
    if (!have_mac) {
        e1k_read_mac_from_ral(nic, &mac);
        have_mac = (mac.addr[0] != 0U || mac.addr[1] != 0U ||
                    mac.addr[2] != 0U || mac.addr[3] != 0U ||
                    mac.addr[4] != 0U || mac.addr[5] != 0U);
    }
    if (!have_mac) {
        mac.addr[0] = 0x52U;
        mac.addr[1] = 0x54U;
        mac.addr[2] = 0x00U;
        mac.addr[3] = 0x12U;
        mac.addr[4] = 0x34U;
        mac.addr[5] = (uint8_t)(0x89U + g_e1000_pci.nic_count);
    }
    e1k_program_station_addr(nic, &mac);
    e1k_clear_mta(nic);

    char ifname[DEVICE_NAME_MAX_LEN];
    ksnprintf(ifname, sizeof(ifname), "net%u", (unsigned int)g_e1000_pci.nic_count);

    int rc = net_device_init(&nic->base, ifname, &mac, NET_DEFAULT_MTU,
                             E1000_SPEED_MBPS,
                             link_up ? NET_FLAG_UP : NET_FLAG_NONE,
                             &g_e1000_pci_ops);
    if (rc != EOK) {
        kmemset(nic, 0, sizeof(*nic));
        return rc;
    }

    if (e1k_alloc_ring_page(nic, true) != EOK) {
        e1k_free_rings(nic);
        kmemset(nic, 0, sizeof(*nic));
        return -ENOMEM;
    }
    if (e1k_alloc_ring_page(nic, false) != EOK) {
        e1k_free_rings(nic);
        kmemset(nic, 0, sizeof(*nic));
        return -ENOMEM;
    }

    spinlock_init(&nic->lock);
    e1k_setup_tx_ring(nic);
    e1k_setup_rx_ring(nic);

    e1k_write(nic, E1000_REG_RCTL, E1000_RCTL_EN | E1000_RCTL_UPE |
                                   E1000_RCTL_MPE | E1000_RCTL_BAM |
                                   E1000_RCTL_BSIZE_2048);
    e1k_write(nic, E1000_REG_TCTL, E1000_TCTL_EN | E1000_TCTL_PSP |
                                   (E1000_TCTL_CT_FD << E1000_TCTL_CT_SHIFT) |
                                   (E1000_TCTL_COLD_FD << E1000_TCTL_COLD_SHIFT));

    nic->link_up  = link_up;
    nic->present  = true;

    rc = device_register(&nic->base.base);
    if (rc != EOK) {
        nic->present = false;
        e1k_free_rings(nic);
        kmemset(nic, 0, sizeof(*nic));
        return rc;
    }
    if (!link_up) {
        nic->base.base.status = DEV_STATUS_OFFLINE;
    }

    g_e1000_pci.nic_count++;
    return EOK;
}

int e1000_pci_init_with_ops(const e1000_pci_io_ops_t *ops) {
    if (!ops || !ops->read32 || !ops->write32) {
        return -EINVAL;
    }
    e1000_pci_reset();
    return e1000_pci_probe_controller(ops);
}

int e1000_pci_init(void) {
#if defined(ZEFITE_HOST_TEST)
    return -ENODEV;
#else
    e1000_pci_reset();
    size_t pci_cnt = pci_get_device_count();
    for (size_t i = 0; i < pci_cnt && g_e1000_pci.nic_count < E1000_MAX_NICS; i++) {
        const pci_device_t *pdev = pci_find_by_id(E1000_PCI_VENDOR_ID,
                                                  E1000_PCI_DEV_82540EM, i);
        if (!pdev) {
            break;
        }
        while (i < pci_cnt && pci_get_device(i) != pdev) {
            i++;
        }
        if (!pdev->bars[0].valid || pdev->bars[0].is_io ||
            pdev->bars[0].base == 0ULL ||
            pdev->bars[0].size < E1000_REG_RAH0 + 4ULL) {
            continue;
        }

        (void)pci_enable_mmio(pdev);
        (void)pci_enable_bus_master(pdev);

        void *mmio_virt = NULL;
        if (vmm_map_mmio(pdev->bars[0].base, (size_t)pdev->bars[0].size, &mmio_virt) != VMM_OK) {
            continue;
        }

        e1000_pci_io_ops_t hw_ops = {
            .read32  = driver_mmio_read32,
            .write32 = driver_mmio_write32,
            .ctx     = mmio_virt
        };
        (void)e1000_pci_probe_controller(&hw_ops);
    }

    return (g_e1000_pci.nic_count > 0U) ? EOK : -ENODEV;
#endif
}

void e1000_pci_reset(void) {
    kmemset(&g_e1000_pci, 0, sizeof(g_e1000_pci));
}

size_t e1000_pci_get_nic_count(void) {
    return g_e1000_pci.nic_count;
}

e1000_pci_nic_t *e1000_pci_get_nic(size_t index) {
    if (index >= g_e1000_pci.nic_count) {
        return NULL;
    }
    return &g_e1000_pci.nics[index];
}

void e1000_pci_poll_all(void) {
    for (size_t i = 0; i < g_e1000_pci.nic_count; i++) {
        if (g_e1000_pci.nics[i].present) {
            (void)e1000_pci_poll_rx(&g_e1000_pci.nics[i]);
        }
    }
}

const net_device_ops_t *e1000_pci_get_ops(void) {
    return &g_e1000_pci_ops;
}
