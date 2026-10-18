#include "zefite/net/icmp.h"
#include "zefite/net/ipv4.h"
#include "zefite/net/arp.h"
#include "zefite/kstring.h"

/* Static ICMP State, Ping Sessions, and Metrics */
static spinlock_t          g_icmp_lock;
static icmp_ping_session_t g_ping_sessions[ICMP_MAX_PING_SESSIONS];
static icmp_stats_t        g_icmp_stats;

/* Helper to check if an IP packet is an ICMP error message per RFC 1122 */
static bool is_icmp_error_packet(const void* ip_packet, size_t len) {
    if (!ip_packet || len < IPV4_MIN_HEADER_LEN) {
        return false;
    }

    const ipv4_header_t* ip_hdr = (const ipv4_header_t*)ip_packet;
    if (ip_hdr->protocol != IP_PROTO_ICMP) {
        return false;
    }

    size_t hlen = ipv4_get_header_len(ip_hdr);
    if (len < hlen + 1) {
        return false;
    }

    uint8_t icmp_type = ((const uint8_t*)ip_packet)[hlen];
    /* Types 3, 4, 5, 11, 12 are ICMP error messages */
    return (icmp_type == ICMP_TYPE_DEST_UNREACH ||
            icmp_type == ICMP_TYPE_SOURCE_QUENCH ||
            icmp_type == ICMP_TYPE_REDIRECT ||
            icmp_type == ICMP_TYPE_TIME_EXCEEDED ||
            icmp_type == ICMP_TYPE_PARAM_PROBLEM);
}

/* Helper to check if IP address is broadcast or multicast */
static bool is_broadcast_or_multicast(uint32_t ip) {
    if (ip == IPV4_ADDR_BROADCAST || ip == 0) {
        return true;
    }
    /* Class D Multicast: 224.0.0.0 to 239.255.255.255 (high nibble 0xE) */
    uint8_t first_octet = (uint8_t)(ip & 0xFFU);
    if ((first_octet & 0xF0U) == 0xE0U) {
        return true;
    }
    return false;
}

/* Build RFC 792 Echo Request */
int icmp_build_echo_request(net_pkt_t* pkt,
                            uint16_t id,
                            uint16_t seq,
                            const void* data,
                            size_t data_len) {
    if (!pkt) {
        return -EINVAL;
    }
    if (data_len > ICMP_MAX_PAYLOAD_LEN) {
        return -EMSGSIZE;
    }

    size_t total_len = ICMP_HEADER_LEN + data_len;
    if (total_len > NET_PKT_BUFFER_SIZE) {
        return -EMSGSIZE;
    }

    kmemset(pkt->data, 0, total_len);
    icmp_header_t* hdr = (icmp_header_t*)pkt->data;

    hdr->type = ICMP_TYPE_ECHO_REQUEST;
    hdr->code = 0;
    hdr->checksum = 0;
    hdr->rest.echo.id = net_htons(id);
    hdr->rest.echo.seq = net_htons(seq);

    if (data && data_len > 0) {
        kmemcpy(pkt->data + ICMP_HEADER_LEN, data, data_len);
    }

    /* Compute 16-bit one's complement Internet checksum */
    uint16_t csum = net_checksum(pkt->data, total_len);
    hdr->checksum = net_htons(csum);

    pkt->head = 0;
    pkt->tail = (uint32_t)total_len;
    pkt->length = (uint32_t)total_len;
    pkt->flags = NET_PKT_F_NONE;

    return EOK;
}

/* Build RFC 792 Echo Reply */
int icmp_build_echo_reply(net_pkt_t* pkt,
                          uint16_t id,
                          uint16_t seq,
                          const void* data,
                          size_t data_len) {
    if (!pkt) {
        return -EINVAL;
    }
    if (data_len > ICMP_MAX_PAYLOAD_LEN) {
        return -EMSGSIZE;
    }

    size_t total_len = ICMP_HEADER_LEN + data_len;
    if (total_len > NET_PKT_BUFFER_SIZE) {
        return -EMSGSIZE;
    }

    kmemset(pkt->data, 0, total_len);
    icmp_header_t* hdr = (icmp_header_t*)pkt->data;

    hdr->type = ICMP_TYPE_ECHO_REPLY;
    hdr->code = 0;
    hdr->checksum = 0;
    hdr->rest.echo.id = net_htons(id);
    hdr->rest.echo.seq = net_htons(seq);

    if (data && data_len > 0) {
        kmemcpy(pkt->data + ICMP_HEADER_LEN, data, data_len);
    }

    uint16_t csum = net_checksum(pkt->data, total_len);
    hdr->checksum = net_htons(csum);

    pkt->head = 0;
    pkt->tail = (uint32_t)total_len;
    pkt->length = (uint32_t)total_len;
    pkt->flags = NET_PKT_F_NONE;

    return EOK;
}

