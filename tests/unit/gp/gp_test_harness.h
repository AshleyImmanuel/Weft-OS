#ifndef ZEFITE_GP_TEST_HARNESS_H
#define ZEFITE_GP_TEST_HARNESS_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/kernel.h"

void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

#define GP_MOCK_FRAMES 512
static uint8_t g_gp_phys_pool[GP_MOCK_FRAMES * 4096] __attribute__((aligned(4096)));
static uint8_t g_gp_bitmap[GP_MOCK_FRAMES / 8];
static uint8_t g_gp_heap_pool[8 * 1024 * 1024];

static inline void gp_test_init_kernel_env(void) {
    pmm_init(g_gp_bitmap, GP_MOCK_FRAMES);
    pmm_set_base_address((uint64_t)g_gp_phys_pool);
    for (int i = 1; i < GP_MOCK_FRAMES; i++) {
        pmm_free_frame((uint64_t)g_gp_phys_pool + (uint64_t)i * PAGE_SIZE);
    }
    kmalloc_init(g_gp_heap_pool, sizeof(g_gp_heap_pool));
    vmm_init(NULL);
    aspace_init_subsystem();
    timer_init(100);
    thread_init_subsystem();
    process_init_subsystem();
    device_subsystem_init();
    devmgr_init();
    identity_init();
    app_registry_init();
}

#endif /* ZEFITE_GP_TEST_HARNESS_H */
