#ifndef ZEFITE_NET_TCP_H
#define ZEFITE_NET_TCP_H

#include "zefite/types.h"
#include "zefite/net/netdev.h"
#include "zefite/net/ipv4.h"
#include "zefite/sync.h"
#include "zefite/errno.h"

/* RFC 793 / RFC 1122 Protocol Constants */
#define TCP_HEADER_MIN_LEN          20
#define TCP_MAX_OPTIONS_LEN         40
#define TCP_HEADER_MAX_LEN          (TCP_HEADER_MIN_LEN + TCP_MAX_OPTIONS_LEN)
#define TCP_DEFAULT_MSS             1460U  /* Ethernet MTU 1500 - 20 IP - 20 TCP */
#define TCP_MAX_SOCKETS             32
#define TCP_MAX_BACKLOG             8
#define TCP_RX_BUFFER_SIZE          8192
#define TCP_TX_BUFFER_SIZE          8192
#define TCP_DEFAULT_WINDOW          TCP_RX_BUFFER_SIZE
#define TCP_EPHEMERAL_PORT_MIN      49152U
#define TCP_EPHEMERAL_PORT_MAX      65535U
#define TCP_HANDSHAKE_MAX_RETRIES   4U
#define TCP_DATA_MAX_RETRIES        4U

/* RFC 793 TCP Control Flags */
#define TCP_FLAG_FIN                0x01U
#define TCP_FLAG_SYN                0x02U
#define TCP_FLAG_RST                0x04U
#define TCP_FLAG_PSH                0x08U
#define TCP_FLAG_ACK                0x10U
#define TCP_FLAG_URG                0x20U
#define TCP_FLAG_ECE                0x40U
#define TCP_FLAG_CWR                0x80U

/* RFC 793 Connection Finite State Machine States */
typedef enum tcp_state {
    TCP_STATE_CLOSED = 0,
    TCP_STATE_LISTEN,
    TCP_STATE_SYN_SENT,
    TCP_STATE_SYN_RECEIVED,
    TCP_STATE_ESTABLISHED,
    TCP_STATE_FIN_WAIT_1,
    TCP_STATE_FIN_WAIT_2,
    TCP_STATE_CLOSE_WAIT,
    TCP_STATE_CLOSING,
    TCP_STATE_LAST_ACK,
    TCP_STATE_TIME_WAIT
} tcp_state_t;

/* RFC 793 Sequence Number Comparison Macros (32-bit Modular Arithmetic) */
#define TCP_SEQ_LT(a, b)    ((int32_t)((uint32_t)(a) - (uint32_t)(b)) < 0)
#define TCP_SEQ_LEQ(a, b)   ((int32_t)((uint32_t)(a) - (uint32_t)(b)) <= 0)
#define TCP_SEQ_GT(a, b)    ((int32_t)((uint32_t)(a) - (uint32_t)(b)) > 0)
#define TCP_SEQ_GEQ(a, b)   ((int32_t)((uint32_t)(a) - (uint32_t)(b)) >= 0)

/* RFC 793 Base TCP Header (Packed 20-Byte Structure) */
#pragma pack(push, 1)
typedef struct tcp_header {
    uint16_t src_port;          /* Source port number (network byte order) */
    uint16_t dest_port;         /* Destination port number (network byte order) */
    uint32_t seq_num;           /* Sequence number (network byte order) */
    uint32_t ack_num;           /* Acknowledgment number (network byte order) */
    uint8_t  data_offset_res;   /* Data offset (high 4 bits) + reserved (low 4 bits) */
    uint8_t  flags;             /* TCP control flags (FIN, SYN, RST, PSH, ACK, URG) */
    uint16_t window_size;       /* Flow control window size (network byte order) */
    uint16_t checksum;          /* RFC 793 / RFC 1071 16-bit one's complement checksum */
    uint16_t urgent_ptr;        /* Urgent pointer (network byte order) */
} tcp_header_t;

