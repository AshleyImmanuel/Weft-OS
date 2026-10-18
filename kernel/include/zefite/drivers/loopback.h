#ifndef ZEFITE_DRIVERS_LOOPBACK_H
#define ZEFITE_DRIVERS_LOOPBACK_H

#include "zefite/types.h"
#include "zefite/net/netdev.h"

#define LOOPBACK_DEVICE_NAME  "lo0"
#define LOOPBACK_MTU          NET_DEFAULT_MTU   /* 1500 bytes standard MTU */
#define LOOPBACK_MAX_FRAME    NET_MAX_FRAME_LEN /* 1518 bytes standard Ethernet frame */
#define LOOPBACK_SPEED_MBPS   10000             /* 10 Gbps virtual interface speed */

/* Initialize and register the universal software loopback device */
int loopback_init(net_device_t* dev);

/* Transmit packet on loopback device (reflects frame into rx_queue) */
int loopback_transmit(struct net_device* dev, const void* frame, size_t length);

/* Receive packet from loopback rx_queue */
int loopback_receive(struct net_device* dev, void* buf, size_t max_len, size_t* actual_len);

/* Set link operational state (up/down) */
int loopback_set_link_state(struct net_device* dev, bool up);

/* Retrieve cumulative traffic statistics */
int loopback_get_stats(struct net_device* dev, net_stats_t* stats_out);

/* Return reference to loopback operations table */
const net_device_ops_t* loopback_get_ops(void);

#endif /* ZEFITE_DRIVERS_LOOPBACK_H */
