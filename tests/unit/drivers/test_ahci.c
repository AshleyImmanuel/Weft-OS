#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/mm/heap.h"
#include "zefite/drivers/device.h"
#include "zefite/drivers/ahci.h"
#include "zefite/live/live_policy.h"

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while(0)

void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }

static uint8_t g_heap_pool[512 * 1024];

typedef struct mock_ahci_hba {
    bool     identify_fails;
    bool     no_lba48;
    uint32_t cap;
    uint32_t ghc;
    uint32_t pi;
    struct {
        uint32_t clb;
        uint32_t clbu;
        uint32_t fb;
        uint32_t fbu;
        uint32_t is;
        uint32_t cmd;
        uint32_t tfd;
        uint32_t sig;
        uint32_t ssts;
        uint32_t serr;
        uint32_t ci;
        uint32_t sig_on_fre; /* signature latched once FIS receive is enabled */
    } ports[2];
    uint8_t disk[64 * AHCI_SECTOR_SIZE];
} mock_ahci_hba_t;

static void mock_execute_port0(mock_ahci_hba_t *h) {
    uint64_t clb = ((uint64_t)h->ports[0].clbu << 32) | h->ports[0].clb;
    const ahci_cmd_header_t *hdr = (const ahci_cmd_header_t *)(uintptr_t)clb;
    uint64_t ctbl = ((uint64_t)hdr->ctbau << 32) | hdr->ctba;
    const ahci_cmd_table_t *tbl = (const ahci_cmd_table_t *)(uintptr_t)ctbl;
    const ahci_fis_reg_h2d_t *fis = (const ahci_fis_reg_h2d_t *)tbl->cfis;

    uint64_t dba = ((uint64_t)tbl->prdt[0].dbau << 32) | tbl->prdt[0].dba;
    uint8_t *buf = (uint8_t *)(uintptr_t)dba;
    uint64_t lba = ((uint64_t)fis->lba5 << 40) | ((uint64_t)fis->lba4 << 32) |
                   ((uint64_t)fis->lba3 << 24) | ((uint64_t)fis->lba2 << 16) |
                   ((uint64_t)fis->lba1 << 8)  | (uint64_t)fis->lba0;
    uint16_t count = (uint16_t)(((uint16_t)fis->counth << 8) | fis->countl);

    if (fis->command == AHCI_ATA_CMD_IDENTIFY && h->identify_fails) {
        h->ports[0].tfd |= AHCI_PxTFD_ERR;
    } else if (fis->command == AHCI_ATA_CMD_IDENTIFY) {
        uint16_t *id = (uint16_t *)buf;
        memset(id, 0, AHCI_SECTOR_SIZE);
        id[AHCI_ID_WORD_CMDSET2] = h->no_lba48 ? 0U : (uint16_t)AHCI_ID_CMDSET2_LBA48;
        id[100] = 64U; /* 64 sectors */
        const char *model = "ZEFITE-SATA-MOCK";
        for (size_t i = 0; i < 8; i++) {
            id[27 + i] = (uint16_t)(((uint16_t)model[i * 2] << 8) | (uint8_t)model[i * 2 + 1]);
        }
    } else if (fis->command == AHCI_ATA_CMD_READ_EXT) {
        memcpy(buf, &h->disk[lba * AHCI_SECTOR_SIZE], (size_t)count * AHCI_SECTOR_SIZE);
    } else if (fis->command == AHCI_ATA_CMD_WRITE_EXT) {
        memcpy(&h->disk[lba * AHCI_SECTOR_SIZE], buf, (size_t)count * AHCI_SECTOR_SIZE);
    }

    h->ports[0].ci = 0U;
}

static uint32_t mock_ahci_read32(void *ctx, uint32_t offset) {
    mock_ahci_hba_t *h = (mock_ahci_hba_t *)ctx;
    if (offset == AHCI_REG_CAP) return h->cap;
    if (offset == AHCI_REG_GHC) return h->ghc;
    if (offset == AHCI_REG_PI)  return h->pi;
    if (offset >= 0x100U && offset < 0x200U) {
        uint32_t p = (offset - 0x100U) / 0x80U;
        uint32_t r = (offset - 0x100U) % 0x80U;
        if (r == AHCI_PORT_CLB)  return h->ports[p].clb;
        if (r == AHCI_PORT_CLBU) return h->ports[p].clbu;
        if (r == AHCI_PORT_FB)   return h->ports[p].fb;
        if (r == AHCI_PORT_FBU)  return h->ports[p].fbu;
        if (r == AHCI_PORT_IS)   return h->ports[p].is;
        if (r == AHCI_PORT_CMD)  return h->ports[p].cmd;
        if (r == AHCI_PORT_TFD)  return h->ports[p].tfd;
        if (r == AHCI_PORT_SIG)  return h->ports[p].sig;
        if (r == AHCI_PORT_SSTS) return h->ports[p].ssts;
        if (r == AHCI_PORT_SERR) return h->ports[p].serr;
        if (r == AHCI_PORT_CI)   return h->ports[p].ci;
    }
    return 0U;
}