/* RFC 793 IPv4 Pseudo-Header for Checksum Calculation (Packed 12-Byte Structure) */
typedef struct tcp_pseudo_header {
    uint32_t src_ip;            /* Source IPv4 address (network byte order) */
    uint32_t dest_ip;           /* Destination IPv4 address (network byte order) */
    uint8_t  zero;              /* Unused (must be 0) */
    uint8_t  protocol;          /* Transport protocol (IP_PROTO_TCP = 6) */
    uint16_t tcp_length;        /* Total TCP length in octets (network byte order) */
} tcp_pseudo_header_t;
#pragma pack(pop)

/* Forward declaration */
struct tcp_socket;

/* Inbound stream data delivery callback signature */
typedef int (*tcp_data_callback_fn)(struct tcp_socket* sock,
                                    const void* data,
                                    size_t len,
                                    void* arg);

/* RFC 793 Transmission Control Block (TCB) & Socket Structure */
typedef struct tcp_socket {
    int                 id;             /* TCB table index (0 to TCP_MAX_SOCKETS-1) */
    tcp_state_t         state;          /* Current RFC 793 connection state */
    uint16_t            local_port;     /* Bound local port (host byte order) */
    uint32_t            local_ip;       /* Bound local IPv4 (network byte order, 0 = ANY) */
    uint16_t            remote_port;    /* Connected peer port (host byte order) */
    uint32_t            remote_ip;      /* Connected peer IPv4 (network byte order) */
    bool                active;         /* Allocation flag */

    /* The table lock protects pending ownership and ingress references. */
    struct tcp_socket*  parent;
    struct tcp_socket*  pending[TCP_MAX_BACKLOG];
    size_t              pending_count;
    size_t              backlog;
    unsigned            ingress_refs;
    bool                accept_ready;
    bool                retired;
    bool                simultaneous_open;
    uint8_t             handshake_retries;
    bool                tx_fin_pending;
    uint8_t             tx_retries;

    /* Send Sequence Variables (RFC 793 Section 3.2) */
    uint32_t            snd_una;        /* Oldest unacknowledged sequence number */
    uint32_t            snd_nxt;        /* Next sequence number to be sent */
    uint32_t            snd_wnd;        /* Peer's receive window */
    uint32_t            iss;            /* Initial send sequence number */
    struct tcp_pending_send* pending_send; /* Owned by the synchronous sender until dispatch returns. */

    /* Receive Sequence Variables (RFC 793 Section 3.2) */
    uint32_t            rcv_nxt;        /* Next sequence number expected on an incoming segment */
    uint32_t            rcv_wnd;        /* Local receive window */
    uint32_t            irs;            /* Initial receive sequence number */

    /* Maximum Segment Size */
    uint16_t            mss;            /* Effective MSS for this connection */

    /* Stream Receive Ring Buffer */
    uint8_t             rx_buf[TCP_RX_BUFFER_SIZE];
    size_t              rx_head;        /* Write index */
    size_t              rx_tail;        /* Read index */
    size_t              rx_count;       /* Buffered octets count */

    /* Unacknowledged Stream Retransmission Ring Buffer */
    uint8_t             tx_buf[TCP_TX_BUFFER_SIZE];
    size_t              tx_head;        /* Next write index */
    size_t              tx_tail;        /* Oldest unacknowledged index */
    size_t              tx_count;       /* Unacknowledged octets buffered */

    /* Delivery Callback */
    tcp_data_callback_fn rx_callback;   /* Stream event notification callback */
    void*               callback_arg;   /* Caller context */

    /* Concurrency and Diagnostic Counters */
    spinlock_t          lock;           /* Per-socket thread-safety spinlock */
    uint64_t            rx_bytes;       /* Cumulative payload octets received */
    uint64_t            tx_bytes;       /* Cumulative payload octets transmitted */
    uint64_t            rx_segments;    /* Inbound segments received */
    uint64_t            tx_segments;    /* Outbound segments dispatched */
} tcp_socket_t;

