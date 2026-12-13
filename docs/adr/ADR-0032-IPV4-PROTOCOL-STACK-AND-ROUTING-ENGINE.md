# ADR-0032: IPv4 Protocol Stack, Packet Parsing, and Routing Table Engine

- Status: ACCEPTED
- Date: 18 October 2026
- Deciders: Project Owner, Antigravity Engineering Agent
- Relevant Phase: N05

## Context and Problem Statement

Following the completion of Ethernet link-layer framing (Phase N03) and Address Resolution Protocol (ARP, Phase N04), Zefite OS requires an Internet Protocol version 4 (IPv4, RFC 791) protocol engine to enable Layer 3 end-to-end packet routing across heterogeneous network devices.

The design must address:
1. Standard RFC 791 20-byte base wire header parsing and serialization with zero compiler padding.
2. RFC 1071 16-bit one's complement Internet Checksum computation and verification.
3. Thread-safe routing table engine supporting Longest Prefix Match (LPM) and default gateway resolution.
4. Deterministic next-hop address resolution bridging Layer 3 IP routing with Layer 2 ARP and Ethernet encapsulation.
5. Inbound protocol demultiplexing for transport layer protocols (ICMP, TCP, UDP).
6. Strict freestanding execution with bounded static memory allocation and zero heap usage on hot packet paths.

## Decision Drivers

- **Standards Conformance**: Strict adherence to RFC 791 (IPv4), RFC 1122 (Host Requirements), and RFC 1071 (Internet Checksum).
- **Longest Prefix Match (LPM)**: Routing decisions must prioritize specific subnet routes over broader routes and fallback to the default gateway (`0.0.0.0/0`).
- **Zero-Allocation Invariant**: Kernel packet routing, parsing, and dispatch must operate entirely on pre-allocated static tables and bounded packet buffers (`net_pkt_t`).
- **Clean Subsystem Decoupling**: Separation of IP header processing, routing table management, link-layer resolution (ARP/Ethernet), and L4 demux.
- **Clean-Room Implementation**: Implementation independently designed from published RFC specifications without copying external code.

## Architecture and Design

### 1. RFC 791 Wire Format (`ipv4_header_t`)

The 20-byte base IPv4 header is declared with `#pragma pack(push, 1)`:

```c
#pragma pack(push, 1)
typedef struct ipv4_header {
    uint8_t  version_ihl;   /* 4 bits version (4) + 4 bits IHL (>= 5 dwords = 20 bytes) */
    uint8_t  tos;           /* Type of Service / DSCP + ECN */
    uint16_t total_len;     /* Total length of header + payload (big-endian) */
    uint16_t id;            /* Identification for fragmentation (big-endian) */
    uint16_t flags_frag;    /* 3 bits flags + 13 bits fragment offset (big-endian) */
    uint8_t  ttl;           /* Time to Live (decremented per hop) */
    uint8_t  protocol;      /* L4 Protocol (1=ICMP, 6=TCP, 17=UDP) */
    uint16_t checksum;      /* RFC 1071 One's Complement Header Checksum */
    uint32_t src_ip;        /* Source IPv4 Address (network byte order) */
    uint32_t dest_ip;       /* Destination IPv4 Address (network byte order) */
} ipv4_header_t;
#pragma pack(pop)
```

Header constraints:
- `version == 4`
- `ihl >= 5` (`ihl * 4 <= total_len`)
- `total_len >= ihl * 4` and `total_len <= buffer_len`
- Checksum matches one's complement sum over the header.

### 2. RFC 1071 Internet Checksum

Calculated over 16-bit words using a 32-bit accumulator. Carries out of the high 16 bits are folded back into the low 16 bits until the value fits in 16 bits, followed by one's complement inversion (`~sum`). Verification verifies that the checksum over a valid header equals zero (`0x0000` / `0xFFFF`).

### 3. Longest Prefix Match Routing Table

