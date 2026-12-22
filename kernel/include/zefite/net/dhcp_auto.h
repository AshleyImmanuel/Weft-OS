#ifndef ZEFITE_NET_DHCP_AUTO_H
#define ZEFITE_NET_DHCP_AUTO_H

#include "zefite/types.h"
#include "zefite/net/netdev.h"

#define DHCP_AUTO_INITIAL_RETRY_MS    1000ULL
#define DHCP_AUTO_MAX_RETRIES         3U
#define DHCP_AUTO_MAX_FRAMES_PER_TICK 16U

typedef enum dhcp_auto_state {
    DHCP_AUTO_IDLE = 0,
    DHCP_AUTO_DISCOVERING,
    DHCP_AUTO_REQUESTING,
    DHCP_AUTO_BOUND,
    DHCP_AUTO_FAILED
} dhcp_auto_state_t;

/* Start non-blocking DHCP acquisition on an active non-loopback network device.
 * Must be called after net_subsystem_init() in thread context. */
int dhcp_auto_start(net_device_t *dev);

/* Stop automatic DHCP tracking and release any open UDP port 68 listener. */
void dhcp_auto_stop(void);

/* Pump bounded inbound Ethernet frames through eth_dispatch_frame and advance
 * the non-blocking DHCP state machine. Call from the idle loop (thread context). */
void dhcp_auto_tick(uint64_t now_ms);

/* Return the current automatic DHCP runner state. */
dhcp_auto_state_t dhcp_auto_get_state(void);

/* Return the device currently managed by dhcp_auto, or NULL if idle. */
net_device_t *dhcp_auto_get_device(void);

#endif /* ZEFITE_NET_DHCP_AUTO_H */