static void mock_ahci_write32(void *ctx, uint32_t offset, uint32_t val) {
    mock_ahci_hba_t *h = (mock_ahci_hba_t *)ctx;
    if (offset == AHCI_REG_GHC) {
        h->ghc = val;
        return;
    }
    if (offset >= 0x100U && offset < 0x200U) {
        uint32_t p = (offset - 0x100U) / 0x80U;
        uint32_t r = (offset - 0x100U) % 0x80U;
        if (r == AHCI_PORT_CLB)  h->ports[p].clb = val;
        else if (r == AHCI_PORT_CLBU) h->ports[p].clbu = val;
        else if (r == AHCI_PORT_FB)   h->ports[p].fb = val;
        else if (r == AHCI_PORT_FBU)  h->ports[p].fbu = val;
        else if (r == AHCI_PORT_IS)   h->ports[p].is &= ~val;
        else if (r == AHCI_PORT_SERR) h->ports[p].serr &= ~val;
        else if (r == AHCI_PORT_CMD) {
            h->ports[p].cmd = val;
            if ((val & AHCI_PxCMD_ST) != 0U) h->ports[p].cmd |= AHCI_PxCMD_CR;
            else h->ports[p].cmd &= ~AHCI_PxCMD_CR;
            if ((val & AHCI_PxCMD_FRE) != 0U) {
                h->ports[p].cmd |= AHCI_PxCMD_FR;
                if (h->ports[p].sig == AHCI_SIG_INVALID) {
                    h->ports[p].sig = h->ports[p].sig_on_fre;
                }
            } else {
                h->ports[p].cmd &= ~AHCI_PxCMD_FR;
            }
        } else if (r == AHCI_PORT_CI) {
            h->ports[p].ci = val;
            if (p == 0 && val == 1U) {
                mock_execute_port0(h);
            }
        }
    }
}

static void test_ahci_invalid_args(void) {
    ahci_mmio_ops_t bad = { NULL, mock_ahci_write32, NULL };
    TEST_ASSERT(ahci_init_with_ops(0ULL, &bad) == -EINVAL);
    TEST_ASSERT(ahci_init_with_ops(0xFEBD0000ULL, NULL) == -EINVAL);
    TEST_ASSERT(ahci_init_with_ops(0xFEBD0000ULL, &bad) == -EINVAL);
    TEST_ASSERT(ahci_get_drive(0) == NULL);
}

static void mock_hba_init(mock_ahci_hba_t *hba) {
    memset(hba, 0, sizeof(*hba));
    hba->cap = AHCI_CAP_S64A | 1U; /* 64-bit DMA, 2 ports */
    hba->pi  = 0x03U;              /* Port 0 and Port 1 implemented */
    hba->ports[0].ssts = AHCI_SSTS_DET_PRESENT | AHCI_SSTS_IPM_ACTIVE;
    /* Firmware handed the port over with FIS receive off: PxSIG not yet valid. */
    hba->ports[0].sig  = AHCI_SIG_INVALID;
    hba->ports[0].sig_on_fre = AHCI_SIG_ATA;
    hba->ports[1].ssts = 0U;       /* Port 1 empty */
    hba->ports[1].sig  = AHCI_SIG_INVALID;
    hba->ports[1].sig_on_fre = AHCI_SIG_INVALID;
}

