#include "zefite/net/tcp.h"
#include "zefite/net/ipv4.h"
#include "zefite/net/arp.h"
#include "zefite/kstring.h"
#include "zefite/sha256.h"

/* Static Global Socket Table and Diagnostic State */
static tcp_socket_t g_tcp_sockets[TCP_MAX_SOCKETS];
static spinlock_t   g_tcp_lock = {0};
static tcp_stats_t  g_tcp_stats = {0};
static uint16_t     g_next_ephemeral_port = TCP_EPHEMERAL_PORT_MIN;
static uint8_t      g_isn_secret[SHA256_DIGEST_SIZE];
static uint32_t     g_isn_clock = 0U;
static uint64_t     g_isn_epoch = 0ULL;

static uint64_t tcp_read_clock_entropy(void) {
#if defined(__x86_64__) || defined(_M_X64)
    uint32_t lo = 0U;
    uint32_t hi = 0U;
    __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | (uint64_t)lo;
#else
    return 0ULL;
#endif
}

static void tcp_reseed_isn_locked(void) {
    sha256_ctx_t ctx;
    uint64_t tsc = tcp_read_clock_entropy();
    uintptr_t addr_entropy = (uintptr_t)&ctx ^ (uintptr_t)&g_tcp_sockets[0];

    g_isn_epoch++;
    sha256_init(&ctx);
    sha256_update(&ctx, g_isn_secret, sizeof(g_isn_secret));
    sha256_feed_u64_le(&ctx, tsc);
    sha256_feed_u64_le(&ctx, (uint64_t)addr_entropy);
    sha256_feed_u64_le(&ctx, g_isn_epoch);
    sha256_final(&ctx, g_isn_secret);

    g_isn_clock += 0x01000000U + (uint32_t)(tsc & 0x00FFFFFFU);
}

static uint32_t tcp_generate_isn_locked(uint32_t local_ip,
                                        uint16_t local_port,
                                        uint32_t remote_ip,
                                        uint16_t remote_port) {
    uint64_t tsc = tcp_read_clock_entropy();
    uint32_t delta = (uint32_t)((tsc >> 4) & 0xFFFFU);
    if (delta == 0U) {
        delta = 64U;
    }
    g_isn_clock += delta;

    sha256_ctx_t ctx;
    uint8_t digest[SHA256_DIGEST_SIZE];
    sha256_init(&ctx);
    sha256_update(&ctx, g_isn_secret, sizeof(g_isn_secret));
    sha256_feed_u32_le(&ctx, local_ip);
    sha256_feed_u16_le(&ctx, local_port);
    sha256_feed_u32_le(&ctx, remote_ip);
    sha256_feed_u16_le(&ctx, remote_port);
    sha256_final(&ctx, digest);

    uint32_t hash_word = ((uint32_t)digest[0]) |
                         ((uint32_t)digest[1] << 8) |
                         ((uint32_t)digest[2] << 16) |
                         ((uint32_t)digest[3] << 24);
    return g_isn_clock + hash_word;
}

struct tcp_pending_send {
    uint32_t end;
    uint32_t ack;
    bool close_requested;
};

static int tcp_close_and_unlock(tcp_socket_t* sock);

/* RFC 793 / RFC 1071 16-Bit One's Complement TCP Checksum */
uint16_t tcp_checksum(uint32_t src_ip,
                      uint32_t dest_ip,
                      const void* tcp_segment,
                      size_t len) {
    if (!tcp_segment || len < TCP_HEADER_MIN_LEN) {
        return 0;
    }

    /* Serialize the 12-byte pseudo-header into bytes so GCC cannot treat the
     * struct fields as dead under strict aliasing when summing 16-bit words. */
    uint8_t pseudo[12];
    kmemcpy(pseudo, &src_ip, 4);
    kmemcpy(pseudo + 4, &dest_ip, 4);
    pseudo[8] = 0U;
    pseudo[9] = IP_PROTO_TCP;
    uint16_t nlen = net_htons((uint16_t)len);
    kmemcpy(pseudo + 10, &nlen, 2);

    uint32_t sum = 0;
    for (size_t i = 0; i < sizeof(pseudo); i += 2U) {
        uint16_t word = (uint16_t)(((uint16_t)pseudo[i] << 8) | (uint16_t)pseudo[i + 1U]);
        sum += word;
    }

    /* Sum TCP Header and Payload (treating checksum field at offset 16..17 as 0) */
    const uint8_t* ptr = (const uint8_t*)tcp_segment;
    size_t rem = len;
    size_t offset = 0;

    while (rem > 1) {
        uint16_t word;
        if (offset == 16) {
            word = 0;
        } else {
            word = (uint16_t)(((uint16_t)ptr[offset] << 8) | (uint16_t)ptr[offset + 1]);
        }
        sum += word;
        offset += 2;
        rem -= 2;
    }

    if (rem == 1) {
        uint16_t word = (uint16_t)((uint16_t)ptr[offset] << 8);
        sum += word;
    }

    while (sum >> 16) {
        sum = (sum & 0xFFFFU) + (sum >> 16);
    }
    uint16_t res = (uint16_t)(~sum);
    return (res == 0) ? 0xFFFFU : res;
}

/* Internal Segment Transmission Dispatcher */
static int tcp_send_segment_raw(uint32_t src_ip,
                                uint32_t dest_ip,
                                uint16_t src_port,
                                uint16_t dest_port,
                                uint32_t seq,
                                uint32_t ack,
                                uint8_t flags,
                                uint16_t window,
                                const void* payload,
                                size_t payload_len) {
    if (dest_ip == 0 || dest_port == 0) {
        return -EINVAL;
    }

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
    int rc = tcp_build_segment(&pkt, src_ip, dest_ip, src_port, dest_port,
                               seq, ack, flags, window, payload, payload_len);
    if (rc != EOK) {
        return rc;
    }

    rc = ipv4_send_packet(ipv4_get_default_routing_table(),
                          arp_get_default_table(),
                          dest_ip,
                          IP_PROTO_TCP,
                          pkt.data,
                          pkt.length);
    if (rc == EOK) {
        spinlock_acquire(&g_tcp_lock);
        g_tcp_stats.tx_segments++;
        g_tcp_stats.tx_bytes += payload_len;
        spinlock_release(&g_tcp_lock);
    }
    return rc;
}

