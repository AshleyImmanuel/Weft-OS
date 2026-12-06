#include "zefite/hw/hw_net_path.h"
#include "zefite/lib/kstring.h"

static int find_adapter_idx_unlocked(const hw_net_path_t *ctx, const char *ifname) {
    if (!ctx || !ifname || ifname[0] == '\0') {
        return -1;
    }
    for (size_t i = 0; i < ctx->adapter_count; i++) {
        if (ctx->adapters[i].registered &&
            kstrcmp(ctx->adapters[i].ifname, ifname) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static void log_net_event(hw_net_path_t *ctx,
                          hw_diag_level_t level,
                          const char *ifname,
                          int err,
                          const char *msg,
                          uint64_t now_ms) {
    if (ctx && ctx->diag) {
        hw_diag_log_record(ctx->diag, level, "net_path", ifname ? ifname : "none",
                           err, msg, now_ms);
    }
}

int hw_net_path_init(hw_net_path_t *ctx, hw_matrix_t *matrix, hw_diag_log_t *diag) {
    if (!ctx) {
        return -EINVAL;
    }
    kmemset(ctx, 0, sizeof(*ctx));
    spinlock_init(&ctx->lock);
    ctx->active_index = -1;
    ctx->state = HW_NET_STATE_DISCONNECTED;
    ctx->matrix = matrix;
    ctx->diag = diag;
    ctx->initialized = true;
    return EOK;
}

int hw_net_path_register_adapter(hw_net_path_t *ctx, const hw_net_adapter_t *adapter) {
    if (!ctx || !ctx->initialized || !adapter || adapter->ifname[0] == '\0') {
        return -EINVAL;
    }

    spinlock_acquire(&ctx->lock);
    int existing = find_adapter_idx_unlocked(ctx, adapter->ifname);
    if (existing >= 0) {
        ctx->adapters[existing] = *adapter;
        ctx->adapters[existing].registered = true;
        spinlock_release(&ctx->lock);
        return EOK;
    }
    if (ctx->adapter_count >= HW_NET_MAX_ADAPTERS) {
        spinlock_release(&ctx->lock);
        return -ENOSPC;
    }
    ctx->adapters[ctx->adapter_count] = *adapter;
    ctx->adapters[ctx->adapter_count].registered = true;
    ctx->adapter_count++;
    spinlock_release(&ctx->lock);
    return EOK;
}

int hw_net_path_connect(hw_net_path_t *ctx,
                        const char *ifname,
                        const char *ssid_opt,
                        const char *psk_opt,
                        uint64_t now_ms) {
    if (!ctx || !ctx->initialized || !ifname || ifname[0] == '\0') {
        return -EINVAL;
    }

    spinlock_acquire(&ctx->lock);

    /* Enforce strictly 1 active NIC/Wi-Fi path at a time */
    if (ctx->active_index >= 0 &&
        (ctx->state == HW_NET_STATE_CONNECTED || ctx->state == HW_NET_STATE_CONNECTING)) {
        spinlock_release(&ctx->lock);
        log_net_event(ctx, HW_DIAG_LEVEL_WARN, ifname, -EBUSY,
                      "Rejected connect: another network path is already active", now_ms);
        return -EBUSY;
    }

    if (ctx->state == HW_NET_STATE_ERROR || ctx->state == HW_NET_STATE_LINK_DOWN) {
        spinlock_release(&ctx->lock);
        return -EALREADY;
    }

    int idx = find_adapter_idx_unlocked(ctx, ifname);
    if (idx < 0) {
        spinlock_release(&ctx->lock);
        return -ENOENT;
    }

    hw_net_adapter_t *ad = &ctx->adapters[idx];
    ctx->connect_attempts++;
    ctx->last_transition_ms = now_ms;

    hw_support_state_t eff_state = ad->support_state;
    if (ctx->matrix && ad->target_id[0] != '\0') {
        hw_support_state_t mstate = eff_state;
        if (hw_matrix_check_supported(ctx->matrix, ad->target_id, &mstate) == -ENOTSUP) {
            eff_state = HW_SUPPORT_UNSUPPORTED;
        }
    }

    if (eff_state == HW_SUPPORT_UNSUPPORTED || ad->kind == HW_NET_KIND_UNKNOWN) {
        ctx->last_error = -ENOTSUP;
        ctx->error_count++;
        kstrlcpy(ctx->last_detail, "Adapter unsupported by hardware matrix",
                 sizeof(ctx->last_detail));
        spinlock_release(&ctx->lock);
        log_net_event(ctx, HW_DIAG_LEVEL_ERROR, ifname, -ENOTSUP,
                      ctx->last_detail, now_ms);
        return -ENOTSUP;
    }

    if (ad->kind == HW_NET_KIND_WIFI) {
        if (!ssid_opt || ssid_opt[0] == '\0') {
            ctx->last_error = -EINVAL;
            spinlock_release(&ctx->lock);
            return -EINVAL;
        }
        if (psk_opt && kstrlen(psk_opt) > 0 && kstrlen(psk_opt) < 8) {
            ctx->last_error = -EINVAL;
            kstrlcpy(ctx->last_detail, "Wi-Fi PSK rejected (length < 8)", sizeof(ctx->last_detail));
            spinlock_release(&ctx->lock);
            log_net_event(ctx, HW_DIAG_LEVEL_WARN, ifname, -EINVAL,
                          "Wi-Fi connect rejected psk=[REDACTED]", now_ms);
            return -EINVAL;
        }
    }

    ctx->active_index = idx;
    ctx->state = HW_NET_STATE_CONNECTING;

    if (ad->netdev && ad->netdev->net_ops && ad->netdev->net_ops->set_link_state) {
        int link_rc = ad->netdev->net_ops->set_link_state(ad->netdev, true);
        if (link_rc != EOK) {
            ctx->state = HW_NET_STATE_ERROR;
            ctx->last_error = link_rc;
            ctx->error_count++;
            kstrlcpy(ctx->last_detail, "Driver set_link_state(UP) failed",
                     sizeof(ctx->last_detail));
            spinlock_release(&ctx->lock);
            log_net_event(ctx, HW_DIAG_LEVEL_ERROR, ifname, link_rc,
                          ctx->last_detail, now_ms);
            return link_rc;
        }
    }

    if (ssid_opt && ssid_opt[0] != '\0') {
        kstrlcpy(ctx->active_ssid, ssid_opt, sizeof(ctx->active_ssid));
    } else {
        ctx->active_ssid[0] = '\0';
    }
    ctx->credential_configured = (psk_opt != NULL && psk_opt[0] != '\0');
    ctx->state = HW_NET_STATE_CONNECTED;
    ctx->last_error = EOK;
    ksnprintf(ctx->last_detail, sizeof(ctx->last_detail),
              "Connected single-path (%s)",
              (ad->kind == HW_NET_KIND_WIFI) ? "wifi" : "ethernet");

    /* Redact credential presence explicitly if logged */
    char log_msg[HW_DIAG_MSG_MAX];
    if (ctx->credential_configured) {
        ksnprintf(log_msg, sizeof(log_msg),
                  "Connected ssid=%s psk=%s",
                  ctx->active_ssid[0] ? ctx->active_ssid : "none",
                  HW_DIAG_REDACT_TOKEN);
    } else {
        ksnprintf(log_msg, sizeof(log_msg),
                  "Connected path %s", ad->ifname);
    }

    spinlock_release(&ctx->lock);
    log_net_event(ctx, HW_DIAG_LEVEL_INFO, ifname, EOK, log_msg, now_ms);
    return EOK;
}

int hw_net_path_disconnect(hw_net_path_t *ctx, uint64_t now_ms) {
    if (!ctx || !ctx->initialized) {
        return -EINVAL;
    }

    spinlock_acquire(&ctx->lock);
    if (ctx->active_index < 0) {
        spinlock_release(&ctx->lock);
        return -ENOTCONN;
    }

    hw_net_adapter_t *ad = &ctx->adapters[ctx->active_index];
    char ifname_copy[DEVICE_NAME_MAX_LEN];
    kstrlcpy(ifname_copy, ad->ifname, sizeof(ifname_copy));

    if (ad->netdev && ad->netdev->net_ops && ad->netdev->net_ops->set_link_state) {
        (void)ad->netdev->net_ops->set_link_state(ad->netdev, false);
    }

    ctx->active_index = -1;
    ctx->state = HW_NET_STATE_DISCONNECTED;
    ctx->active_ssid[0] = '\0';
    ctx->credential_configured = false;
    ctx->disconnect_count++;
    ctx->last_transition_ms = now_ms;
    ctx->last_error = EOK;
    kstrlcpy(ctx->last_detail, "Disconnected cleanly", sizeof(ctx->last_detail));

    spinlock_release(&ctx->lock);
    log_net_event(ctx, HW_DIAG_LEVEL_INFO, ifname_copy, EOK,
                  "Disconnected active network path", now_ms);
    return EOK;
}

int hw_net_path_handle_link_drop(hw_net_path_t *ctx, int reason_err, uint64_t now_ms) {
    if (!ctx || !ctx->initialized) {
        return -EINVAL;
    }

    spinlock_acquire(&ctx->lock);
    if (ctx->active_index < 0 || ctx->state != HW_NET_STATE_CONNECTED) {
        spinlock_release(&ctx->lock);
        return -ENOTCONN;
    }

    hw_net_adapter_t *ad = &ctx->adapters[ctx->active_index];
    char ifname_copy[DEVICE_NAME_MAX_LEN];
    kstrlcpy(ifname_copy, ad->ifname, sizeof(ifname_copy));

    if (ad->netdev) {
        ad->netdev->net_flags &= ~NET_FLAG_UP;
    }

    ctx->state = HW_NET_STATE_LINK_DOWN;
    ctx->last_error = (reason_err != 0) ? reason_err : -ENETDOWN;
    ctx->link_drops++;
    ctx->last_transition_ms = now_ms;
    kstrlcpy(ctx->last_detail, "Carrier link dropped", sizeof(ctx->last_detail));

    int err_copy = ctx->last_error;
    spinlock_release(&ctx->lock);
    log_net_event(ctx, HW_DIAG_LEVEL_WARN, ifname_copy, err_copy,
                  "Network link dropped", now_ms);
    return EOK;
}

int hw_net_path_inject_error(hw_net_path_t *ctx, int err_code, const char *detail, uint64_t now_ms) {
    if (!ctx || !ctx->initialized) {
        return -EINVAL;
    }

    spinlock_acquire(&ctx->lock);
    const char *ifname = (ctx->active_index >= 0) ? ctx->adapters[ctx->active_index].ifname : "none";
    char ifname_copy[DEVICE_NAME_MAX_LEN];
    kstrlcpy(ifname_copy, ifname, sizeof(ifname_copy));

    if (ctx->active_index >= 0 && ctx->adapters[ctx->active_index].netdev) {
        ctx->adapters[ctx->active_index].netdev->net_flags &= ~NET_FLAG_UP;
    }

    ctx->state = HW_NET_STATE_ERROR;
    ctx->last_error = (err_code != 0) ? err_code : -EIO;
    ctx->error_count++;
    ctx->last_transition_ms = now_ms;
    kstrlcpy(ctx->last_detail, detail ? detail : "Hardware fault", sizeof(ctx->last_detail));

    int err_copy = ctx->last_error;
    char detail_copy[HW_NET_DETAIL_MAX];
    kstrlcpy(detail_copy, ctx->last_detail, sizeof(detail_copy));

    spinlock_release(&ctx->lock);
    log_net_event(ctx, HW_DIAG_LEVEL_ERROR, ifname_copy, err_copy, detail_copy, now_ms);
    return EOK;
}

int hw_net_path_recover(hw_net_path_t *ctx, uint64_t now_ms) {
    if (!ctx || !ctx->initialized) {
        return -EINVAL;
    }

    spinlock_acquire(&ctx->lock);
    if (ctx->state != HW_NET_STATE_LINK_DOWN && ctx->state != HW_NET_STATE_ERROR) {
        spinlock_release(&ctx->lock);
        return -EINVAL;
    }

    char ifname_copy[DEVICE_NAME_MAX_LEN];
    kstrlcpy(ifname_copy,
             (ctx->active_index >= 0) ? ctx->adapters[ctx->active_index].ifname : "none",
             sizeof(ifname_copy));

    if (ctx->active_index >= 0 &&
        ctx->adapters[ctx->active_index].netdev &&
        ctx->adapters[ctx->active_index].netdev->base.status == DEV_STATUS_ERROR) {
        ctx->adapters[ctx->active_index].netdev->base.status = DEV_STATUS_ONLINE;
    }

    ctx->active_index = -1;
    ctx->active_ssid[0] = '\0';
    ctx->credential_configured = false;
    ctx->state = HW_NET_STATE_DISCONNECTED;
    ctx->last_error = EOK;
    ctx->last_transition_ms = now_ms;
    kstrlcpy(ctx->last_detail, "Recovered to DISCONNECTED", sizeof(ctx->last_detail));

    spinlock_release(&ctx->lock);
    log_net_event(ctx, HW_DIAG_LEVEL_INFO, ifname_copy, EOK,
                  "Network path recovered to DISCONNECTED", now_ms);
    return EOK;
}

int hw_net_path_check_health(hw_net_path_t *ctx, uint64_t now_ms) {
    if (!ctx || !ctx->initialized) {
        return -EINVAL;
    }

    spinlock_acquire(&ctx->lock);
    if (ctx->active_index < 0 || ctx->state != HW_NET_STATE_CONNECTED) {
        hw_net_state_t st = ctx->state;
        spinlock_release(&ctx->lock);
        return (st == HW_NET_STATE_ERROR) ? -EIO :
               (st == HW_NET_STATE_LINK_DOWN) ? -ENETDOWN : EOK;
    }

    net_device_t *nd = ctx->adapters[ctx->active_index].netdev;
    if (nd) {
        if (nd->base.status == DEV_STATUS_ERROR) {
            spinlock_release(&ctx->lock);
            (void)hw_net_path_inject_error(ctx, -EIO, "NIC device status ERROR", now_ms);
            return -EIO;
        }
        if (!(nd->net_flags & NET_FLAG_UP)) {
            spinlock_release(&ctx->lock);
            (void)hw_net_path_handle_link_drop(ctx, -ENETDOWN, now_ms);
            return -ENETDOWN;
        }
    }

    spinlock_release(&ctx->lock);
    return EOK;
}

hw_net_state_t hw_net_path_get_state(const hw_net_path_t *ctx) {
    if (!ctx || !ctx->initialized) {
        return HW_NET_STATE_UNINITIALIZED;
    }
    return ctx->state;
}

const char *hw_net_path_active_ifname(const hw_net_path_t *ctx) {
    if (!ctx || !ctx->initialized || ctx->active_index < 0) {
        return NULL;
    }
    return ctx->adapters[ctx->active_index].ifname;
}

const char *hw_net_state_name(hw_net_state_t state) {
    switch (state) {
        case HW_NET_STATE_DISCONNECTED:  return "DISCONNECTED";
        case HW_NET_STATE_CONNECTING:    return "CONNECTING";
        case HW_NET_STATE_CONNECTED:     return "CONNECTED";
        case HW_NET_STATE_LINK_DOWN:     return "LINK_DOWN";
        case HW_NET_STATE_ERROR:         return "ERROR";
        case HW_NET_STATE_UNINITIALIZED:
        default:                         return "UNINITIALIZED";
    }
}
