#ifndef ZEFITE_NET_SOCKET_H
#define ZEFITE_NET_SOCKET_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/sync.h"
#include "zefite/fs/vfs.h"
#include "zefite/net/netdev.h"
#include "zefite/net/ipv4.h"
#include "zefite/net/udp.h"
#include "zefite/net/tcp.h"

/* Standard POSIX Types */
typedef uint32_t socklen_t;
typedef uint16_t sa_family_t;
typedef uint32_t in_addr_t;
typedef uint16_t in_port_t;

/* Address Families */
#define AF_UNSPEC       0
#define AF_UNIX         1
#define AF_LOCAL        1
#define AF_INET         2
#define AF_INET6        10

/* Socket Types */
#define SOCK_STREAM     1
#define SOCK_DGRAM      2
#define SOCK_RAW        3
#define SOCK_NONBLOCK   0x4000
#define SOCK_CLOEXEC    0x8000

/* Standard Protocol Numbers (RFC 1700 / IANA) */
#define IPPROTO_IP      0
#define IPPROTO_ICMP    1
#define IPPROTO_TCP     6
#define IPPROTO_UDP     17
#define IPPROTO_RAW     255

/* Socket Options Protocol Level */
#define SOL_SOCKET      1

/* Socket Options (SO_*) */
#define SO_DEBUG        1
#define SO_REUSEADDR    2
#define SO_TYPE         3
#define SO_ERROR        4
#define SO_DONTROUTE    5
#define SO_BROADCAST    6
#define SO_SNDBUF       7
#define SO_RCVBUF       8
#define SO_KEEPALIVE    9
#define SO_OOBINLINE    10
#define SO_NO_CHECK     11
#define SO_PRIORITY     12
#define SO_LINGER       13
#define SO_BSDCOMPAT    14
#define SO_REUSEPORT    15
#define SO_RCVTIMEO     20
#define SO_SNDTIMEO     21

/* Shutdown Constants */
#define SHUT_RD         0
#define SHUT_WR         1
#define SHUT_RDWR       2

/* Event Polling Constants (poll / struct pollfd) */
#define POLLIN          0x0001
#define POLLPRI         0x0002
#define POLLOUT         0x0004
#define POLLERR         0x0008
#define POLLHUP         0x0010
#define POLLNVAL        0x0020

/* Message Transmission Flags */
#define MSG_OOB         0x01
#define MSG_PEEK        0x02
#define MSG_DONTWAIT    0x40
#define MSG_WAITALL     0x100

/* Maximum Resource Limits */
#define SOCKET_MAX_TABLE    64
#define SOCKET_MAX_BACKLOG  8

/* Generic IPv4 Address Container (Network Byte Order) */
struct in_addr {
    in_addr_t s_addr;
};

/* Generic Socket Address Header */
struct sockaddr {
    sa_family_t sa_family;
    char        sa_data[14];
};

/* IPv4 Socket Address Structure */
struct sockaddr_in {
    sa_family_t    sin_family;  /* AF_INET */
    in_port_t      sin_port;    /* Network byte order */
    struct in_addr sin_addr;    /* Network byte order */
    uint8_t        sin_zero[8]; /* Padding for 16-byte sockaddr alignment */
};

/* Polling Event Descriptor */
struct pollfd {
    int     fd;
    int16_t events;
    int16_t revents;
};

/* Socket Timeout Specification */
struct timeval {
    int64_t tv_sec;
    int64_t tv_usec;
};

/* Forward declaration */
struct zefite_socket;

