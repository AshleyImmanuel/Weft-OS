#include "zefite/net/udp.h"
#include "zefite/net/ipv4.h"
#include "zefite/net/icmp.h"
#include "zefite/net/arp.h"
#include "zefite/kstring.h"

/* Bounded internal queue envelope for demux queueing */
#pragma pack(push, 1)
typedef struct udp_queue_envelope {
    uint32_t src_ip;
    uint32_t dest_ip;
    uint16_t src_port;
    uint16_t dest_port;
    uint16_t payload_len;
} udp_queue_envelope_t;
#pragma pack(pop)

/* Static UDP Sockets Table and Metrics */
static udp_socket_t g_udp_sockets[UDP_MAX_SOCKETS];
static spinlock_t   g_udp_lock;
static udp_stats_t  g_udp_stats;
static uint16_t     g_next_ephemeral_port = UDP_EPHEMERAL_PORT_MIN;

/* Check for broadcast or multicast IP address per RFC 1122 */
static bool is_broadcast_or_multicast(uint32_t ip) {
    if (ip == IPV4_ADDR_BROADCAST || ip == 0) {
        return true;
    }
    uint8_t first_octet = (uint8_t)(ip & 0xFFU);
    if ((first_octet & 0xF0U) == 0xE0U) {
        return true;
    }
    return false;
}

/* RFC 768 / RFC 1071 Checksum Computation with Pseudo-Header */
uint16_t udp_checksum(uint32_t src_ip,
                      uint32_t dest_ip,
                      const void* udp_datagram,
                      size_t len) {
    if (!udp_datagram || len < UDP_HEADER_LEN) {
        return 0;
    }

    /* Construct 12-byte IPv4 Pseudo-Header */
    uint8_t pseudo[12];
    kmemcpy(pseudo, &src_ip, 4);
    kmemcpy(pseudo + 4, &dest_ip, 4);
    pseudo[8] = 0;
    pseudo[9] = IP_PROTO_UDP;
    uint16_t nlen = net_htons((uint16_t)len);
    kmemcpy(pseudo + 10, &nlen, 2);

    uint32_t sum = 0;

    /* Sum 16-bit big-endian words of pseudo-header */
    for (size_t i = 0; i < 12; i += 2) {
        uint16_t word = (uint16_t)(((uint16_t)pseudo[i] << 8) | (uint16_t)pseudo[i + 1]);
        sum += word;
    }

    /* Sum UDP Header and Payload (treating checksum field at offset 6..7 as 0) */
    const uint8_t* ptr = (const uint8_t*)udp_datagram;
    size_t rem = len;
    size_t offset = 0;

    while (rem > 1) {
        uint16_t word;
        if (offset == 6) {
            word = 0;
        } else {
            word = (uint16_t)(((uint16_t)ptr[offset] << 8) | (uint16_t)ptr[offset + 1]);
        }
        sum += word;
        offset += 2;
        rem -= 2;
    }

    /* Handle odd trailing byte with zero-padding */
    if (rem == 1) {
        uint16_t word = (uint16_t)((uint16_t)ptr[offset] << 8);
        sum += word;
    }

    /* Fold carries into 16 bits */
    while (sum >> 16) {
        sum = (sum & 0xFFFFU) + (sum >> 16);
    }

    uint16_t result = (uint16_t)(~sum);

    /* RFC 768: If computed checksum is 0, transmit as 0xFFFF */
    if (result == 0) {
        result = 0xFFFFU;
    }

    return result;
}

/* Serialize RFC 768 UDP Packet into Packet Buffer */
int udp_build_packet(net_pkt_t* pkt,
                     uint32_t src_ip,
                     uint32_t dest_ip,
                     uint16_t src_port,
                     uint16_t dest_port,
                     const void* payload,
                     size_t payload_len) {
    if (!pkt) {
        return -EINVAL;
    }
    if (payload_len > UDP_MAX_PAYLOAD_LEN) {
        return -EMSGSIZE;
    }

    size_t total_len = UDP_HEADER_LEN + payload_len;
    if (total_len > NET_PKT_BUFFER_SIZE) {
        return -EMSGSIZE;
    }

    kmemset(pkt->data, 0, total_len);
    udp_header_t* hdr = (udp_header_t*)pkt->data;

    hdr->src_port = net_htons(src_port);
    hdr->dest_port = net_htons(dest_port);
    hdr->length = net_htons((uint16_t)total_len);
    hdr->checksum = 0;

    if (payload && payload_len > 0) {
        kmemcpy(pkt->data + UDP_HEADER_LEN, payload, payload_len);
    }

    /* Compute RFC 768 pseudo-header checksum */
    uint16_t csum = udp_checksum(src_ip, dest_ip, pkt->data, total_len);
    hdr->checksum = net_htons(csum);

    pkt->head = 0;
    pkt->tail = (uint32_t)total_len;
    pkt->length = (uint32_t)total_len;
    pkt->flags = NET_PKT_F_NONE;

    return EOK;
}

