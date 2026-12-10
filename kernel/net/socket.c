#include "zefite/net/socket.h"
#include "zefite/process.h"
#include "zefite/timer.h"
#include "zefite/sched.h"
#include "zefite/kstring.h"
#include "zefite/capability.h"

/* Bounded Static Socket Table */
static zefite_socket_t g_socket_table[SOCKET_MAX_TABLE];
static spinlock_t      g_socket_lock;
static bool            g_socket_subsystem_initialized = false;

/* VFS Operations Forward Declarations */
static int socket_vfs_open(vfs_node_t* node, uint32_t flags);
static int socket_vfs_close(vfs_node_t* node);
static int socket_vfs_read(vfs_node_t* node, uint64_t offset, void* buf, size_t count, size_t* bytes_read);
static int socket_vfs_write(vfs_node_t* node, uint64_t offset, const void* buf, size_t count, size_t* bytes_written);
static int socket_vfs_stat(vfs_node_t* node, vfs_stat_t* out_stat);

/* Static Vnode Dispatch Table for Network Sockets */
static const vfs_node_ops_t g_socket_vfs_ops = {
    .open = socket_vfs_open,
    .close = socket_vfs_close,
    .read = socket_vfs_read,
    .write = socket_vfs_write,
    .lookup = NULL,
    .create = NULL,
    .mkdir = NULL,
    .stat = socket_vfs_stat
};

/* VFS Dispatch Implementations */
static int socket_vfs_open(vfs_node_t* node, uint32_t flags) {
    (void)node;
    (void)flags;
    return EOK;
}

static int socket_vfs_close(vfs_node_t* node) {
    if (!node || !node->internal_data) {
        return -EINVAL;
    }
    zefite_socket_t* sock = (zefite_socket_t*)node->internal_data;
    return socket_close(sock);
}

static int socket_vfs_read(vfs_node_t* node, uint64_t offset, void* buf, size_t count, size_t* bytes_read) {
    (void)offset;
    if (!node || !node->internal_data || !buf || !bytes_read) {
        return -EINVAL;
    }
    zefite_socket_t* sock = (zefite_socket_t*)node->internal_data;
    return socket_recv(sock, buf, count, 0, bytes_read);
}

static int socket_vfs_write(vfs_node_t* node, uint64_t offset, const void* buf, size_t count, size_t* bytes_written) {
    (void)offset;
    if (!node || !node->internal_data || !buf || !bytes_written) {
        return -EINVAL;
    }
    zefite_socket_t* sock = (zefite_socket_t*)node->internal_data;
    return socket_send(sock, buf, count, 0, bytes_written);
}

static int socket_vfs_stat(vfs_node_t* node, vfs_stat_t* out_stat) {
    if (!node || !out_stat) {
        return -EINVAL;
    }
    kmemset(out_stat, 0, sizeof(*out_stat));
    out_stat->inode_num = node->inode_num;
    out_stat->mode = VFS_NODE_SOCKET;
    out_stat->links_count = 1;

    if (node->internal_data) {
        zefite_socket_t* sock = (zefite_socket_t*)node->internal_data;
        if (sock->type == SOCK_STREAM && sock->proto.tcp) {
            out_stat->size = sock->proto.tcp->rx_count;
        } else if (sock->type == SOCK_DGRAM && sock->proto.udp) {
            out_stat->size = sock->proto.udp->rx_queue.count;
        }
    }
    return EOK;
}

/* Subsystem Lifecycle */
int socket_subsystem_init(void) {
    spinlock_acquire(&g_socket_lock);
    kmemset(g_socket_table, 0, sizeof(g_socket_table));
    g_socket_subsystem_initialized = true;
    spinlock_release(&g_socket_lock);
    return EOK;
}

/* Helper: Table Slot Lookup */
zefite_socket_t* socket_get_by_id(int id) {
    if (id < 0 || id >= SOCKET_MAX_TABLE) {
        return NULL;
    }
    zefite_socket_t* s = &g_socket_table[id];
    return (s->active) ? s : NULL;
}

