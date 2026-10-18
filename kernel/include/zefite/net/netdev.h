#ifndef ZEFITE_NET_NETDEV_H
#define ZEFITE_NET_NETDEV_H

#include "zefite/types.h"
#include "zefite/device.h"
#include "zefite/sync.h"
#include "zefite/errno.h"

#define NET_MAC_ADDR_LEN     6
#define NET_DEFAULT_MTU      1500
#define NET_MAX_FRAME_LEN    1518
#define NET_PKT_BUFFER_SIZE  1536
#define NET_MAX_QUEUE_DEPTH  64

/* Network Interface Flags */
#define NET_FLAG_NONE        0x00000000
#define NET_FLAG_UP          0x00000001
#define NET_FLAG_LOOPBACK    0x00000002
#define NET_FLAG_PROMISC     0x00000004
#define NET_FLAG_BROADCAST   0x00000008

/* Packet Flags */
#define NET_PKT_F_NONE       0x00000000
#define NET_PKT_F_BROADCAST  0x00000001
#define NET_PKT_F_MULTICAST  0x00000002

/* Standard 48-bit MAC Address */
typedef struct net_mac_addr {
    uint8_t addr[NET_MAC_ADDR_LEN];
} net_mac_addr_t;

/* Bounded Inline Packet Buffer */
typedef struct net_pkt {
    uint8_t data[NET_PKT_BUFFER_SIZE];
    uint32_t head;
    uint32_t tail;
    uint32_t length;
    uint32_t flags;
} net_pkt_t;

/* Network Traffic Statistics */
typedef struct net_stats {
    uint64_t rx_packets;
    uint64_t tx_packets;
    uint64_t rx_bytes;
    uint64_t tx_bytes;
    uint64_t rx_dropped;
    uint64_t tx_dropped;
    uint64_t rx_errors;
    uint64_t tx_errors;
} net_stats_t;

/* Thread-safe Bounded FIFO Packet Ring Buffer */
typedef struct net_queue {
    net_pkt_t packets[NET_MAX_QUEUE_DEPTH];
    uint32_t head;
    uint32_t tail;
    uint32_t count;
    spinlock_t lock;
} net_queue_t;

struct net_device;

/* Network Device Operations Table */
typedef struct net_device_ops {
    int (*transmit)(struct net_device* dev, const void* frame, size_t length);
    int (*receive)(struct net_device* dev, void* buf, size_t max_len, size_t* actual_len);
    int (*set_link_state)(struct net_device* dev, bool up);
    int (*get_stats)(struct net_device* dev, net_stats_t* stats_out);
} net_device_ops_t;

/* Unified Network Device Structure */
typedef struct net_device {
    device_t base;                     /* Base device descriptor */
    net_mac_addr_t mac;                /* Hardware MAC address */
    uint32_t ipv4_addr;                /* Primary IPv4 address (network byte order) */
    uint32_t ipv4_subnet;              /* IPv4 subnet mask (network byte order) */
    uint32_t ipv4_gateway;             /* Default gateway (network byte order) */
    uint32_t mtu;                      /* MTU size */
    uint32_t link_speed_mbps;          /* Nominal link speed in Mbps */
    uint32_t net_flags;                /* Interface operational flags */
    const net_device_ops_t* net_ops;   /* Specialized network operations */
    net_queue_t rx_queue;              /* Inbound packet FIFO */
    net_queue_t tx_queue;              /* Outbound packet FIFO */
    net_stats_t stats;                 /* Cumulative traffic metrics */
} net_device_t;

/* Packet Buffer Manipulation Functions */
void net_pkt_init(net_pkt_t* pkt);
int net_pkt_put_data(net_pkt_t* pkt, const void* data, size_t len);
int net_pkt_push_header(net_pkt_t* pkt, size_t header_len);
int net_pkt_pull_header(net_pkt_t* pkt, size_t header_len);

/* Queue Operations */
void net_queue_init(net_queue_t* q);
int net_queue_push(net_queue_t* q, const void* frame, size_t len, uint32_t flags);
int net_queue_pop(net_queue_t* q, void* out_buf, size_t max_len, size_t* out_len);
size_t net_queue_count(net_queue_t* q);

/* Network Device Initialization & Configuration */
int net_device_init(net_device_t* dev, const char* name, const net_mac_addr_t* mac,
                    uint32_t mtu, uint32_t speed_mbps, uint32_t flags,
                    const net_device_ops_t* ops);
int net_device_set_ipv4(net_device_t* dev, uint32_t ip, uint32_t subnet, uint32_t gateway);

/* MAC Address Formatter */
int net_mac_format(const net_mac_addr_t* mac, char* buf, size_t max_len);

#endif /* ZEFITE_NET_NETDEV_H */
