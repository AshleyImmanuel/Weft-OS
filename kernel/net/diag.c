#include "zefite/net/diag.h"
#include "zefite/net/arp.h"
#include "zefite/net/ipv4.h"
#include "zefite/net/icmp.h"
#include "zefite/net/udp.h"
#include "zefite/net/tcp.h"
#include "zefite/net/socket.h"
#include "zefite/net/dhcp.h"
#include "zefite/net/dns.h"
#include "zefite/kstring.h"

int net_diag_get_snapshot(net_diag_snapshot_t* out_snap) {
    if (!out_snap) {
        return -EINVAL;
    }

    kmemset(out_snap, 0, sizeof(net_diag_snapshot_t));

    /* 1. ARP Telemetry */
    arp_table_t* atbl = arp_get_default_table();
    if (atbl) {
        spinlock_acquire(&atbl->lock);
        out_snap->arp_table_entries = atbl->count;
        out_snap->arp_lookups = atbl->lookups;
        out_snap->arp_hits = atbl->hits;
        out_snap->arp_misses = atbl->misses;
        spinlock_release(&atbl->lock);
    }

    /* 2. IPv4 & Routing Telemetry */
    ipv4_route_table_t* rtbl = ipv4_get_default_routing_table();
    if (rtbl) {
        spinlock_acquire(&rtbl->lock);
        out_snap->ipv4_route_count = rtbl->count;
        out_snap->ipv4_lookups = rtbl->lookups;
        out_snap->ipv4_hits = rtbl->hits;
        out_snap->ipv4_misses = rtbl->misses;
        spinlock_release(&rtbl->lock);
    }

    ipv4_registry_t* ip_reg = ipv4_get_default_registry();
    if (ip_reg) {
        spinlock_acquire(&ip_reg->lock);
        out_snap->ipv4_rx_packets = ip_reg->rx_packets;
        out_snap->ipv4_dispatched = ip_reg->dispatched_packets;
        out_snap->ipv4_dropped = ip_reg->dropped_packets;
        spinlock_release(&ip_reg->lock);
    }

    /* 3. ICMP Telemetry */
    icmp_stats_t icmp_st;
    icmp_get_stats(&icmp_st);
    out_snap->icmp_echo_req_rx = icmp_st.echo_requests_rx;
    out_snap->icmp_echo_reply_tx = icmp_st.echo_replies_tx;
    out_snap->icmp_echo_reply_rx = icmp_st.echo_replies_rx;
    out_snap->icmp_dest_unreach_rx = icmp_st.dest_unreach_rx;
    out_snap->icmp_csum_errors = icmp_st.dropped_bad_checksum;

    /* 4. UDP Telemetry */
    udp_stats_t udp_st;
    udp_get_stats(&udp_st);
    out_snap->udp_tx_packets = udp_st.tx_datagrams;
    out_snap->udp_rx_packets = udp_st.rx_datagrams;
    out_snap->udp_dropped = udp_st.port_unreach;

    /* 5. TCP Telemetry */
    tcp_stats_t tcp_st;
    tcp_get_stats(&tcp_st);
    out_snap->tcp_conn_opened = tcp_st.conn_opened;
    out_snap->tcp_conn_closed = tcp_st.conn_closed;
    out_snap->tcp_conn_aborted = tcp_st.conn_aborted;
    out_snap->tcp_segments_rx = tcp_st.rx_segments;
    out_snap->tcp_segments_tx = tcp_st.tx_segments;
    out_snap->tcp_rst_sent = tcp_st.rst_sent;

    /* 6. Socket Table Counts */
    socket_get_table_counts(&out_snap->socket_table_count,
                            &out_snap->socket_stream_count,
                            &out_snap->socket_dgram_count,
                            &out_snap->socket_raw_count);

    /* 7. DHCP Client Status */
    dhcp_client_t* dhc = dhcp_get_default_client();
    if (dhc) {
        spinlock_acquire(&dhc->lock);
        out_snap->dhcp_state = dhc->state;
        out_snap->dhcp_discovers_sent = dhc->discovers_sent;
        out_snap->dhcp_acks_received = dhc->acks_received;
        if (dhc->lease.valid) {
            out_snap->dhcp_ip = dhc->lease.ip;
            out_snap->dhcp_netmask = dhc->lease.netmask;
            out_snap->dhcp_gateway = dhc->lease.gateway;
            if (dhc->lease.dns_server_count > 0) {
                out_snap->dhcp_dns_server = dhc->lease.dns_servers[0];
            }
            out_snap->dhcp_lease_seconds = dhc->lease.lease_time_secs;
        }
        spinlock_release(&dhc->lock);
    }

    /* 8. DNS Resolver Status */
    dns_resolver_t* dns = dns_get_default_resolver();
    if (dns) {
        spinlock_acquire(&dns->cache.lock);
        out_snap->dns_cache_entries = dns->cache.count;
        out_snap->dns_queries = dns->cache.queries;
        out_snap->dns_cache_hits = dns->cache.hits;
        out_snap->dns_cache_misses = dns->cache.misses;
        spinlock_release(&dns->cache.lock);
    }

    return EOK;
}