/* Core Socket Creation */
int socket_create(int domain, int type, int protocol, zefite_socket_t** out_sock) {
    if (!out_sock) {
        return -EINVAL;
    }
    *out_sock = NULL;

    /* Verify Address Family */
    if (domain != AF_INET && domain != AF_UNSPEC) {
        return -EAFNOSUPPORT;
    }

    /* Extract and Mask Type Flags */
    bool nonblock = (type & SOCK_NONBLOCK) != 0;
    int clean_type = type & ~(SOCK_NONBLOCK | SOCK_CLOEXEC);

    if (clean_type != SOCK_STREAM && clean_type != SOCK_DGRAM && clean_type != SOCK_RAW) {
        return -EPROTONOSUPPORT;
    }

    /* Protocol Compatibility Checks */
    if (clean_type == SOCK_STREAM && protocol != 0 && protocol != IPPROTO_TCP) {
        return -EPROTONOSUPPORT;
    }
    if (clean_type == SOCK_DGRAM && protocol != 0 && protocol != IPPROTO_UDP) {
        return -EPROTONOSUPPORT;
    }

    spinlock_acquire(&g_socket_lock);

    int free_slot = -1;
    for (size_t i = 0; i < SOCKET_MAX_TABLE; i++) {
        if (!g_socket_table[i].active && !g_socket_table[i].stream_sending) {
            free_slot = (int)i;
            break;
        }
    }

    if (free_slot == -1) {
        spinlock_release(&g_socket_lock);
        return -ENFILE;
    }

    zefite_socket_t* sock = &g_socket_table[free_slot];
    kmemset(sock, 0, sizeof(zefite_socket_t));
    sock->id = free_slot;
    sock->domain = domain;
    sock->type = clean_type;
    sock->protocol = protocol;
    sock->nonblocking = nonblock;
    sock->active = true;
    sock->backlog = SOCKET_MAX_BACKLOG;
    spinlock_init(&sock->lock);

    /* Allocate underlying transport endpoint */
    int proto_rc = EOK;
    if (clean_type == SOCK_STREAM) {
        proto_rc = tcp_socket_create(&sock->proto.tcp);
    } else if (clean_type == SOCK_DGRAM) {
        proto_rc = udp_socket_create(&sock->proto.udp);
    } else if (clean_type == SOCK_RAW) {
        net_queue_init(&sock->proto.raw.rx_queue);
        sock->proto.raw.protocol = (protocol == 0) ? IPPROTO_ICMP : (uint8_t)protocol;
        proto_rc = EOK;
    }

    if (proto_rc != EOK) {
        sock->active = false;
        spinlock_release(&g_socket_lock);
        return proto_rc;
    }

    /* Allocate associated VFS vnode and open file session */
    vfs_node_t* vnode = vfs_node_alloc();
    if (!vnode) {
        if (clean_type == SOCK_STREAM) {
            tcp_socket_close(sock->proto.tcp);
        } else if (clean_type == SOCK_DGRAM) {
            udp_socket_close(sock->proto.udp);
        }
        sock->active = false;
        spinlock_release(&g_socket_lock);
        return -ENOMEM;
    }

    vnode->type = VFS_NODE_SOCKET;
    vnode->inode_num = (uint32_t)(2000 + free_slot);
    vnode->ops = &g_socket_vfs_ops;
    vnode->internal_data = sock;
    kstrlcpy(vnode->name, "socket", VFS_NAME_MAX);
    sock->vnode = vnode;

    int ferr = vfs_file_alloc(vnode, VFS_O_RDWR, &sock->vfile);
    if (ferr != EOK) {
        vfs_node_release(vnode);
        sock->vnode = NULL;
        if (clean_type == SOCK_STREAM) {
            tcp_socket_close(sock->proto.tcp);
        } else if (clean_type == SOCK_DGRAM) {
            udp_socket_close(sock->proto.udp);
        }
        sock->active = false;
        spinlock_release(&g_socket_lock);
        return ferr;
    }

    spinlock_release(&g_socket_lock);

    *out_sock = sock;
    return EOK;
}

