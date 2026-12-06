#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zefite/drivers/device.h"
#include "zefite/drivers/devmgr.h"
#include "zefite/drivers/virtio_net.h"
#include "zefite/hw/hw_matrix.h"
#include "zefite/hw/hw_diag_log.h"
#include "zefite/hw/hw_net_path.h"

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while (0)

static bool g_fail_next_link_up = false;

static int mock_set_link_state(struct net_device *dev, bool up) {
    if (!dev) {
        return -EINVAL;
    }
    if (up && g_fail_next_link_up) {
        return -EIO;
    }
    if (up) {
        dev->net_flags |= NET_FLAG_UP;
    } else {
        dev->net_flags &= ~NET_FLAG_UP;
    }
    return EOK;
}

static const net_device_ops_t g_mock_net_ops = {
    .transmit = NULL,
    .receive = NULL,
    .set_link_state = mock_set_link_state,
    .get_stats = NULL
};

static void setup_env(void) {
    device_subsystem_init();
    devmgr_init();
    g_fail_next_link_up = false;
}

static void test_single_path_and_unsupported_refusal(void) {
    setup_env();
    hw_matrix_t matrix;
    hw_diag_log_t diag;
    hw_net_path_t net_path;
    TEST_ASSERT(hw_matrix_init(&matrix) == EOK);
    TEST_ASSERT(hw_matrix_load_defaults(&matrix) == EOK);
    TEST_ASSERT(hw_diag_log_init(&diag) == EOK);
    TEST_ASSERT(hw_net_path_init(&net_path, &matrix, &diag) == EOK);

    net_device_t nic0;
    net_device_t wifi_unsupported;
    net_device_t nic1;
    net_mac_addr_t mac0 = {{0x52, 0x54, 0x00, 0x12, 0x34, 0x01}};
    net_mac_addr_t mac1 = {{0x52, 0x54, 0x00, 0x12, 0x34, 0x02}};
    TEST_ASSERT(net_device_init(&nic0, "net0", &mac0, 1500, 1000, NET_FLAG_BROADCAST, &g_mock_net_ops) == EOK);
    TEST_ASSERT(net_device_init(&nic1, "eth1", &mac1, 1500, 1000, NET_FLAG_BROADCAST, &g_mock_net_ops) == EOK);
    memset(&wifi_unsupported, 0, sizeof(wifi_unsupported));

    hw_net_adapter_t ad_nic0 = {
        .ifname = "net0",
        .target_id = "qemu-virtio-net",
        .kind = HW_NET_KIND_ETHERNET,
        .vendor_id = 0x1AF4,
        .device_id = 0x1000,
        .support_state = HW_SUPPORT_TESTED,
        .netdev = &nic0
    };
    hw_net_adapter_t ad_wifi = {
        .ifname = "wlan0",
        .target_id = "wifi-generic",
        .kind = HW_NET_KIND_WIFI,
        .vendor_id = 0x8086,
        .device_id = 0x2723,
        .support_state = HW_SUPPORT_UNSUPPORTED,
        .netdev = NULL
    };
    hw_net_adapter_t ad_nic1 = {
        .ifname = "eth1",
        .target_id = "qemu-virtio-net",
        .kind = HW_NET_KIND_ETHERNET,
        .vendor_id = 0x1AF4,
        .device_id = 0x1000,
        .support_state = HW_SUPPORT_TESTED,
        .netdev = &nic1
    };

    TEST_ASSERT(hw_net_path_register_adapter(&net_path, &ad_nic0) == EOK);
    TEST_ASSERT(hw_net_path_register_adapter(&net_path, &ad_wifi) == EOK);
    TEST_ASSERT(hw_net_path_register_adapter(&net_path, &ad_nic1) == EOK);

    /* Unsupported Wi-Fi path must refuse cleanly */
    TEST_ASSERT(hw_net_path_connect(&net_path, "wlan0", "LabNet", "secretpass123", 100ULL) == -ENOTSUP);
    TEST_ASSERT(hw_net_path_get_state(&net_path) == HW_NET_STATE_DISCONNECTED);

    /* Connect primary path net0 */
    TEST_ASSERT(hw_net_path_connect(&net_path, "net0", NULL, NULL, 200ULL) == EOK);
    TEST_ASSERT(hw_net_path_get_state(&net_path) == HW_NET_STATE_CONNECTED);
    TEST_ASSERT(strcmp(hw_net_path_active_ifname(&net_path), "net0") == 0);
    TEST_ASSERT((nic0.net_flags & NET_FLAG_UP) != 0);

    /* Concurrent second path must be rejected with -EBUSY */
    TEST_ASSERT(hw_net_path_connect(&net_path, "eth1", NULL, NULL, 210ULL) == -EBUSY);
    TEST_ASSERT(strcmp(hw_net_path_active_ifname(&net_path), "net0") == 0);

    /* Disconnect net0, then connect eth1 */
    TEST_ASSERT(hw_net_path_disconnect(&net_path, 220ULL) == EOK);
    TEST_ASSERT(hw_net_path_get_state(&net_path) == HW_NET_STATE_DISCONNECTED);
    TEST_ASSERT((nic0.net_flags & NET_FLAG_UP) == 0);
    TEST_ASSERT(hw_net_path_connect(&net_path, "eth1", NULL, NULL, 230ULL) == EOK);
    TEST_ASSERT(strcmp(hw_net_path_active_ifname(&net_path), "eth1") == 0);
}

