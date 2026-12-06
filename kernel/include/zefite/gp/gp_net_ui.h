#ifndef ZEFITE_GP_NET_UI_H
#define ZEFITE_GP_NET_UI_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/identity.h"
#include "zefite/net/net.h"
#include "zefite/drivers/devmgr.h"

#define GP_NET_UI_MAX_IFACES 8U

typedef struct gp_net_iface_view {
    char name[DEVICE_NAME_MAX_LEN];
    char mac_str[20];
    char ipv4_str[20];
    char subnet_str[20];
    char gateway_str[20];
    bool link_up;
    bool is_loopback;
    uint32_t mtu;
    uint32_t link_speed_mbps;
    uint64_t rx_packets;
    uint64_t tx_packets;
} gp_net_iface_view_t;

typedef struct gp_net_ui {
    bool initialized;
    gp_net_iface_view_t ifaces[GP_NET_UI_MAX_IFACES];
    uint32_t iface_count;
    int last_error;
    char status_message[96];
} gp_net_ui_t;

int gp_net_ui_init(gp_net_ui_t *ui);
int gp_net_ui_refresh(gp_net_ui_t *ui);

int gp_net_ui_connect(gp_net_ui_t *ui, uid_t caller_uid, const char *ifname);
int gp_net_ui_disconnect(gp_net_ui_t *ui, uid_t caller_uid, const char *ifname);

int gp_net_ui_configure_static(gp_net_ui_t *ui,
                               uid_t caller_uid,
                               const char *ifname,
                               const char *ipv4_str,
                               const char *subnet_str,
                               const char *gateway_str);

const gp_net_iface_view_t *gp_net_ui_find_iface(const gp_net_ui_t *ui, const char *ifname);

#endif /* ZEFITE_GP_NET_UI_H */
