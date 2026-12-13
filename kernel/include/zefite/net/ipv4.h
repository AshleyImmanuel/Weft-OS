#ifndef ZEFITE_NET_IPV4_H
#define ZEFITE_NET_IPV4_H

#include "zefite/types.h"
#include "zefite/net/netdev.h"
#include "zefite/net/ethernet.h"
#include "zefite/net/arp.h"
#include "zefite/sync.h"
#include "zefite/errno.h"

/* RFC 791 Version and Length Constants */
#define IPV4_VERSION             4
#define IPV4_MIN_IHL             5
#define IPV4_MIN_HEADER_LEN     20
#define IPV4_MAX_HEADER_LEN     60
#define IPV4_DEFAULT_TTL        64

/* RFC 790 / RFC 791 Standard Assigned Protocol Numbers */
#define IP_PROTO_HOPOPT          0   /* IPv6 Hop-by-Hop Option */
#define IP_PROTO_ICMP            1   /* Internet Control Message Protocol */
#define IP_PROTO_IGMP            2   /* Internet Group Management Protocol */
#define IP_PROTO_TCP             6   /* Transmission Control Protocol */
#define IP_PROTO_UDP            17   /* User Datagram Protocol */
#define IP_PROTO_IPV6           41   /* IPv6 encapsulation */
#define IP_PROTO_ROUTING        43   /* Routing Header for IPv6 */
#define IP_PROTO_FRAGMENT       44   /* Fragment Header for IPv6 */
#define IP_PROTO_RAW           255   /* Raw IP packets */

/* RFC 791 Flag and Fragment Masks (in network byte order / 16-bit word) */
#define IPV4_FLAG_RESERVED  0x8000U  /* Must be zero */
#define IPV4_FLAG_DF        0x4000U  /* Don't Fragment */
#define IPV4_FLAG_MF        0x2000U  /* More Fragments */
#define IPV4_FRAG_OFF_MASK  0x1FFFU  /* Fragment offset mask (8-byte units) */

/* Routing Table Capacity and Flags */
#define IPV4_MAX_ROUTES         32
#define IPV4_MAX_L4_HANDLERS     8

#define ROUTE_FLAG_UP       0x0001U  /* Route is active and up */
#define ROUTE_FLAG_GATEWAY  0x0002U  /* Route traverses a next-hop gateway */
#define ROUTE_FLAG_STATIC   0x0004U  /* Statically configured route */
#define ROUTE_FLAG_HOST     0x0008U  /* Host route (/32) */

/* Standard Well-Known Addresses (in host representation) */
#define IPV4_ADDR_ANY       0x00000000U
#define IPV4_ADDR_BROADCAST 0xFFFFFFFFU

/* RFC 791 IPv4 Wire Frame Header (Packed 20-Byte Base Structure) */
#pragma pack(push, 1)
typedef struct ipv4_header {
    uint8_t  version_ihl;   /* Version (high 4 bits) + IHL (low 4 bits in 32-bit dwords) */
    uint8_t  tos;           /* Type of Service / DSCP + ECN */
    uint16_t total_len;     /* Total length in octets including header and data (big-endian) */
    uint16_t id;            /* Identification for fragmentation (big-endian) */
    uint16_t flags_frag;    /* 3 bits flags + 13 bits fragment offset (big-endian) */
    uint8_t  ttl;           /* Time to Live (hop limit) */
    uint8_t  protocol;      /* L4 Transport Protocol (1=ICMP, 6=TCP, 17=UDP) */
    uint16_t checksum;      /* RFC 1071 Header Checksum */
    uint32_t src_ip;        /* Source IPv4 Address (network byte order) */
    uint32_t dest_ip;       /* Destination IPv4 Address (network byte order) */
} ipv4_header_t;
#pragma pack(pop)

/* Header Field Accessor Inline Helpers */
static inline uint8_t ipv4_get_version(const ipv4_header_t* hdr) {
    return (uint8_t)((hdr->version_ihl >> 4) & 0x0F);
}

static inline uint8_t ipv4_get_ihl(const ipv4_header_t* hdr) {
    return (uint8_t)(hdr->version_ihl & 0x0F);
}

static inline size_t ipv4_get_header_len(const ipv4_header_t* hdr) {
    return (size_t)(ipv4_get_ihl(hdr) * 4);
}

static inline void ipv4_set_version_ihl(ipv4_header_t* hdr, uint8_t version, uint8_t ihl) {
    hdr->version_ihl = (uint8_t)(((version & 0x0F) << 4) | (ihl & 0x0F));
}