/* Bind Socket to Local Address and Port */
int socket_bind(zefite_socket_t* sock, const struct sockaddr* addr, socklen_t addrlen) {
    if (!sock || !sock->active || !addr) {
        return -EINVAL;
    }
    if (addrlen < sizeof(struct sockaddr_in)) {
        return -EINVAL;
    }

    const struct sockaddr_in* sin = (const struct sockaddr_in*)addr;
    if (sin->sin_family != AF_INET) {
        return -EAFNOSUPPORT;
    }

    uint32_t ip = sin->sin_addr.s_addr;
    uint16_t port = net_ntohs(sin->sin_port);

    if (sock->type == SOCK_STREAM) {
        if (!sock->proto.tcp) {
            return -EINVAL;
        }
        return tcp_socket_bind(sock->proto.tcp, ip, port);
    } else if (sock->type == SOCK_DGRAM) {
        if (!sock->proto.udp) {
            return -EINVAL;
        }
        return udp_socket_bind(sock->proto.udp, ip, port);
    } else if (sock->type == SOCK_RAW) {
        sock->proto.raw.local_ip = ip;
        return EOK;
    }

    return -EINVAL;
}

/* Connect Socket to Remote Peer */
int socket_connect(zefite_socket_t* sock, const struct sockaddr* addr, socklen_t addrlen) {
    if (!sock || !sock->active || !addr) {
        return -EINVAL;
    }
    if (addrlen < sizeof(struct sockaddr_in)) {
        return -EINVAL;
    }

    const struct sockaddr_in* sin = (const struct sockaddr_in*)addr;
    if (sin->sin_family != AF_INET) {
        return -EAFNOSUPPORT;
    }

    uint32_t ip = sin->sin_addr.s_addr;
    uint16_t port = net_ntohs(sin->sin_port);

    if (sock->type == SOCK_STREAM) {
        if (!sock->proto.tcp) {
            return -EINVAL;
        }
        return tcp_socket_connect(sock->proto.tcp, ip, port);
    } else if (sock->type == SOCK_DGRAM) {
        if (!sock->proto.udp) {
            return -EINVAL;
        }
        return udp_socket_connect(sock->proto.udp, ip, port);
    }

    return -EINVAL;
}

/* Configure Stream Socket for Listening */
int socket_listen(zefite_socket_t* sock, int backlog) {
    if (!sock || !sock->active) {
        return -EINVAL;
    }
    if (sock->type != SOCK_STREAM) {
        return -EOPNOTSUPP;
    }
    if (!sock->proto.tcp) {
        return -EINVAL;
    }

    sock->backlog = (backlog > 0 && backlog <= SOCKET_MAX_BACKLOG) ? backlog : SOCKET_MAX_BACKLOG;
    return tcp_socket_listen(sock->proto.tcp);
}