/* Build RFC 792 Destination Unreachable Error (Type 3) */
int icmp_build_dest_unreach(net_pkt_t* pkt,
                            uint8_t code,
                            const void* orig_ip_pkt,
                            size_t orig_len) {
    if (!pkt || !orig_ip_pkt || orig_len < IPV4_MIN_HEADER_LEN) {
        return -EINVAL;
    }

    const ipv4_header_t* orig_hdr = (const ipv4_header_t*)orig_ip_pkt;

    /* RFC 1122 Section 3.2.2 Suppression Rules */
    /* 1. Never send ICMP error in response to an ICMP error */
    if (is_icmp_error_packet(orig_ip_pkt, orig_len)) {
        return -EPERM;
    }

    /* 2. Never send ICMP error in response to broadcast or multicast destination */
    if (is_broadcast_or_multicast(orig_hdr->dest_ip) || is_broadcast_or_multicast(orig_hdr->src_ip)) {
        return -EPERM;
    }

    /* 3. Never send ICMP error in response to a non-initial fragment */
    uint16_t frag_off = net_ntohs(orig_hdr->flags_frag) & IPV4_FRAG_OFF_MASK;
    if (frag_off != 0) {
        return -EPERM;
    }

    /* Original datagram snapshot: Header + at least 64 bits (8 bytes) of payload */
    size_t orig_hdr_len = ipv4_get_header_len(orig_hdr);
    if (orig_hdr_len < IPV4_MIN_HEADER_LEN) {
        orig_hdr_len = IPV4_MIN_HEADER_LEN;
    }

    size_t copy_len = orig_hdr_len + 8;
    if (copy_len > orig_len) {
        copy_len = orig_len;
    }
    if (copy_len > ICMP_ERROR_ORIG_IP_MAX_LEN) {
        copy_len = ICMP_ERROR_ORIG_IP_MAX_LEN;
    }

    size_t total_len = ICMP_HEADER_LEN + copy_len;
    kmemset(pkt->data, 0, total_len);

    icmp_header_t* hdr = (icmp_header_t*)pkt->data;
    hdr->type = ICMP_TYPE_DEST_UNREACH;
    hdr->code = code;
    hdr->checksum = 0;
    hdr->rest.reserved = 0;

    kmemcpy(pkt->data + ICMP_HEADER_LEN, orig_ip_pkt, copy_len);

    uint16_t csum = net_checksum(pkt->data, total_len);
    hdr->checksum = net_htons(csum);

    pkt->head = 0;
    pkt->tail = (uint32_t)total_len;
    pkt->length = (uint32_t)total_len;
    pkt->flags = NET_PKT_F_NONE;

    return EOK;
}

/* Build RFC 792 Time Exceeded Error (Type 11) */
int icmp_build_time_exceeded(net_pkt_t* pkt,
                             uint8_t code,
                             const void* orig_ip_pkt,
                             size_t orig_len) {
    if (!pkt || !orig_ip_pkt || orig_len < IPV4_MIN_HEADER_LEN) {
        return -EINVAL;
    }

    const ipv4_header_t* orig_hdr = (const ipv4_header_t*)orig_ip_pkt;

    /* RFC 1122 Section 3.2.2 Suppression Rules */
    if (is_icmp_error_packet(orig_ip_pkt, orig_len)) {
        return -EPERM;
    }

    if (is_broadcast_or_multicast(orig_hdr->dest_ip) || is_broadcast_or_multicast(orig_hdr->src_ip)) {
        return -EPERM;
    }

    uint16_t frag_off = net_ntohs(orig_hdr->flags_frag) & IPV4_FRAG_OFF_MASK;
    if (frag_off != 0) {
        return -EPERM;
    }

    size_t orig_hdr_len = ipv4_get_header_len(orig_hdr);
    if (orig_hdr_len < IPV4_MIN_HEADER_LEN) {
        orig_hdr_len = IPV4_MIN_HEADER_LEN;
    }

    size_t copy_len = orig_hdr_len + 8;
    if (copy_len > orig_len) {
        copy_len = orig_len;
    }
    if (copy_len > ICMP_ERROR_ORIG_IP_MAX_LEN) {
        copy_len = ICMP_ERROR_ORIG_IP_MAX_LEN;
    }

    size_t total_len = ICMP_HEADER_LEN + copy_len;
    kmemset(pkt->data, 0, total_len);

    icmp_header_t* hdr = (icmp_header_t*)pkt->data;
    hdr->type = ICMP_TYPE_TIME_EXCEEDED;
    hdr->code = code;
    hdr->checksum = 0;
    hdr->rest.reserved = 0;

    kmemcpy(pkt->data + ICMP_HEADER_LEN, orig_ip_pkt, copy_len);

    uint16_t csum = net_checksum(pkt->data, total_len);
    hdr->checksum = net_htons(csum);

    pkt->head = 0;
    pkt->tail = (uint32_t)total_len;
    pkt->length = (uint32_t)total_len;
    pkt->flags = NET_PKT_F_NONE;

    return EOK;
}

