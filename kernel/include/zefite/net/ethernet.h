#ifndef ZEFITE_NET_ETHERNET_H
#define ZEFITE_NET_ETHERNET_H

#include "zefite/types.h"
#include "zefite/net/netdev.h"
#include "zefite/sync.h"
#include "zefite/errno.h"

#define ETH_ALEN             6    /* Octets in one Ethernet address */
#define ETH_HLEN            14    /* Total octets in header: 6 dest + 6 src + 2 type */
#define ETH_ZLEN            60    /* Minimum octets in frame sans FCS */
#define ETH_MIN_PAYLOAD     46    /* Minimum payload octets: 60 - 14 */
#define ETH_MAX_PAYLOAD   1500    /* Maximum payload octets */
#define ETH_FRAME_LEN     1514    /* Maximum frame octets sans FCS */
#define ETH_FCS_LEN          4    /* Frame check sequence */
#define ETH_TOTAL_MAX_LEN 1518    /* Maximum frame octets with FCS */

/* Standard Ethernet Layer 3 Protocol Identifiers (Host Byte Order) */
#define ETHERTYPE_IPV4    0x0800  /* Internet Protocol version 4 */
#define ETHERTYPE_ARP     0x0806  /* Address Resolution Protocol */
#define ETHERTYPE_WOL     0x0842  /* Wake-on-LAN */
#define ETHERTYPE_RARP    0x8035  /* Reverse Address Resolution Protocol */
#define ETHERTYPE_VLAN    0x8100  /* IEEE 802.1Q VLAN Tagging */
#define ETHERTYPE_IPV6    0x86DD  /* Internet Protocol version 6 */
#define ETHERTYPE_PAE     0x888E  /* 802.1X Port-Based Network Access Control */

#define ETH_MAX_PROTOCOL_HANDLERS 8

/* Portable Network Endianness Utilities */
static inline uint16_t net_htons(uint16_t val) {
    return (uint16_t)((val << 8) | (val >> 8));
}

static inline uint16_t net_ntohs(uint16_t val) {
    return (uint16_t)((val << 8) | (val >> 8));
}

static inline uint32_t net_htonl(uint32_t val) {
    return ((val & 0x000000FFU) << 24) |
           ((val & 0x0000FF00U) << 8)  |
           ((val & 0x00FF0000U) >> 8)  |
           ((val & 0xFF000000U) >> 24);
}

static inline uint32_t net_ntohl(uint32_t val) {
    return ((val & 0x000000FFU) << 24) |
           ((val & 0x0000FF00U) << 8)  |
           ((val & 0x00FF0000U) >> 8)  |
           ((val & 0xFF000000U) >> 24);
}

/* IEEE 802.3 / Ethernet II Header (Packed 14-byte Structure) */
#pragma pack(push, 1)
typedef struct eth_header {
    uint8_t  dest[ETH_ALEN];
    uint8_t  src[ETH_ALEN];
    uint16_t ethertype; /* Stored in network byte order (big-endian) */
} eth_header_t;
#pragma pack(pop)

/* Protocol Inbound Demux Callback */
typedef int (*eth_rx_handler_fn)(net_device_t* dev,
                                 const eth_header_t* hdr,
                                 const void* payload,
                                 size_t len);

/* Registered Protocol Dispatch Entry */
typedef struct eth_proto_entry {
    uint16_t ethertype;
    eth_rx_handler_fn handler;
    bool active;
} eth_proto_entry_t;

/* Ethernet Demux Registry */
typedef struct eth_registry {
    eth_proto_entry_t handlers[ETH_MAX_PROTOCOL_HANDLERS];
    size_t handler_count;
    uint64_t total_frames_received;
    uint64_t total_frames_dispatched;
    uint64_t total_frames_dropped;
    spinlock_t lock;
} eth_registry_t;

/* MAC Address Classification Helpers */
bool eth_addr_equal(const uint8_t* a, const uint8_t* b);
bool eth_is_broadcast(const uint8_t* mac);
bool eth_is_multicast(const uint8_t* mac);
bool eth_is_unicast(const uint8_t* mac);
bool eth_is_zero(const uint8_t* mac);

/* Device Frame Filter: Tests if device should accept frame with given destination MAC */
bool eth_should_accept(const net_device_t* dev, const uint8_t* dest_mac);

/* Frame Encapsulation and Serialization */
int eth_encapsulate(net_pkt_t* pkt,
                    const uint8_t* dest_mac,
                    const uint8_t* src_mac,
                    uint16_t ethertype,
                    const void* payload,
                    size_t payload_len);

/* Frame Deserialization and Validation */
int eth_parse_header(const void* frame,
                     size_t frame_len,
                     eth_header_t* out_hdr,
                     const void** out_payload,
                     size_t* out_payload_len);

/* Protocol Demultiplexing Registry APIs */
void eth_registry_init(eth_registry_t* reg);
void eth_registry_reset(eth_registry_t* reg);

int eth_register_handler(eth_registry_t* reg, uint16_t ethertype, eth_rx_handler_fn handler);
int eth_unregister_handler(eth_registry_t* reg, uint16_t ethertype);

/* Inbound Frame Demultiplexing & Dispatch */
int eth_dispatch_frame(eth_registry_t* reg, net_device_t* dev, const void* frame, size_t frame_len);

/* Global default registry instance */
eth_registry_t* eth_get_default_registry(void);

#endif /* ZEFITE_NET_ETHERNET_H */
