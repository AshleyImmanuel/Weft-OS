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
#include "zefite/drivers/e1000_pci.h"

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

static uint8_t g_heap_pool[2 * 1024 * 1024];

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

typedef struct mock_e1000 {
    /* Configuration-space-visible state */
    uint8_t  mac[NET_MAC_ADDR_LEN];
    bool     eerd_enabled;
    bool     ral_populated;

    /* Register file (driver-written values) */
    uint32_t ctrl;
    uint32_t status;
    uint32_t imc;
    uint32_t icr;
    uint32_t rctl;
    uint32_t tctl;
    uint32_t eer_read_addr;
    uint32_t eerd_write_count;
    uint64_t rdba;
    uint32_t rdlen;
    uint32_t rdh;
    uint32_t rdt;
    uint64_t tdba;
    uint32_t tdlen;
    uint32_t tdh;
    uint32_t tdt;
    uint32_t ral0;
    uint32_t rah0;
    uint32_t mta_zero_writes;
    bool     saw_ctrl_rst;

    /* Behaviour switches */
    bool     auto_complete_tx;
    bool     reset_stuck;

    /* Captured TX traffic */
    uint32_t tx_count;
    uint32_t tx_pending;
    uint8_t  last_tx_frame[NET_PKT_BUFFER_SIZE];
    size_t   last_tx_len;
    uint8_t  last_tx_cmd;
} mock_e1000_t;

static e1000_pci_tx_desc_t *mock_tx_ring(mock_e1000_t *m) {
    return (e1000_pci_tx_desc_t *)(uintptr_t)m->tdba;
}

static e1000_pci_rx_desc_t *mock_rx_ring(mock_e1000_t *m) {
    return (e1000_pci_rx_desc_t *)(uintptr_t)m->rdba;
}

static void mock_process_tx(mock_e1000_t *m) {
    if (!m->auto_complete_tx || m->tdba == 0U) {
        return;
    }
    e1000_pci_tx_desc_t *ring = mock_tx_ring(m);
    while (m->tx_pending > 0U) {
        e1000_pci_tx_desc_t *d = &ring[m->tdh];
        m->last_tx_cmd = d->cmd;
        m->last_tx_len = d->length;
        TEST_ASSERT(d->length <= sizeof(m->last_tx_frame));
        memcpy(m->last_tx_frame, (const void *)(uintptr_t)d->addr, d->length);
        d->status |= E1000_TXD_STAT_DD;
        m->tdh = (m->tdh + 1U) % E1000_NUM_TX_DESC;
        m->tx_pending--;
        m->tx_count++;
    }
}

static void mock_deliver_rx(mock_e1000_t *m, const void *frame, size_t len,
                            uint8_t status_extra, uint8_t errors) {
    TEST_ASSERT(m->rdba != 0U);
    e1000_pci_rx_desc_t *d = &mock_rx_ring(m)[m->rdh];
    uint8_t *buf = (uint8_t *)(uintptr_t)d->addr;
    TEST_ASSERT(buf != NULL);
    TEST_ASSERT(len <= E1000_BUFFER_SIZE);
    memset(buf, 0, len);
    memcpy(buf, frame, len);
    d->length = (uint16_t)len;
    d->csum = 0U;
    d->status = (uint8_t)(E1000_RXD_STAT_DD | E1000_RXD_STAT_EOP | status_extra);
    d->errors = errors;
    d->special = 0U;
    m->rdh = (m->rdh + 1U) % E1000_NUM_RX_DESC;
}