static inline bool ipv4_is_fragment(const ipv4_header_t* hdr) {
    if (!hdr) {
        return false;
    }
    uint16_t flags_frag = net_ntohs(hdr->flags_frag);
    return (flags_frag & (IPV4_FLAG_MF | IPV4_FRAG_OFF_MASK)) != 0U;
}

/* RFC 1071 Internet Checksum Functions */
uint16_t net_checksum(const void* buf, size_t len);
uint16_t ipv4_header_checksum(const ipv4_header_t* hdr);

/* Routing Entry Structure */
typedef struct ipv4_route_entry {
    uint32_t      dest_subnet;  /* Destination subnet in network byte order */
    uint32_t      netmask;      /* Subnet mask in network byte order */
    uint32_t      gateway;      /* Next-hop gateway in network byte order (0 if direct) */
    net_device_t* dev;          /* Outbound network device interface */
    uint32_t      metric;       /* Administrative distance / preference metric */
    uint32_t      flags;        /* ROUTE_FLAG_* */
    bool          active;       /* Entry allocated flag */
} ipv4_route_entry_t;

/* Thread-safe Bounded Routing Table */
typedef struct ipv4_route_table {
    ipv4_route_entry_t entries[IPV4_MAX_ROUTES];
    size_t             count;
    spinlock_t         lock;
    uint64_t           lookups;
    uint64_t           hits;
    uint64_t           misses;
} ipv4_route_table_t;

/* Layer 4 Protocol Inbound Callback Handler */
typedef int (*ipv4_rx_handler_fn)(net_device_t* dev,
                                  const ipv4_header_t* ip_hdr,
                                  const void* payload,
                                  size_t len);

/* Registered L4 Protocol Entry */
typedef struct ipv4_l4_entry {
    uint8_t            protocol;
    ipv4_rx_handler_fn handler;
    bool               active;
} ipv4_l4_entry_t;

/* Upper-Layer Protocol Dispatch Registry */
typedef struct ipv4_registry {
    ipv4_l4_entry_t    handlers[IPV4_MAX_L4_HANDLERS];
    size_t             handler_count;
    spinlock_t         lock;
    uint64_t           rx_packets;
    uint64_t           dispatched_packets;
    uint64_t           dropped_packets;
} ipv4_registry_t;

/* Routing Table Management APIs */
void ipv4_route_init(ipv4_route_table_t* table);
int  ipv4_route_add(ipv4_route_table_t* table,
                    uint32_t dest_subnet,
                    uint32_t netmask,
                    uint32_t gateway,
                    net_device_t* dev,
                    uint32_t metric,
                    uint32_t flags);
int  ipv4_route_del(ipv4_route_table_t* table, uint32_t dest_subnet, uint32_t netmask);
int  ipv4_route_lookup(ipv4_route_table_t* table, uint32_t dest_ip, ipv4_route_entry_t* out_route);
void ipv4_route_clear(ipv4_route_table_t* table);

/* L4 Protocol Dispatch Registry APIs */
void ipv4_registry_init(ipv4_registry_t* reg);
int  ipv4_register_handler(ipv4_registry_t* reg, uint8_t protocol, ipv4_rx_handler_fn handler);
int  ipv4_unregister_handler(ipv4_registry_t* reg, uint8_t protocol);
int  ipv4_dispatch_packet(ipv4_registry_t* reg, net_device_t* dev, const void* ip_packet, size_t len);

/* Packet Parsing and Ingress Header Validation */
int ipv4_parse_header(const void* packet,
                      size_t packet_len,
                      ipv4_header_t* out_hdr,
                      const void** out_payload,
                      size_t* out_payload_len);

/* Packet Serialization and Transmission */
int ipv4_build_packet(net_pkt_t* pkt,
                      uint32_t src_ip,
                      uint32_t dest_ip,
                      uint8_t proto,
                      uint8_t ttl,
                      const void* payload,
                      size_t payload_len);

int ipv4_send_packet(ipv4_route_table_t* route_table,
                     arp_table_t* arp_tbl,
                     uint32_t dest_ip,
                     uint8_t proto,
                     const void* payload,
                     size_t payload_len);

/* Ethernet Layer 2 Demux Callback for EtherType 0x0800 */
int ipv4_rx_handler(net_device_t* dev,
                    const eth_header_t* eth_hdr,
                    const void* payload,
                    size_t len);

/* Subsystem Lifecycle and Singleton Accessors */
void ipv4_init(void);
ipv4_route_table_t* ipv4_get_default_routing_table(void);
ipv4_registry_t*    ipv4_get_default_registry(void);

#endif /* ZEFITE_NET_IPV4_H */
