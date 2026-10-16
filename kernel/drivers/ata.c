#include "zefite/drivers/ata.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/kstring.h"
#include "zefite/sync.h"

#define ATA_PRIMARY_IO      0x1F0
#define ATA_PRIMARY_CTRL    0x3F6
#define ATA_SECONDARY_IO    0x170
#define ATA_SECONDARY_CTRL  0x376

#define ATA_REG_DATA        0
#define ATA_REG_ERROR       1
#define ATA_REG_FEATURES    1
#define ATA_REG_SECCOUNT    2
#define ATA_REG_LBA_LO      3
#define ATA_REG_LBA_MID     4
#define ATA_REG_LBA_HI      5
#define ATA_REG_DEVICE      6
#define ATA_REG_STATUS      7
#define ATA_REG_COMMAND     7

#define ATA_SR_BSY          0x80
#define ATA_SR_DRDY         0x40
#define ATA_SR_DF           0x20
#define ATA_SR_DRQ          0x08
#define ATA_SR_ERR          0x01

#define ATA_CMD_READ_PIO     0x20
#define ATA_CMD_WRITE_PIO    0x30
#define ATA_CMD_READ_PIO_EXT 0x24
#define ATA_CMD_WRITE_PIO_EXT 0x34
#define ATA_CMD_IDENTIFY     0xEC
#define ATA_CMD_FLUSH        0xE7

#define ATA_TIMEOUT_CYCLES   100000

static ata_drive_t g_ata_drives[4];
static size_t g_ata_drive_count = 0;
static spinlock_t g_ata_lock;

#if defined(ZEFITE_HOST_TEST)
static uint8_t* g_ata_mock_bufs[4] = {NULL, NULL, NULL, NULL};
static size_t g_ata_mock_sizes[4] = {0, 0, 0, 0};

void ata_set_mock_buffer(uint8_t drive_index, void* buf, size_t size) {
    if (drive_index < 4) {
        g_ata_mock_bufs[drive_index] = (uint8_t*)buf;
        g_ata_mock_sizes[drive_index] = size;
        if (g_ata_drives[drive_index].is_present && size > 0) {
            g_ata_drives[drive_index].total_sectors = size / ATA_SECTOR_SIZE;
            g_ata_drives[drive_index].base.block_info.total_sectors = size / ATA_SECTOR_SIZE;
        }
    }
}
#endif

#if !defined(ZEFITE_HOST_TEST)

static void ata_io_wait(uint16_t ctrl_base) {
    inb(ctrl_base);
    inb(ctrl_base);
    inb(ctrl_base);
    inb(ctrl_base);
}

static int ata_poll_status(uint16_t io_base, uint8_t mask_set, uint8_t mask_clear) {
    for (uint32_t i = 0; i < ATA_TIMEOUT_CYCLES; i++) {
        uint8_t status = inb(io_base + ATA_REG_STATUS);
        if (status & ATA_SR_ERR) {
            return -EIO;
        }
        if (status & ATA_SR_DF) {
            return -EIO;
        }
        if ((status & mask_clear) == 0 && (mask_set == 0 || (status & mask_set) != 0)) {
            return EOK;
        }
        pause();
    }
    return -EAGAIN;
}

static int ata_read_sector_pio(ata_drive_t* drive, uint64_t lba, void* buf) {
    uint16_t io = drive->io_base;
    uint16_t ctrl = drive->ctrl_base;

    /* Select drive */
    outb(io + ATA_REG_DEVICE, (drive->drive_index == 0 ? 0xE0 : 0xF0) | ((lba >> 24) & 0x0F));
    ata_io_wait(ctrl);

    outb(io + ATA_REG_SECCOUNT, 1);
    outb(io + ATA_REG_LBA_LO, (uint8_t)(lba & 0xFF));
    outb(io + ATA_REG_LBA_MID, (uint8_t)((lba >> 8) & 0xFF));
    outb(io + ATA_REG_LBA_HI, (uint8_t)((lba >> 16) & 0xFF));
    outb(io + ATA_REG_COMMAND, ATA_CMD_READ_PIO);

    int err = ata_poll_status(io, ATA_SR_DRQ, ATA_SR_BSY);
    if (err != EOK) {
        return err;
    }

    uint16_t* ptr = (uint16_t*)buf;
    for (int i = 0; i < 256; i++) {
        ptr[i] = inw(io + ATA_REG_DATA);
    }

    return EOK;
}