static uint32_t mock_read32(void *ctx, uint32_t offset) {
    mock_e1000_t *m = (mock_e1000_t *)ctx;
    switch (offset) {
    case E1000_REG_CTRL:   return m->ctrl;
    case E1000_REG_STATUS: return m->status;
    case E1000_REG_EERD:
        if (m->eerd_enabled && m->eerd_write_count > 0U) {
            uint16_t w = (uint16_t)(m->eer_read_addr % 3U);
            uint16_t data = (uint16_t)(m->mac[w * 2U] |
                                       ((uint16_t)m->mac[w * 2U + 1U] << 8));
            return E1000_EERD_DONE | ((uint32_t)data << E1000_EERD_DATA_SHIFT);
        }
        return 0U;
    case E1000_REG_RCTL:   return m->rctl;
    case E1000_REG_TCTL:   return m->tctl;
    case E1000_REG_RDBAL:  return (uint32_t)(m->rdba & 0xFFFFFFFFU);
    case E1000_REG_RDBAH:  return (uint32_t)(m->rdba >> 32);
    case E1000_REG_RDLEN:  return m->rdlen;
    case E1000_REG_RDH:    return m->rdh;
    case E1000_REG_RDT:    return m->rdt;
    case E1000_REG_TDBAL:  return (uint32_t)(m->tdba & 0xFFFFFFFFU);
    case E1000_REG_TDBAH:  return (uint32_t)(m->tdba >> 32);
    case E1000_REG_TDLEN:  return m->tdlen;
    case E1000_REG_TDH:    return m->tdh;
    case E1000_REG_TDT:    return m->tdt;
    case E1000_REG_RAL0:   return m->ral0;
    case E1000_REG_RAH0:   return m->rah0;
    default:               return 0U;
    }
}

static void mock_write32(void *ctx, uint32_t offset, uint32_t val) {
    mock_e1000_t *m = (mock_e1000_t *)ctx;
    switch (offset) {
    case E1000_REG_CTRL:
        if ((val & E1000_CTRL_RST) != 0U) {
            m->saw_ctrl_rst = true;
            m->ctrl = m->reset_stuck ? val : (val & ~E1000_CTRL_RST);
        } else {
            m->ctrl = val;
        }
        break;
    case E1000_REG_EERD:
        m->eerd_write_count++;
        m->eer_read_addr = (val >> E1000_EERD_ADDR_SHIFT) & 0xFFU;
        break;
    case E1000_REG_ICR:    m->icr = val; break;
    case E1000_REG_IMC:    m->imc = val; break;
    case E1000_REG_RCTL:   m->rctl = val; break;
    case E1000_REG_TCTL:   m->tctl = val; break;
    case E1000_REG_RDBAL:  m->rdba = (m->rdba & 0xFFFFFFFF00000000ULL) | val; break;
    case E1000_REG_RDBAH:  m->rdba = (m->rdba & 0x00000000FFFFFFFFULL) |
                                     ((uint64_t)val << 32); break;
    case E1000_REG_RDLEN:  m->rdlen = val; break;
    case E1000_REG_RDH:    m->rdh = val; break;
    case E1000_REG_RDT:    m->rdt = val; break;
    case E1000_REG_TDBAL:  m->tdba = (m->tdba & 0xFFFFFFFF00000000ULL) | val; break;
    case E1000_REG_TDBAH:  m->tdba = (m->tdba & 0x00000000FFFFFFFFULL) |
                                     ((uint64_t)val << 32); break;
    case E1000_REG_TDLEN:  m->tdlen = val; break;
    case E1000_REG_TDH:    m->tdh = val; break;
    case E1000_REG_TDT:
        if (val != m->tdt) { /* ignore the idle TDT=0 write during ring setup */
            m->tdt = val;
            m->tx_pending++;
            mock_process_tx(m);
        }
        break;
    case E1000_REG_RAL0:   m->ral0 = val; break;
    case E1000_REG_RAH0:   m->rah0 = val; break;
    default:
        if (offset >= E1000_REG_MTA &&
            offset < E1000_REG_MTA + E1000_MTA_WORDS * 4U) {
            if (val == 0U) {
                m->mta_zero_writes++;
            }
        }
        break;
    }
}

static void reset_env(mock_e1000_t *m, e1000_pci_io_ops_t *ops) {
    static void *arena = NULL;
    static const size_t arena_size = 2U * 1024U * 1024U;
    if (!arena) {
        arena = alloc_host_heap_pool(arena_size);
    }
    kmalloc_init(arena, arena_size);
    device_subsystem_init();
    e1000_pci_reset();

    memset(m, 0, sizeof(*m));
    m->mac[0] = 0x52U;
    m->mac[1] = 0x54U;
    m->mac[2] = 0x00U;
    m->mac[3] = 0x11U;
    m->mac[4] = 0x22U;
    m->mac[5] = 0x33U;
    m->eerd_enabled = true;
    m->status = E1000_STATUS_LU;
    m->auto_complete_tx = true;

    ops->read32  = mock_read32;
    ops->write32 = mock_write32;
    ops->ctx     = m;
}