static void test_ahci_probe_read_write_and_ro_guard(void) {
    device_subsystem_init();
    mock_ahci_hba_t hba;
    mock_hba_init(&hba);
    memcpy(&hba.disk[2U * AHCI_SECTOR_SIZE], "ZEFITE-AHCI-OK", 14);

    ahci_mmio_ops_t ops = { mock_ahci_read32, mock_ahci_write32, &hba };
    TEST_ASSERT(ahci_init_with_ops(0xFEBD0000ULL, &ops) == EOK);
    TEST_ASSERT((hba.ghc & AHCI_GHC_AE) != 0U);
    TEST_ASSERT(ahci_get_drive_count() == 1U);

    ahci_drive_t *drv = ahci_get_drive(0);
    TEST_ASSERT(drv != NULL && drv->present);
    TEST_ASSERT(drv->total_sectors == 64ULL);
    TEST_ASSERT(strcmp(drv->model, "ZEFITE-SATA-MOCK") == 0);

    device_t *dev = device_acquire_by_name("ahci0");
    TEST_ASSERT(dev != NULL);

    uint8_t rbuf[AHCI_SECTOR_SIZE];
    size_t nread = 0;
    TEST_ASSERT(device_read(dev, 2ULL * AHCI_SECTOR_SIZE, rbuf, AHCI_SECTOR_SIZE, &nread) == EOK);
    TEST_ASSERT(nread == AHCI_SECTOR_SIZE);
    TEST_ASSERT(memcmp(rbuf, "ZEFITE-AHCI-OK", 14) == 0);

    /* Unaligned access rejected */
    TEST_ASSERT(device_read(dev, 1ULL, rbuf, AHCI_SECTOR_SIZE, &nread) == -EINVAL);

    /* Write and verify readback */
    uint8_t wbuf[AHCI_SECTOR_SIZE];
    memset(wbuf, 0x5A, sizeof(wbuf));
    size_t nwritten = 0;
    TEST_ASSERT(device_write(dev, 3ULL * AHCI_SECTOR_SIZE, wbuf, AHCI_SECTOR_SIZE, &nwritten) == EOK);
    TEST_ASSERT(nwritten == AHCI_SECTOR_SIZE);
    TEST_ASSERT(device_flush(dev) == EOK);

    memset(rbuf, 0, sizeof(rbuf));
    TEST_ASSERT(device_read(dev, 3ULL * AHCI_SECTOR_SIZE, rbuf, AHCI_SECTOR_SIZE, &nread) == EOK);
    TEST_ASSERT(memcmp(rbuf, wbuf, AHCI_SECTOR_SIZE) == 0);

    /* Read-only live-policy flag blocks writes */
    dev->flags |= DEV_FLAG_READONLY;
    TEST_ASSERT(device_write(dev, 3ULL * AHCI_SECTOR_SIZE, wbuf, AHCI_SECTOR_SIZE, &nwritten) == -EROFS);

    device_release(dev);
    ahci_reset();
}

static void test_ahci_bounds_and_multi_chunk(void) {
    device_subsystem_init();
    mock_ahci_hba_t hba;
    mock_hba_init(&hba);
    ahci_mmio_ops_t ops = { mock_ahci_read32, mock_ahci_write32, &hba };
    TEST_ASSERT(ahci_init_with_ops(0xFEBD0000ULL, &ops) == EOK);
    TEST_ASSERT(ahci_get_drive_count() == 1U);
    device_t *dev = &ahci_get_drive(0)->base;
    const device_ops_t *dops = ahci_get_ops();
    const uint64_t disk_bytes = 64ULL * AHCI_SECTOR_SIZE;

    /* 16 sectors exceed the 8-sector bounce buffer and need two commands. */
    static uint8_t wbuf[16U * AHCI_SECTOR_SIZE];
    static uint8_t rbuf[16U * AHCI_SECTOR_SIZE];
    for (size_t i = 0; i < sizeof(wbuf); i++) {
        wbuf[i] = (uint8_t)(i * 7U + 3U);
    }
    size_t n = 0;
    TEST_ASSERT(dops->write(dev, 10ULL * AHCI_SECTOR_SIZE, wbuf, sizeof(wbuf), &n) == EOK);
    TEST_ASSERT(n == sizeof(wbuf));
    TEST_ASSERT(memcmp(&hba.disk[10U * AHCI_SECTOR_SIZE], wbuf, sizeof(wbuf)) == 0);
    memset(rbuf, 0, sizeof(rbuf));
    TEST_ASSERT(dops->read(dev, 10ULL * AHCI_SECTOR_SIZE, rbuf, sizeof(rbuf), &n) == EOK);
    TEST_ASSERT(n == sizeof(rbuf));
    TEST_ASSERT(memcmp(rbuf, wbuf, sizeof(rbuf)) == 0);

    /* Reads straddling the end are truncated; reads past the end return nothing. */
    TEST_ASSERT(dops->read(dev, 63ULL * AHCI_SECTOR_SIZE, rbuf, 2U * AHCI_SECTOR_SIZE, &n) == EOK);
    TEST_ASSERT(n == AHCI_SECTOR_SIZE);
    TEST_ASSERT(dops->read(dev, disk_bytes, rbuf, AHCI_SECTOR_SIZE, &n) == EOK);
    TEST_ASSERT(n == 0U);
    TEST_ASSERT(dops->read(dev, 0ULL, rbuf, AHCI_SECTOR_SIZE + 1U, &n) == -EINVAL);

    /* Writes past the end, including offsets that would wrap offset + count, are refused. */
    TEST_ASSERT(dops->write(dev, 63ULL * AHCI_SECTOR_SIZE, wbuf, 2U * AHCI_SECTOR_SIZE, &n) == -ENOSPC);
    TEST_ASSERT(n == 0U);
    TEST_ASSERT(dops->write(dev, disk_bytes, wbuf, AHCI_SECTOR_SIZE, &n) == -ENOSPC);
    const uint64_t wrap_offset = UINT64_MAX - (AHCI_SECTOR_SIZE - 1U);
    TEST_ASSERT(dops->write(dev, wrap_offset, wbuf, AHCI_SECTOR_SIZE, &n) == -ENOSPC);
    TEST_ASSERT(dops->write(dev, AHCI_SECTOR_SIZE, wbuf,
                            (size_t)(SIZE_MAX - (AHCI_SECTOR_SIZE - 1U)), &n) == -ENOSPC);
    TEST_ASSERT(dops->read(dev, AHCI_SECTOR_SIZE, rbuf, 0U, &n) == EOK);
    TEST_ASSERT(n == 0U);

    ahci_reset();
}