static int ata_write_sector_pio(ata_drive_t* drive, uint64_t lba, const void* buf) {
    uint16_t io = drive->io_base;
    uint16_t ctrl = drive->ctrl_base;

    /* Select drive */
    outb(io + ATA_REG_DEVICE, (drive->drive_index == 0 ? 0xE0 : 0xF0) | ((lba >> 24) & 0x0F));
    ata_io_wait(ctrl);

    outb(io + ATA_REG_SECCOUNT, 1);
    outb(io + ATA_REG_LBA_LO, (uint8_t)(lba & 0xFF));
    outb(io + ATA_REG_LBA_MID, (uint8_t)((lba >> 8) & 0xFF));
    outb(io + ATA_REG_LBA_HI, (uint8_t)((lba >> 16) & 0xFF));
    outb(io + ATA_REG_COMMAND, ATA_CMD_WRITE_PIO);

    int err = ata_poll_status(io, ATA_SR_DRQ, ATA_SR_BSY);
    if (err != EOK) {
        return err;
    }

    const uint16_t* ptr = (const uint16_t*)buf;
    for (int i = 0; i < 256; i++) {
        outw(io + ATA_REG_DATA, ptr[i]);
    }

    outb(io + ATA_REG_COMMAND, ATA_CMD_FLUSH);
    return ata_poll_status(io, 0, ATA_SR_BSY);
}

#endif /* !defined(ZEFITE_HOST_TEST) */

static int ata_dev_read(device_t* dev, uint64_t offset, void* buf, size_t count, size_t* bytes_read) {
    if (!dev || !buf || !bytes_read) {
        return -EINVAL;
    }
    ata_drive_t* drive = (ata_drive_t*)dev;
    if (!drive->is_present) {
        return -ENODEV;
    }

    uint64_t total_bytes = drive->total_sectors * ATA_SECTOR_SIZE;
    if (offset >= total_bytes) {
        *bytes_read = 0;
        return EOK;
    }
    if (offset + count > total_bytes) {
        count = (size_t)(total_bytes - offset);
    }

    uint64_t start_sector = offset / ATA_SECTOR_SIZE;
    size_t sector_offset = (size_t)(offset % ATA_SECTOR_SIZE);
    size_t remaining = count;
    uint8_t* dest = (uint8_t*)buf;

    uint8_t sector_buf[ATA_SECTOR_SIZE];

    spinlock_acquire(&g_ata_lock);

    while (remaining > 0) {
#if defined(ZEFITE_HOST_TEST)
        uint8_t d_idx = drive->drive_index;
        if (d_idx < 4 && g_ata_mock_bufs[d_idx] && (start_sector + 1) * ATA_SECTOR_SIZE <= g_ata_mock_sizes[d_idx]) {
            kmemcpy(sector_buf, g_ata_mock_bufs[d_idx] + (start_sector * ATA_SECTOR_SIZE), ATA_SECTOR_SIZE);
        } else {
            kmemset(sector_buf, 0, ATA_SECTOR_SIZE);
        }
#else
        int err = ata_read_sector_pio(drive, start_sector, sector_buf);
        if (err != EOK) {
            spinlock_release(&g_ata_lock);
            return err;
        }
#endif
        size_t to_copy = ATA_SECTOR_SIZE - sector_offset;
        if (to_copy > remaining) {
            to_copy = remaining;
        }

        kmemcpy(dest, sector_buf + sector_offset, to_copy);

        dest += to_copy;
        remaining -= to_copy;
        start_sector++;
        sector_offset = 0;
    }

    spinlock_release(&g_ata_lock);

    *bytes_read = count;
    return EOK;
}