static void test_invalid_args_and_host_enodev(void) {
    mock_e1000_t m;
    e1000_pci_io_ops_t ops;
    reset_env(&m, &ops);

    TEST_ASSERT(sizeof(e1000_pci_tx_desc_t) == 16U);
    TEST_ASSERT(sizeof(e1000_pci_rx_desc_t) == 16U);
    TEST_ASSERT(e1000_pci_init_with_ops(NULL) == -EINVAL);
    TEST_ASSERT(e1000_pci_init() == -ENODEV);
    TEST_ASSERT(e1000_pci_poll_rx(NULL) == -EINVAL);
    TEST_ASSERT(e1000_pci_get_nic(0U) == NULL);

    e1000_pci_io_ops_t bad_ops = ops;
    bad_ops.write32 = NULL;
    TEST_ASSERT(e1000_pci_init_with_ops(&bad_ops) == -EINVAL);

    bad_ops = ops;
    bad_ops.read32 = NULL;
    TEST_ASSERT(e1000_pci_init_with_ops(&bad_ops) == -EINVAL);
}

static void test_probe_handshake_and_mac(void) {
    mock_e1000_t m;
    e1000_pci_io_ops_t ops;
    reset_env(&m, &ops);

    TEST_ASSERT(e1000_pci_init_with_ops(&ops) == EOK);
    TEST_ASSERT(e1000_pci_get_nic_count() == 1U);
    TEST_ASSERT(m.saw_ctrl_rst);
    TEST_ASSERT(m.ctrl == E1000_CTRL_SLU);
    TEST_ASSERT(m.imc == 0xFFFFFFFFU);
    TEST_ASSERT(m.icr == 0xFFFFFFFFU);
    TEST_ASSERT(m.eerd_write_count >= 3U);
    TEST_ASSERT(m.rctl == (E1000_RCTL_EN | E1000_RCTL_UPE |
                           E1000_RCTL_MPE | E1000_RCTL_BAM |
                           E1000_RCTL_BSIZE_2048));
    TEST_ASSERT(m.tctl == (E1000_TCTL_EN | E1000_TCTL_PSP |
                           (E1000_TCTL_CT_FD << E1000_TCTL_CT_SHIFT) |
                           (E1000_TCTL_COLD_FD << E1000_TCTL_COLD_SHIFT)));
    TEST_ASSERT(m.rdlen == E1000_RX_RING_BYTES);
    TEST_ASSERT(m.tdlen == E1000_TX_RING_BYTES);
    TEST_ASSERT(m.rdba != 0U);
    TEST_ASSERT(m.tdba != 0U);
    TEST_ASSERT(m.rdh == 0U);
    TEST_ASSERT(m.rdt == (E1000_NUM_RX_DESC - 1U));
    TEST_ASSERT(m.tdh == 0U);
    TEST_ASSERT(m.tdt == 0U);
    TEST_ASSERT(m.mta_zero_writes == E1000_MTA_WORDS);

    uint32_t exp_ral = (uint32_t)m.mac[0] | ((uint32_t)m.mac[1] << 8) |
                       ((uint32_t)m.mac[2] << 16) | ((uint32_t)m.mac[3] << 24);
    uint32_t exp_rah = (uint32_t)m.mac[4] | ((uint32_t)m.mac[5] << 8) | E1000_RAH_AV;
    TEST_ASSERT(m.ral0 == exp_ral);
    TEST_ASSERT(m.rah0 == exp_rah);

    e1000_pci_nic_t *nic = e1000_pci_get_nic(0U);
    TEST_ASSERT(nic != NULL);
    TEST_ASSERT(nic->present);
    TEST_ASSERT(nic->link_up);
    TEST_ASSERT(memcmp(nic->base.mac.addr, m.mac, NET_MAC_ADDR_LEN) == 0);
    TEST_ASSERT((nic->base.net_flags & NET_FLAG_UP) != 0U);
    TEST_ASSERT(nic->base.base.status == DEV_STATUS_ONLINE);
    TEST_ASSERT(nic->base.net_ops == e1000_pci_get_ops());
    TEST_ASSERT(nic->base.net_ops->transmit != NULL);
}