/* Unified Kernel Socket Structure */
typedef struct zefite_socket {
    int                  id;            /* Descriptor table index (0..SOCKET_MAX_TABLE-1) */
    int                  domain;        /* Address family (AF_INET) */
    int                  type;          /* Socket type (SOCK_STREAM, SOCK_DGRAM, SOCK_RAW) */
    int                  protocol;      /* Transport protocol */
    bool                 active;        /* Allocation slot active flag */
    bool                 stream_sending; /* Pins descriptor storage across TCP dispatch. */
    bool                 nonblocking;   /* Non-blocking mode flag */
    int                  error;         /* Last recorded SO_ERROR */
    int                  backlog;       /* Listen backlog depth */
    uint32_t             rcvtimeo_ms;   /* Receive timeout in milliseconds */
    uint32_t             sndtimeo_ms;   /* Send timeout in milliseconds */
    bool                 reuseaddr;     /* SO_REUSEADDR flag */

    /* Transport Protocol Engine Union */
    union {
        tcp_socket_t*    tcp;           /* Connected or listening TCP TCB */
        udp_socket_t*    udp;           /* Bound or connected UDP endpoint */
        struct {
            uint32_t     local_ip;      /* Bound local IP (network byte order) */
            uint8_t      protocol;      /* Bound protocol number */
            net_queue_t  rx_queue;      /* Inbound datagram queue */
        } raw;
    } proto;

    /* Accept Queue for Listening Stream Sockets */
    struct zefite_socket* pending_conns[SOCKET_MAX_BACKLOG];
    size_t               pending_count;

    /* Associated VFS Nodes */
    vfs_node_t*          vnode;         /* VFS node (type VFS_NODE_SOCKET) */
    vfs_file_t*          vfile;         /* VFS open file descriptor */

    /* Synchronization */
    spinlock_t           lock;

    /* Cumulative Socket Statistics */
    uint64_t             rx_bytes;
    uint64_t             tx_bytes;
    uint64_t             rx_packets;
    uint64_t             tx_packets;
} zefite_socket_t;

/* Subsystem Lifecycle */
int socket_subsystem_init(void);

/* Core Socket API */
int socket_create(int domain, int type, int protocol, zefite_socket_t** out_sock);
int socket_bind(zefite_socket_t* sock, const struct sockaddr* addr, socklen_t addrlen);
int socket_connect(zefite_socket_t* sock, const struct sockaddr* addr, socklen_t addrlen);
int socket_listen(zefite_socket_t* sock, int backlog);
int socket_accept(zefite_socket_t* sock, struct sockaddr* cli_addr, socklen_t* addrlen, zefite_socket_t** out_client);

int socket_send(zefite_socket_t* sock, const void* buf, size_t len, int flags, size_t* bytes_sent);
int socket_sendto(zefite_socket_t* sock, const void* buf, size_t len, int flags,
                  const struct sockaddr* dest_addr, socklen_t addrlen, size_t* bytes_sent);

int socket_recv(zefite_socket_t* sock, void* buf, size_t len, int flags, size_t* bytes_received);
int socket_recvfrom(zefite_socket_t* sock, void* buf, size_t len, int flags,
                    struct sockaddr* src_addr, socklen_t* addrlen, size_t* bytes_received);

int socket_shutdown(zefite_socket_t* sock, int how);
int socket_close(zefite_socket_t* sock);
int socket_poll(zefite_socket_t* sock, int16_t events, int16_t* revents);

int socket_setsockopt(zefite_socket_t* sock, int level, int optname, const void* optval, socklen_t optlen);
int socket_getsockopt(zefite_socket_t* sock, int level, int optname, void* optval, socklen_t* optlen);

/* Synchronous Multi-Descriptor Event Polling */
int socket_poll_fds(struct pollfd* fds, size_t nfds, int timeout_ms, int* out_ready);

/* Descriptor Table and Capability Handle Bridges */
zefite_socket_t* socket_get_by_id(int id);
zefite_socket_t* socket_from_handle(handle_t h);
int socket_create_handle(int domain, int type, int protocol, handle_t* out_h);
void socket_get_table_counts(size_t* out_total, size_t* out_stream, size_t* out_dgram, size_t* out_raw);

#endif /* ZEFITE_NET_SOCKET_H */
