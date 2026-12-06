#include "zefite/gp/gp_net_ui.h"
#include "zefite/kstring.h"

static bool parse_ipv4_strict(const char *s, uint32_t *out_net_order) {
    if (!s || s[0] == '\0' || !out_net_order) {
        return false;
    }
    uint32_t octets[4] = {0, 0, 0, 0};
    int part = 0;
    int digits = 0;

    for (size_t i = 0; s[i] != '\0'; i++) {
        char c = s[i];
        if (c >= '0' && c <= '9') {
            octets[part] = octets[part] * 10U + (uint32_t)(c - '0');
            if (octets[part] > 255U) {
                return false;
            }
            digits++;
        } else if (c == '.') {
            if (digits == 0 || part >= 3) {
                return false;
            }
            part++;
            digits = 0;
        } else {
            return false;
        }
    }
    if (part != 3 || digits == 0) {
        return false;
    }
    *out_net_order = (octets[3] << 24) | (octets[2] << 16) | (octets[1] << 8) | octets[0];
    return true;
}

static bool is_valid_contiguous_netmask(uint32_t mask_net_order) {
    /* Convert little-endian wire layout octets to host-order 32-bit mask */
    uint32_t b0 = (mask_net_order & 0xFFU);
    uint32_t b1 = ((mask_net_order >> 8) & 0xFFU);
    uint32_t b2 = ((mask_net_order >> 16) & 0xFFU);
    uint32_t b3 = ((mask_net_order >> 24) & 0xFFU);
    uint32_t hmask = (b0 << 24) | (b1 << 16) | (b2 << 8) | b3;
    if (hmask == 0 || hmask == 0xFFFFFFFFU) {
        return false;
    }
    uint32_t inv = ~hmask;
    return (inv & (inv + 1U)) == 0;
}

static void fmt_ip(uint32_t ip_net, char *buf, size_t len) {
    ksnprintf(buf, len, "%u.%u.%u.%u",
              (uint32_t)(ip_net & 0xFFU),
              (uint32_t)((ip_net >> 8) & 0xFFU),
              (uint32_t)((ip_net >> 16) & 0xFFU),
              (uint32_t)((ip_net >> 24) & 0xFFU));
}

static net_device_t *lookup_net_device(const char *ifname) {
    if (!ifname || ifname[0] == '\0') {
        return NULL;
    }
    device_t *d = device_lookup_by_name(ifname);
    if (!d || d->dev_class != DEV_CLASS_NET) {
        return NULL;
    }
    return (net_device_t *)d;
}

int gp_net_ui_init(gp_net_ui_t *ui) {
    if (!ui) {
        return -EINVAL;
    }
    kmemset(ui, 0, sizeof(*ui));
    ui->initialized = true;
    int rc = gp_net_ui_refresh(ui);
    if (rc == 0) {
        kstrlcpy(ui->status_message, "Network settings synchronized", sizeof(ui->status_message));
    }
    return rc;
}

int gp_net_ui_refresh(gp_net_ui_t *ui) {
    if (!ui || !ui->initialized) {
        return -EINVAL;
    }

    device_t *devs[GP_NET_UI_MAX_IFACES];
    size_t count = 0;
    int rc = devmgr_find_by_class(DEV_CLASS_NET, devs, GP_NET_UI_MAX_IFACES, &count);
    if (rc != 0) {
        ui->last_error = rc;
        kstrlcpy(ui->status_message, "Failed to query network devices", sizeof(ui->status_message));
        return rc;
    }

    ui->iface_count = 0;
    kmemset(ui->ifaces, 0, sizeof(ui->ifaces));
    for (size_t i = 0; i < count && i < GP_NET_UI_MAX_IFACES; i++) {
        const net_device_t *nd = (const net_device_t *)devs[i];
        gp_net_iface_view_t *v = &ui->ifaces[ui->iface_count++];
        kstrlcpy(v->name, nd->base.name, sizeof(v->name));
        net_mac_format(&nd->mac, v->mac_str, sizeof(v->mac_str));
        fmt_ip(nd->ipv4_addr, v->ipv4_str, sizeof(v->ipv4_str));
        fmt_ip(nd->ipv4_subnet, v->subnet_str, sizeof(v->subnet_str));
        fmt_ip(nd->ipv4_gateway, v->gateway_str, sizeof(v->gateway_str));
        v->link_up = ((nd->net_flags & NET_FLAG_UP) != 0) &&
                     (nd->base.status == DEV_STATUS_ONLINE);
        v->is_loopback = (nd->net_flags & NET_FLAG_LOOPBACK) != 0;
        v->mtu = nd->mtu;
        v->link_speed_mbps = nd->link_speed_mbps;
        v->rx_packets = nd->stats.rx_packets;
        v->tx_packets = nd->stats.tx_packets;
    }
    return 0;
}