/* Helper to append text safely */
static size_t append_str(char* dst, size_t pos, size_t max_len, const char* src) {
    if (pos >= max_len) {
        return pos;
    }
    size_t i = 0;
    while (src[i] != '\0' && (pos + 1) < max_len) {
        dst[pos++] = src[i++];
    }
    dst[pos] = '\0';
    return pos;
}

/* Helper to append integer */
static size_t append_u64(char* dst, size_t pos, size_t max_len, uint64_t val) {
    char num_buf[32];
    size_t n = 0;
    if (val == 0) {
        num_buf[n++] = '0';
    } else {
        char rev[32];
        size_t rn = 0;
        while (val > 0) {
            rev[rn++] = (char)('0' + (val % 10));
            val /= 10;
        }
        while (rn > 0) {
            num_buf[n++] = rev[--rn];
        }
    }
    num_buf[n] = '\0';
    return append_str(dst, pos, max_len, num_buf);
}

int net_diag_format_summary(const net_diag_snapshot_t* snap, char* buf, size_t max_len) {
    if (!snap || !buf || max_len < 64) {
        return -EINVAL;
    }

    size_t pos = 0;
    pos = append_str(buf, pos, max_len, "=== Zefite OS Network Subsystem Diagnostics ===\n");

    /* IPv4 & Routing */
    pos = append_str(buf, pos, max_len, "IPv4 Routes: ");
    pos = append_u64(buf, pos, max_len, (uint64_t)snap->ipv4_route_count);
    pos = append_str(buf, pos, max_len, " | Route Hits: ");
    pos = append_u64(buf, pos, max_len, snap->ipv4_hits);
    pos = append_str(buf, pos, max_len, " | IPv4 RX: ");
    pos = append_u64(buf, pos, max_len, snap->ipv4_rx_packets);
    pos = append_str(buf, pos, max_len, "\n");

    /* ARP */
    pos = append_str(buf, pos, max_len, "ARP Entries: ");
    pos = append_u64(buf, pos, max_len, (uint64_t)snap->arp_table_entries);
    pos = append_str(buf, pos, max_len, " | ARP Hits: ");
    pos = append_u64(buf, pos, max_len, snap->arp_hits);
    pos = append_str(buf, pos, max_len, " | ARP Misses: ");
    pos = append_u64(buf, pos, max_len, snap->arp_misses);
    pos = append_str(buf, pos, max_len, "\n");

    /* ICMP */
    pos = append_str(buf, pos, max_len, "ICMP Echo RX: ");
    pos = append_u64(buf, pos, max_len, snap->icmp_echo_req_rx);
    pos = append_str(buf, pos, max_len, " | Echo TX: ");
    pos = append_u64(buf, pos, max_len, snap->icmp_echo_reply_tx);
    pos = append_str(buf, pos, max_len, "\n");

    /* UDP */
    pos = append_str(buf, pos, max_len, "UDP TX: ");
    pos = append_u64(buf, pos, max_len, snap->udp_tx_packets);
    pos = append_str(buf, pos, max_len, " | UDP RX: ");
    pos = append_u64(buf, pos, max_len, snap->udp_rx_packets);
    pos = append_str(buf, pos, max_len, "\n");

    /* TCP */
    pos = append_str(buf, pos, max_len, "TCP Conns Opened: ");
    pos = append_u64(buf, pos, max_len, snap->tcp_conn_opened);
    pos = append_str(buf, pos, max_len, " | Conns Closed: ");
    pos = append_u64(buf, pos, max_len, snap->tcp_conn_closed);
    pos = append_str(buf, pos, max_len, " | RST Sent: ");
    pos = append_u64(buf, pos, max_len, snap->tcp_rst_sent);
    pos = append_str(buf, pos, max_len, "\n");

    /* Sockets */
    pos = append_str(buf, pos, max_len, "Sockets Total: ");
    pos = append_u64(buf, pos, max_len, (uint64_t)snap->socket_table_count);
    pos = append_str(buf, pos, max_len, " (Stream: ");
    pos = append_u64(buf, pos, max_len, (uint64_t)snap->socket_stream_count);
    pos = append_str(buf, pos, max_len, ", Dgram: ");
    pos = append_u64(buf, pos, max_len, (uint64_t)snap->socket_dgram_count);
    pos = append_str(buf, pos, max_len, ", Raw: ");
    pos = append_u64(buf, pos, max_len, (uint64_t)snap->socket_raw_count);
    pos = append_str(buf, pos, max_len, ")\n");

    /* DHCP */
    pos = append_str(buf, pos, max_len, "DHCP State: ");
    pos = append_u64(buf, pos, max_len, (uint64_t)snap->dhcp_state);
    pos = append_str(buf, pos, max_len, " | Lease Secs: ");
    pos = append_u64(buf, pos, max_len, (uint64_t)snap->dhcp_lease_seconds);
    pos = append_str(buf, pos, max_len, "\n");

    /* DNS */
    pos = append_str(buf, pos, max_len, "DNS Cache Entries: ");
    pos = append_u64(buf, pos, max_len, (uint64_t)snap->dns_cache_entries);
    pos = append_str(buf, pos, max_len, " | Queries: ");
    pos = append_u64(buf, pos, max_len, snap->dns_queries);
    pos = append_str(buf, pos, max_len, " | Hits: ");
    pos = append_u64(buf, pos, max_len, snap->dns_cache_hits);
    pos = append_str(buf, pos, max_len, "\n");

    return EOK;
}