/* Accept Inbound Connection on Listening Stream Socket */
int socket_accept(zefite_socket_t* sock, struct sockaddr* cli_addr, socklen_t* addrlen, zefite_socket_t** out_client) {
    if (!sock || !sock->active || !out_client) {
        return -EINVAL;
    }
    *out_client = NULL;

    if (sock->type != SOCK_STREAM || !sock->proto.tcp) {
        return -EOPNOTSUPP;
    }

    /* Verify listening socket state */
    spinlock_acquire(&sock->lock);
    tcp_socket_t* tcp = sock->proto.tcp;

    if (tcp->state != TCP_STATE_ESTABLISHED) {
        spinlock_release(&sock->lock);
        return -EAGAIN;
    }

    /* Create new socket descriptor to host the accepted connection */
    zefite_socket_t* client_sock = NULL;
    int rc = socket_create(sock->domain, sock->type, sock->protocol, &client_sock);
    if (rc != EOK) {
        spinlock_release(&sock->lock);
        return rc;
    }

    /* Release initial placeholder TCB on client socket and transfer established TCB */
    if (client_sock->proto.tcp) {
        tcp_socket_close(client_sock->proto.tcp);
    }
    client_sock->proto.tcp = tcp;

    /* Extract peer connection details */
    uint32_t peer_ip = tcp->remote_ip;
    uint16_t peer_port = tcp->remote_port;
    uint32_t local_ip = tcp->local_ip;
    uint16_t local_port = tcp->local_port;

    /* Re-instantiate a fresh listening socket endpoint on the parent socket */
    tcp_socket_t* new_listener_tcp = NULL;
    rc = tcp_socket_create(&new_listener_tcp);
    if (rc == EOK) {
        tcp_socket_bind(new_listener_tcp, local_ip, local_port);
        tcp_socket_listen(new_listener_tcp);
        sock->proto.tcp = new_listener_tcp;
    } else {
        sock->proto.tcp = NULL;
    }
    spinlock_release(&sock->lock);

    /* Populate client address output */
    if (cli_addr && addrlen && *addrlen >= sizeof(struct sockaddr_in)) {
        struct sockaddr_in* sin = (struct sockaddr_in*)cli_addr;
        sin->sin_family = AF_INET;
        sin->sin_port = net_htons(peer_port);
        sin->sin_addr.s_addr = peer_ip;
        kmemset(sin->sin_zero, 0, sizeof(sin->sin_zero));
        *addrlen = sizeof(struct sockaddr_in);
    }

    *out_client = client_sock;
    return EOK;
}

/* Transmit Data over Connected Stream or Default Datagram Endpoint */
int socket_send(zefite_socket_t* sock, const void* buf, size_t len, int flags, size_t* bytes_sent) {
    (void)flags;
    if (bytes_sent) *bytes_sent = 0;
    if (!sock || !sock->active || (!buf && len > 0)) {
        return -EINVAL;
    }
    if (len == 0) {
        return EOK;
    }

    if (sock->type == SOCK_STREAM) {
        spinlock_acquire(&g_socket_lock);
        if (!sock->active || !sock->proto.tcp) {
            spinlock_release(&g_socket_lock);
            return -EINVAL;
        }
        if (sock->stream_sending) {
            spinlock_release(&g_socket_lock);
            return -EAGAIN;
        }
        tcp_socket_t* tcp = sock->proto.tcp;
        spinlock_acquire(&tcp->lock);
        bool established = tcp->state == TCP_STATE_ESTABLISHED;
        spinlock_release(&tcp->lock);
        if (!established) {
            spinlock_release(&g_socket_lock);
            return -ENOTCONN;
        }
        sock->stream_sending = true;
        spinlock_release(&g_socket_lock);

        int rc = tcp_socket_send(tcp, buf, len);
        spinlock_acquire(&g_socket_lock);
        if (rc == EOK) {
            if (bytes_sent) *bytes_sent = len;
            sock->tx_bytes += len;
            sock->tx_packets++;
        }
        sock->stream_sending = false;
        spinlock_release(&g_socket_lock);
        return rc;
    } else if (sock->type == SOCK_DGRAM) {
        if (!sock->proto.udp) {
            return -EINVAL;
        }
        if (!sock->proto.udp->connected) {
            return -EDESTADDRREQ;
        }
        int rc = udp_socket_send(sock->proto.udp, buf, len);
        if (rc == EOK) {
            if (bytes_sent) *bytes_sent = len;
            sock->tx_bytes += len;
            sock->tx_packets++;
            return EOK;
        }
        return rc;
    }

    return -EINVAL;
}

