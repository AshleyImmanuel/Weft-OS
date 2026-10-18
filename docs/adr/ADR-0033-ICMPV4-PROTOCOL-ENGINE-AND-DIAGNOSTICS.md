# ADR-0033: ICMPv4 Protocol Engine, Echo Diagnostics, and Error Reporting

- Status: ACCEPTED
- Date: 18 October 2026
- Deciders: Project Owner, Antigravity Engineering Agent
- Relevant Phase: N06

## Context and Problem Statement

Following the completion of the IPv4 packet parsing, checksum verification, and routing engine (Phase N05, ADR-0032), Zefite OS requires an Internet Control Message Protocol version 4 (ICMPv4, RFC 792) protocol engine.

ICMP is integral to IP operations:
1. It provides active link-layer and network-layer diagnostic verification (Echo Request and Echo Reply, commonly referred to as "ping").
2. It conveys critical transport and routing error conditions back to transmitting hosts (Destination Unreachable, Time Exceeded / TTL expired).
3. It requires strict standards compliance (RFC 792, RFC 1122) to avoid network packet storms, amplification attacks, and recursive error message generation loops.

## Decision Drivers

- **RFC 792 / RFC 1122 Compliance**: Strict implementation of standard ICMP wire message formats, checksums, and host requirements.
- **Automated Echo Reply Handling**: Inbound Echo Requests addressed to any local interface must be answered automatically and deterministically with an Echo Reply.
- **Error Loop Prevention Invariant**: ICMP error messages (Type 3 Destination Unreachable, Type 11 Time Exceeded) must NEVER be generated in response to an ICMP error message, a broadcast/multicast destination, or a truncated IP header.
- **Zero-Allocation Freestanding Model**: Kernel ICMP packet construction, reflection, and dispatch must operate entirely on bounded static structures and bounded packet buffers (`net_pkt_t`).

## Architecture and Design

### 1. RFC 792 Wire Format (`icmp_header_t`)

The 8-byte base ICMP header is defined with `#pragma pack(push, 1)`:

```c
#pragma pack(push, 1)
typedef struct icmp_header {
    uint8_t  type;      /* ICMP Message Type (0=Echo Reply, 3=Dest Unreach, 8=Echo Request, 11=Time Exceeded) */
    uint8_t  code;      /* Sub-type code */
    uint16_t checksum;  /* RFC 1071 16-bit One's Complement Checksum */
    union {
        struct {
            uint16_t id;   /* Identifier in network byte order */
            uint16_t seq;  /* Sequence number in network byte order */
        } echo;
        struct {
            uint16_t unused;
            uint16_t next_mtu; /* Next-hop MTU for Path MTU Discovery */
        } frag;
        uint32_t gateway;      /* Redirect Gateway IP */
        uint32_t reserved;
    } rest;
} icmp_header_t;
#pragma pack(pop)
```

### 2. Message Types and Operational Semantics

| Type | Code | Name | Description |
|:---|:---|:---|:---|
| **0** | 0 | Echo Reply | Generated in response to an Echo Request |
| **3** | 0 | Net Unreachable | Generated when no route exists to target subnet |
| **3** | 1 | Host Unreachable | Generated when ARP resolution fails for next-hop |
| **3** | 2 | Protocol Unreachable | Generated when no L4 handler is registered for IP protocol |
| **3** | 3 | Port Unreachable | Generated when transport port is not listening |
| **3** | 4 | Fragmentation Needed | Generated when DF bit is set but packet exceeds MTU |
| **8** | 0 | Echo Request | Outbound diagnostic probe ("ping") |
| **11** | 0 | TTL Exceeded in Transit | Generated when IPv4 TTL decrements to 0 |
| **11** | 1 | Reassembly Time Exceeded | Generated when fragment reassembly timer expires |

### 3. Automated Inbound Processing (`icmp_rx_handler`)

When an incoming IPv4 packet has `protocol == IP_PROTO_ICMP` (1):
1. Validates packet length ($\ge 8$ bytes) and verifies RFC 1071 ICMP checksum (`net_checksum(payload, len) == 0`).
2. If `type == ICMP_TYPE_ECHO_REQUEST`:
   - Reverses source and destination IP addresses.
   - Preserves `id`, `seq`, and all accompanying echo data bytes.
   - Sets `type = ICMP_TYPE_ECHO_REPLY` and `code = 0`.
   - Computes new ICMP checksum.
   - Transmits packet back to sender via `ipv4_send_packet`.
3. If `type == ICMP_TYPE_ECHO_REPLY`:
   - Inspects waiting ping session records and notifies listeners / updates round-trip metrics.

### 4. Network Error Generation Invariants

Per RFC 1122 Section 3.2.2:
- An ICMP error message MUST NOT be sent in response to:
  1. An ICMP error message (Type 3, 4, 5, 11, 12).
  2. A packet with a broadcast or multicast destination IP.
  3. A packet sent as a link-layer broadcast or multicast.
  4. Any fragment other than the first (offset == 0).
- When an ICMP error is constructed:
  - It MUST include the full IPv4 header of the offending datagram PLUS at least 64 bits (8 bytes) of the offending datagram's payload.

## Invariants and Safety Rules

| Component | Static Bound / Invariant | Enforcement Mechanism |
|:---|:---|:---|
| **Header Layout** | Exact 8 bytes base | `#pragma pack(push, 1)` and static compile-time assertions |
| **Checksum Integrity** | One's complement over entire ICMP body | Validated on ingress; generated on transmission |
| **Recursive Suppression** | Zero error-loop cascade | Strict check: if offending packet is ICMP error, drop silently |
| **Ping Session Depth** | Bounded active sessions (16 sessions) | Static array allocation; thread-safe spinlock protection |
| **Buffer Safety** | Fits inside `NET_PKT_BUFFER_SIZE` | Clamped to packet buffer limits; returns `-EMSGSIZE` on overflow |

## Consequences

- Zefite OS gains standard IP diagnostic capabilities (ping, round-trip tracking).
- Network routing failures and unreachable destinations are reported to remote senders.
- Zero dynamic heap allocation maintains kernel stability and resilience against packet flooding.
