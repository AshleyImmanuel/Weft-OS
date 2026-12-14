#ifndef ZEFITE_NET_DHCP_H
#define ZEFITE_NET_DHCP_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/net/netdev.h"

/* RFC 2131 / RFC 2132 Protocol Ports & Magic Values */
#define DHCP_CLIENT_PORT             68
#define DHCP_SERVER_PORT             67
#define DHCP_MAGIC_COOKIE    0x63825363U

#define DHCP_OP_BOOTREQUEST           1
#define DHCP_OP_BOOTREPLY             2
#define DHCP_HTYPE_ETHERNET           1
#define DHCP_HLEN_ETHERNET            6
#define DHCP_FLAG_BROADCAST      0x8000U

/* Standard RFC 2132 DHCP Options */
#define DHCP_OPT_PAD                  0
#define DHCP_OPT_SUBNET_MASK          1
#define DHCP_OPT_ROUTER               3
#define DHCP_OPT_DNS_SERVERS          6
#define DHCP_OPT_HOSTNAME            12
#define DHCP_OPT_DOMAIN_NAME         15
#define DHCP_OPT_REQUESTED_IP        50
#define DHCP_OPT_LEASE_TIME          51
#define DHCP_OPT_MESSAGE_TYPE        53
#define DHCP_OPT_SERVER_ID           54
#define DHCP_OPT_PARAM_REQUEST_LIST  55
#define DHCP_OPT_END                255

/* DHCP Message Types (Option 53) */
#define DHCP_MSG_DISCOVER             1
#define DHCP_MSG_OFFER                2
#define DHCP_MSG_REQUEST              3
#define DHCP_MSG_DECLINE              4
#define DHCP_MSG_ACK                  5
#define DHCP_MSG_NAK                  6
#define DHCP_MSG_RELEASE              7
#define DHCP_MSG_INFORM               8

/* Maximum Option Buffer Capacity */
#define DHCP_CHADDR_LEN              16
#define DHCP_SNAME_LEN               64
#define DHCP_FILE_LEN               128
#define DHCP_OPTIONS_BUF_LEN        308
#define DHCP_MAX_DNS_SERVERS          4

/* DHCP Client State Machine */
typedef enum dhcp_state {
    DHCP_STATE_INIT = 0,
    DHCP_STATE_SELECTING,
    DHCP_STATE_REQUESTING,
    DHCP_STATE_BOUND,
    DHCP_STATE_RENEWING
} dhcp_state_t;

/* Packed RFC 2131 DHCP Wire Header Structure (236 Base Octets + 4 Cookie + Options) */
#pragma pack(push, 1)
typedef struct dhcp_packet {
    uint8_t  op;                         /* Message op code / message type (1=BOOTREQUEST, 2=BOOTREPLY) */
    uint8_t  htype;                      /* Hardware address type (1 = 10Mb Ethernet) */
    uint8_t  hlen;                       /* Hardware address length (6 for Ethernet) */
    uint8_t  hops;                       /* Client sets to zero, optionally used by relay agents */
    uint32_t xid;                        /* Transaction ID (network wire byte order) */
    uint16_t secs;                       /* Seconds elapsed since client began acquisition */
    uint16_t flags;                      /* Broadcast flag (0x8000 = broadcast) */
    uint32_t ciaddr;                     /* Client IP address (if already assigned/renewing) */
    uint32_t yiaddr;                     /* 'Your' (client) IP address offered by server */
    uint32_t siaddr;                     /* Next server IP address */
    uint32_t giaddr;                     /* Relay agent IP address */
    uint8_t  chaddr[DHCP_CHADDR_LEN];    /* Client hardware address */
    char     sname[DHCP_SNAME_LEN];      /* Optional server host name */
    char     file[DHCP_FILE_LEN];        /* Boot file name */
    uint32_t magic;                      /* RFC 1497 / 2131 Magic Cookie (0x63825363) */
    uint8_t  options[DHCP_OPTIONS_BUF_LEN]; /* Variable vendor options */
} dhcp_packet_t;
#pragma pack(pop)

/* In-Memory Lease Profile */
typedef struct dhcp_lease {
    uint32_t ip;                         /* Assigned client IP (network byte order) */
    uint32_t netmask;                    /* Assigned subnet mask (network byte order) */
    uint32_t gateway;                    /* Assigned default gateway (network byte order) */
    uint32_t dns_servers[DHCP_MAX_DNS_SERVERS]; /* Assigned DNS servers */
    size_t   dns_server_count;           /* Count of DNS servers returned */
    uint32_t server_id;                  /* DHCP Server Identifier */
    uint32_t lease_time_secs;            /* Total lease time in seconds */
    uint64_t acquired_timestamp_ms;      /* Monotonic timestamp of acquisition */
    bool     valid;                      /* True if active valid lease */
} dhcp_lease_t;

/* DHCP Client Subsystem Controller */
typedef struct dhcp_client {
    dhcp_state_t   state;
    uint32_t       xid;
    net_device_t*  dev;
    dhcp_lease_t   lease;
    spinlock_t     lock;
    uint64_t       discovers_sent;
    uint64_t       offers_received;
    uint64_t       requests_sent;
    uint64_t       acks_received;
    uint64_t       naks_received;
    uint64_t       releases_sent;
} dhcp_client_t;

/* Subsystem Lifecycle and Protocol APIs */
void dhcp_client_init(dhcp_client_t* client, net_device_t* dev);
int  dhcp_client_build_discover(dhcp_client_t* client, dhcp_packet_t* out_pkt, size_t* out_len);
int  dhcp_client_build_request(dhcp_client_t* client, dhcp_packet_t* out_pkt, size_t* out_len);
int  dhcp_client_build_release(dhcp_client_t* client, dhcp_packet_t* out_pkt, size_t* out_len);

int  dhcp_client_process_offer(dhcp_client_t* client, const dhcp_packet_t* pkt, size_t len);
int  dhcp_client_process_ack(dhcp_client_t* client, const dhcp_packet_t* pkt, size_t len);
int  dhcp_client_process_packet(dhcp_client_t* client, const void* buf, size_t len);

dhcp_state_t dhcp_client_get_state(dhcp_client_t* client);
int  dhcp_client_get_lease(dhcp_client_t* client, dhcp_lease_t* out_lease);
bool dhcp_client_check_expiry(dhcp_client_t* client);
void dhcp_client_reset(dhcp_client_t* client);

/* Global Singleton Accessor */
dhcp_client_t* dhcp_get_default_client(void);

#endif /* ZEFITE_NET_DHCP_H */
