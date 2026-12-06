#ifndef ZEFITE_HW_NET_PATH_H
#define ZEFITE_HW_NET_PATH_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/net/netdev.h"
#include "zefite/hw/hw_matrix.h"
#include "zefite/hw/hw_diag_log.h"

#define HW_NET_MAX_ADAPTERS     4U
#define HW_NET_SSID_MAX         32U
#define HW_NET_DETAIL_MAX       96U

typedef enum hw_net_kind {
    HW_NET_KIND_UNKNOWN  = 0,
    HW_NET_KIND_ETHERNET = 1,
    HW_NET_KIND_WIFI     = 2
} hw_net_kind_t;

typedef enum hw_net_state {
    HW_NET_STATE_UNINITIALIZED = 0,
    HW_NET_STATE_DISCONNECTED  = 1,
    HW_NET_STATE_CONNECTING    = 2,
    HW_NET_STATE_CONNECTED     = 3,
    HW_NET_STATE_LINK_DOWN     = 4,
    HW_NET_STATE_ERROR         = 5
} hw_net_state_t;

typedef struct hw_net_adapter {
    char ifname[DEVICE_NAME_MAX_LEN];
    char target_id[HW_MATRIX_ID_MAX];
    hw_net_kind_t kind;
    uint16_t vendor_id;
    uint16_t device_id;
    hw_support_state_t support_state;
    net_device_t *netdev;
    bool registered;
} hw_net_adapter_t;

typedef struct hw_net_path {
    bool initialized;
    hw_net_adapter_t adapters[HW_NET_MAX_ADAPTERS];
    size_t adapter_count;
    int active_index; /* -1 when no path is active */
    hw_net_state_t state;
    char active_ssid[HW_NET_SSID_MAX];
    bool credential_configured;
    int last_error;
    char last_detail[HW_NET_DETAIL_MAX];
    uint32_t connect_attempts;
    uint32_t disconnect_count;
    uint32_t link_drops;
    uint32_t error_count;
    uint64_t last_transition_ms;
    hw_matrix_t *matrix;
    hw_diag_log_t *diag;
    spinlock_t lock;
} hw_net_path_t;

int hw_net_path_init(hw_net_path_t *ctx, hw_matrix_t *matrix, hw_diag_log_t *diag);
int hw_net_path_register_adapter(hw_net_path_t *ctx, const hw_net_adapter_t *adapter);

/*
 * Single-path connect: enforces strictly one active NIC/Wi-Fi path at a time.
 * Refuses UNSUPPORTED adapters (-ENOTSUP) and concurrent second paths (-EBUSY).
 * Optional Wi-Fi PSK is validated and never emitted to diagnostic logs.
 */
int hw_net_path_connect(hw_net_path_t *ctx,
                        const char *ifname,
                        const char *ssid_opt,
                        const char *psk_opt,
                        uint64_t now_ms);

int hw_net_path_disconnect(hw_net_path_t *ctx, uint64_t now_ms);
int hw_net_path_handle_link_drop(hw_net_path_t *ctx, int reason_err, uint64_t now_ms);
int hw_net_path_inject_error(hw_net_path_t *ctx, int err_code, const char *detail, uint64_t now_ms);
int hw_net_path_recover(hw_net_path_t *ctx, uint64_t now_ms);
int hw_net_path_check_health(hw_net_path_t *ctx, uint64_t now_ms);

hw_net_state_t hw_net_path_get_state(const hw_net_path_t *ctx);
const char *hw_net_path_active_ifname(const hw_net_path_t *ctx);
const char *hw_net_state_name(hw_net_state_t state);

#endif /* ZEFITE_HW_NET_PATH_H */
