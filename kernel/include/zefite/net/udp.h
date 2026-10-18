#ifndef ZEFITE_NET_UDP_H
#define ZEFITE_NET_UDP_H

#include "zefite/types.h"
#include "zefite/net/netdev.h"
#include "zefite/net/ipv4.h"
#include "zefite/sync.h"
#include "zefite/errno.h"

/* RFC 768 Protocol Constants */
#define UDP_HEADER_LEN              8
#define UDP_MAX_PAYLOAD_LEN         1472  /* Standard Ethernet MTU 1500 - 20 IP - 8 UDP */
#define UDP_MAX_SOCKETS             32
#define UDP_EPHEMERAL_PORT_MIN      49152U
#define UDP_EPHEMERAL_PORT_MAX      65535U

/* Well-Known UDP Port Numbers */
#define UDP_PORT_ECHO               7
#define UDP_PORT_DISCARD            9
#define UDP_PORT_DAYTIME            13
#define UDP_PORT_DNS                53
#define UDP_PORT_BOOTPS             67
#define UDP_PORT_BOOTPC             68
#define UDP_PORT_TFTP               69
#define UDP_PORT_NTP                123
#define UDP_PORT_SNMP               161
#define UDP_PORT_SYSLOG             514

/* RFC 768 UDP Header (Packed 8-Byte Structure) */
#pragma pack(push, 1)
typedef struct udp_header {
    uint16_t src_port;      /* Source port number (network byte order) */
    uint16_t dest_port;     /* Destination port number (network byte order) */
    uint16_t length;        /* Total length in octets of header + payload */
    uint16_t checksum;      /* RFC 768 / RFC 1071 16-bit one's complement checksum */
} udp_header_t;

/* RFC 768 IPv4 Pseudo-Header for Checksum Calculation (Packed 12-Byte Structure) */
typedef struct udp_pseudo_header {
    uint32_t src_ip;        /* Source IPv4 address (network byte order) */
    uint32_t dest_ip;       /* Destination IPv4 address (network byte order) */
    uint8_t  zero;          /* Unused (must be 0) */
    uint8_t  protocol;      /* Transport protocol (IP_PROTO_UDP = 17) */
    uint16_t udp_length;    /* Total UDP length in octets (network byte order) */
} udp_pseudo_header_t;
#pragma pack(pop)

/* Forward declaration */
struct udp_socket;

/* Inbound datagram notification callback signature */
typedef int (*udp_rx_callback_fn)(struct udp_socket* sock,
                                  uint32_t src_ip,
                                  uint16_t src_port,
                                  const void* payload,
                                  size_t len,
                                  void* arg);

/* Bounded UDP Socket Endpoint Structure */
typedef struct udp_socket {
    int                id;             /* Socket descriptor index (0 to UDP_MAX_SOCKETS-1) */
    uint16_t           local_port;     /* Bound local port (host byte order) */
    uint32_t           local_ip;       /* Bound local IP (network byte order, 0 = ANY) */
    uint16_t           remote_port;    /* Connected peer port (host byte order, 0 = unbound) */
    uint32_t           remote_ip;      /* Connected peer IP (network byte order, 0 = unbound) */
    bool               active;         /* Socket allocation flag */
    bool               connected;      /* Connected state flag */
    udp_rx_callback_fn rx_callback;    /* Ingress packet callback (optional) */
    void*              callback_arg;   /* Caller context passed to callback */
    net_queue_t        rx_queue;       /* Bounded FIFO receive packet queue */
    spinlock_t         lock;           /* Per-socket synchronization lock */
    uint64_t           rx_packets;     /* Successfully received datagrams */
    uint64_t           tx_packets;     /* Successfully transmitted datagrams */
    uint64_t           rx_bytes;       /* Received payload octets */
    uint64_t           tx_bytes;       /* Transmitted payload octets */
    uint64_t           dropped_packets;/* Discarded datagrams (e.g. queue overflow) */
} udp_socket_t;

/* Cumulative UDP Traffic and Diagnostic Metrics */
typedef struct udp_stats {
    uint64_t rx_datagrams;          /* Inbound datagrams processed */
    uint64_t tx_datagrams;          /* Outbound datagrams dispatched */
    uint64_t rx_bytes;              /* Inbound payload octets */
    uint64_t tx_bytes;              /* Outbound payload octets */
    uint64_t bad_checksum;          /* Discarded due to invalid checksum */
    uint64_t port_unreach;          /* Discarded and reported via ICMP port unreachable */
    uint64_t dropped_malformed;     /* Discarded due to header length truncation */
    uint64_t dropped_queue_full;    /* Discarded due to socket queue capacity */
} udp_stats_t;

/* Checksum calculation APIs */
uint16_t udp_checksum(uint32_t src_ip,
                      uint32_t dest_ip,
                      const void* udp_datagram,
                      size_t len);

/* Serialization and Deserialization APIs */
int udp_build_packet(net_pkt_t* pkt,
                     uint32_t src_ip,
                     uint32_t dest_ip,
                     uint16_t src_port,
                     uint16_t dest_port,
                     const void* payload,
                     size_t payload_len);

int udp_parse_packet(const void* buf,
                     size_t len,
                     udp_header_t* out_hdr,
                     const void** out_payload,
                     size_t* out_payload_len);

/* High-Level Stateless Transmission API */
int udp_send(uint32_t src_ip,
             uint32_t dest_ip,
             uint16_t src_port,
             uint16_t dest_port,
             const void* payload,
             size_t len);

/* Socket Management APIs */
int  udp_socket_create(udp_socket_t** out_sock);
int  udp_socket_bind(udp_socket_t* sock, uint32_t local_ip, uint16_t local_port);
int  udp_socket_connect(udp_socket_t* sock, uint32_t remote_ip, uint16_t remote_port);
int  udp_socket_close(udp_socket_t* sock);
int  udp_socket_set_callback(udp_socket_t* sock, udp_rx_callback_fn cb, void* arg);
int  udp_socket_send(udp_socket_t* sock, const void* payload, size_t len);
int  udp_socket_sendto(udp_socket_t* sock,
                       uint32_t dest_ip,
                       uint16_t dest_port,
                       const void* payload,
                       size_t len);
int  udp_socket_recv(udp_socket_t* sock, void* buf, size_t max_len, size_t* out_len);
int  udp_socket_recvfrom(udp_socket_t* sock,
                        void* buf,
                        size_t max_len,
                        size_t* out_len,
                        uint32_t* out_src_ip,
                        uint16_t* out_src_port);

/* Ingress Protocol Demux Handler (Registered with IPv4 layer for IP_PROTO_UDP) */
int udp_rx_handler(net_device_t* dev,
                   const ipv4_header_t* ip_hdr,
                   const void* payload,
                   size_t len);

/* Subsystem Lifecycle and Metrics Access */
void udp_init(void);
void udp_get_stats(udp_stats_t* out_stats);
void udp_reset_stats(void);

#endif /* ZEFITE_NET_UDP_H */
