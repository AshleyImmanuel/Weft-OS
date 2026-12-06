#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include "zefite/kernel.h"
#include "zefite/image_builder.h"

/* Avoid <time.h> which pulls MinGW _timeval.h and collides with zefite/net/socket.h timeval */
extern long clock(void);
#define HOST_CLOCKS_PER_SEC 1000.0

void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

static uint8_t g_heap[4 * 1024 * 1024];

int main(void) {
    printf("[test_gp_baseline_metrics] Running U13 GP footprint & performance baseline...\n");
    kmalloc_init(g_heap, sizeof(g_heap));
    device_subsystem_init();
    devmgr_init();
    identity_init();
    app_registry_init();

    long t0 = clock();

    /* 1. Reference image footprint measurement */
    image_builder_config_t icfg;
    image_builder_config_init_default(&icfg);
    const uint8_t dummy_k[4096] = { 0x5A, 0x45, 0x46 };
    icfg.kernel_payload = dummy_k;
    icfg.kernel_payload_size = sizeof(dummy_k);
    size_t disk_bytes = (size_t)icfg.total_sectors * icfg.sector_size;
    uint8_t *disk = (uint8_t *)malloc(disk_bytes);
    assert(disk != NULL);
    image_manifest_info_t img_info;
    assert(image_builder_create(&icfg, disk, disk_bytes, &img_info) == 0);

    long t_img = clock();

    app_contract_version_t host_os;
    app_contract_version_init(&host_os, 1, 0, 0);
    pkg_txn_store_t *store = (pkg_txn_store_t *)calloc(1, sizeof(pkg_txn_store_t));
    assert(store != NULL);
    assert(pkg_txn_store_init(store, CAP_ARCH_X86_64, &host_os) == 0);

    pkg_footprint_report_t fp;
    assert(pkg_accounting_measure(store, NULL, &img_info, &fp) == 0);
    assert(fp.within_gp_30gb_ceiling == true);
    assert(fp.gp_clean_installed_total_bytes <= 10ULL * 1024ULL * 1024ULL * 1024ULL);

    /* 2. Settings + desktop render benchmark (100 frames at 800x600) */
    surface_t surf;
    settings_app_t settings;
    assert(surface_create(&surf, 800, 600, PIXEL_FORMAT_BGRA8888) == 0);
    assert(settings_init(&settings) == 0);

    long t_r0 = clock();
    for (int f = 0; f < 100; f++) {
        assert(settings_render(&settings, &surf) == 0);
    }
    long t_r1 = clock();

    double img_ms = ((double)(t_img - t0) * 1000.0) / HOST_CLOCKS_PER_SEC;
    double render_100_ms = ((double)(t_r1 - t_r0) * 1000.0) / HOST_CLOCKS_PER_SEC;

    printf("[test_gp_baseline_metrics] Methodology: host x86_64 clock() timing, clean 32MiB MBR+ext2 image\n");
    printf("[test_gp_baseline_metrics] gp_clean_total=%lluB image_alloc=%lluB within_30GB=%d\n",
           (unsigned long long)fp.gp_clean_installed_total_bytes,
           (unsigned long long)fp.image_allocated_bytes,
           fp.within_gp_30gb_ceiling ? 1 : 0);
    printf("[test_gp_baseline_metrics] image_build_ms=%.2f settings_100frames_ms=%.2f\n",
           img_ms, render_100_ms);

    surface_destroy(&surf);
    free(store);
    free(disk);
    printf("[test_gp_baseline_metrics] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