/* Transmit Datagram to Explicit Destination Address */
int socket_sendto(zefite_socket_t* sock, const void* buf, size_t len, int flags,
                  const struct sockaddr* dest_addr, socklen_t addrlen, size_t* bytes_sent) {
    if (!dest_addr) {
        return socket_send(sock, buf, len, flags, bytes_sent);
    }
    if (!sock || !sock->active || (!buf && len > 0)) {
        return -EINVAL;
    }
    if (addrlen < sizeof(struct sockaddr_in)) {
        return -EINVAL;
    }

    const struct sockaddr_in* sin = (const struct sockaddr_in*)dest_addr;
    if (sin->sin_family != AF_INET) {
        return -EAFNOSUPPORT;
    }

    uint32_t dest_ip = sin->sin_addr.s_addr;
    uint16_t dest_port = net_ntohs(sin->sin_port);

    if (sock->type == SOCK_DGRAM) {
        if (!sock->proto.udp) {
            return -EINVAL;
        }
        int rc = udp_socket_sendto(sock->proto.udp, dest_ip, dest_port, buf, len);
        if (rc == EOK) {
            if (bytes_sent) *bytes_sent = len;
            sock->tx_bytes += len;
            sock->tx_packets++;
            return EOK;
        }
        return rc;
    } else if (sock->type == SOCK_RAW) {
        ipv4_route_table_t* rtable = ipv4_get_default_routing_table();
        arp_table_t* atable = arp_get_default_table();
        int rc = ipv4_send_packet(rtable, atable, dest_ip,
                                  sock->proto.raw.protocol, buf, len);
        if (rc == EOK) {
            if (bytes_sent) *bytes_sent = len;
            sock->tx_bytes += len;
            sock->tx_packets++;
            return EOK;
        }
        return rc;
    } else if (sock->type == SOCK_STREAM) {
        return socket_send(sock, buf, len, flags, bytes_sent);
    }

    return -EINVAL;
}

/* Inbound Data Reception */
int socket_recv(zefite_socket_t* sock, void* buf, size_t len, int flags, size_t* bytes_received) {
    (void)flags;
    if (!sock || !sock->active || !buf || !bytes_received) {
        return -EINVAL;
    }
    *bytes_received = 0;

    if (sock->type == SOCK_STREAM) {
        if (!sock->proto.tcp) {
            return -EINVAL;
        }
        size_t actual = 0;
        int rc = tcp_socket_recv(sock->proto.tcp, buf, len, &actual);
        if (rc == EOK) {
            *bytes_received = actual;
            sock->rx_bytes += actual;
            if (actual > 0) {
                sock->rx_packets++;
            }
            return EOK;
        }
        return rc;
    } else if (sock->type == SOCK_DGRAM) {
        if (!sock->proto.udp) {
            return -EINVAL;
        }
        size_t actual = 0;
        int rc = udp_socket_recv(sock->proto.udp, buf, len, &actual);
        if (rc == EOK) {
            *bytes_received = actual;
            sock->rx_bytes += actual;
            sock->rx_packets++;
            return EOK;
        }
        return rc;
    }

    return -EINVAL;
}

/* Inbound Datagram Reception with Source Address Recovery */
int socket_recvfrom(zefite_socket_t* sock, void* buf, size_t len, int flags,
                    struct sockaddr* src_addr, socklen_t* addrlen, size_t* bytes_received) {
    (void)flags;
    if (!sock || !sock->active || !buf || !bytes_received) {
        return -EINVAL;
    }
    *bytes_received = 0;

    if (sock->type == SOCK_DGRAM) {
        if (!sock->proto.udp) {
            return -EINVAL;
        }
        size_t actual = 0;
        uint32_t src_ip = 0;
        uint16_t src_port = 0;
        int rc = udp_socket_recvfrom(sock->proto.udp, buf, len, &actual, &src_ip, &src_port);
        if (rc == EOK) {
            *bytes_received = actual;
            sock->rx_bytes += actual;
            sock->rx_packets++;

            if (src_addr && addrlen && *addrlen >= sizeof(struct sockaddr_in)) {
                struct sockaddr_in* sin = (struct sockaddr_in*)src_addr;
                sin->sin_family = AF_INET;
                sin->sin_port = net_htons(src_port);
                sin->sin_addr.s_addr = src_ip;
                kmemset(sin->sin_zero, 0, sizeof(sin->sin_zero));
                *addrlen = sizeof(struct sockaddr_in);
            }
            return EOK;
        }
        return rc;
    } else if (sock->type == SOCK_STREAM) {
        int rc = socket_recv(sock, buf, len, flags, bytes_received);
        if (rc == EOK && sock->proto.tcp && src_addr && addrlen && *addrlen >= sizeof(struct sockaddr_in)) {
            struct sockaddr_in* sin = (struct sockaddr_in*)src_addr;
            sin->sin_family = AF_INET;
            sin->sin_port = net_htons(sock->proto.tcp->remote_port);
            sin->sin_addr.s_addr = sock->proto.tcp->remote_ip;
            kmemset(sin->sin_zero, 0, sizeof(sin->sin_zero));
            *addrlen = sizeof(struct sockaddr_in);
        }
        return rc;
    }

    return -EINVAL;
}

