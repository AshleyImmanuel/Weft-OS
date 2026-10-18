#ifndef ZEFITE_NET_ARP_H
#define ZEFITE_NET_ARP_H

#include "zefite/types.h"
#include "zefite/net/ethernet.h"
#include "zefite/net/netdev.h"
#include "zefite/sync.h"
#include "zefite/errno.h"

/* RFC 826 Hardware and Protocol Types */
#define ARP_HTYPE_ETHERNET   0x0001
#define ARP_PTYPE_IPV4       0x0800
#define ARP_HLEN_ETHERNET    6
#define ARP_PLEN_IPV4        4

/* RFC 826 Operation Codes */
#define ARP_OP_REQUEST       1
#define ARP_OP_REPLY         2
#define ARP_OP_RREQUEST      3
#define ARP_OP_RREPLY        4

/* Wire Frame Lengths */
#define ARP_PACKET_LEN       28    /* 2+2+1+1+2+6+4+6+4 octets */

/* Cache Capacity and TTL Policies */
#define ARP_TABLE_CAPACITY   64
#define ARP_DEFAULT_TTL      300   /* 5 minutes default dynamic entry lifetime */

/* Little-endian host utility to construct IPv4 address in network wire byte order */
static inline uint32_t net_ipv4(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    return ((uint32_t)a) | ((uint32_t)b << 8) | ((uint32_t)c << 16) | ((uint32_t)d << 24);
}

/* RFC 826 ARP Wire Frame Header (Packed 28-Byte Structure) */
#pragma pack(push, 1)
typedef struct arp_header {
    uint16_t htype;                /* Hardware type (stored big-endian) */
    uint16_t ptype;                /* Protocol type (stored big-endian) */
    uint8_t  hlen;                 /* Hardware address length in octets (6) */
    uint8_t  plen;                 /* Protocol address length in octets (4) */
    uint16_t opcode;               /* Operation code (stored big-endian) */
    uint8_t  sender_mac[ETH_ALEN]; /* Sender hardware address (SHA) */
    uint32_t sender_ip;            /* Sender protocol address (SPA) in wire byte order */
    uint8_t  target_mac[ETH_ALEN]; /* Target hardware address (THA) */
    uint32_t target_ip;            /* Target protocol address (TPA) in wire byte order */
} arp_header_t;
#pragma pack(pop)

/* ARP Cache Entry States */
typedef enum arp_entry_state {
    ARP_STATE_FREE = 0,
    ARP_STATE_RESOLVED,
    ARP_STATE_STATIC,
    ARP_STATE_PENDING
} arp_entry_state_t;

/* ARP Cache Entry */
typedef struct arp_entry {
    uint32_t          ip;             /* IPv4 address in network wire byte order */
    uint8_t           mac[ETH_ALEN];  /* Resolved 6-byte Ethernet MAC address */
    arp_entry_state_t state;          /* Status of table entry */
    uint32_t          ttl_seconds;    /* Remaining TTL in seconds (0 = expired) */
    uint64_t          last_updated;   /* Monotonic update counter */
} arp_entry_t;

/* Thread-safe Bounded ARP Cache Table */
typedef struct arp_table {
    arp_entry_t entries[ARP_TABLE_CAPACITY];
    size_t      count;
    spinlock_t  lock;
    uint64_t    lookups;
    uint64_t    hits;
    uint64_t    misses;
    uint64_t    evictions;
} arp_table_t;

/* ARP Cache Table Management APIs */
void arp_table_init(arp_table_t* table);
int arp_table_insert(arp_table_t* table, uint32_t ip, const uint8_t* mac, bool is_static, uint32_t ttl_sec);
int arp_table_lookup(arp_table_t* table, uint32_t ip, uint8_t* out_mac);
int arp_table_delete(arp_table_t* table, uint32_t ip);
size_t arp_table_age(arp_table_t* table, uint32_t delta_seconds);
void arp_table_clear(arp_table_t* table);

/* ARP Outbound Frame Construction */
int arp_build_request(net_pkt_t* pkt,
                      const uint8_t* sender_mac,
                      uint32_t sender_ip,
                      uint32_t target_ip);

int arp_build_reply(net_pkt_t* pkt,
                    const uint8_t* sender_mac,
                    uint32_t sender_ip,
                    const uint8_t* target_mac,
                    uint32_t target_ip);

/* ARP Ingress Packet Processing */
int arp_process_packet(net_device_t* dev,
                       const void* payload,
                       size_t len,
                       arp_table_t* table,
                       uint32_t local_ip);

/* Protocol Demux Handler Callback for EtherType 0x0806 */
int arp_rx_handler(net_device_t* dev,
                   const eth_header_t* hdr,
                   const void* payload,
                   size_t len);

/* Subsystem Initialization & Singleton Access */
void arp_init(void);
arp_table_t* arp_get_default_table(void);

#endif /* ZEFITE_NET_ARP_H */