static void test_mac_fallback_to_ral(void) {
    mock_e1000_t m;
    e1000_pci_io_ops_t ops;
    reset_env(&m, &ops);
    m.eerd_enabled = false;
    m.ral_populated = true;
    /* Pre-set RAL0/RAH0 readback values distinct from the EEPROM MAC */
    m.ral0 = 0x0A0B0C0DU;
    m.rah0 = 0x0E0FU;

    TEST_ASSERT(e1000_pci_init_with_ops(&ops) == EOK);
    e1000_pci_nic_t *nic = e1000_pci_get_nic(0U);
    TEST_ASSERT(nic != NULL);
    const uint8_t exp_mac[NET_MAC_ADDR_LEN] = { 0x0DU, 0x0CU, 0x0BU, 0x0AU, 0x0FU, 0x0EU };
    TEST_ASSERT(memcmp(nic->base.mac.addr, exp_mac, NET_MAC_ADDR_LEN) == 0);
}

static void test_transmit_and_reclaim(void) {
    mock_e1000_t m;
    e1000_pci_io_ops_t ops;
    reset_env(&m, &ops);
    TEST_ASSERT(e1000_pci_init_with_ops(&ops) == EOK);

    e1000_pci_nic_t *nic = e1000_pci_get_nic(0U);
    uint8_t frame[64];
    uint64_t total_bytes = 0U;

    for (uint32_t i = 0; i < 32U; i++) {
        memset(frame, (int)(i + 1U), sizeof(frame));
        TEST_ASSERT(nic->base.net_ops->transmit(&nic->base, frame, sizeof(frame)) == EOK);
        TEST_ASSERT(m.tx_count == i + 1U);
        TEST_ASSERT(m.last_tx_len == sizeof(frame));
        TEST_ASSERT(memcmp(m.last_tx_frame, frame, sizeof(frame)) == 0);
        TEST_ASSERT(m.last_tx_cmd == (E1000_TXD_CMD_EOP | E1000_TXD_CMD_IFCS |
                                      E1000_TXD_CMD_RS));
        total_bytes += sizeof(frame);
    }

    net_stats_t stats;
    TEST_ASSERT(nic->base.net_ops->get_stats(&nic->base, &stats) == EOK);
    TEST_ASSERT(stats.tx_packets == 32U);
    TEST_ASSERT(stats.tx_bytes == total_bytes);
    TEST_ASSERT(stats.tx_dropped == 0U);
}

static void test_transmit_oversize_and_state_checks(void) {
    mock_e1000_t m;
    e1000_pci_io_ops_t ops;
    reset_env(&m, &ops);
    TEST_ASSERT(e1000_pci_init_with_ops(&ops) == EOK);

    e1000_pci_nic_t *nic = e1000_pci_get_nic(0U);
    uint8_t frame[16];

    TEST_ASSERT(nic->base.net_ops->transmit(NULL, frame, sizeof(frame)) == -EINVAL);
    TEST_ASSERT(nic->base.net_ops->transmit(&nic->base, NULL, sizeof(frame)) == -EINVAL);
    TEST_ASSERT(nic->base.net_ops->transmit(&nic->base, frame, 0U) == -EINVAL);
    TEST_ASSERT(nic->base.net_ops->transmit(&nic->base, frame,
                                            NET_PKT_BUFFER_SIZE + 1U) == -EMSGSIZE);

    net_stats_t stats;
    TEST_ASSERT(nic->base.net_ops->get_stats(NULL, &stats) == -EINVAL);
    TEST_ASSERT(nic->base.net_ops->set_link_state(NULL, true) == -EINVAL);
    TEST_ASSERT(nic->base.net_ops->receive(NULL, frame, sizeof(frame), NULL) == -EINVAL);
}