/* Orderly Socket Teardown */
int socket_shutdown(zefite_socket_t* sock, int how) {
    if (!sock || !sock->active) {
        return -EINVAL;
    }
    if (sock->type == SOCK_STREAM && sock->proto.tcp) {
        if (how == SHUT_WR || how == SHUT_RDWR) {
            return tcp_socket_close(sock->proto.tcp);
        }
    }
    return EOK;
}

/* Close Socket Descriptor and Free Allocated Resources */
int socket_close(zefite_socket_t* sock) {
    if (!sock) {
        return -EINVAL;
    }

    spinlock_acquire(&sock->lock);
    spinlock_acquire(&g_socket_lock);
    if (!sock->active) {
        spinlock_release(&g_socket_lock);
        spinlock_release(&sock->lock);
        return -EBADF;
    }
    sock->active = false;
    tcp_socket_t* tcp = sock->type == SOCK_STREAM ? sock->proto.tcp : NULL;
    udp_socket_t* udp = sock->type == SOCK_DGRAM ? sock->proto.udp : NULL;
    vfs_node_t* vnode = sock->vnode;
    sock->vnode = NULL;
    if (sock->type == SOCK_RAW) net_queue_init(&sock->proto.raw.rx_queue);
    else sock->proto.tcp = NULL;
    spinlock_release(&sock->lock);
    spinlock_release(&g_socket_lock);

    if (tcp) tcp_socket_close(tcp);
    if (udp) udp_socket_close(udp);
    if (vnode) vfs_node_release(vnode);
    return EOK;
}

/* Event Polling Query */
int socket_poll(zefite_socket_t* sock, int16_t events, int16_t* revents) {
    if (!sock || !revents) {
        return -EINVAL;
    }
    int16_t rev = 0;

    if (!sock->active) {
        *revents = POLLNVAL;
        return EOK;
    }

    if (sock->error != 0) {
        rev |= POLLERR;
    }

    if (sock->type == SOCK_STREAM && sock->proto.tcp) {
        tcp_socket_t* tcp = sock->proto.tcp;
        if (tcp->state == TCP_STATE_LISTEN) {
            if (tcp->state == TCP_STATE_ESTABLISHED || sock->pending_count > 0) {
                rev |= POLLIN;
            }
        } else if (tcp->state == TCP_STATE_ESTABLISHED) {
            if (tcp->rx_count > 0) {
                rev |= POLLIN;
            }
            rev |= POLLOUT;
        } else if (tcp->state == TCP_STATE_CLOSE_WAIT || tcp->state == TCP_STATE_TIME_WAIT) {
            rev |= POLLIN | POLLHUP;
        } else if (tcp->state == TCP_STATE_CLOSED) {
            rev |= POLLHUP;
        }
    } else if (sock->type == SOCK_DGRAM && sock->proto.udp) {
        if (sock->proto.udp->rx_queue.count > 0) {
            rev |= POLLIN;
        }
        rev |= POLLOUT;
    } else if (sock->type == SOCK_RAW) {
        if (sock->proto.raw.rx_queue.count > 0) {
            rev |= POLLIN;
        }
        rev |= POLLOUT;
    }

    *revents = (rev & (events | POLLERR | POLLHUP | POLLNVAL));
    return EOK;
}