static int ata_dev_write(device_t* dev, uint64_t offset, const void* buf, size_t count, size_t* bytes_written) {
    if (!dev || !buf || !bytes_written) {
        return -EINVAL;
    }
    ata_drive_t* drive = (ata_drive_t*)dev;
    if (!drive->is_present) {
        return -ENODEV;
    }

    uint64_t total_bytes = drive->total_sectors * ATA_SECTOR_SIZE;
    if (offset >= total_bytes || offset + count > total_bytes) {
        return -ENOSPC;
    }

    uint64_t start_sector = offset / ATA_SECTOR_SIZE;
    size_t sector_offset = (size_t)(offset % ATA_SECTOR_SIZE);
    size_t remaining = count;
    const uint8_t* src = (const uint8_t*)buf;

    uint8_t sector_buf[ATA_SECTOR_SIZE];

    spinlock_acquire(&g_ata_lock);

    while (remaining > 0) {
        size_t to_write = ATA_SECTOR_SIZE - sector_offset;
        if (to_write > remaining) {
            to_write = remaining;
        }

        /* If sub-sector write, read-modify-write */
        if (sector_offset != 0 || to_write < ATA_SECTOR_SIZE) {
#if defined(ZEFITE_HOST_TEST)
            uint8_t d_idx = drive->drive_index;
            if (d_idx < 4 && g_ata_mock_bufs[d_idx] && (start_sector + 1) * ATA_SECTOR_SIZE <= g_ata_mock_sizes[d_idx]) {
                kmemcpy(sector_buf, g_ata_mock_bufs[d_idx] + (start_sector * ATA_SECTOR_SIZE), ATA_SECTOR_SIZE);
            } else {
                kmemset(sector_buf, 0, ATA_SECTOR_SIZE);
            }
#else
            int err = ata_read_sector_pio(drive, start_sector, sector_buf);
            if (err != EOK) {
                spinlock_release(&g_ata_lock);
                return err;
            }
#endif
            kmemcpy(sector_buf + sector_offset, src, to_write);
#if defined(ZEFITE_HOST_TEST)
            if (d_idx < 4 && g_ata_mock_bufs[d_idx] && (start_sector + 1) * ATA_SECTOR_SIZE <= g_ata_mock_sizes[d_idx]) {
                kmemcpy(g_ata_mock_bufs[d_idx] + (start_sector * ATA_SECTOR_SIZE), sector_buf, ATA_SECTOR_SIZE);
            }
#else
            err = ata_write_sector_pio(drive, start_sector, sector_buf);
            if (err != EOK) {
                spinlock_release(&g_ata_lock);
                return err;
            }
#endif
        } else {
            /* Full sector write */
            kmemcpy(sector_buf, src, ATA_SECTOR_SIZE);
#if defined(ZEFITE_HOST_TEST)
            uint8_t d_idx = drive->drive_index;
            if (d_idx < 4 && g_ata_mock_bufs[d_idx] && (start_sector + 1) * ATA_SECTOR_SIZE <= g_ata_mock_sizes[d_idx]) {
                kmemcpy(g_ata_mock_bufs[d_idx] + (start_sector * ATA_SECTOR_SIZE), sector_buf, ATA_SECTOR_SIZE);
            }
#else
            int err = ata_write_sector_pio(drive, start_sector, sector_buf);
            if (err != EOK) {
                spinlock_release(&g_ata_lock);
                return err;
            }
#endif
        }

        src += to_write;
        remaining -= to_write;
        start_sector++;
        sector_offset = 0;
    }

    spinlock_release(&g_ata_lock);

    *bytes_written = count;
    return EOK;
}

static int ata_dev_flush(device_t* dev) {
    if (!dev) {
        return -EINVAL;
    }
#if !defined(ZEFITE_HOST_TEST)
    ata_drive_t* drive = (ata_drive_t*)dev;
    if (!drive->is_present) {
        return -ENODEV;
    }
    spinlock_acquire(&g_ata_lock);
    outb(drive->io_base + ATA_REG_COMMAND, ATA_CMD_FLUSH);
    int err = ata_poll_status(drive->io_base, 0, ATA_SR_BSY);
    spinlock_release(&g_ata_lock);
    return err;
#else
    return EOK;
#endif
}

