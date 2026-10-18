#ifndef ZEFITE_NET_ICMP_H
#define ZEFITE_NET_ICMP_H

#include "zefite/types.h"
#include "zefite/net/netdev.h"
#include "zefite/net/ipv4.h"
#include "zefite/sync.h"
#include "zefite/errno.h"

/* RFC 792 ICMP Message Types */
#define ICMP_TYPE_ECHO_REPLY            0
#define ICMP_TYPE_DEST_UNREACH          3
#define ICMP_TYPE_SOURCE_QUENCH         4
#define ICMP_TYPE_REDIRECT              5
#define ICMP_TYPE_ECHO_REQUEST          8
#define ICMP_TYPE_TIME_EXCEEDED        11
#define ICMP_TYPE_PARAM_PROBLEM        12
#define ICMP_TYPE_TIMESTAMP_REQ        13
#define ICMP_TYPE_TIMESTAMP_REP        14

/* RFC 792 ICMP Type 3 (Destination Unreachable) Codes */
#define ICMP_CODE_NET_UNREACH           0
#define ICMP_CODE_HOST_UNREACH          1
#define ICMP_CODE_PROTO_UNREACH         2
#define ICMP_CODE_PORT_UNREACH          3
#define ICMP_CODE_FRAG_NEEDED           4
#define ICMP_CODE_SRC_ROUTE_FAILED      5

/* RFC 792 ICMP Type 11 (Time Exceeded) Codes */
#define ICMP_CODE_TTL_EXCEEDED          0
#define ICMP_CODE_FRAG_TIME_EXCEEDED    1

/* Protocol Sizing Constants */
#define ICMP_HEADER_LEN                 8
#define ICMP_MAX_PAYLOAD_LEN            1472  /* 1500 MTU - 20 IP - 8 ICMP */
#define ICMP_ERROR_ORIG_IP_MAX_LEN      64    /* RFC 792 snapshot: IP hdr + 64 bits */
#define ICMP_MAX_PING_SESSIONS          16

/* RFC 792 Base ICMP Wire Frame Header (Packed 8-Byte Structure) */
#pragma pack(push, 1)
typedef struct icmp_header {
    uint8_t  type;      /* ICMP Message Type */
    uint8_t  code;      /* Subtype Code */
    uint16_t checksum;  /* RFC 1071 Header & Data Checksum */
    union {
        struct {
            uint16_t id;   /* Echo Identifier (network byte order) */
            uint16_t seq;  /* Echo Sequence Number (network byte order) */
        } echo;
        struct {
            uint16_t unused;
            uint16_t next_mtu; /* Next-hop MTU for Fragmentation Needed */
        } frag;
        uint32_t gateway;      /* Redirect Gateway Address */
        uint32_t reserved;
    } rest;
} icmp_header_t;
#pragma pack(pop)

/* Active Ping Session Tracking */
typedef struct icmp_ping_session {
    uint16_t id;
    uint16_t seq;
    uint32_t target_ip;
    bool     active;
    bool     received_reply;
    uint64_t timestamp_sent;
    uint64_t rtt_us;
} icmp_ping_session_t;

/* Cumulative ICMP Traffic and Diagnostic Metrics */
typedef struct icmp_stats {
    uint64_t echo_requests_rx;
    uint64_t echo_replies_tx;
    uint64_t echo_requests_tx;
    uint64_t echo_replies_rx;
    uint64_t dest_unreach_rx;
    uint64_t dest_unreach_tx;
    uint64_t time_exceeded_rx;
    uint64_t time_exceeded_tx;
    uint64_t dropped_bad_checksum;
    uint64_t dropped_malformed;
} icmp_stats_t;

/* Checksum helper */
static inline uint16_t icmp_checksum(const void* buf, size_t len) {
    return net_checksum(buf, len);
}

/* ICMP Packet Serialization APIs */
int icmp_build_echo_request(net_pkt_t* pkt,
                            uint16_t id,
                            uint16_t seq,
                            const void* data,
                            size_t data_len);

int icmp_build_echo_reply(net_pkt_t* pkt,
                          uint16_t id,
                          uint16_t seq,
                          const void* data,
                          size_t data_len);

int icmp_build_dest_unreach(net_pkt_t* pkt,
                            uint8_t code,
                            const void* orig_ip_pkt,
                            size_t orig_len);

int icmp_build_time_exceeded(net_pkt_t* pkt,
                             uint8_t code,
                             const void* orig_ip_pkt,
                             size_t orig_len);

/* Packet Parsing and Ingress Validation */
int icmp_parse_packet(const void* buf,
                      size_t len,
                      icmp_header_t* out_hdr,
                      const void** out_payload,
                      size_t* out_payload_len);

/* High-Level Transmission APIs */
int icmp_send_echo(uint32_t dest_ip,
                   uint16_t id,
                   uint16_t seq,
                   const void* data,
                   size_t data_len);

int icmp_send_error(uint32_t dest_ip,
                    uint8_t type,
                    uint8_t code,
                    const void* orig_ip_pkt,
                    size_t orig_len);

/* Ingress Protocol Demux Handler (Registered with IPv4 layer for IP_PROTO_ICMP) */
int icmp_rx_handler(net_device_t* dev,
                    const ipv4_header_t* ip_hdr,
                    const void* payload,
                    size_t len);

/* Ping Session Management */
int icmp_register_ping_session(uint16_t id, uint16_t seq, uint32_t target_ip);
int icmp_check_ping_reply(uint16_t id, uint16_t seq, bool* out_received, uint64_t* out_rtt_us);

/* Subsystem Lifecycle and Metrics Access */
void icmp_init(void);
void icmp_get_stats(icmp_stats_t* out_stats);
void icmp_reset_stats(void);

#endif /* ZEFITE_NET_ICMP_H */
