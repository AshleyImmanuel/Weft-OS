#ifndef ZEFITE_INSTALLER_PART_SIMULATOR_H
#define ZEFITE_INSTALLER_PART_SIMULATOR_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/lib/sha256.h"
#include "zefite/installer/disk_inventory.h"
#include "zefite/installer/install_preview.h"

/* Disposable Image-Only Partition Simulator Magic ("ZSIM") */
#define INSTALLER_SIM_MAGIC 0x5A53494DU

/* Deterministic Simulator Fault Injection Points */
typedef enum installer_sim_fault {
    INSTALLER_SIM_FAULT_NONE = 0,
    INSTALLER_SIM_FAULT_WRITE_PROTECTED,
    INSTALLER_SIM_FAULT_IO_ON_PTABLE,
    INSTALLER_SIM_FAULT_IO_ON_ESP,
    INSTALLER_SIM_FAULT_IO_ON_PART_DATA,
    INSTALLER_SIM_FAULT_TRUNCATED_IMAGE
} installer_sim_fault_t;

/* Optional Pre-Write Sector Observer Hook (Used by R06 Undo Journal) */
typedef int (*installer_sim_pre_write_fn)(void *ctx,
                                          uint64_t lba,
                                          const uint8_t *current_sector_bytes);

/* Disposable In-Memory Image Simulator (Zero Physical Disk Operations) */
typedef struct installer_part_sim {
    uint32_t magic;
    uint8_t *image_buf;
    size_t   image_bytes;
    uint32_t sector_size;
    uint64_t total_sectors;
    bool     read_only;
    installer_sim_fault_t fault_point;

    uint32_t writes_attempted;
    uint32_t writes_committed;
    uint64_t bytes_written;
    uint64_t physical_disk_ops; /* INVARIANT: Always 0 */

    installer_sim_pre_write_fn pre_write_hook;
    void *pre_write_ctx;

    uint8_t  pre_image_sha256[SHA256_DIGEST_SIZE];
    uint8_t  post_image_sha256[SHA256_DIGEST_SIZE];
} installer_part_sim_t;

/* Simulator Lifecycle & Fault Injection */
int installer_sim_init(installer_part_sim_t *sim,
                       uint8_t *image_buf,
                       size_t image_bytes,
                       uint32_t sector_size);

int installer_sim_set_fault(installer_part_sim_t *sim,
                            installer_sim_fault_t fault);

int installer_sim_set_read_only(installer_part_sim_t *sim,
                                bool read_only);

int installer_sim_set_pre_write_hook(installer_part_sim_t *sim,
                                     installer_sim_pre_write_fn hook,
                                     void *ctx);

/* Low-Level Disposable Image Sector Primitives */
int installer_sim_read_sector(const installer_part_sim_t *sim,
                              uint64_t lba,
                              uint8_t out_sector[INSTALLER_SECTOR_SIZE]);

int installer_sim_write_sector(installer_part_sim_t *sim,
                               uint64_t lba,
                               const uint8_t sector_data[INSTALLER_SECTOR_SIZE],
                               bool is_ptable_write,
                               bool is_esp_write,
                               bool is_part_data_write);

/* Execute Planned Partitioning on Disposable Image Only */
int installer_sim_run_plan(installer_part_sim_t *sim,
                           const installer_plan_preview_t *preview,
                           installer_disk_inventory_t *out_post_inv);

#endif /* ZEFITE_INSTALLER_PART_SIMULATOR_H */