/* Parse Ingress UDP Packet */
int udp_parse_packet(const void* buf,
                     size_t len,
                     udp_header_t* out_hdr,
                     const void** out_payload,
                     size_t* out_payload_len) {
    if (!buf || len < UDP_HEADER_LEN) {
        return -EINVAL;
    }

    const udp_header_t* hdr = (const udp_header_t*)buf;
    uint16_t udp_len = net_ntohs(hdr->length);

    if (udp_len < UDP_HEADER_LEN || udp_len > len) {
        return -EINVAL;
    }

    if (out_hdr) {
        kmemcpy(out_hdr, hdr, sizeof(udp_header_t));
    }

    if (out_payload) {
        *out_payload = (const uint8_t*)buf + UDP_HEADER_LEN;
    }

    if (out_payload_len) {
        *out_payload_len = (size_t)(udp_len - UDP_HEADER_LEN);
    }

    return EOK;
}

/* High-Level Stateless Datagram Transmission */
int udp_send(uint32_t src_ip,
             uint32_t dest_ip,
             uint16_t src_port,
             uint16_t dest_port,
             const void* payload,
             size_t len) {
    if (dest_ip == 0 || dest_port == 0) {
        return -EINVAL;
    }

    /* Auto-discover source IP if not specified */
    if (src_ip == 0) {
        ipv4_route_entry_t route;
        int r_rc = ipv4_route_lookup(ipv4_get_default_routing_table(), dest_ip, &route);
        if (r_rc == EOK && route.dev) {
            src_ip = route.dev->ipv4_addr;
        } else {
            src_ip = net_ipv4(127, 0, 0, 1);
        }
    }

    net_pkt_t pkt;
    int rc = udp_build_packet(&pkt, src_ip, dest_ip, src_port, dest_port, payload, len);
    if (rc != EOK) {
        return rc;
    }

    rc = ipv4_send_packet(ipv4_get_default_routing_table(),
                          arp_get_default_table(),
                          dest_ip,
                          IP_PROTO_UDP,
                          pkt.data,
                          pkt.length);
    if (rc == EOK) {
        spinlock_acquire(&g_udp_lock);
        g_udp_stats.tx_datagrams++;
        g_udp_stats.tx_bytes += len;
        spinlock_release(&g_udp_lock);
    }

    return rc;
}

/* Socket Allocation and Management */
int udp_socket_create(udp_socket_t** out_sock) {
    if (!out_sock) {
        return -EINVAL;
    }

    spinlock_acquire(&g_udp_lock);
    for (size_t i = 0; i < UDP_MAX_SOCKETS; i++) {
        if (!g_udp_sockets[i].active) {
            udp_socket_t* sock = &g_udp_sockets[i];
            kmemset(sock, 0, sizeof(udp_socket_t));
            sock->id = (int)i;
            sock->active = true;
            sock->connected = false;
            spinlock_init(&sock->lock);
            net_queue_init(&sock->rx_queue);

            *out_sock = sock;
            spinlock_release(&g_udp_lock);
            return EOK;
        }
    }

    spinlock_release(&g_udp_lock);
    return -ENOSPC;
}

