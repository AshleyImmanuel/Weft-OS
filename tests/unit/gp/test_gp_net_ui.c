#include "gp_test_harness.h"

int main(void) {
    printf("[test_gp_net_ui] Running U03 network settings UI tests...\n");
    gp_test_init_kernel_env();
    net_subsystem_init();

    net_device_t nd;
    net_mac_addr_t mac = { { 0x52, 0x54, 0x00, 0x12, 0x34, 0x56 } };
    assert(net_device_init(&nd, "eth0", &mac, 1500, 1000, NET_FLAG_UP | NET_FLAG_BROADCAST, NULL) == 0);
    nd.base.status = DEV_STATUS_ONLINE;
    assert(device_register(&nd.base) == 0);

    uid_t std_uid = UID_USER + 1;
    assert(identity_register_user(std_uid, GID_USER, "guest", "ZefitePass1!",
                                  IDENTITY_RIGHT_READ | IDENTITY_RIGHT_WRITE) == 0);

    gp_net_ui_t ui;
    assert(gp_net_ui_init(&ui) == 0);
    const gp_net_iface_view_t *eth0 = gp_net_ui_find_iface(&ui, "eth0");
    assert(eth0 != NULL && eth0->link_up == true);

    /* Non-net-admin caller rejected */
    assert(gp_net_ui_disconnect(&ui, std_uid, "eth0") == -EPERM);

    /* Admin disconnect -> updates actual device state & UI view */
    assert(gp_net_ui_disconnect(&ui, UID_ROOT, "eth0") == 0);
    eth0 = gp_net_ui_find_iface(&ui, "eth0");
    assert(eth0 != NULL && eth0->link_up == false);
    assert(nd.base.status == DEV_STATUS_OFFLINE);

    /* Reconnect & configure valid static IPv4 */
    assert(gp_net_ui_connect(&ui, UID_ROOT, "eth0") == 0);
    assert(gp_net_ui_configure_static(&ui, UID_ROOT, "eth0",
                                      "192.168.10.25", "255.255.255.0", "192.168.10.1") == 0);
    eth0 = gp_net_ui_find_iface(&ui, "eth0");
    assert(eth0 != NULL && eth0->link_up == true);
    assert(strcmp(eth0->ipv4_str, "192.168.10.25") == 0);
    assert(strcmp(eth0->subnet_str, "255.255.255.0") == 0);

    /* Invalid subnet mask & bad IPv4 fail with actionable error message */
    assert(gp_net_ui_configure_static(&ui, UID_ROOT, "eth0", "192.168.10.25", "255.0.255.0", "192.168.10.1") == -EINVAL);
    assert(gp_net_ui_configure_static(&ui, UID_ROOT, "eth0", "999.1.1.1", "255.255.255.0", NULL) == -EINVAL);
    assert(gp_net_ui_configure_static(&ui, UID_ROOT, "wlan9", "192.168.10.25", "255.255.255.0", NULL) == -ENODEV);

    printf("[test_gp_net_ui] ALL TESTS PASSED (1/1 suites)\n");
    return 0;
}