static int set_iface_link(gp_net_ui_t *ui, uid_t caller_uid, const char *ifname, bool up) {
    if (!ui || !ui->initialized || !ifname) {
        return -EINVAL;
    }
    if (!identity_has_rights(caller_uid, IDENTITY_RIGHT_NET_ADMIN)) {
        ui->last_error = -EPERM;
        kstrlcpy(ui->status_message, "Permission denied: net_admin right required", sizeof(ui->status_message));
        return -EPERM;
    }
    net_device_t *nd = lookup_net_device(ifname);
    if (!nd) {
        ui->last_error = -ENODEV;
        kstrlcpy(ui->status_message, "Interface not found", sizeof(ui->status_message));
        return -ENODEV;
    }

    if (nd->net_ops && nd->net_ops->set_link_state) {
        int rc = nd->net_ops->set_link_state(nd, up);
        if (rc != 0) {
            ui->last_error = rc;
            ksnprintf(ui->status_message, sizeof(ui->status_message), "Driver rejected link change (%d)", rc);
            return rc;
        }
    }
    if (up) {
        nd->net_flags |= NET_FLAG_UP;
        nd->base.status = DEV_STATUS_ONLINE;
    } else {
        nd->net_flags &= ~NET_FLAG_UP;
        nd->base.status = DEV_STATUS_OFFLINE;
    }
    ui->last_error = 0;
    ksnprintf(ui->status_message, sizeof(ui->status_message), "%s %s",
              ifname, up ? "connected" : "disconnected");
    return gp_net_ui_refresh(ui);
}

int gp_net_ui_connect(gp_net_ui_t *ui, uid_t caller_uid, const char *ifname) {
    return set_iface_link(ui, caller_uid, ifname, true);
}

int gp_net_ui_disconnect(gp_net_ui_t *ui, uid_t caller_uid, const char *ifname) {
    return set_iface_link(ui, caller_uid, ifname, false);
}

int gp_net_ui_configure_static(gp_net_ui_t *ui,
                               uid_t caller_uid,
                               const char *ifname,
                               const char *ipv4_str,
                               const char *subnet_str,
                               const char *gateway_str) {
    if (!ui || !ui->initialized || !ifname || !ipv4_str || !subnet_str) {
        return -EINVAL;
    }
    if (!identity_has_rights(caller_uid, IDENTITY_RIGHT_NET_ADMIN)) {
        ui->last_error = -EPERM;
        kstrlcpy(ui->status_message, "Permission denied: net_admin right required", sizeof(ui->status_message));
        return -EPERM;
    }

    net_device_t *nd = lookup_net_device(ifname);
    if (!nd) {
        ui->last_error = -ENODEV;
        kstrlcpy(ui->status_message, "Interface not found", sizeof(ui->status_message));
        return -ENODEV;
    }

    uint32_t ip = 0, mask = 0, gw = 0;
    if (!parse_ipv4_strict(ipv4_str, &ip) || ip == 0 || ip == IPV4_ADDR_BROADCAST) {
        ui->last_error = -EINVAL;
        kstrlcpy(ui->status_message, "Invalid IPv4 address format or reserved address", sizeof(ui->status_message));
        return -EINVAL;
    }
    if (!parse_ipv4_strict(subnet_str, &mask) || !is_valid_contiguous_netmask(mask)) {
        ui->last_error = -EINVAL;
        kstrlcpy(ui->status_message, "Invalid subnet mask: contiguous CIDR mask required", sizeof(ui->status_message));
        return -EINVAL;
    }
    if (gateway_str && gateway_str[0] != '\0') {
        if (!parse_ipv4_strict(gateway_str, &gw) || gw == 0 || gw == IPV4_ADDR_BROADCAST) {
            ui->last_error = -EINVAL;
            kstrlcpy(ui->status_message, "Invalid default gateway IPv4 address", sizeof(ui->status_message));
            return -EINVAL;
        }
    }

    int rc = net_device_set_ipv4(nd, ip, mask, gw);
    if (rc != 0) {
        ui->last_error = rc;
        ksnprintf(ui->status_message, sizeof(ui->status_message), "Failed to apply IPv4 (%d)", rc);
        return rc;
    }
    ui->last_error = 0;
    ksnprintf(ui->status_message, sizeof(ui->status_message), "Configured %s (%s)", ifname, ipv4_str);
    return gp_net_ui_refresh(ui);
}

const gp_net_iface_view_t *gp_net_ui_find_iface(const gp_net_ui_t *ui, const char *ifname) {
    if (!ui || !ifname) {
        return NULL;
    }
    for (uint32_t i = 0; i < ui->iface_count; i++) {
        if (kstrcmp(ui->ifaces[i].name, ifname) == 0) {
            return &ui->ifaces[i];
        }
    }
    return NULL;
}