static void test_ahci_probe_failures_stop_port(void) {
    mock_ahci_hba_t hba;
    ahci_mmio_ops_t ops = { mock_ahci_read32, mock_ahci_write32, &hba };

    device_subsystem_init();
    mock_hba_init(&hba);
    hba.identify_fails = true;
    TEST_ASSERT(ahci_init_with_ops(0xFEBD0000ULL, &ops) == EOK);
    TEST_ASSERT(ahci_get_drive_count() == 0U);
    TEST_ASSERT((hba.ports[0].cmd & (AHCI_PxCMD_ST | AHCI_PxCMD_CR)) == 0U);
    TEST_ASSERT(device_acquire_by_name("ahci0") == NULL);
    ahci_reset();

    device_subsystem_init();
    mock_hba_init(&hba);
    hba.no_lba48 = true;
    TEST_ASSERT(ahci_init_with_ops(0xFEBD0000ULL, &ops) == EOK);
    TEST_ASSERT(ahci_get_drive_count() == 0U);
    TEST_ASSERT((hba.ports[0].cmd & (AHCI_PxCMD_ST | AHCI_PxCMD_CR)) == 0U);
    ahci_reset();

    /* ATAPI is not handled: a signature already latched is refused before any setup. */
    device_subsystem_init();
    mock_hba_init(&hba);
    hba.ports[0].sig = AHCI_SIG_ATAPI;
    TEST_ASSERT(ahci_init_with_ops(0xFEBD0000ULL, &ops) == EOK);
    TEST_ASSERT(ahci_get_drive_count() == 0U);
    TEST_ASSERT(hba.ports[0].clb == 0U && hba.ports[0].clbu == 0U);
    ahci_reset();

    /* ATAPI reported only after FIS receive starts: port is stopped again. */
    device_subsystem_init();
    mock_hba_init(&hba);
    hba.ports[0].sig_on_fre = AHCI_SIG_ATAPI;
    TEST_ASSERT(ahci_init_with_ops(0xFEBD0000ULL, &ops) == EOK);
    TEST_ASSERT(ahci_get_drive_count() == 0U);
    TEST_ASSERT((hba.ports[0].cmd & (AHCI_PxCMD_ST | AHCI_PxCMD_FRE | AHCI_PxCMD_FR)) == 0U);
    ahci_reset();

    /* Device never posts its signature. */
    device_subsystem_init();
    mock_hba_init(&hba);
    hba.ports[0].sig_on_fre = AHCI_SIG_INVALID;
    TEST_ASSERT(ahci_init_with_ops(0xFEBD0000ULL, &ops) == EOK);
    TEST_ASSERT(ahci_get_drive_count() == 0U);
    TEST_ASSERT((hba.ports[0].cmd & (AHCI_PxCMD_ST | AHCI_PxCMD_FRE)) == 0U);
    ahci_reset();

    /* Without CAP.S64A, DMA pages above 4 GiB must not be handed to the HBA. */
    device_subsystem_init();
    mock_hba_init(&hba);
    hba.cap &= ~AHCI_CAP_S64A;
    TEST_ASSERT(ahci_init_with_ops(0xFEBD0000ULL, &ops) == EOK);
    /* The host test pool's address decides which outcome is correct. */
    bool pool_above_4g = ((uint64_t)(uintptr_t)g_heap_pool + sizeof(g_heap_pool)) > 0x100000000ULL;
    if (pool_above_4g) {
        TEST_ASSERT(ahci_get_drive_count() == 0U);
        TEST_ASSERT(hba.ports[0].clb == 0U && hba.ports[0].clbu == 0U);
    } else {
        TEST_ASSERT(ahci_get_drive_count() == 1U);
    }
    ahci_reset();
}

int main(void) {
    printf("=== Zefite OS Unit Test Suite: AHCI SATA HBA Driver ===\n");
    kmalloc_init(g_heap_pool, sizeof(g_heap_pool));
    device_subsystem_init();
    test_ahci_invalid_args();
    test_ahci_probe_read_write_and_ro_guard();
    test_ahci_bounds_and_multi_chunk();
    test_ahci_probe_failures_stop_port();
    printf("[PASS] unit_tests_ahci\n");
    return 0;
}