The routing table maintains up to `IPV4_MAX_ROUTES` (32) static routing entries protected by `spinlock_t`:

```c
typedef struct ipv4_route_entry {
    uint32_t      dest_subnet;  /* Subnet base address in network byte order */
    uint32_t      netmask;      /* Subnet mask in network byte order */
    uint32_t      gateway;      /* Next-hop gateway IP (0 if directly connected) */
    net_device_t* dev;          /* Outbound network interface */
    uint32_t      metric;       /* Route administrative metric */
    uint32_t      flags;        /* ROUTE_FLAG_ACTIVE, ROUTE_FLAG_GATEWAY, etc. */
} ipv4_route_entry_t;
```

**LPM Algorithm**:
For a target destination IP $D$:
1. Check each route $R$: if $(D \ \& \ R.\text{netmask}) == R.\text{dest\_subnet}$
2. Calculate prefix length: number of contiguous leading 1 bits in $R.\text{netmask}$.
3. Select route with maximum prefix length.
4. If prefix lengths match, select route with lowest metric.

### 4. Outbound Packet Forwarding & ARP Resolution

When `ipv4_send_packet` is called:
1. Lookup outbound route for `dest_ip` via `ipv4_route_lookup`.
2. Next-hop determination:
   - If route has `gateway != 0`, next-hop is `gateway`.
   - Otherwise, next-hop is `dest_ip`.
3. If destination device is loopback (`NET_FLAG_LOOPBACK`):
   - Transmit packet directly on `dev->transmit`.
4. If destination device is Ethernet:
   - Query ARP cache (`arp_table_lookup`) for next-hop IP.
   - If ARP entry resolved: encapsulate with Ethernet header and transmit.
   - If unresolved: return `-EAGAIN` or trigger ARP resolution.

### 5. Ingress Demultiplexing & L4 Registry

An upper-layer dispatch registry (`ipv4_registry_t`) allows registering protocol handlers (ICMP, TCP, UDP):
- Callback signature: `int (*ipv4_rx_handler_fn)(net_device_t* dev, const ipv4_header_t* ip_hdr, const void* payload, size_t len)`
- Registered as Ethernet protocol handler for `ETHERTYPE_IPV4` (0x0800).
- Validates header, verifies destination IP (matches interface IP, `127.0.0.1`, subnet broadcast, or `255.255.255.255`), drops fragmented datagrams (`MF` set or nonzero fragment offset) with `-EOPNOTSUPP` before L4 lookup because IPv4 reassembly is unsupported, strips header, and forwards payload to registered L4 handler.
- Outbound packet serialization (`ipv4_build_packet`) rejects non-empty lengths paired with a `NULL` payload (`-EINVAL`) and validates payload capacity against `NET_PKT_BUFFER_SIZE - IPV4_MIN_HEADER_LEN` before adding header length (`-EMSGSIZE`).

## Invariants and Safety Rules

| Component | Static Bound / Invariant | Enforcement Mechanism |
|:---|:---|:---|
| **Header Layout** | Exactly 20 bytes base | `#pragma pack(push, 1)` and static assertion |
| **Minimum IHL** | 5 dwords (20 bytes) | Explicit check `ihl >= 5` |
| **Checksum Correctness** | RFC 1071 One's complement | Validated on ingress, computed on egress |
| **Route Capacity** | 32 static entries (`IPV4_MAX_ROUTES`) | Array bounds checking, `-ENOSPC` when full |
| **L4 Handler Capacity**| 8 registered protocols | Static bounds, `-ENOSPC` on table full |
| **Thread Safety** | Routing table protected | Spinlock (`spinlock_t`) synchronization |

## Consequences

- Full RFC 791 IPv4 transmission, reception, validation, and routing capabilities in Zefite OS.
- Transparent loopback and multi-interface Ethernet routing.
- Zero dynamic heap allocation in packet path, preserving freestanding kernel stability.