int udp_socket_bind(udp_socket_t* sock, uint32_t local_ip, uint16_t local_port) {
    if (!sock || !sock->active) {
        return -EINVAL;
    }

    spinlock_acquire(&g_udp_lock);

    /* Allocate ephemeral port if requested port is 0 */
    if (local_port == 0) {
        bool found = false;

        for (uint32_t i = 0; i < (UDP_EPHEMERAL_PORT_MAX - UDP_EPHEMERAL_PORT_MIN + 1); i++) {
            uint16_t candidate = g_next_ephemeral_port;
            if (g_next_ephemeral_port >= UDP_EPHEMERAL_PORT_MAX) {
                g_next_ephemeral_port = UDP_EPHEMERAL_PORT_MIN;
            } else {
                g_next_ephemeral_port++;
            }

            bool in_use = false;
            for (size_t s = 0; s < UDP_MAX_SOCKETS; s++) {
                if (g_udp_sockets[s].active &&
                    g_udp_sockets[s].local_port == candidate &&
                    (g_udp_sockets[s].local_ip == 0 || local_ip == 0 || g_udp_sockets[s].local_ip == local_ip)) {
                    in_use = true;
                    break;
                }
            }

            if (!in_use) {
                local_port = candidate;
                found = true;
                break;
            }
        }

        if (!found) {
            spinlock_release(&g_udp_lock);
            return -EADDRINUSE;
        }
    } else {
        /* Check if requested port is already in use */
        for (size_t i = 0; i < UDP_MAX_SOCKETS; i++) {
            if (g_udp_sockets[i].active &&
                &g_udp_sockets[i] != sock &&
                g_udp_sockets[i].local_port == local_port &&
                (g_udp_sockets[i].local_ip == 0 || local_ip == 0 || g_udp_sockets[i].local_ip == local_ip)) {
                spinlock_release(&g_udp_lock);
                return -EADDRINUSE;
            }
        }
    }

    spinlock_acquire(&sock->lock);
    sock->local_ip = local_ip;
    sock->local_port = local_port;
    spinlock_release(&sock->lock);

    spinlock_release(&g_udp_lock);
    return EOK;
}

int udp_socket_connect(udp_socket_t* sock, uint32_t remote_ip, uint16_t remote_port) {
    if (!sock || !sock->active || remote_ip == 0 || remote_port == 0) {
        return -EINVAL;
    }

    /* Auto-bind to ephemeral port if not yet bound */
    if (sock->local_port == 0) {
        int rc = udp_socket_bind(sock, 0, 0);
        if (rc != EOK) {
            return rc;
        }
    }

    spinlock_acquire(&sock->lock);
    sock->remote_ip = remote_ip;
    sock->remote_port = remote_port;
    sock->connected = true;
    spinlock_release(&sock->lock);

    return EOK;
}

int udp_socket_close(udp_socket_t* sock) {
    if (!sock || !sock->active) {
        return -EINVAL;
    }

    spinlock_acquire(&g_udp_lock);
    spinlock_acquire(&sock->lock);

    sock->active = false;
    sock->connected = false;
    sock->local_port = 0;
    sock->local_ip = 0;
    sock->remote_port = 0;
    sock->remote_ip = 0;
    sock->rx_callback = NULL;
    sock->callback_arg = NULL;
    net_queue_init(&sock->rx_queue);

    spinlock_release(&sock->lock);
    spinlock_release(&g_udp_lock);

    return EOK;
}

int udp_socket_set_callback(udp_socket_t* sock, udp_rx_callback_fn cb, void* arg) {
    if (!sock || !sock->active) {
        return -EINVAL;
    }

    spinlock_acquire(&sock->lock);
    sock->rx_callback = cb;
    sock->callback_arg = arg;
    spinlock_release(&sock->lock);

    return EOK;
}

int udp_socket_sendto(udp_socket_t* sock,
                       uint32_t dest_ip,
                       uint16_t dest_port,
                       const void* payload,
                       size_t len) {
    if (!sock || !sock->active || dest_ip == 0 || dest_port == 0) {
        return -EINVAL;
    }

    /* Auto-bind to ephemeral port if unbound */
    if (sock->local_port == 0) {
        int b_rc = udp_socket_bind(sock, 0, 0);
        if (b_rc != EOK) {
            return b_rc;
        }
    }

    uint32_t src_ip = sock->local_ip;
    uint16_t src_port = sock->local_port;

    int rc = udp_send(src_ip, dest_ip, src_port, dest_port, payload, len);
    if (rc == EOK) {
        spinlock_acquire(&sock->lock);
        sock->tx_packets++;
        sock->tx_bytes += len;
        spinlock_release(&sock->lock);
    }

    return rc;
}