/* Socket Option Configuration */
int socket_setsockopt(zefite_socket_t* sock, int level, int optname, const void* optval, socklen_t optlen) {
    if (!sock || !sock->active || !optval) {
        return -EINVAL;
    }
    if (level != SOL_SOCKET) {
        return -ENOPROTOOPT;
    }

    switch (optname) {
        case SO_REUSEADDR:
        case SO_REUSEPORT: {
            if (optlen < sizeof(int)) return -EINVAL;
            sock->reuseaddr = (*(const int*)optval != 0);
            return EOK;
        }
        case SO_RCVTIMEO: {
            if (optlen >= sizeof(struct timeval)) {
                const struct timeval* tv = (const struct timeval*)optval;
                sock->rcvtimeo_ms = (uint32_t)(tv->tv_sec * 1000 + tv->tv_usec / 1000);
                return EOK;
            } else if (optlen >= sizeof(uint32_t)) {
                sock->rcvtimeo_ms = *(const uint32_t*)optval;
                return EOK;
            }
            return -EINVAL;
        }
        case SO_SNDTIMEO: {
            if (optlen >= sizeof(struct timeval)) {
                const struct timeval* tv = (const struct timeval*)optval;
                sock->sndtimeo_ms = (uint32_t)(tv->tv_sec * 1000 + tv->tv_usec / 1000);
                return EOK;
            } else if (optlen >= sizeof(uint32_t)) {
                sock->sndtimeo_ms = *(const uint32_t*)optval;
                return EOK;
            }
            return -EINVAL;
        }
        default:
            return -ENOPROTOOPT;
    }
}

/* Socket Option Inspection */
int socket_getsockopt(zefite_socket_t* sock, int level, int optname, void* optval, socklen_t* optlen) {
    if (!sock || !sock->active || !optval || !optlen) {
        return -EINVAL;
    }
    if (level != SOL_SOCKET) {
        return -ENOPROTOOPT;
    }

    switch (optname) {
        case SO_TYPE: {
            if (*optlen < sizeof(int)) return -EINVAL;
            *(int*)optval = sock->type;
            *optlen = sizeof(int);
            return EOK;
        }
        case SO_ERROR: {
            if (*optlen < sizeof(int)) return -EINVAL;
            *(int*)optval = sock->error;
            sock->error = 0;
            *optlen = sizeof(int);
            return EOK;
        }
        case SO_REUSEADDR:
        case SO_REUSEPORT: {
            if (*optlen < sizeof(int)) return -EINVAL;
            *(int*)optval = sock->reuseaddr ? 1 : 0;
            *optlen = sizeof(int);
            return EOK;
        }
        case SO_RCVTIMEO: {
            if (*optlen >= sizeof(struct timeval)) {
                struct timeval* tv = (struct timeval*)optval;
                tv->tv_sec = sock->rcvtimeo_ms / 1000;
                tv->tv_usec = (sock->rcvtimeo_ms % 1000) * 1000;
                *optlen = sizeof(struct timeval);
                return EOK;
            } else if (*optlen >= sizeof(uint32_t)) {
                *(uint32_t*)optval = sock->rcvtimeo_ms;
                *optlen = sizeof(uint32_t);
                return EOK;
            }
            return -EINVAL;
        }
        case SO_SNDTIMEO: {
            if (*optlen >= sizeof(struct timeval)) {
                struct timeval* tv = (struct timeval*)optval;
                tv->tv_sec = sock->sndtimeo_ms / 1000;
                tv->tv_usec = (sock->sndtimeo_ms % 1000) * 1000;
                *optlen = sizeof(struct timeval);
                return EOK;
            } else if (*optlen >= sizeof(uint32_t)) {
                *(uint32_t*)optval = sock->sndtimeo_ms;
                *optlen = sizeof(uint32_t);
                return EOK;
            }
            return -EINVAL;
        }
        default:
            return -ENOPROTOOPT;
    }
}