/* Ingress Packet Deserialization & Verification */
int icmp_parse_packet(const void* buf,
                      size_t len,
                      icmp_header_t* out_hdr,
                      const void** out_payload,
                      size_t* out_payload_len) {
    if (!buf || len < ICMP_HEADER_LEN) {
        return -EINVAL;
    }

    /* Verify checksum over the entire ICMP datagram */
    if (net_checksum(buf, len) != 0) {
        return -EINVAL;
    }

    const icmp_header_t* hdr = (const icmp_header_t*)buf;

    if (out_hdr) {
        kmemcpy(out_hdr, hdr, sizeof(icmp_header_t));
    }

    if (out_payload) {
        *out_payload = (const uint8_t*)buf + ICMP_HEADER_LEN;
    }

    if (out_payload_len) {
        *out_payload_len = len - ICMP_HEADER_LEN;
    }

    return EOK;
}

/* Ingress Protocol Demux Handler */
int icmp_rx_handler(net_device_t* dev,
                    const ipv4_header_t* ip_hdr,
                    const void* payload,
                    size_t len) {
    if (!dev || !ip_hdr || !payload || len < ICMP_HEADER_LEN) {
        g_icmp_stats.dropped_malformed++;
        return -EINVAL;
    }

    /* Checksum verification */
    if (net_checksum(payload, len) != 0) {
        g_icmp_stats.dropped_bad_checksum++;
        return -EINVAL;
    }

    const icmp_header_t* icmp = (const icmp_header_t*)payload;

    if (icmp->type == ICMP_TYPE_ECHO_REQUEST && icmp->code == 0) {
        g_icmp_stats.echo_requests_rx++;

        uint16_t id = net_ntohs(icmp->rest.echo.id);
        uint16_t seq = net_ntohs(icmp->rest.echo.seq);
        const void* echo_data = (const uint8_t*)payload + ICMP_HEADER_LEN;
        size_t data_len = len - ICMP_HEADER_LEN;

        /* Automatically build Echo Reply */
        net_pkt_t reply_pkt;
        int rc = icmp_build_echo_reply(&reply_pkt, id, seq, echo_data, data_len);
        if (rc != EOK) {
            return rc;
        }

        /* Send Echo Reply to remote sender */
        rc = ipv4_send_packet(ipv4_get_default_routing_table(),
                              arp_get_default_table(),
                              ip_hdr->src_ip,
                              IP_PROTO_ICMP,
                              reply_pkt.data,
                              reply_pkt.length);
        if (rc == EOK) {
            g_icmp_stats.echo_replies_tx++;
        }
        return rc;
    } else if (icmp->type == ICMP_TYPE_ECHO_REPLY && icmp->code == 0) {
        g_icmp_stats.echo_replies_rx++;

        uint16_t id = net_ntohs(icmp->rest.echo.id);
        uint16_t seq = net_ntohs(icmp->rest.echo.seq);

        /* Update active ping session */
        spinlock_acquire(&g_icmp_lock);
        for (size_t i = 0; i < ICMP_MAX_PING_SESSIONS; i++) {
            if (g_ping_sessions[i].active &&
                g_ping_sessions[i].id == id &&
                g_ping_sessions[i].seq == seq) {
                g_ping_sessions[i].received_reply = true;
                break;
            }
        }
        spinlock_release(&g_icmp_lock);
        return EOK;
    } else if (icmp->type == ICMP_TYPE_DEST_UNREACH) {
        g_icmp_stats.dest_unreach_rx++;
        return EOK;
    } else if (icmp->type == ICMP_TYPE_TIME_EXCEEDED) {
        g_icmp_stats.time_exceeded_rx++;
        return EOK;
    }

    return EOK;
}

