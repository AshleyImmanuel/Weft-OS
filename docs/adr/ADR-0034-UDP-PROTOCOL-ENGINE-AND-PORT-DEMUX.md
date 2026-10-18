# ADR-0034: UDP Protocol Engine and Port Demultiplexing

- Status: PROPOSED
- Date: 18 October 2026
- Deciders: Project Owner, Antigravity Engineering Agent
- Relevant Phase: N07

## Context and Problem Statement

Following the completion of the IPv4 layer (Phase N05, RFC 791) and ICMPv4 protocol engine (Phase N06, RFC 792), the Zefite OS kernel networking stack requires transport-layer datagram services.
The User Datagram Protocol (UDP, RFC 768) provides connectionless, lightweight transport service with minimal protocol overhead, acting as the foundation for DNS, DHCP, NTP, and real-time streaming protocols.

Key requirements for the UDP protocol engine in Zefite OS:
1. RFC 768 wire format conformance with packed 8-byte header representation.
2. End-to-end data integrity verification via RFC 768 IPv4 pseudo-header checksums.
3. Thread-safe, bounded port binding and endpoint demultiplexing without dynamic heap allocation.
4. Autonomous generation of RFC 792 ICMP Port Unreachable (Type 3, Code 3) error reports when traffic targets unbound ports.
5. Deterministic, fully automated host testability via in-memory loopback (`lo0`).

## Decision Drivers

- **Zero Dynamic Heap Allocations**: Hot datagram send and receive paths must operate entirely within bounded static structures (`net_pkt_t`, static socket descriptors, fixed circular queues).
- **Standards Conformance**: Strict adherence to RFC 768 and RFC 1122 requirements, specifically regarding checksum generation (0x0000 transmitted as 0xFFFF), checksum omission acceptance (0x0000 on receive), and ICMP port unreachable generation.
- **Port Isolation and Demultiplexing**: Efficient lookup of registered socket endpoints by destination port and IP address, supporting `INADDR_ANY` wildcard matching and specific address binding.
- **Concurrency Safety**: Spinlock-protected socket state allowing concurrent datagram dispatch from network interrupt/poll contexts and transmission from kernel/user threads.

## Decision Outcome

Adopt an in-kernel, statically-bounded UDP protocol engine integrated directly with the IPv4 layer and ICMP error reporter.

### 1. UDP Header and Wire Format (RFC 768)

The UDP header is fixed at 8 octets:
```c
#pragma pack(push, 1)
typedef struct udp_header {
    uint16_t src_port;    /* Source port number (network byte order) */
    uint16_t dest_port;   /* Destination port number (network byte order) */
    uint16_t length;      /* Length of UDP header + payload in octets */
    uint16_t checksum;    /* RFC 768 16-bit one's complement checksum */
} udp_header_t;
#pragma pack(pop)
```

### 2. IPv4 Pseudo-Header Checksum Verification

RFC 768 specifies that UDP checksum covers a 12-byte pseudo-header prepended conceptually to the UDP datagram:
```c
#pragma pack(push, 1)
typedef struct udp_pseudo_header {
    uint32_t src_ip;      /* Source IPv4 address */
    uint32_t dest_ip;     /* Destination IPv4 address */
    uint8_t  zero;        /* Fixed 0 */
    uint8_t  protocol;    /* IP_PROTO_UDP (17) */
    uint16_t udp_length;  /* UDP header + payload length */
} udp_pseudo_header_t;
#pragma pack(pop)
```

In accordance with RFC 768 and RFC 1122:
- If the computed checksum is `0x0000`, it is transmitted as `0xFFFF` (all ones).
- On ingress, an incoming checksum value of `0x0000` indicates the sender omitted checksumming; the packet is accepted.
- Any non-zero checksum that fails verification results in immediate packet discard and counter increment.

### 3. Socket Binding and Port Demultiplexing Architecture

A bounded static table of socket structures (`UDP_MAX_SOCKETS = 32`) manages local port bindings:
```c
typedef struct udp_socket {
    uint16_t           local_port;     /* Bound local port (host byte order) */
    uint32_t           local_ip;       /* Bound local IP (host byte order, 0 = ANY) */
    uint16_t           remote_port;    /* Connected peer port (optional) */
    uint32_t           remote_ip;      /* Connected peer IP (optional) */
    bool               active;         /* Socket allocation flag */
    udp_rx_callback_fn rx_callback;    /* Optional notification callback */
    void*              callback_arg;   /* User context */
    net_queue_t        rx_queue;       /* Bounded FIFO receive queue */
    spinlock_t         lock;           /* Per-socket synchronization lock */
    uint64_t           rx_packets;
    uint64_t           tx_packets;
    uint64_t           rx_bytes;
    uint64_t           tx_bytes;
    uint64_t           dropped_packets;
} udp_socket_t;
```

Binding rules:
- Ports `1` through `1023` are reserved for privileged services.
- Ephemeral ports (`49152` through `65535`) are dynamically allocated if local port `0` is passed during bind.
- Exact IP match takes precedence over wildcard (`INADDR_ANY`) match during ingress lookup.

### 4. ICMP Port Unreachable Generation

When `udp_rx_handler` receives a datagram for a port with no active binding:
1. Verify the packet was not sent to a link-layer or IP-layer broadcast or multicast destination.
2. Invoke `icmp_send_error` passing `ICMP_TYPE_DEST_UNREACH` and `ICMP_CODE_PORT_UNREACH`, including the original IPv4 header and 8 octets of the UDP datagram.
3. Increment `port_unreach` metric in UDP statistics.

## Consequences

- **Positive**:
  - Full RFC 768 and RFC 1122 compliance for connectionless transport.
  - Zero heap fragmentation; bounded memory limits prevent denial of service from datagram flooding.
  - Complete integration with existing IPv4 LPM routing and ICMP diagnostics.
- **Negative / Constraints**:
  - Upper bound of 32 simultaneous UDP sockets per system, suitable for kernel and early userland services, expandable via compile-time tuning.