static void test_transmit_exhaustion(void) {
    mock_e1000_t m;
    e1000_pci_io_ops_t ops;
    reset_env(&m, &ops);
    m.auto_complete_tx = false;
    TEST_ASSERT(e1000_pci_init_with_ops(&ops) == EOK);

    e1000_pci_nic_t *nic = e1000_pci_get_nic(0U);
    uint8_t frame[32];
    memset(frame, 0xABU, sizeof(frame));

    for (uint32_t i = 0; i < E1000_NUM_TX_DESC; i++) {
        TEST_ASSERT(nic->base.net_ops->transmit(&nic->base, frame, sizeof(frame)) == EOK);
    }
    TEST_ASSERT(nic->base.net_ops->transmit(&nic->base, frame, sizeof(frame)) == -ENOBUFS);

    net_stats_t stats;
    TEST_ASSERT(nic->base.net_ops->get_stats(&nic->base, &stats) == EOK);
    TEST_ASSERT(stats.tx_dropped == 1U);

    /* Enable completion; reclaim then frees every slot on the next call */
    m.auto_complete_tx = true;
    mock_process_tx(&m);
    TEST_ASSERT(nic->base.net_ops->transmit(&nic->base, frame, sizeof(frame)) == EOK);
    TEST_ASSERT(m.tx_count == (uint32_t)E1000_NUM_TX_DESC + 1U);
}

static void test_receive_and_recycle(void) {
    mock_e1000_t m;
    e1000_pci_io_ops_t ops;
    reset_env(&m, &ops);
    TEST_ASSERT(e1000_pci_init_with_ops(&ops) == EOK);

    e1000_pci_nic_t *nic = e1000_pci_get_nic(0U);
    uint8_t frame[100];
    uint8_t rxbuf[NET_PKT_BUFFER_SIZE];
    size_t rxlen = 0U;
    uint64_t total_bytes = 0U;

    for (uint32_t round = 0; round < 2U; round++) {
        for (uint32_t i = 0; i < 10U; i++) {
            memset(frame, (int)(round * 10U + i + 1U), sizeof(frame));
            mock_deliver_rx(&m, frame, sizeof(frame), 0U, 0U);
        }

        TEST_ASSERT(e1000_pci_poll_rx(nic) > 0);
        for (uint32_t i = 0; i < 10U; i++) {
            rxlen = 0U;
            TEST_ASSERT(nic->base.net_ops->receive(&nic->base, rxbuf,
                                                   sizeof(rxbuf), &rxlen) == EOK);
            TEST_ASSERT(rxlen == sizeof(frame));
            memset(frame, (int)(round * 10U + i + 1U), sizeof(frame));
            TEST_ASSERT(memcmp(rxbuf, frame, sizeof(frame)) == 0);
            total_bytes += rxlen;
        }
        /* Queue drained; next poll sees no completed descriptors */
        TEST_ASSERT(e1000_pci_poll_rx(nic) == EOK);
    }

    net_stats_t stats;
    TEST_ASSERT(nic->base.net_ops->get_stats(&nic->base, &stats) == EOK);
    TEST_ASSERT(stats.rx_packets == 20U);
    TEST_ASSERT(stats.rx_bytes == total_bytes);
    TEST_ASSERT(stats.rx_errors == 0U);
    TEST_ASSERT(stats.rx_dropped == 0U);
}

static void test_receive_malformed_frames(void) {
    mock_e1000_t m;
    e1000_pci_io_ops_t ops;
    reset_env(&m, &ops);
    TEST_ASSERT(e1000_pci_init_with_ops(&ops) == EOK);

    e1000_pci_nic_t *nic = e1000_pci_get_nic(0U);
    uint8_t frame[64];

    /* CRC error bit set */
    memset(frame, 0x11U, sizeof(frame));
    mock_deliver_rx(&m, frame, sizeof(frame), 0U, 0x0BU);
    /* Frame split across descriptors (EOP missing) */
    mock_deliver_rx(&m, frame, sizeof(frame), 0U, 0U);
    mock_rx_ring(&m)[(m.rdh + E1000_NUM_RX_DESC - 1U) % E1000_NUM_RX_DESC].status =
        E1000_RXD_STAT_DD;

    TEST_ASSERT(e1000_pci_poll_rx(nic) > 0);
    net_stats_t stats;
    TEST_ASSERT(nic->base.net_ops->get_stats(&nic->base, &stats) == EOK);
    TEST_ASSERT(stats.rx_errors == 2U);
    TEST_ASSERT(stats.rx_packets == 0U);
}