static void test_link_drop_error_and_secret_redaction(void) {
    setup_env();
    hw_matrix_t matrix;
    hw_diag_log_t diag;
    hw_net_path_t net_path;
    TEST_ASSERT(hw_matrix_init(&matrix) == EOK);
    TEST_ASSERT(hw_diag_log_init(&diag) == EOK);
    TEST_ASSERT(hw_net_path_init(&net_path, &matrix, &diag) == EOK);

    net_device_t nic0;
    net_mac_addr_t mac0 = {{0x52, 0x54, 0x00, 0xAA, 0xBB, 0x01}};
    TEST_ASSERT(net_device_init(&nic0, "net0", &mac0, 1500, 1000, NET_FLAG_BROADCAST, &g_mock_net_ops) == EOK);

    hw_net_adapter_t ad_wifi_test = {
        .ifname = "wlan_sup0",
        .target_id = "",
        .kind = HW_NET_KIND_WIFI,
        .support_state = HW_SUPPORT_PARTIAL,
        .netdev = &nic0
    };
    TEST_ASSERT(hw_net_path_register_adapter(&net_path, &ad_wifi_test) == EOK);

    /* Short PSK rejected */
    TEST_ASSERT(hw_net_path_connect(&net_path, "wlan_sup0", "CorpSSID", "123", 300ULL) == -EINVAL);

    /* Valid Wi-Fi connect: verify PSK never appears in diagnostic log */
    const char *raw_psk = "UltraSecretWifiPassphrase99";
    TEST_ASSERT(hw_net_path_connect(&net_path, "wlan_sup0", "CorpSSID", raw_psk, 310ULL) == EOK);
    TEST_ASSERT(hw_net_path_get_state(&net_path) == HW_NET_STATE_CONNECTED);

    for (size_t i = 0; i < hw_diag_log_count(&diag); i++) {
        hw_diag_entry_t entry;
        TEST_ASSERT(hw_diag_log_get_entry(&diag, i, &entry) == EOK);
        TEST_ASSERT(strstr(entry.message, raw_psk) == NULL);
    }

    /* Unexpected link drop detected via health check */
    nic0.net_flags &= ~NET_FLAG_UP;
    TEST_ASSERT(hw_net_path_check_health(&net_path, 320ULL) == -ENETDOWN);
    TEST_ASSERT(hw_net_path_get_state(&net_path) == HW_NET_STATE_LINK_DOWN);
    TEST_ASSERT(net_path.link_drops == 1);

    /* Reconnect blocked until recovery */
    TEST_ASSERT(hw_net_path_connect(&net_path, "wlan_sup0", "CorpSSID", raw_psk, 330ULL) == -EALREADY);
    TEST_ASSERT(hw_net_path_recover(&net_path, 340ULL) == EOK);
    TEST_ASSERT(hw_net_path_get_state(&net_path) == HW_NET_STATE_DISCONNECTED);

    /* Driver link_up failure -> ERROR -> recover */
    g_fail_next_link_up = true;
    TEST_ASSERT(hw_net_path_connect(&net_path, "wlan_sup0", "CorpSSID", raw_psk, 350ULL) == -EIO);
    TEST_ASSERT(hw_net_path_get_state(&net_path) == HW_NET_STATE_ERROR);
    TEST_ASSERT(hw_net_path_recover(&net_path, 360ULL) == EOK);
    TEST_ASSERT(hw_net_path_get_state(&net_path) == HW_NET_STATE_DISCONNECTED);
}

int main(void) {
    printf("[test_hw_net_path] Running H07 single-path NIC/Wi-Fi state machine tests...\n");
    test_single_path_and_unsupported_refusal();
    test_link_drop_error_and_secret_redaction();
    printf("[test_hw_net_path] ALL TESTS PASSED.\n");
    return 0;
}