int udp_socket_send(udp_socket_t* sock, const void* payload, size_t len) {
    if (!sock || !sock->active) {
        return -EINVAL;
    }
    if (!sock->connected) {
        return -EDESTADDRREQ;
    }

    return udp_socket_sendto(sock, sock->remote_ip, sock->remote_port, payload, len);
}

int udp_socket_recvfrom(udp_socket_t* sock,
                        void* buf,
                        size_t max_len,
                        size_t* out_len,
                        uint32_t* out_src_ip,
                        uint16_t* out_src_port) {
    if (!sock || !sock->active || !buf || !out_len) {
        return -EINVAL;
    }

    uint8_t frame_buf[NET_PKT_BUFFER_SIZE];
    size_t actual_frame_len = 0;

    int rc = net_queue_pop(&sock->rx_queue, frame_buf, sizeof(frame_buf), &actual_frame_len);
    if (rc != EOK) {
        return rc;
    }

    if (actual_frame_len < sizeof(udp_queue_envelope_t)) {
        return -EINVAL;
    }

    const udp_queue_envelope_t* env = (const udp_queue_envelope_t*)frame_buf;
    size_t payload_len = env->payload_len;
    const uint8_t* payload_ptr = frame_buf + sizeof(udp_queue_envelope_t);

    if (payload_len > actual_frame_len - sizeof(udp_queue_envelope_t)) {
        payload_len = actual_frame_len - sizeof(udp_queue_envelope_t);
    }

    size_t copy_len = (payload_len > max_len) ? max_len : payload_len;
    kmemcpy(buf, payload_ptr, copy_len);
    *out_len = copy_len;

    if (out_src_ip) {
        *out_src_ip = env->src_ip;
    }
    if (out_src_port) {
        *out_src_port = env->src_port;
    }

    return EOK;
}

int udp_socket_recv(udp_socket_t* sock, void* buf, size_t max_len, size_t* out_len) {
    return udp_socket_recvfrom(sock, buf, max_len, out_len, NULL, NULL);
}

