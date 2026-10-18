#ifndef ZEFITE_NET_DIAG_H
#define ZEFITE_NET_DIAG_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/net/dhcp.h"
#include "zefite/net/dns.h"

/* Network Subsystem Telemetry Snapshot */
typedef struct net_diag_snapshot {
    /* Layer 2 Ethernet & Drivers */
    uint64_t dev_tx_frames;
    uint64_t dev_rx_frames;
    uint64_t dev_tx_bytes;
    uint64_t dev_rx_bytes;
    uint64_t dev_tx_errors;
    uint64_t dev_rx_errors;

    /* ARP Telemetry */
    size_t   arp_table_entries;
    uint64_t arp_lookups;
    uint64_t arp_hits;
    uint64_t arp_misses;

    /* IPv4 & Routing */
    size_t   ipv4_route_count;
    uint64_t ipv4_lookups;
    uint64_t ipv4_hits;
    uint64_t ipv4_misses;
    uint64_t ipv4_rx_packets;
    uint64_t ipv4_dispatched;
    uint64_t ipv4_dropped;

    /* ICMP */
    uint64_t icmp_echo_req_rx;
    uint64_t icmp_echo_reply_tx;
    uint64_t icmp_echo_reply_rx;
    uint64_t icmp_dest_unreach_rx;
    uint64_t icmp_csum_errors;

    /* UDP */
    size_t   udp_active_sockets;
    uint64_t udp_tx_packets;
    uint64_t udp_rx_packets;
    uint64_t udp_dropped;

    /* TCP */
    size_t   tcp_active_sockets;
    uint64_t tcp_conn_opened;
    uint64_t tcp_conn_closed;
    uint64_t tcp_conn_aborted;
    uint64_t tcp_segments_rx;
    uint64_t tcp_segments_tx;
    uint64_t tcp_rst_sent;

    /* Unified Sockets */
    size_t   socket_table_count;
    size_t   socket_stream_count;
    size_t   socket_dgram_count;
    size_t   socket_raw_count;

    /* DHCP Client Status */
    dhcp_state_t dhcp_state;
    uint32_t     dhcp_ip;
    uint32_t     dhcp_netmask;
    uint32_t     dhcp_gateway;
    uint32_t     dhcp_dns_server;
    uint32_t     dhcp_lease_seconds;
    uint64_t     dhcp_discovers_sent;
    uint64_t     dhcp_acks_received;

    /* DNS Resolver Status */
    size_t   dns_cache_entries;
    uint64_t dns_queries;
    uint64_t dns_cache_hits;
    uint64_t dns_cache_misses;
} net_diag_snapshot_t;

/* Diagnostic Management APIs */
int net_diag_get_snapshot(net_diag_snapshot_t* out_snap);
int net_diag_format_summary(const net_diag_snapshot_t* snap, char* buf, size_t max_len);

#endif /* ZEFITE_NET_DIAG_H */