/* Global TCP Subsystem Diagnostic Counters */
typedef struct tcp_stats {
    uint64_t rx_segments;               /* Inbound segments processed */
    uint64_t tx_segments;               /* Outbound segments dispatched */
    uint64_t rx_bytes;                  /* Inbound payload octets */
    uint64_t tx_bytes;                  /* Outbound payload octets */
    uint64_t bad_checksum;              /* Discarded due to invalid checksum */
    uint64_t dropped_malformed;          /* Discarded due to invalid header */
    uint64_t rst_sent;                  /* RFC 793 RST segments dispatched */
    uint64_t conn_opened;               /* Handshakes completed (ESTABLISHED) */
    uint64_t conn_closed;               /* Clean teardoowns completed */
    uint64_t conn_aborted;              /* Terminated via RST or error */
    uint64_t retransmitted_segments;    /* Retransmitted data or FIN segments */
} tcp_stats_t;

/* Helper Macros for Data Offset Extraction */
static inline size_t tcp_header_len(const tcp_header_t* hdr) {
    return (size_t)((hdr->data_offset_res >> 4) & 0x0F) * 4;
}

static inline void tcp_set_header_len(tcp_header_t* hdr, size_t len_bytes) {
    uint8_t offset_words = (uint8_t)((len_bytes + 3) / 4);
    hdr->data_offset_res = (uint8_t)((offset_words << 4) & 0xF0);
}

/* Checksum Calculation APIs */
uint16_t tcp_checksum(uint32_t src_ip,
                      uint32_t dest_ip,
                      const void* tcp_segment,
                      size_t len);

/* Serialization and Deserialization APIs */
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
                      size_t payload_len);

int tcp_parse_segment(const void* buf,
                      size_t len,
                      tcp_header_t* out_hdr,
                      const void** out_payload,
                      size_t* out_payload_len);

/* Autonomous Reset Dispatch */
int tcp_send_rst(uint32_t src_ip,
                 uint32_t dest_ip,
                 uint16_t src_port,
                 uint16_t dest_port,
                 uint32_t seq,
                 uint32_t ack,
                 bool ack_valid);

/* Socket / TCB Lifecycle Management APIs */
int tcp_socket_create(tcp_socket_t** out_sock);
int tcp_socket_bind(tcp_socket_t* sock, uint32_t local_ip, uint16_t local_port);
int tcp_socket_listen(tcp_socket_t* sock);
int tcp_socket_listen_backlog(tcp_socket_t* sock, size_t backlog);
bool tcp_socket_accept_ready(tcp_socket_t* listener);
int tcp_socket_accept(tcp_socket_t* listener, tcp_socket_t** out_child);
int tcp_socket_connect(tcp_socket_t* sock, uint32_t remote_ip, uint16_t remote_port);
int tcp_socket_retry_handshake(tcp_socket_t* sock);
int tcp_handshake_tick(void);
int tcp_socket_retransmit(tcp_socket_t* sock);
int tcp_retransmit_tick(void);
int tcp_socket_close(tcp_socket_t* sock);
int tcp_socket_send(tcp_socket_t* sock, const void* data, size_t len);
int tcp_socket_recv(tcp_socket_t* sock, void* buf, size_t max_len, size_t* out_len);
int tcp_socket_set_callback(tcp_socket_t* sock, tcp_data_callback_fn cb, void* arg);

/* Protocol Demultiplexing and State Machine Handler */
int tcp_rx_handler(net_device_t* dev,
                   const ipv4_header_t* ip_hdr,
                   const void* payload,
                   size_t len);

int tcp_process_segment(tcp_socket_t* sock,
                        uint32_t src_ip,
                        const tcp_header_t* hdr,
                        const void* payload,
                        size_t payload_len);

/* Subsystem Lifecycle and Metrics Access */
void tcp_init(void);
void tcp_get_stats(tcp_stats_t* out_stats);
void tcp_reset_stats(void);

#endif /* ZEFITE_NET_TCP_H */