/* Ingress Layer 4 Protocol Demultiplexing Handler */
int udp_rx_handler(net_device_t* dev,
                   const ipv4_header_t* ip_hdr,
                   const void* payload,
                   size_t len) {
    (void)dev;
    if (!ip_hdr || !payload || len < UDP_HEADER_LEN) {
        spinlock_acquire(&g_udp_lock);
        g_udp_stats.dropped_malformed++;
        spinlock_release(&g_udp_lock);
        return -EINVAL;
    }

    const udp_header_t* hdr = (const udp_header_t*)payload;
    uint16_t src_port = net_ntohs(hdr->src_port);
    uint16_t dest_port = net_ntohs(hdr->dest_port);
    uint16_t udp_len = net_ntohs(hdr->length);

    if (udp_len < UDP_HEADER_LEN || udp_len > len) {
        spinlock_acquire(&g_udp_lock);
        g_udp_stats.dropped_malformed++;
        spinlock_release(&g_udp_lock);
        return -EINVAL;
    }

    /* Checksum Verification: RFC 768 / RFC 1122
     * Checksum value 0x0000 denotes transmitter did not generate checksum.
     */
    if (hdr->checksum != 0) {
        uint16_t calc_csum = udp_checksum(ip_hdr->src_ip, ip_hdr->dest_ip, payload, udp_len);
        if (net_ntohs(hdr->checksum) != calc_csum) {
            spinlock_acquire(&g_udp_lock);
            g_udp_stats.bad_checksum++;
            spinlock_release(&g_udp_lock);
            return -EINVAL;
        }
    }

    /* Locate Bound Target Socket */
    udp_socket_t* target = NULL;
    int best_score = -1;

    spinlock_acquire(&g_udp_lock);
    for (size_t i = 0; i < UDP_MAX_SOCKETS; i++) {
        udp_socket_t* s = &g_udp_sockets[i];
        if (!s->active || s->local_port != dest_port) {
            continue;
        }

        /* Check connected socket constraint */
        if (s->connected) {
            if (s->remote_ip != ip_hdr->src_ip || s->remote_port != src_port) {
                continue;
            }
        }

        /* Evaluate binding specificity score */
        int score = 0;
        if (s->local_ip == ip_hdr->dest_ip) {
            score += 2;
        } else if (s->local_ip == 0) {
            score += 1;
        } else {
            continue;
        }

        if (s->connected) {
            score += 4;
        }

        if (score > best_score) {
            best_score = score;
            target = s;
        }
    }

    if (target != NULL) {
        /* Matching socket found: Deliver datagram */
        size_t payload_bytes = udp_len - UDP_HEADER_LEN;
        const void* payload_data = (const uint8_t*)payload + UDP_HEADER_LEN;

        g_udp_stats.rx_datagrams++;
        g_udp_stats.rx_bytes += payload_bytes;

        spinlock_acquire(&target->lock);
        target->rx_packets++;
        target->rx_bytes += payload_bytes;

        /* Deliver to user notification callback if registered */
        if (target->rx_callback != NULL) {
            udp_rx_callback_fn cb = target->rx_callback;
            void* arg = target->callback_arg;
            spinlock_release(&target->lock);
            spinlock_release(&g_udp_lock);

            cb(target, ip_hdr->src_ip, src_port, payload_data, payload_bytes, arg);

            spinlock_acquire(&g_udp_lock);
            spinlock_acquire(&target->lock);
        }

        /* Pack and enqueue into bounded receive FIFO */
        uint8_t frame_buf[NET_PKT_BUFFER_SIZE];
        size_t frame_len = sizeof(udp_queue_envelope_t) + payload_bytes;

        if (frame_len <= sizeof(frame_buf)) {
            udp_queue_envelope_t* env = (udp_queue_envelope_t*)frame_buf;
            env->src_ip = ip_hdr->src_ip;
            env->dest_ip = ip_hdr->dest_ip;
            env->src_port = src_port;
            env->dest_port = dest_port;
            env->payload_len = (uint16_t)payload_bytes;

            if (payload_bytes > 0) {
                kmemcpy(frame_buf + sizeof(udp_queue_envelope_t), payload_data, payload_bytes);
            }

            int q_rc = net_queue_push(&target->rx_queue, frame_buf, frame_len, NET_PKT_F_NONE);
            if (q_rc != EOK) {
                target->dropped_packets++;
                g_udp_stats.dropped_queue_full++;
            }
        } else {
            target->dropped_packets++;
            g_udp_stats.dropped_queue_full++;
        }

        spinlock_release(&target->lock);
        spinlock_release(&g_udp_lock);
        return EOK;
    }

    /* No socket bound: RFC 768 / RFC 1122 Destination Unreachable Port Unreachable */
    g_udp_stats.port_unreach++;
    spinlock_release(&g_udp_lock);

    /* Generate ICMP Port Unreachable only if not broadcast/multicast */
    if (!is_broadcast_or_multicast(ip_hdr->dest_ip) && !is_broadcast_or_multicast(ip_hdr->src_ip)) {
        uint8_t orig_snapshot[sizeof(ipv4_header_t) + UDP_HEADER_LEN];
        kmemcpy(orig_snapshot, ip_hdr, sizeof(ipv4_header_t));
        kmemcpy(orig_snapshot + sizeof(ipv4_header_t), payload, UDP_HEADER_LEN);

        icmp_send_error(ip_hdr->src_ip,
                        ICMP_TYPE_DEST_UNREACH,
                        ICMP_CODE_PORT_UNREACH,
                        orig_snapshot,
                        sizeof(orig_snapshot));
    }

    return -ECONNREFUSED;
}

/* Subsystem Lifecycle */
void udp_init(void) {
    spinlock_init(&g_udp_lock);
    kmemset(g_udp_sockets, 0, sizeof(g_udp_sockets));
    kmemset(&g_udp_stats, 0, sizeof(g_udp_stats));
    g_next_ephemeral_port = UDP_EPHEMERAL_PORT_MIN;

    /* Register UDP protocol handler with IPv4 layer */
    ipv4_register_handler(ipv4_get_default_registry(), IP_PROTO_UDP, udp_rx_handler);
}

void udp_get_stats(udp_stats_t* out_stats) {
    if (!out_stats) {
        return;
    }
    spinlock_acquire(&g_udp_lock);
    *out_stats = g_udp_stats;
    spinlock_release(&g_udp_lock);
}

void udp_reset_stats(void) {
    spinlock_acquire(&g_udp_lock);
    kmemset(&g_udp_stats, 0, sizeof(g_udp_stats));
    spinlock_release(&g_udp_lock);
}