/* Ping Session Management */
int icmp_register_ping_session(uint16_t id, uint16_t seq, uint32_t target_ip) {
    spinlock_acquire(&g_icmp_lock);
    for (size_t i = 0; i < ICMP_MAX_PING_SESSIONS; i++) {
        if (g_ping_sessions[i].active &&
            g_ping_sessions[i].id == id &&
            g_ping_sessions[i].seq == seq) {
            g_ping_sessions[i].target_ip = target_ip;
            g_ping_sessions[i].received_reply = false;
            spinlock_release(&g_icmp_lock);
            return EOK;
        }
    }
    for (size_t i = 0; i < ICMP_MAX_PING_SESSIONS; i++) {
        if (!g_ping_sessions[i].active) {
            g_ping_sessions[i].id = id;
            g_ping_sessions[i].seq = seq;
            g_ping_sessions[i].target_ip = target_ip;
            g_ping_sessions[i].active = true;
            g_ping_sessions[i].received_reply = false;
            spinlock_release(&g_icmp_lock);
            return EOK;
        }
    }

    /* Recycle slot 0 */
    g_ping_sessions[0].id = id;
    g_ping_sessions[0].seq = seq;
    g_ping_sessions[0].target_ip = target_ip;
    g_ping_sessions[0].active = true;
    g_ping_sessions[0].received_reply = false;
    spinlock_release(&g_icmp_lock);
    return EOK;
}

int icmp_check_ping_reply(uint16_t id, uint16_t seq, bool* out_received, uint64_t* out_rtt_us) {
    if (!out_received) {
        return -EINVAL;
    }

    spinlock_acquire(&g_icmp_lock);
    for (size_t i = 0; i < ICMP_MAX_PING_SESSIONS; i++) {
        if (g_ping_sessions[i].active &&
            g_ping_sessions[i].id == id &&
            g_ping_sessions[i].seq == seq) {
            *out_received = g_ping_sessions[i].received_reply;
            if (out_rtt_us) {
                *out_rtt_us = g_ping_sessions[i].rtt_us;
            }
            spinlock_release(&g_icmp_lock);
            return EOK;
        }
    }
    spinlock_release(&g_icmp_lock);
    return -ENOENT;
}

/* Outbound Diagnostics */
int icmp_send_echo(uint32_t dest_ip,
                   uint16_t id,
                   uint16_t seq,
                   const void* data,
                   size_t data_len) {
    if (dest_ip == 0) {
        return -EINVAL;
    }

    icmp_register_ping_session(id, seq, dest_ip);

    net_pkt_t pkt;
    int rc = icmp_build_echo_request(&pkt, id, seq, data, data_len);
    if (rc != EOK) {
        return rc;
    }

    rc = ipv4_send_packet(ipv4_get_default_routing_table(),
                          arp_get_default_table(),
                          dest_ip,
                          IP_PROTO_ICMP,
                          pkt.data,
                          pkt.length);
    if (rc == EOK) {
        g_icmp_stats.echo_requests_tx++;
    }
    return rc;
}

int icmp_send_error(uint32_t dest_ip,
                    uint8_t type,
                    uint8_t code,
                    const void* orig_ip_pkt,
                    size_t orig_len) {
    if (dest_ip == 0 || !orig_ip_pkt || orig_len < IPV4_MIN_HEADER_LEN) {
        return -EINVAL;
    }

    net_pkt_t pkt;
    int rc = -EINVAL;
    if (type == ICMP_TYPE_DEST_UNREACH) {
        rc = icmp_build_dest_unreach(&pkt, code, orig_ip_pkt, orig_len);
    } else if (type == ICMP_TYPE_TIME_EXCEEDED) {
        rc = icmp_build_time_exceeded(&pkt, code, orig_ip_pkt, orig_len);
    } else {
        return -EPROTONOSUPPORT;
    }

    if (rc != EOK) {
        return rc;
    }

    rc = ipv4_send_packet(ipv4_get_default_routing_table(),
                          arp_get_default_table(),
                          dest_ip,
                          IP_PROTO_ICMP,
                          pkt.data,
                          pkt.length);
    if (rc == EOK) {
        if (type == ICMP_TYPE_DEST_UNREACH) {
            g_icmp_stats.dest_unreach_tx++;
        } else {
            g_icmp_stats.time_exceeded_tx++;
        }
    }
    return rc;
}

/* Subsystem Lifecycle */
void icmp_init(void) {
    spinlock_init(&g_icmp_lock);
    kmemset(g_ping_sessions, 0, sizeof(g_ping_sessions));
    kmemset(&g_icmp_stats, 0, sizeof(g_icmp_stats));

    /* Register ICMP protocol handler with IPv4 layer */
    ipv4_register_handler(ipv4_get_default_registry(), IP_PROTO_ICMP, icmp_rx_handler);
}

void icmp_get_stats(icmp_stats_t* out_stats) {
    if (!out_stats) {
        return;
    }
    spinlock_acquire(&g_icmp_lock);
    *out_stats = g_icmp_stats;
    spinlock_release(&g_icmp_lock);
}

void icmp_reset_stats(void) {
    spinlock_acquire(&g_icmp_lock);
    kmemset(&g_icmp_stats, 0, sizeof(g_icmp_stats));
    spinlock_release(&g_icmp_lock);
}