/* Multi-Descriptor Event Polling Loop */
int socket_poll_fds(struct pollfd* fds, size_t nfds, int timeout_ms, int* out_ready) {
    if (!fds) {
        return -EINVAL;
    }

    uint64_t start_ms = timer_get_uptime_ms();
    int ready = 0;

    while (1) {
        ready = 0;
        for (size_t i = 0; i < nfds; i++) {
            fds[i].revents = 0;
            zefite_socket_t* s = socket_from_handle((handle_t)fds[i].fd);
            if (!s) {
                fds[i].revents = POLLNVAL;
                ready++;
                continue;
            }
            int16_t rev = 0;
            socket_poll(s, fds[i].events, &rev);
            fds[i].revents = rev;
            if (rev != 0) {
                ready++;
            }
        }

        if (ready > 0 || timeout_ms == 0) {
            break;
        }

        if (timeout_ms > 0) {
            uint64_t elapsed = timer_get_uptime_ms() - start_ms;
            if (elapsed >= (uint64_t)timeout_ms) {
                break;
            }
        }

        sched_yield();
    }

    if (out_ready) {
        *out_ready = ready;
    }
    return EOK;
}

/* Capability Handle Resolution */
zefite_socket_t* socket_from_handle(handle_t h) {
    if (h < 0 || h >= CAP_MAX_HANDLES) {
        return NULL;
    }

    process_t* proc = process_get_current();
    if (proc != NULL) {
        capability_t cap;
        int rc = handle_lookup(&proc->handles, h, CAP_RIGHT_NONE, &cap);
        if (rc == 0) {
            if (cap.type == CAP_TYPE_SOCKET && cap.object != NULL) {
                return (zefite_socket_t*)cap.object;
            }
            if (cap.type == CAP_TYPE_FILE && cap.object != NULL) {
                vfs_file_t* vf = (vfs_file_t*)cap.object;
                if (vf->node && vf->node->type == VFS_NODE_SOCKET) {
                    return (zefite_socket_t*)vf->node->internal_data;
                }
            }
        }
    }

    /* Fallback for kernel-mode test harnesses without an active process */
    return socket_get_by_id((int)h);
}

/* Create Socket and Register into Process Capability Handle Table */
int socket_create_handle(int domain, int type, int protocol, handle_t* out_h) {
    if (!out_h) {
        return -EINVAL;
    }

    zefite_socket_t* sock = NULL;
    int rc = socket_create(domain, type, protocol, &sock);
    if (rc != EOK) {
        return rc;
    }

    process_t* proc = process_get_current();
    if (proc != NULL) {
        capability_t cap;
        cap.type = CAP_TYPE_SOCKET;
        cap.rights = CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_TRANSFER | CAP_RIGHT_INSPECT;
        cap.object = sock;

        handle_t h = handle_allocate(&proc->handles, cap);
        if (h < 0) {
            socket_close(sock);
            return (int)h;
        }
        *out_h = h;
        return EOK;
    }

    /* Fallback to raw socket id when no process structure is bound */
    *out_h = (handle_t)sock->id;
    return EOK;
}

void socket_get_table_counts(size_t* out_total, size_t* out_stream, size_t* out_dgram, size_t* out_raw) {
    size_t total = 0, stream = 0, dgram = 0, raw = 0;
    spinlock_acquire(&g_socket_lock);
    for (size_t i = 0; i < SOCKET_MAX_TABLE; i++) {
        if (g_socket_table[i].active) {
            total++;
            if (g_socket_table[i].type == SOCK_STREAM) {
                stream++;
            } else if (g_socket_table[i].type == SOCK_DGRAM) {
                dgram++;
            } else if (g_socket_table[i].type == SOCK_RAW) {
                raw++;
            }
        }
    }
    spinlock_release(&g_socket_lock);
    if (out_total) *out_total = total;
    if (out_stream) *out_stream = stream;
    if (out_dgram) *out_dgram = dgram;
    if (out_raw) *out_raw = raw;
}