/* Packet Serialization API */
int tcp_build_segment(net_pkt_t* pkt,
                      uint32_t src_ip,
                      uint32_t dest_ip,
                      uint16_t src_port,
                      uint16_t dest_port,
                      uint32_t seq,
                      uint32_t ack,
                      uint8_t flags,
                      uint16_t window,
                      const void* payload,
                      size_t payload_len) {
    if (!pkt || src_port == 0 || dest_port == 0 || (!payload && payload_len > 0U)) {
        return -EINVAL;
    }

    if (payload_len > NET_PKT_BUFFER_SIZE - TCP_HEADER_MIN_LEN) {
        return -EMSGSIZE;
    }
    size_t total_len = TCP_HEADER_MIN_LEN + payload_len;

    tcp_header_t* hdr = (tcp_header_t*)pkt->data;
    kmemset(hdr, 0, TCP_HEADER_MIN_LEN);

    hdr->src_port = net_htons(src_port);
    hdr->dest_port = net_htons(dest_port);
    hdr->seq_num = net_htonl(seq);
    hdr->ack_num = net_htonl(ack);
    tcp_set_header_len(hdr, TCP_HEADER_MIN_LEN);
    hdr->flags = flags;
    hdr->window_size = net_htons(window);
    hdr->checksum = 0;
    hdr->urgent_ptr = 0;

    if (payload && payload_len > 0) {
        kmemcpy(pkt->data + TCP_HEADER_MIN_LEN, payload, payload_len);
    }

    uint16_t csum = tcp_checksum(src_ip, dest_ip, pkt->data, total_len);
    hdr->checksum = net_htons(csum);

    pkt->length = (uint32_t)total_len;
    pkt->head = 0;
    pkt->tail = (uint32_t)total_len;
    return EOK;
}

/* Packet Parsing API */
int tcp_parse_segment(const void* buf,
                      size_t len,
                      tcp_header_t* out_hdr,
                      const void** out_payload,
                      size_t* out_payload_len) {
    if (!buf || len < TCP_HEADER_MIN_LEN || !out_hdr) {
        return -EINVAL;
    }

    const tcp_header_t* hdr = (const tcp_header_t*)buf;
    size_t hdr_len = tcp_header_len(hdr);

    if (hdr_len < TCP_HEADER_MIN_LEN || hdr_len > len) {
        return -EINVAL;
    }

    out_hdr->src_port = net_ntohs(hdr->src_port);
    out_hdr->dest_port = net_ntohs(hdr->dest_port);
    out_hdr->seq_num = net_ntohl(hdr->seq_num);
    out_hdr->ack_num = net_ntohl(hdr->ack_num);
    out_hdr->data_offset_res = hdr->data_offset_res;
    out_hdr->flags = hdr->flags;
    out_hdr->window_size = net_ntohs(hdr->window_size);
    out_hdr->checksum = net_ntohs(hdr->checksum);
    out_hdr->urgent_ptr = net_ntohs(hdr->urgent_ptr);

    if (out_payload) {
        *out_payload = (const uint8_t*)buf + hdr_len;
    }
    if (out_payload_len) {
        *out_payload_len = len - hdr_len;
    }

    return EOK;
}

/* Autonomous RFC 793 Reset Segment Dispatch */
int tcp_send_rst(uint32_t src_ip,
                 uint32_t dest_ip,
                 uint16_t src_port,
                 uint16_t dest_port,
                 uint32_t seq,
                 uint32_t ack,
                 bool ack_valid) {
    uint8_t flags = TCP_FLAG_RST;
    uint32_t rst_seq = seq;
    uint32_t rst_ack = 0;

    if (ack_valid) {
        rst_seq = ack;
    } else {
        flags |= TCP_FLAG_ACK;
        rst_ack = seq + 1;
    }

    int rc = tcp_send_segment_raw(src_ip, dest_ip, src_port, dest_port,
                                  rst_seq, rst_ack, flags, 0, NULL, 0);

    spinlock_acquire(&g_tcp_lock);
    g_tcp_stats.rst_sent++;
    spinlock_release(&g_tcp_lock);

    return rc;
}

/* Socket Allocation and Management */
static tcp_socket_t* tcp_alloc_locked(void) {
    for (size_t i = 0; i < TCP_MAX_SOCKETS; i++) {
        tcp_socket_t* sock = &g_tcp_sockets[i];
        if (sock->active || sock->ingress_refs) continue;
        kmemset(sock, 0, sizeof(*sock));
        sock->id = (int)i;
        sock->active = true;
        sock->mss = TCP_DEFAULT_MSS;
        sock->rcv_wnd = TCP_DEFAULT_WINDOW;
        sock->snd_wnd = TCP_DEFAULT_WINDOW;
        spinlock_init(&sock->lock);
        return sock;
    }
    return NULL;
}

int tcp_socket_create(tcp_socket_t** out_sock) {
    if (!out_sock) return -EINVAL;
    spinlock_acquire(&g_tcp_lock);
    *out_sock = tcp_alloc_locked();
    spinlock_release(&g_tcp_lock);
    return *out_sock ? EOK : -ENOSPC;
}

static void detach_child_locked(tcp_socket_t* child) {
    tcp_socket_t* parent = child->parent;
    size_t index = 0;
    while (parent->pending[index] != child) index++;
    for (++index; index < parent->pending_count; index++) {
        parent->pending[index - 1] = parent->pending[index];
    }
    parent->pending[--parent->pending_count] = NULL;
    child->parent = NULL;
    child->accept_ready = false;
}

static void discard_child_locked(tcp_socket_t* child) {
    detach_child_locked(child);
    child->retired = true;
    child->active = false;
}

static tcp_socket_t* ready_child_locked(tcp_socket_t* listener) {
    for (size_t i = 0; i < listener->pending_count; i++) {
        if (listener->pending[i]->accept_ready) return listener->pending[i];
    }
    return NULL;
}

bool tcp_socket_accept_ready(tcp_socket_t* listener) {
    spinlock_acquire(&g_tcp_lock);
    bool ready = listener && listener->active && ready_child_locked(listener);
    spinlock_release(&g_tcp_lock);
    return ready;
}

int tcp_socket_accept(tcp_socket_t* listener, tcp_socket_t** out_child) {
    if (!listener || !out_child) return -EINVAL;
    spinlock_acquire(&g_tcp_lock);
    *out_child = ready_child_locked(listener);
    if (*out_child) detach_child_locked(*out_child);
    spinlock_release(&g_tcp_lock);
    return *out_child ? EOK : -EAGAIN;
}

