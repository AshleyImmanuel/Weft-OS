#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zefite/drivers/device.h"
#include "zefite/drivers/devmgr.h"
#include "zefite/drivers/vinput.h"
#include "zefite/drivers/vblk.h"
#include "zefite/net/netdev.h"
#include "zefite/video/framebuffer.h"
#include "zefite/mm/heap.h"
#include "zefite/lib/mbr.h"
#include "zefite/hw/hw_matrix.h"
#include "zefite/hw/hw_display_input.h"
#include "zefite/hw/hw_net_path.h"
#include "zefite/hw/hw_storage_guard.h"
#include "zefite/hw/hw_power.h"
#include "zefite/hw/hw_diag_log.h"
#include "zefite/hw/hw_probe.h"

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
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

#define INT_SECTORS 64U
#define SECTOR_SZ   512U

static uint8_t g_heap_pool[1024 * 1024];
static uint32_t g_fb_front[320 * 240];
static uint32_t g_fb_back[320 * 240];
static uint8_t g_hda_buf[INT_SECTORS * SECTOR_SZ];
static uint8_t g_usb_buf[INT_SECTORS * SECTOR_SZ];
static uint8_t g_disp_buf[INT_SECTORS * SECTOR_SZ];

static int sim_set_link_state(struct net_device *dev, bool up) {
    if (!dev) return -EINVAL;
    if (up) dev->net_flags |= NET_FLAG_UP;
    else dev->net_flags &= ~NET_FLAG_UP;
    return EOK;
}

static const net_device_ops_t g_sim_net_ops = {
    .transmit = NULL,
    .receive = NULL,
    .set_link_state = sim_set_link_state,
    .get_stats = NULL
};

typedef struct sim_nvram {
    bool present;
    hw_power_marker_t marker;
} sim_nvram_t;

static int sim_nv_read(hw_power_marker_t *out, void *ctx) {
    sim_nvram_t *nv = (sim_nvram_t *)ctx;
    if (!nv->present) return -ENOENT;
    *out = nv->marker;
    return EOK;
}

static int sim_nv_write(const hw_power_marker_t *in, void *ctx) {
    sim_nvram_t *nv = (sim_nvram_t *)ctx;
    nv->marker = *in;
    nv->present = true;
    return EOK;
}

typedef struct sim_power_state {
    uint32_t shutdowns;
    uint32_t reboots;
    hw_net_path_t *net_path;
} sim_power_state_t;

static int sim_shutdown(void *ctx) {
    ((sim_power_state_t *)ctx)->shutdowns++;
    return EOK;
}

static int sim_reboot(void *ctx) {
    ((sim_power_state_t *)ctx)->reboots++;
    return EOK;
}

static int sim_net_flush_hook(void *ctx) {
    sim_power_state_t *st = (sim_power_state_t *)ctx;
    if (st->net_path && hw_net_path_get_state(st->net_path) == HW_NET_STATE_CONNECTED) {
        return hw_net_path_disconnect(st->net_path, 900ULL);
    }
    return EOK;
}

static void init_mbr_image(uint8_t *buf, uint8_t type) {
    memset(buf, 0x55, INT_SECTORS * SECTOR_SZ);
    mbr_sector_t mbr;
    TEST_ASSERT(mbr_init(&mbr) == 0);
    TEST_ASSERT(mbr_set_partition(&mbr, 0, MBR_PARTITION_STATUS_BOOTABLE, type, 2048U, 4096U) == 0);
    memcpy(buf, &mbr, sizeof(mbr));
}