static void test_link_down_init_and_toggle(void) {
    mock_e1000_t m;
    e1000_pci_io_ops_t ops;
    reset_env(&m, &ops);
    m.status = 0U; /* Link-up bit clear */
    TEST_ASSERT(e1000_pci_init_with_ops(&ops) == EOK);

    e1000_pci_nic_t *nic = e1000_pci_get_nic(0U);
    TEST_ASSERT(nic != NULL);
    TEST_ASSERT(!nic->link_up);
    TEST_ASSERT((nic->base.net_flags & NET_FLAG_UP) == 0U);
    TEST_ASSERT(nic->base.base.status == DEV_STATUS_OFFLINE);

    uint8_t frame[32];
    TEST_ASSERT(nic->base.net_ops->transmit(&nic->base, frame, sizeof(frame)) == -ENETDOWN);
    size_t rxlen = 0U;
    uint8_t rxbuf[NET_PKT_BUFFER_SIZE];
    TEST_ASSERT(nic->base.net_ops->receive(&nic->base, rxbuf, sizeof(rxbuf), &rxlen) == -ENETDOWN);

    TEST_ASSERT(nic->base.net_ops->set_link_state(&nic->base, true) == EOK);
    TEST_ASSERT((nic->base.net_flags & NET_FLAG_UP) != 0U);
    TEST_ASSERT(nic->base.base.status == DEV_STATUS_ONLINE);
    TEST_ASSERT(nic->base.net_ops->transmit(&nic->base, frame, sizeof(frame)) == EOK);

    TEST_ASSERT(nic->base.net_ops->set_link_state(&nic->base, false) == EOK);
    TEST_ASSERT((nic->base.net_flags & NET_FLAG_UP) == 0U);
    TEST_ASSERT(nic->base.base.status == DEV_STATUS_OFFLINE);
}

static void test_reset_timeout_and_invalid_rdh(void) {
    mock_e1000_t m;
    e1000_pci_io_ops_t ops;
    reset_env(&m, &ops);
    m.reset_stuck = true;
    TEST_ASSERT(e1000_pci_init_with_ops(&ops) == -ETIMEDOUT);
    TEST_ASSERT(m.saw_ctrl_rst);
    TEST_ASSERT(e1000_pci_get_nic_count() == 0U);

    reset_env(&m, &ops);
    TEST_ASSERT(e1000_pci_init_with_ops(&ops) == EOK);
    e1000_pci_nic_t *nic = e1000_pci_get_nic(0U);
    TEST_ASSERT(nic != NULL);

    /* Bus-fault all-ones read or out-of-range head must fail closed */
    m.rdh = 0xFFFFFFFFU;
    TEST_ASSERT(e1000_pci_poll_rx(nic) == -EIO);
    m.rdh = E1000_NUM_RX_DESC;
    TEST_ASSERT(e1000_pci_poll_rx(nic) == -EIO);

    /* Restore valid head and confirm poll_all drains queued RX frames */
    m.rdh = 0U;
    uint8_t frame[60];
    memset(frame, 0x5AU, sizeof(frame));
    mock_deliver_rx(&m, frame, sizeof(frame), 0U, 0U);
    e1000_pci_poll_all();
    net_stats_t stats;
    TEST_ASSERT(nic->base.net_ops->get_stats(&nic->base, &stats) == EOK);
    TEST_ASSERT(stats.rx_packets == 1U);
    TEST_ASSERT(stats.rx_errors == 0U);
}

static void test_ring_alloc_failure_no_leak(void) {
    mock_e1000_t m;
    e1000_pci_io_ops_t ops;
    reset_env(&m, &ops);

    /* Shrink heap so TX ring allocates but RX buffer allocation fails */
    static uint8_t tiny_arena[48 * 1024];
    kmalloc_init(tiny_arena, sizeof(tiny_arena));
    size_t free_before = kmalloc_get_free_bytes();
    TEST_ASSERT(e1000_pci_init_with_ops(&ops) == -ENOMEM);
    TEST_ASSERT(e1000_pci_get_nic_count() == 0U);
    TEST_ASSERT(kmalloc_get_free_bytes() == free_before);
}

int main(void) {
    test_invalid_args_and_host_enodev();
    test_probe_handshake_and_mac();
    test_mac_fallback_to_ral();
    test_transmit_and_reclaim();
    test_transmit_oversize_and_state_checks();
    test_transmit_exhaustion();
    test_receive_and_recycle();
    test_receive_malformed_frames();
    test_link_down_init_and_toggle();
    test_reset_timeout_and_invalid_rdh();
    test_ring_alloc_failure_no_leak();
    printf("unit_tests_e1000_pci: all tests passed\n");
    return 0;
}