int tcp_socket_bind(tcp_socket_t* sock, uint32_t local_ip, uint16_t local_port) {
    if (!sock || !sock->active) {
        return -EINVAL;
    }

    spinlock_acquire(&sock->lock);
    if (sock->pending_send || sock->backlog) {
        spinlock_release(&sock->lock);
        return -EBUSY;
    }
    spinlock_acquire(&g_tcp_lock);

    /* Allocate ephemeral port if 0 */
    if (local_port == 0) {
        bool found = false;
        for (uint32_t attempt = 0; attempt < (TCP_EPHEMERAL_PORT_MAX - TCP_EPHEMERAL_PORT_MIN + 1); attempt++) {
            uint16_t candidate = g_next_ephemeral_port;
            if (g_next_ephemeral_port == TCP_EPHEMERAL_PORT_MAX) {
                g_next_ephemeral_port = TCP_EPHEMERAL_PORT_MIN;
            } else {
                g_next_ephemeral_port++;
            }

            bool in_use = false;
            for (size_t i = 0; i < TCP_MAX_SOCKETS; i++) {
                if (g_tcp_sockets[i].active && g_tcp_sockets[i].local_port == candidate) {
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
            spinlock_release(&g_tcp_lock);
            spinlock_release(&sock->lock);
            return -EADDRINUSE;
        }
    } else {
        /* Verify port is not already bound */
        for (size_t i = 0; i < TCP_MAX_SOCKETS; i++) {
            if (g_tcp_sockets[i].active &&
                &g_tcp_sockets[i] != sock &&
                g_tcp_sockets[i].local_port == local_port) {
                if (g_tcp_sockets[i].local_ip == 0 ||
                    local_ip == 0 ||
                    g_tcp_sockets[i].local_ip == local_ip) {
                    spinlock_release(&g_tcp_lock);
                    spinlock_release(&sock->lock);
                    return -EADDRINUSE;
                }
            }
        }
    }

    sock->local_ip = local_ip;
    sock->local_port = local_port;
    spinlock_release(&g_tcp_lock);
    spinlock_release(&sock->lock);
    return EOK;
}

static int tcp_listen(tcp_socket_t* sock, size_t backlog) {
    if (!sock || !sock->active) {
        return -EINVAL;
    }

    if (sock->local_port == 0) {
        int rc = tcp_socket_bind(sock, sock->local_ip, 0);
        if (rc != EOK) {
            return rc;
        }
    }

    spinlock_acquire(&sock->lock);
    if (sock->pending_send) {
        spinlock_release(&sock->lock);
        return -EBUSY;
    }
    if (sock->state != TCP_STATE_CLOSED && sock->state != TCP_STATE_LISTEN) {
        spinlock_release(&sock->lock);
        return -EINVAL;
    }
    spinlock_acquire(&g_tcp_lock);
    if (sock->backlog && !backlog) {
        spinlock_release(&g_tcp_lock);
        spinlock_release(&sock->lock);
        return -EBUSY;
    }
    sock->retired = false;
    sock->backlog = backlog;
    sock->state = TCP_STATE_LISTEN;
    spinlock_release(&g_tcp_lock);
    spinlock_release(&sock->lock);
    return EOK;
}

int tcp_socket_listen(tcp_socket_t* sock) {
    return tcp_listen(sock, 0);
}

int tcp_socket_listen_backlog(tcp_socket_t* sock, size_t backlog) {
    if (!backlog || backlog > TCP_MAX_BACKLOG) return -EINVAL;
    return tcp_listen(sock, backlog);
}

int tcp_socket_connect(tcp_socket_t* sock, uint32_t remote_ip, uint16_t remote_port) {
    if (!sock || !sock->active || remote_ip == 0 || remote_port == 0) {
        return -EINVAL;
    }

    if (sock->local_port == 0) {
        int rc = tcp_socket_bind(sock, sock->local_ip, 0);
        if (rc != EOK) {
            return rc;
        }
    }

    spinlock_acquire(&sock->lock);
    if (sock->pending_send || sock->backlog) {
        spinlock_release(&sock->lock);
        return -EBUSY;
    }
    if (sock->state == TCP_STATE_ESTABLISHED) {
        spinlock_release(&sock->lock);
        return -EISCONN;
    }
    if (sock->state == TCP_STATE_SYN_SENT || sock->state == TCP_STATE_SYN_RECEIVED) {
        spinlock_release(&sock->lock);
        return -EALREADY;
    }
    if (sock->state != TCP_STATE_CLOSED) {
        spinlock_release(&sock->lock);
        return -EINVAL;
    }

    uint32_t prev_local_ip = sock->local_ip;
    if (sock->local_ip == 0) {
        ipv4_route_entry_t route;
        int r_rc = ipv4_route_lookup(ipv4_get_default_routing_table(), remote_ip, &route);
        if (r_rc == EOK && route.dev) {
            sock->local_ip = route.dev->ipv4_addr;
        } else {
            sock->local_ip = net_ipv4(127, 0, 0, 1);
        }
    }

    spinlock_acquire(&g_tcp_lock);
    sock->retired = false;
    sock->simultaneous_open = false;
    sock->handshake_retries = 0U;
    sock->remote_ip = remote_ip;
    sock->remote_port = remote_port;
    sock->iss = tcp_generate_isn_locked(sock->local_ip, sock->local_port, remote_ip, remote_port);
    spinlock_release(&g_tcp_lock);
    sock->snd_una = sock->iss;
    sock->snd_nxt = sock->iss + 1;
    sock->state = TCP_STATE_SYN_SENT;

    uint32_t src_ip = sock->local_ip;
    uint16_t src_port = sock->local_port;
    uint32_t iss = sock->iss;
    uint16_t rcv_wnd = (uint16_t)sock->rcv_wnd;
    spinlock_release(&sock->lock);

    /* Dispatch initial SYN segment; roll back state if local transmission fails */
    int rc = tcp_send_segment_raw(src_ip, remote_ip, src_port, remote_port,
                                  iss, 0, TCP_FLAG_SYN, rcv_wnd, NULL, 0);
    if (rc != EOK) {
        spinlock_acquire(&sock->lock);
        if (sock->state == TCP_STATE_SYN_SENT && sock->iss == iss) {
            sock->state = TCP_STATE_CLOSED;
            sock->local_ip = prev_local_ip;
            sock->remote_ip = 0;
            sock->remote_port = 0;
            sock->iss = 0;
            sock->snd_una = 0;
            sock->snd_nxt = 0;
            sock->handshake_retries = 0U;
        }
        spinlock_release(&sock->lock);
    }
    return rc;
}

int tcp_socket_retry_handshake(tcp_socket_t* sock) {
    if (!sock || !sock->active) {
        return -EINVAL;
    }

    spinlock_acquire(&sock->lock);
    if (sock->retired) {
        spinlock_release(&sock->lock);
        return -EINVAL;
    }

    if (sock->state == TCP_STATE_SYN_SENT) {
        if (sock->handshake_retries >= TCP_HANDSHAKE_MAX_RETRIES) {
            sock->state = TCP_STATE_CLOSED;
            sock->retired = true;
            spinlock_acquire(&g_tcp_lock);
            g_tcp_stats.conn_aborted++;
            spinlock_release(&g_tcp_lock);
            spinlock_release(&sock->lock);
            return -ETIMEDOUT;
        }

        sock->handshake_retries++;
        uint32_t src_ip = sock->local_ip;
        uint32_t dst_ip = sock->remote_ip;
        uint16_t src_port = sock->local_port;
        uint16_t dst_port = sock->remote_port;
        uint32_t iss = sock->iss;
        uint16_t rcv_wnd = (uint16_t)sock->rcv_wnd;
        spinlock_release(&sock->lock);

        return tcp_send_segment_raw(src_ip, dst_ip, src_port, dst_port,
                                    iss, 0, TCP_FLAG_SYN, rcv_wnd, NULL, 0);
    }

    if (sock->state == TCP_STATE_SYN_RECEIVED) {
        if (sock->handshake_retries >= TCP_HANDSHAKE_MAX_RETRIES) {
            spinlock_acquire(&g_tcp_lock);
            if (sock->parent) {
                discard_child_locked(sock);
            } else if (sock->simultaneous_open) {
                sock->state = TCP_STATE_CLOSED;
                sock->retired = true;
            } else {
                sock->state = TCP_STATE_LISTEN;
                sock->remote_ip = 0;
                sock->remote_port = 0;
                sock->irs = 0;
                sock->rcv_nxt = 0;
                sock->iss = 0;
                sock->snd_una = 0;
                sock->snd_nxt = 0;
                sock->handshake_retries = 0U;
            }
            g_tcp_stats.conn_aborted++;
            spinlock_release(&g_tcp_lock);
            spinlock_release(&sock->lock);
            return -ETIMEDOUT;
        }

        sock->handshake_retries++;
        uint32_t src_ip = sock->local_ip;
        uint32_t dst_ip = sock->remote_ip;
        uint16_t src_port = sock->local_port;
        uint16_t dst_port = sock->remote_port;
        uint32_t iss = sock->iss;
        uint32_t ack = sock->rcv_nxt;
        uint16_t rcv_wnd = (uint16_t)sock->rcv_wnd;
        spinlock_release(&sock->lock);

        return tcp_send_segment_raw(src_ip, dst_ip, src_port, dst_port,
                                    iss, ack, TCP_FLAG_SYN | TCP_FLAG_ACK, rcv_wnd, NULL, 0);
    }

    spinlock_release(&sock->lock);
    return -EINVAL;
}

int tcp_handshake_tick(void) {
    tcp_socket_t* targets[TCP_MAX_SOCKETS];
    size_t count = 0U;

    spinlock_acquire(&g_tcp_lock);
    for (size_t i = 0; i < TCP_MAX_SOCKETS; i++) {
        tcp_socket_t* s = &g_tcp_sockets[i];
        if (s->active && !s->retired &&
            (s->state == TCP_STATE_SYN_SENT || s->state == TCP_STATE_SYN_RECEIVED)) {
            s->ingress_refs++;
            targets[count++] = s;
        }
    }
    spinlock_release(&g_tcp_lock);

    for (size_t i = 0; i < count; i++) {
        (void)tcp_socket_retry_handshake(targets[i]);
        spinlock_acquire(&g_tcp_lock);
        targets[i]->ingress_refs--;
        spinlock_release(&g_tcp_lock);
    }

    return (int)count;
}

int tcp_socket_send(tcp_socket_t* sock, const void* data, size_t len) {
    if (!sock || !sock->active || !data || len == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&sock->lock);
    if (sock->state != TCP_STATE_ESTABLISHED && sock->state != TCP_STATE_CLOSE_WAIT) {
        spinlock_release(&sock->lock);
        return -ENOTCONN;
    }
    if (sock->pending_send) {
        spinlock_release(&sock->lock);
        return -EAGAIN;
    }
    if (len > NET_PKT_BUFFER_SIZE - TCP_HEADER_MIN_LEN) {
        spinlock_release(&sock->lock);
        return -EMSGSIZE;
    }
    if (len > TCP_TX_BUFFER_SIZE - sock->tx_count) {
        spinlock_release(&sock->lock);
        return -ENOBUFS;
    }

    uint32_t src_ip = sock->local_ip;
    uint32_t dest_ip = sock->remote_ip;
    uint16_t src_port = sock->local_port;
    uint16_t dest_port = sock->remote_port;
    uint32_t seq = sock->snd_nxt;
    uint32_t ack = sock->rcv_nxt;
    uint16_t rcv_wnd = (uint16_t)sock->rcv_wnd;

    struct tcp_pending_send pending = { .end = seq + (uint32_t)len, .ack = seq };
    sock->pending_send = &pending;
    spinlock_release(&sock->lock);

    int rc = tcp_send_segment_raw(src_ip, dest_ip, src_port, dest_port,
                                  seq, ack, TCP_FLAG_ACK | TCP_FLAG_PSH,
                                  rcv_wnd, data, len);
    spinlock_acquire(&sock->lock);
    sock->pending_send = NULL;
    if (rc == EOK) {
        sock->snd_nxt = pending.end;
        uint32_t acked_here = 0U;
        if (TCP_SEQ_GT(pending.ack, seq)) {
            acked_here = pending.ack - seq;
            if (acked_here > (uint32_t)len) {
                acked_here = (uint32_t)len;
            }
            if (sock->tx_count > 0U) {
                sock->tx_tail = (sock->tx_tail + sock->tx_count) % TCP_TX_BUFFER_SIZE;
                sock->tx_count = 0U;
            }
            sock->snd_una = pending.ack;
            sock->tx_retries = 0U;
        }
        const uint8_t* unacked = (const uint8_t*)data + acked_here;
        size_t unacked_len = len - (size_t)acked_here;
        for (size_t i = 0; i < unacked_len; i++) {
            sock->tx_buf[sock->tx_head] = unacked[i];
            sock->tx_head = (sock->tx_head + 1U) % TCP_TX_BUFFER_SIZE;
        }
        sock->tx_count += unacked_len;
        sock->tx_segments++;
        sock->tx_bytes += len;
    }
    if (pending.close_requested)
        tcp_close_and_unlock(sock);
    else
        spinlock_release(&sock->lock);
    return rc;
}

int tcp_socket_retransmit(tcp_socket_t* sock) {
    if (!sock || !sock->active) {
        return -EINVAL;
    }

    spinlock_acquire(&sock->lock);
    if (sock->retired || sock->state < TCP_STATE_ESTABLISHED) {
        spinlock_release(&sock->lock);
        return -EINVAL;
    }
    if (sock->pending_send) {
        spinlock_release(&sock->lock);
        return -EAGAIN;
    }

    bool has_unacked_data = (sock->tx_count > 0U);
    bool has_unacked_fin = (!has_unacked_data && sock->tx_fin_pending &&
                            TCP_SEQ_LT(sock->snd_una, sock->snd_nxt));
    if (!has_unacked_data && !has_unacked_fin) {
        spinlock_release(&sock->lock);
        return EOK;
    }

    if (sock->tx_retries >= TCP_DATA_MAX_RETRIES) {
        tcp_state_t previous = sock->state;
        sock->state = TCP_STATE_CLOSED;
        sock->tx_count = 0U;
        sock->tx_fin_pending = false;
        spinlock_acquire(&g_tcp_lock);
        sock->retired = true;
        if (sock->parent) {
            discard_child_locked(sock);
        } else if (previous != TCP_STATE_ESTABLISHED && previous != TCP_STATE_CLOSE_WAIT) {
            sock->active = false;
        }
        g_tcp_stats.conn_aborted++;
        spinlock_release(&g_tcp_lock);
        spinlock_release(&sock->lock);
        return -ETIMEDOUT;
    }

    sock->tx_retries++;
    uint32_t src_ip = sock->local_ip;
    uint32_t dst_ip = sock->remote_ip;
    uint16_t src_port = sock->local_port;
    uint16_t dst_port = sock->remote_port;
    uint32_t seq = sock->snd_una;
    uint32_t ack = sock->rcv_nxt;
    uint16_t rcv_wnd = (uint16_t)sock->rcv_wnd;

    if (has_unacked_data) {
        uint8_t seg_buf[NET_PKT_BUFFER_SIZE - TCP_HEADER_MIN_LEN];
        size_t max_seg = (size_t)sock->mss;
        if (max_seg == 0U || max_seg > sizeof(seg_buf)) {
            max_seg = sizeof(seg_buf);
        }
        size_t chunk = (sock->tx_count < max_seg) ? sock->tx_count : max_seg;
        if (sock->snd_wnd == 0U) {
            chunk = 1U;
        } else if (chunk > sock->snd_wnd) {
            chunk = sock->snd_wnd;
        }
        for (size_t i = 0; i < chunk; i++) {
            seg_buf[i] = sock->tx_buf[(sock->tx_tail + i) % TCP_TX_BUFFER_SIZE];
        }
        spinlock_release(&sock->lock);

        int rc = tcp_send_segment_raw(src_ip, dst_ip, src_port, dst_port,
                                      seq, ack, TCP_FLAG_ACK | TCP_FLAG_PSH,
                                      rcv_wnd, seg_buf, chunk);
        if (rc == EOK) {
            spinlock_acquire(&g_tcp_lock);
            g_tcp_stats.retransmitted_segments++;
            spinlock_release(&g_tcp_lock);
        }
        return rc;
    }

    spinlock_release(&sock->lock);
    int rc = tcp_send_segment_raw(src_ip, dst_ip, src_port, dst_port,
                                  seq, ack, TCP_FLAG_FIN | TCP_FLAG_ACK,
                                  rcv_wnd, NULL, 0);
    if (rc == EOK) {
        spinlock_acquire(&g_tcp_lock);
        g_tcp_stats.retransmitted_segments++;
        spinlock_release(&g_tcp_lock);
    }
    return rc;
}

int tcp_retransmit_tick(void) {
    tcp_socket_t* targets[TCP_MAX_SOCKETS];
    size_t count = 0U;

    spinlock_acquire(&g_tcp_lock);
    for (size_t i = 0; i < TCP_MAX_SOCKETS; i++) {
        tcp_socket_t* s = &g_tcp_sockets[i];
        if (s->active && !s->retired && s->state >= TCP_STATE_ESTABLISHED &&
            (s->tx_count > 0U || s->tx_fin_pending)) {
            s->ingress_refs++;
            targets[count++] = s;
        }
    }
    spinlock_release(&g_tcp_lock);

    for (size_t i = 0; i < count; i++) {
        (void)tcp_socket_retransmit(targets[i]);
        spinlock_acquire(&g_tcp_lock);
        targets[i]->ingress_refs--;
        spinlock_release(&g_tcp_lock);
    }

    return (int)count;
}

static bool tcp_receives_stream(tcp_state_t state) {
    return state == TCP_STATE_ESTABLISHED || state == TCP_STATE_FIN_WAIT_1 ||
           state == TCP_STATE_FIN_WAIT_2;
}

/* Snapshot the ACK while locked; the network driver runs after unlocking. */
static void tcp_ack_and_unlock(tcp_socket_t* sock) {
    uint32_t local_ip = sock->local_ip, remote_ip = sock->remote_ip;
    uint16_t local_port = sock->local_port, remote_port = sock->remote_port;
    uint32_t seq = sock->snd_nxt, ack = sock->rcv_nxt;
    uint16_t window = (uint16_t)sock->rcv_wnd;
    spinlock_release(&sock->lock);
    tcp_send_segment_raw(local_ip, remote_ip, local_port, remote_port,
                         seq, ack, TCP_FLAG_ACK, window, NULL, 0);
}

int tcp_socket_recv(tcp_socket_t* sock, void* buf, size_t max_len, size_t* out_len) {
    if (!sock || !sock->active || !buf || max_len == 0) {
        return -EINVAL;
    }

    spinlock_acquire(&sock->lock);
    if (sock->rx_count == 0) {
        if (sock->state == TCP_STATE_CLOSE_WAIT || sock->state == TCP_STATE_CLOSED) {
            if (out_len) *out_len = 0;
            spinlock_release(&sock->lock);
            return EOK; /* EOF */
        }
        spinlock_release(&sock->lock);
        return -EAGAIN;
    }

    size_t to_read = (max_len < sock->rx_count) ? max_len : sock->rx_count;
    uint8_t* dest = (uint8_t*)buf;

    for (size_t i = 0; i < to_read; i++) {
        dest[i] = sock->rx_buf[sock->rx_tail];
        sock->rx_tail = (sock->rx_tail + 1) % TCP_RX_BUFFER_SIZE;
    }

    bool reopen = sock->rcv_wnd == 0 && tcp_receives_stream(sock->state);
    sock->rx_count -= to_read;
    sock->rcv_wnd += (uint32_t)to_read;
    if (out_len) {
        *out_len = to_read;
    }

    if (reopen) tcp_ack_and_unlock(sock);
    else spinlock_release(&sock->lock);
    return EOK;
}

static int tcp_close_and_unlock(tcp_socket_t* sock) {
    tcp_state_t prev_state = sock->state;

    if (prev_state == TCP_STATE_CLOSED || prev_state == TCP_STATE_LISTEN || prev_state == TCP_STATE_SYN_SENT) {
        spinlock_acquire(&g_tcp_lock);
        sock->state = TCP_STATE_CLOSED;
        while (sock->pending_count) discard_child_locked(sock->pending[sock->pending_count - 1]);
        sock->backlog = 0;
        sock->active = false;
        spinlock_release(&sock->lock);
        spinlock_release(&g_tcp_lock);
        return EOK;
    }

    if (prev_state == TCP_STATE_ESTABLISHED || prev_state == TCP_STATE_SYN_RECEIVED) {
        uint32_t src_ip = sock->local_ip;
        uint32_t dest_ip = sock->remote_ip;
        uint16_t src_port = sock->local_port;
        uint16_t dest_port = sock->remote_port;
        uint32_t seq = sock->snd_nxt;
        uint32_t ack = sock->rcv_nxt;
        uint16_t rcv_wnd = (uint16_t)sock->rcv_wnd;

        sock->snd_nxt += 1;
        sock->tx_fin_pending = true;
        sock->tx_retries = 0U;
        sock->state = TCP_STATE_FIN_WAIT_1;
        spinlock_release(&sock->lock);

        return tcp_send_segment_raw(src_ip, dest_ip, src_port, dest_port,
                                    seq, ack, TCP_FLAG_FIN | TCP_FLAG_ACK,
                                    rcv_wnd, NULL, 0);
    }

    if (prev_state == TCP_STATE_CLOSE_WAIT) {
        uint32_t src_ip = sock->local_ip;
        uint32_t dest_ip = sock->remote_ip;
        uint16_t src_port = sock->local_port;
        uint16_t dest_port = sock->remote_port;
        uint32_t seq = sock->snd_nxt;
        uint32_t ack = sock->rcv_nxt;
        uint16_t rcv_wnd = (uint16_t)sock->rcv_wnd;

        sock->snd_nxt += 1;
        sock->tx_fin_pending = true;
        sock->tx_retries = 0U;
        sock->state = TCP_STATE_LAST_ACK;
        spinlock_release(&sock->lock);

        return tcp_send_segment_raw(src_ip, dest_ip, src_port, dest_port,
                                    seq, ack, TCP_FLAG_FIN | TCP_FLAG_ACK,
                                    rcv_wnd, NULL, 0);
    }

    spinlock_release(&sock->lock);
    return EOK;
}

int tcp_socket_close(tcp_socket_t* sock) {
    if (!sock || !sock->active) return -EINVAL;
    spinlock_acquire(&sock->lock);
    if (sock->pending_send) {
        sock->pending_send->close_requested = true;
        spinlock_release(&sock->lock);
        return EOK;
    }
    return tcp_close_and_unlock(sock);
}

int tcp_socket_set_callback(tcp_socket_t* sock, tcp_data_callback_fn cb, void* arg) {
    if (!sock || !sock->active) {
        return -EINVAL;
    }

    spinlock_acquire(&sock->lock);
    sock->rx_callback = cb;
    sock->callback_arg = arg;
    spinlock_release(&sock->lock);
    return EOK;
}

static void begin_passive_open_locked(tcp_socket_t* sock, uint32_t remote_ip,
                                      const tcp_header_t* hdr) {
    sock->remote_ip = remote_ip;
    sock->remote_port = hdr->src_port;
    sock->irs = hdr->seq_num;
    sock->rcv_nxt = hdr->seq_num + 1;
    sock->snd_wnd = hdr->window_size;
    sock->simultaneous_open = false;
    sock->handshake_retries = 0U;
    sock->iss = tcp_generate_isn_locked(sock->local_ip, sock->local_port,
                                        remote_ip, hdr->src_port);
    sock->snd_una = sock->iss;
    sock->snd_nxt = sock->iss + 1;
    sock->state = TCP_STATE_SYN_RECEIVED;
}

/* RFC 793 State Machine Ingress Logic */
int tcp_process_segment(tcp_socket_t* sock,
                        uint32_t src_ip,
                        const tcp_header_t* hdr,
                        const void* payload,
                        size_t payload_len) {
    if (!sock || !hdr || (payload_len && !payload) || payload_len > UINT16_MAX) {
        return -EINVAL;
    }

    uint16_t src_port = hdr->src_port;
    uint32_t seq = hdr->seq_num;
    uint32_t ack = hdr->ack_num;
    uint8_t  flags = hdr->flags;
    uint16_t window = hdr->window_size;

    spinlock_acquire(&sock->lock);
    sock->rx_segments++;

    /* 1. In State LISTEN */
    if (sock->state == TCP_STATE_LISTEN) {
        if (flags & TCP_FLAG_RST) {
            spinlock_release(&sock->lock);
            return EOK;
        }
        if (flags & TCP_FLAG_ACK) {
            spinlock_release(&sock->lock);
            return tcp_send_rst(sock->local_ip, src_ip, sock->local_port, src_port, ack, 0, true);
        }
        if ((flags & TCP_FLAG_SYN) && !sock->backlog) {
            spinlock_acquire(&g_tcp_lock);
            begin_passive_open_locked(sock, src_ip, hdr);
            spinlock_release(&g_tcp_lock);

            uint32_t my_ip = sock->local_ip;
            uint16_t my_port = sock->local_port;
            uint32_t my_seq = sock->iss;
            uint32_t my_ack = sock->rcv_nxt;
            uint16_t my_wnd = (uint16_t)sock->rcv_wnd;
            spinlock_release(&sock->lock);

            int rc = tcp_send_segment_raw(my_ip, src_ip, my_port, src_port,
                                          my_seq, my_ack, TCP_FLAG_SYN | TCP_FLAG_ACK,
                                          my_wnd, NULL, 0);
            if (rc != EOK) {
                spinlock_acquire(&sock->lock);
                if (sock->state == TCP_STATE_SYN_RECEIVED && sock->iss == my_seq) {
                    sock->state = TCP_STATE_LISTEN;
                    sock->remote_ip = 0;
                    sock->remote_port = 0;
                    sock->irs = 0;
                    sock->rcv_nxt = 0;
                    sock->iss = 0;
                    sock->snd_una = 0;
                    sock->snd_nxt = 0;
                    sock->handshake_retries = 0U;
                }
                spinlock_release(&sock->lock);
            }
            return rc;
        }
        spinlock_release(&sock->lock);
        return EOK;
    }

    /* 2. In State SYN_SENT */
    if (sock->state == TCP_STATE_SYN_SENT) {
        if (flags & TCP_FLAG_ACK) {
            if (ack != sock->snd_nxt) {
                if (!(flags & TCP_FLAG_RST)) {
                    spinlock_release(&sock->lock);
                    return tcp_send_rst(sock->local_ip, src_ip, sock->local_port, src_port, ack, 0, true);
                }
                spinlock_release(&sock->lock);
                return EOK;
            }
            if (flags & TCP_FLAG_RST) {
                sock->state = TCP_STATE_CLOSED;
                spinlock_acquire(&g_tcp_lock);
                g_tcp_stats.conn_aborted++;
                spinlock_release(&g_tcp_lock);
                spinlock_release(&sock->lock);
                return EOK;
            }
        } else if (flags & TCP_FLAG_RST) {
            /* RFC 9293 Section 3.10.7.3: ignore RST without ACK in SYN-SENT */
            spinlock_release(&sock->lock);
            return EOK;
        }

        if ((flags & (TCP_FLAG_SYN | TCP_FLAG_ACK)) == (TCP_FLAG_SYN | TCP_FLAG_ACK)) {
            sock->irs = seq;
            sock->rcv_nxt = seq + 1;
            sock->snd_una = ack;
            sock->snd_wnd = window;
            sock->handshake_retries = 0U;
            sock->state = TCP_STATE_ESTABLISHED;

            spinlock_acquire(&g_tcp_lock);
            g_tcp_stats.conn_opened++;
            spinlock_release(&g_tcp_lock);

            uint32_t my_ip = sock->local_ip;
            uint16_t my_port = sock->local_port;
            uint32_t my_seq = sock->snd_nxt;
            uint32_t my_ack = sock->rcv_nxt;
            uint16_t my_wnd = (uint16_t)sock->rcv_wnd;
            spinlock_release(&sock->lock);

            /* Reply with final ACK to complete 3-way handshake */
            return tcp_send_segment_raw(my_ip, src_ip, my_port, src_port,
                                        my_seq, my_ack, TCP_FLAG_ACK,
                                        my_wnd, NULL, 0);
        }

        if (flags & TCP_FLAG_SYN) {
            /* Simultaneous open: SYN without ACK transitions SYN_SENT -> SYN_RECEIVED */
            sock->irs = seq;
            sock->rcv_nxt = seq + 1;
            sock->snd_wnd = window;
            sock->simultaneous_open = true;
            sock->handshake_retries = 0U;
            sock->state = TCP_STATE_SYN_RECEIVED;

            uint32_t my_ip = sock->local_ip;
            uint16_t my_port = sock->local_port;
            uint32_t my_seq = sock->iss;
            uint32_t my_ack = sock->rcv_nxt;
            uint16_t my_wnd = (uint16_t)sock->rcv_wnd;
            spinlock_release(&sock->lock);

            return tcp_send_segment_raw(my_ip, src_ip, my_port, src_port,
                                        my_seq, my_ack, TCP_FLAG_SYN | TCP_FLAG_ACK,
                                        my_wnd, NULL, 0);
        }

        spinlock_release(&sock->lock);
        return EOK;
    }

    /* 3. In State SYN_RECEIVED */
    if (sock->state == TCP_STATE_SYN_RECEIVED) {
        if (flags & TCP_FLAG_RST) {
            if (TCP_SEQ_LT(seq, sock->rcv_nxt) ||
                TCP_SEQ_GT(seq, sock->rcv_nxt + sock->rcv_wnd)) {
                spinlock_release(&sock->lock);
                return EOK;
            }
            spinlock_acquire(&g_tcp_lock);
            if (sock->parent || sock->retired || sock->simultaneous_open) {
                sock->state = TCP_STATE_CLOSED;
                if (sock->parent) discard_child_locked(sock);
                else sock->retired = true;
            } else {
                sock->state = TCP_STATE_LISTEN;
                sock->remote_ip = 0;
                sock->remote_port = 0;
                sock->irs = 0;
                sock->rcv_nxt = 0;
                sock->iss = 0;
                sock->snd_una = 0;
                sock->snd_nxt = 0;
                sock->handshake_retries = 0U;
            }
            g_tcp_stats.conn_aborted++;
            spinlock_release(&g_tcp_lock);
            spinlock_release(&sock->lock);
            return EOK;
        }
        if ((flags & (TCP_FLAG_SYN | TCP_FLAG_ACK)) == TCP_FLAG_SYN) {
            if (seq == sock->irs) {
                uint32_t my_ip = sock->local_ip;
                uint16_t my_port = sock->local_port;
                uint32_t my_seq = sock->iss;
                uint32_t my_ack = sock->rcv_nxt;
                uint16_t my_wnd = (uint16_t)sock->rcv_wnd;
                spinlock_release(&sock->lock);

                return tcp_send_segment_raw(my_ip, src_ip, my_port, src_port,
                                            my_seq, my_ack, TCP_FLAG_SYN | TCP_FLAG_ACK,
                                            my_wnd, NULL, 0);
            }
            tcp_ack_and_unlock(sock);
            return EOK;
        }
        if (flags & TCP_FLAG_ACK) {
            if (ack != sock->snd_nxt) {
                spinlock_release(&sock->lock);
                return tcp_send_rst(sock->local_ip, src_ip, sock->local_port, src_port, ack, 0, true);
            }
            if (seq != sock->rcv_nxt) {
                tcp_ack_and_unlock(sock);
                return EOK;
            }
            sock->snd_una = ack;
            sock->snd_wnd = window;
            sock->handshake_retries = 0U;
            sock->state = TCP_STATE_ESTABLISHED;

            spinlock_acquire(&g_tcp_lock);
            if (sock->parent) sock->accept_ready = true;
            g_tcp_stats.conn_opened++;
            spinlock_release(&g_tcp_lock);
        }
    }

    /* 4. In State ESTABLISHED, FIN_WAIT_1, FIN_WAIT_2, CLOSE_WAIT, CLOSING, LAST_ACK, TIME_WAIT */
    if (sock->state >= TCP_STATE_ESTABLISHED) {
        if ((flags & (TCP_FLAG_SYN | TCP_FLAG_ACK)) == (TCP_FLAG_SYN | TCP_FLAG_ACK) &&
            sock->state == TCP_STATE_ESTABLISHED && seq == sock->irs && ack == sock->snd_una) {
            tcp_ack_and_unlock(sock);
            return EOK;
        }
        if (flags & TCP_FLAG_RST) {
            tcp_state_t previous = sock->state;
            sock->state = TCP_STATE_CLOSED;
            spinlock_acquire(&g_tcp_lock);
            sock->retired = true;
            if (sock->parent) discard_child_locked(sock);
            else if (!sock->pending_send && previous != TCP_STATE_ESTABLISHED &&
                     previous != TCP_STATE_CLOSE_WAIT) sock->active = false;
            g_tcp_stats.conn_aborted++;
            spinlock_release(&g_tcp_lock);
            spinlock_release(&sock->lock);
            return EOK;
        }

        /* Update acknowledgment */
        if (flags & TCP_FLAG_ACK) {
            if (TCP_SEQ_GT(ack, sock->snd_una) && TCP_SEQ_LEQ(ack, sock->snd_nxt)) {
                uint32_t newly_acked = ack - sock->snd_una;
                size_t data_acked = (newly_acked < sock->tx_count) ? (size_t)newly_acked : sock->tx_count;
                sock->tx_tail = (sock->tx_tail + data_acked) % TCP_TX_BUFFER_SIZE;
                sock->tx_count -= data_acked;
                if (sock->tx_fin_pending && ack == sock->snd_nxt) {
                    sock->tx_fin_pending = false;
                }
                sock->snd_una = ack;
                sock->tx_retries = 0U;
            } else if (sock->pending_send && TCP_SEQ_GT(ack, sock->pending_send->ack) &&
                       TCP_SEQ_LEQ(ack, sock->pending_send->end)) {
                sock->pending_send->ack = ack;
                if (sock->tx_count > 0U) {
                    sock->tx_tail = (sock->tx_tail + sock->tx_count) % TCP_TX_BUFFER_SIZE;
                    sock->tx_count = 0U;
                    sock->tx_retries = 0U;
                }
            }
            sock->snd_wnd = window;
        }

        size_t accepted = 0;
        const uint8_t* fresh = NULL;
        bool receive_open = tcp_receives_stream(sock->state);
        if (receive_open && payload_len && TCP_SEQ_LEQ(seq, sock->rcv_nxt)) {
            uint32_t prefix = sock->rcv_nxt - seq;
            if (prefix < payload_len) {
                fresh = (const uint8_t*)payload + prefix;
                accepted = payload_len - prefix;
                if (accepted > sock->rcv_wnd) accepted = sock->rcv_wnd;
                for (size_t i = 0; i < accepted; i++) {
                    sock->rx_buf[sock->rx_head] = fresh[i];
                    sock->rx_head = (sock->rx_head + 1) % TCP_RX_BUFFER_SIZE;
                }
                sock->rx_count += accepted;
                sock->rx_bytes += accepted;
                sock->rcv_nxt += (uint32_t)accepted;
                sock->rcv_wnd -= (uint32_t)accepted;
            }
        }

        /* FIN occupies the sequence position immediately after the payload. */
        if (receive_open && (flags & TCP_FLAG_FIN) && sock->rcv_wnd &&
            seq + (uint32_t)payload_len == sock->rcv_nxt) {
            sock->rcv_nxt++;
            if (sock->state == TCP_STATE_ESTABLISHED) {
                sock->state = TCP_STATE_CLOSE_WAIT;
            } else if (sock->state == TCP_STATE_FIN_WAIT_1 &&
                       (!(flags & TCP_FLAG_ACK) || ack != sock->snd_nxt)) {
                sock->state = TCP_STATE_CLOSING;
            } else {
                sock->state = TCP_STATE_TIME_WAIT;
            }
        }

        /* Check for ACK in closing states */
        if (sock->state == TCP_STATE_FIN_WAIT_1 && (flags & TCP_FLAG_ACK)) {
            if (ack == sock->snd_nxt) {
                sock->tx_fin_pending = false;
                sock->state = TCP_STATE_FIN_WAIT_2;
            }
        } else if (sock->state == TCP_STATE_CLOSING && (flags & TCP_FLAG_ACK)) {
            if (ack == sock->snd_nxt) {
                sock->tx_fin_pending = false;
                sock->state = TCP_STATE_TIME_WAIT;
            }
        } else if (sock->state == TCP_STATE_LAST_ACK && (flags & TCP_FLAG_ACK)) {
            if (ack == sock->snd_nxt) {
                sock->tx_fin_pending = false;
                sock->state = TCP_STATE_CLOSED;
                spinlock_acquire(&g_tcp_lock);
                sock->active = false;
                g_tcp_stats.conn_closed++;
                spinlock_release(&g_tcp_lock);
            }
        }
        if ((payload_len || (flags & TCP_FLAG_FIN)) && sock->state != TCP_STATE_CLOSED) {
            tcp_data_callback_fn cb = sock->rx_callback;
            void* arg = sock->callback_arg;
            tcp_ack_and_unlock(sock);
            if (accepted && cb) cb(sock, fresh, accepted, arg);
            return EOK;
        }
    }

    spinlock_release(&sock->lock);
    return EOK;
}

/* Layer 4 Ingress Demultiplexer */
int tcp_rx_handler(net_device_t* dev,
                   const ipv4_header_t* ip_hdr,
                   const void* payload,
                   size_t len) {
    (void)dev;
    if (!ip_hdr || !payload || len < TCP_HEADER_MIN_LEN) {
        spinlock_acquire(&g_tcp_lock);
        g_tcp_stats.dropped_malformed++;
        spinlock_release(&g_tcp_lock);
        return -EINVAL;
    }

    /* Verify RFC 793 TCP Checksum */
    const tcp_header_t* raw_hdr = (const tcp_header_t*)payload;
    uint16_t calc_csum = tcp_checksum(ip_hdr->src_ip, ip_hdr->dest_ip, payload, len);
    if (net_ntohs(raw_hdr->checksum) != calc_csum) {
        spinlock_acquire(&g_tcp_lock);
        g_tcp_stats.bad_checksum++;
        spinlock_release(&g_tcp_lock);
        return -EINVAL;
    }

    tcp_header_t hdr;
    const void* tcp_payload = NULL;
    size_t tcp_payload_len = 0;

    int rc = tcp_parse_segment(payload, len, &hdr, &tcp_payload, &tcp_payload_len);
    if (rc != EOK) {
        spinlock_acquire(&g_tcp_lock);
        g_tcp_stats.dropped_malformed++;
        spinlock_release(&g_tcp_lock);
        return rc;
    }

    spinlock_acquire(&g_tcp_lock);
    g_tcp_stats.rx_segments++;
    g_tcp_stats.rx_bytes += tcp_payload_len;

    tcp_socket_t* matched = NULL;

    /* 1. Exact 4-tuple match */
    for (size_t i = 0; i < TCP_MAX_SOCKETS; i++) {
        tcp_socket_t* s = &g_tcp_sockets[i];
        if (s->active && !s->retired &&
            s->local_port == hdr.dest_port &&
            s->remote_port == hdr.src_port &&
            s->remote_ip == ip_hdr->src_ip &&
            (s->local_ip == 0 || s->local_ip == ip_hdr->dest_ip)) {
            matched = s;
            break;
        }
    }

    /* 2. Listener 2-tuple match */
    if (!matched) {
        for (size_t i = 0; i < TCP_MAX_SOCKETS; i++) {
            tcp_socket_t* s = &g_tcp_sockets[i];
            if (s->active && !s->retired &&
                s->state == TCP_STATE_LISTEN &&
                s->local_port == hdr.dest_port &&
                (s->local_ip == 0 || s->local_ip == ip_hdr->dest_ip)) {
                matched = s;
                break;
            }
        }
    }

    /* Reserve the tuple before releasing the table lock or submitting SYN-ACK. */
    uint32_t reply_iss = 0;
    bool new_child = false;
    if (matched && matched->backlog &&
        (hdr.flags & (TCP_FLAG_SYN | TCP_FLAG_ACK | TCP_FLAG_RST)) == TCP_FLAG_SYN) {
        tcp_socket_t* listener = matched;
        matched = listener->pending_count < listener->backlog ? tcp_alloc_locked() : NULL;
        if (!matched) {
            spinlock_release(&g_tcp_lock);
            return EOK; /* A later SYN can retry after capacity becomes available. */
        }
        matched->local_ip = ip_hdr->dest_ip;
        matched->local_port = hdr.dest_port;
        matched->parent = listener;
        listener->pending[listener->pending_count++] = matched;
        begin_passive_open_locked(matched, ip_hdr->src_ip, &hdr);
        matched->rx_segments++;
        reply_iss = matched->iss;
        new_child = true;
    }
    if (matched) matched->ingress_refs++;
    spinlock_release(&g_tcp_lock);
    /* 3. Non-existent port: dispatch RFC 793 RST */
    if (!matched) {
        if (!(hdr.flags & TCP_FLAG_RST)) {
            tcp_send_rst(ip_hdr->dest_ip, ip_hdr->src_ip, hdr.dest_port, hdr.src_port,
                         hdr.seq_num, hdr.ack_num, (hdr.flags & TCP_FLAG_ACK) != 0);
        }
        return EOK;
    }

    if (new_child) {
        rc = tcp_send_segment_raw(ip_hdr->dest_ip, ip_hdr->src_ip, hdr.dest_port, hdr.src_port,
                                  reply_iss, hdr.seq_num + 1, TCP_FLAG_SYN | TCP_FLAG_ACK,
                                  TCP_DEFAULT_WINDOW, NULL, 0);
    } else {
        rc = tcp_process_segment(matched, ip_hdr->src_ip, &hdr, tcp_payload, tcp_payload_len);
    }
    spinlock_acquire(&g_tcp_lock);
    if (new_child && rc != EOK && matched->parent && !matched->accept_ready)
        discard_child_locked(matched);
    matched->ingress_refs--;
    spinlock_release(&g_tcp_lock);
    return rc;
}

/* Subsystem Lifecycle */
void tcp_init(void) {
    spinlock_acquire(&g_tcp_lock);
    kmemset(g_tcp_sockets, 0, sizeof(g_tcp_sockets));
    kmemset(&g_tcp_stats, 0, sizeof(g_tcp_stats));
    g_next_ephemeral_port = TCP_EPHEMERAL_PORT_MIN;
    tcp_reseed_isn_locked();
    spinlock_release(&g_tcp_lock);

    /* Register Layer 4 Protocol Handler with IPv4 Subsystem */
    ipv4_register_handler(ipv4_get_default_registry(), IP_PROTO_TCP, tcp_rx_handler);
}

void tcp_get_stats(tcp_stats_t* out_stats) {
    if (!out_stats) {
        return;
    }
    spinlock_acquire(&g_tcp_lock);
    kmemcpy(out_stats, &g_tcp_stats, sizeof(tcp_stats_t));
    spinlock_release(&g_tcp_lock);
}

void tcp_reset_stats(void) {
    spinlock_acquire(&g_tcp_lock);
    kmemset(&g_tcp_stats, 0, sizeof(tcp_stats_t));
    spinlock_release(&g_tcp_lock);
}