static const device_ops_t g_ata_ops = {
    .open = NULL,
    .close = NULL,
    .read = ata_dev_read,
    .write = ata_dev_write,
    .ioctl = NULL,
    .flush = ata_dev_flush
};

int ata_probe_drive(uint16_t io_base, uint16_t ctrl_base, uint8_t drive_index, ata_drive_t* out_drive, const char* dev_name) {
    if (!out_drive || !dev_name) {
        return -EINVAL;
    }

    kmemset(out_drive, 0, sizeof(*out_drive));
    out_drive->io_base = io_base;
    out_drive->ctrl_base = ctrl_base;
    out_drive->drive_index = drive_index;

#if !defined(ZEFITE_HOST_TEST)
    /* Select drive */
    outb(io_base + ATA_REG_DEVICE, drive_index == 0 ? 0xA0 : 0xB0);
    ata_io_wait(ctrl_base);

    outb(io_base + ATA_REG_SECCOUNT, 0);
    outb(io_base + ATA_REG_LBA_LO, 0);
    outb(io_base + ATA_REG_LBA_MID, 0);
    outb(io_base + ATA_REG_LBA_HI, 0);
    outb(io_base + ATA_REG_COMMAND, ATA_CMD_IDENTIFY);

    uint8_t status = inb(io_base + ATA_REG_STATUS);
    if (status == 0 || status == 0xFF) {
        /* No drive present */
        return -ENODEV;
    }

    int err = ata_poll_status(io_base, ATA_SR_DRQ, ATA_SR_BSY);
    if (err != EOK) {
        return -ENODEV;
    }

    uint16_t identify_buf[256];
    for (int i = 0; i < 256; i++) {
        identify_buf[i] = inw(io_base + ATA_REG_DATA);
    }

    /* Word 60-61 contains 28-bit sector count */
    uint32_t sectors_28 = ((uint32_t)identify_buf[61] << 16) | identify_buf[60];
    out_drive->total_sectors = sectors_28;
    out_drive->is_lba48 = false;

    /* Check if LBA48 is supported (word 83 bit 10) */
    if (identify_buf[83] & (1 << 10)) {
        uint64_t sectors_48 = ((uint64_t)identify_buf[103] << 48) |
                              ((uint64_t)identify_buf[102] << 32) |
                              ((uint64_t)identify_buf[101] << 16) |
                              (uint64_t)identify_buf[100];
        if (sectors_48 > 0) {
            out_drive->total_sectors = sectors_48;
            out_drive->is_lba48 = true;
        }
    }
#else
    /* Mock geometry for host testing */
    out_drive->total_sectors = 65536; /* 32 MB */
    out_drive->is_lba48 = false;
#endif

    out_drive->is_present = true;
    kstrlcpy(out_drive->base.name, dev_name, DEVICE_NAME_MAX_LEN);
    out_drive->base.dev_class = DEV_CLASS_BLOCK;
    out_drive->base.flags = DEV_FLAG_NONE;
    out_drive->base.ops = &g_ata_ops;
    out_drive->base.block_info.sector_size = ATA_SECTOR_SIZE;
    out_drive->base.block_info.total_sectors = out_drive->total_sectors;
    out_drive->base.block_info.block_size = ATA_SECTOR_SIZE;

    return device_register(&out_drive->base);
}

int ata_subsystem_init(void) {
    spinlock_init(&g_ata_lock);
    g_ata_drive_count = 0;

    /* Probe Primary Master */
    int err = ata_probe_drive(ATA_PRIMARY_IO, ATA_PRIMARY_CTRL, 0, &g_ata_drives[0], "hda");
    if (err == EOK) {
        g_ata_drive_count++;
    }

    /* Probe Primary Slave */
    err = ata_probe_drive(ATA_PRIMARY_IO, ATA_PRIMARY_CTRL, 1, &g_ata_drives[1], "hdb");
    if (err == EOK) {
        g_ata_drive_count++;
    }

    return EOK;
}