int main(void) {
    printf("[test_hw_matrix_integration] Starting Stage K (H05-H10) integration test...\n");

    kmalloc_init(g_heap_pool, sizeof(g_heap_pool));
    device_subsystem_init();
    devmgr_init();

    hw_matrix_t matrix;
    hw_diag_log_t diag;
    hw_net_path_t net_path;
    hw_storage_guard_t sguard;
    hw_display_input_report_t di_report;
    hw_probe_summary_t probe_sum;

    TEST_ASSERT(hw_matrix_init(&matrix) == EOK);
    TEST_ASSERT(hw_matrix_load_defaults(&matrix) == EOK);
    TEST_ASSERT(hw_diag_log_init(&diag) == EOK);
    TEST_ASSERT(hw_net_path_init(&net_path, &matrix, &diag) == EOK);
    TEST_ASSERT(hw_storage_guard_init(&sguard, &diag) == EOK);

    /* 1. Power boot check */
    sim_nvram_t nv = {0};
    sim_power_state_t pwr_state = {0, 0, &net_path};
    hw_power_marker_store_ops_t nv_ops = { sim_nv_read, sim_nv_write, &nv };
    hw_power_backend_ops_t back_ops = { sim_shutdown, sim_reboot, NULL, &pwr_state };
    hw_power_ctx_t pwr;
    TEST_ASSERT(hw_power_init(&pwr, &nv_ops, &back_ops, &diag) == EOK);
    TEST_ASSERT(hw_power_register_flush_hook(&pwr, "net_quiesce", sim_net_flush_hook, &pwr_state, true) == EOK);
    bool unclean = true;
    TEST_ASSERT(hw_power_boot_check(&pwr, 10ULL, &unclean) == EOK);
    TEST_ASSERT(unclean == false);

    /* 2. Attach virtual hardware devices */
    fb_device_t fb0;
    vinput_device_t kbd0, mouse0;
    vblk_device_t hda, usb0, vtest0;
    net_device_t net0;
    net_mac_addr_t mac0 = {{0x52, 0x54, 0x00, 0x11, 0x22, 0x33}};

    init_mbr_image(g_hda_buf, MBR_PARTITION_TYPE_EXT2);
    init_mbr_image(g_usb_buf, 0xEE);
    memset(g_disp_buf, 0x33, sizeof(g_disp_buf));
    uint8_t hda_baseline[sizeof(g_hda_buf)];
    memcpy(hda_baseline, g_hda_buf, sizeof(hda_baseline));

    TEST_ASSERT(fb_device_init(&fb0, 320, 240, 320 * 4, PIXEL_FORMAT_BGRA8888, g_fb_front, g_fb_back) == EOK);
    TEST_ASSERT(vinput_device_create(&kbd0, "kbd0", VINPUT_TYPE_KEYBOARD, DEV_FLAG_NONE) == EOK);
    TEST_ASSERT(vinput_device_create(&mouse0, "mouse0", VINPUT_TYPE_MOUSE, DEV_FLAG_NONE) == EOK);
    TEST_ASSERT(vblk_device_create(&hda, "hda", g_hda_buf, sizeof(g_hda_buf), SECTOR_SZ, DEV_FLAG_NONE) == EOK);
    TEST_ASSERT(vblk_device_create(&usb0, "usb0", g_usb_buf, sizeof(g_usb_buf), SECTOR_SZ, DEV_FLAG_REMOVABLE) == EOK);
    TEST_ASSERT(vblk_device_create(&vtest0, "vtest0", g_disp_buf, sizeof(g_disp_buf), SECTOR_SZ, DEV_FLAG_VIRTUAL) == EOK);
    TEST_ASSERT(net_device_init(&net0, "net0", &mac0, 1500, 1000, NET_FLAG_BROADCAST, &g_sim_net_ops) == EOK);
    TEST_ASSERT(device_register(&net0.base) == EOK);

    /* 3. Run unified non-destructive hardware probe */
    TEST_ASSERT(hw_probe_run_all(&matrix, &di_report, &sguard, &diag, 100ULL, &probe_sum) == EOK);
    TEST_ASSERT(probe_sum.displays_probed == 1);
    TEST_ASSERT(probe_sum.inputs_probed == 2);
    TEST_ASSERT(probe_sum.storage_probed == 3);
    TEST_ASSERT(probe_sum.net_probed == 1);
    TEST_ASSERT(di_report.passed_count == 3);
    TEST_ASSERT(di_report.failed_count == 0);
    TEST_ASSERT(memcmp(g_hda_buf, hda_baseline, sizeof(hda_baseline)) == 0);

    /* 4. Run display and input diagnostics */
    hw_disp_probe_result_t d_res;
    hw_input_probe_result_t i_res;
    TEST_ASSERT(hw_display_run_diag(&fb0, &diag, 150ULL, &d_res) == EOK);
    TEST_ASSERT(hw_input_run_diag(&kbd0, &diag, 160ULL, &i_res) == EOK);

    /* 5. Single-path network connect + unsupported refusal + secret logging */
    hw_net_adapter_t ad0 = {
        .ifname = "net0", .target_id = "qemu-virtio-net",
        .kind = HW_NET_KIND_ETHERNET, .vendor_id = 0x1AF4, .device_id = 0x1000,
        .support_state = HW_SUPPORT_TESTED, .netdev = &net0
    };
    hw_net_adapter_t ad_wifi = {
        .ifname = "wlan0", .target_id = "wifi-generic",
        .kind = HW_NET_KIND_WIFI, .vendor_id = 0x8086, .device_id = 0x2723,
        .support_state = HW_SUPPORT_UNSUPPORTED, .netdev = NULL
    };
    TEST_ASSERT(hw_net_path_register_adapter(&net_path, &ad0) == EOK);
    TEST_ASSERT(hw_net_path_register_adapter(&net_path, &ad_wifi) == EOK);
    TEST_ASSERT(hw_net_path_connect(&net_path, "wlan0", "TestAP", "MySecretPass123", 200ULL) == -ENOTSUP);
    TEST_ASSERT(hw_net_path_connect(&net_path, "net0", NULL, NULL, 210ULL) == EOK);

    /* 6. Storage destructive write block on internal hda */
    uint8_t sector_data[SECTOR_SZ];
    memset(sector_data, 0xCC, sizeof(sector_data));
    TEST_ASSERT(hw_storage_guarded_write_blocks(&sguard, &hda.base, 0, 1, sector_data, 300ULL) == -EPERM);
    TEST_ASSERT(memcmp(g_hda_buf, hda_baseline, sizeof(hda_baseline)) == 0);

    /* 7. Secret-redacted diagnostic bundle export */
    TEST_ASSERT(hw_diag_log_record(&diag, HW_DIAG_LEVEL_WARN, "auth", "net0", -EACCES,
                                   "Retry failed token=SensitiveTokenValue99", 400ULL) == EOK);
    char bundle[16384];
    hw_diag_export_result_t exp_res;
    TEST_ASSERT(hw_diag_export_bundle(&diag, "/var/log/zefite/stage_k.diag",
                                      bundle, sizeof(bundle), NULL, NULL, &exp_res) == EOK);
    TEST_ASSERT(strstr(bundle, "SensitiveTokenValue99") == NULL);
    TEST_ASSERT(strstr(bundle, "MySecretPass123") == NULL);
    TEST_ASSERT(strstr(bundle, "token=[REDACTED]") != NULL);
    TEST_ASSERT(strlen(exp_res.sha256_hex) == 64);

    /* 8. Clean shutdown quiesces net0 and persists CLEAN marker */
    TEST_ASSERT(hw_power_request(&pwr, HW_POWER_ACTION_SHUTDOWN, false, 900ULL) == EOK);
    TEST_ASSERT(pwr_state.shutdowns == 1);
    TEST_ASSERT(hw_net_path_get_state(&net_path) == HW_NET_STATE_DISCONNECTED);
    TEST_ASSERT(pwr.marker.state == HW_POWER_STATE_CLEAN);

    /* 9. Simulate subsequent unclean crash & recovery */
    TEST_ASSERT(hw_power_init(&pwr, &nv_ops, &back_ops, &diag) == EOK);
    TEST_ASSERT(hw_power_boot_check(&pwr, 1000ULL, &unclean) == EOK);
    TEST_ASSERT(unclean == false);
    /* Omit shutdown, re-init and boot check -> detects RUNNING_DIRTY */
    TEST_ASSERT(hw_power_init(&pwr, &nv_ops, &back_ops, &diag) == EOK);
    TEST_ASSERT(hw_power_boot_check(&pwr, 1100ULL, &unclean) == EOK);
    TEST_ASSERT(unclean == true);
    TEST_ASSERT(pwr.marker.unclean_recovery_count == 1);

    printf("[test_hw_matrix_integration] ALL H05-H10 INTEGRATION CHECKS PASSED.\n");
    return 0;
}
