# ADR-0037: DHCP Client (RFC 2131/2132), DNS Resolver Engine (RFC 1035), and Network Diagnostics Architecture

## Status
Accepted

## Context
Across Phases N01 through N09, Zefite OS established a complete network foundation:
1. Virtual Network Device layer (`net_device_t`, VirtIO-Net, Loopback `lo0`).
2. Layer 2 Ethernet framing with EtherType demux.
3. Address Resolution Protocol (ARP, RFC 826) dynamic cache.
4. IPv4 (RFC 791) longest-prefix match routing and ICMP (RFC 792) error/echo processing.
5. User Datagram Protocol (UDP, RFC 768) and Transmission Control Protocol (TCP, RFC 793) state machines.
6. Unified POSIX-style Sockets (`zefite_socket_t`), capability handle binding (`CAP_TYPE_SOCKET`), and VFS file descriptor integration.

To operate seamlessly on local area networks, virtual networks (such as QEMU user networking `slirp` with DHCP/DNS), and cloud deployments, Zefite OS requires:
- **Autonomous Network Configuration**: Dynamic Host Configuration Protocol (DHCP, RFC 2131 / RFC 2132) to negotiate and acquire IP addresses, netmasks, default gateways, and nameservers without manual static intervention.
- **Name Resolution Service**: Domain Name System (DNS, RFC 1035) client resolver capable of formatting queries, parsing responses (handling label compression), and caching results with Time-To-Live (TTL) tracking.
- **Network Diagnostics and Telemetry**: Centralized inspection interface for link status, packet counters, drop statistics, active sockets, ARP entries, and routing tables.

## Decision

### 1. DHCP Client Architecture (RFC 2131 / RFC 2132)

1. **Wire Frame Structure**:
   - Packed structure `dhcp_header_t` (236 octets base header + 4 octets magic cookie `0x63825363` + variable options).
   - Base fields: `op` (1=BOOTREQUEST, 2=BOOTREPLY), `htype` (1=Ethernet), `hlen` (6), `hops` (0), `xid` (transaction ID), `secs`, `flags` (0x8000 for broadcast), `ciaddr`, `yiaddr`, `siaddr`, `giaddr`, `chaddr` (client MAC), `sname`, `file`.
2. **Standard Port Configuration**:
   - Client Port: UDP 68 (`DHCP_CLIENT_PORT`)
   - Server Port: UDP 67 (`DHCP_SERVER_PORT`)
3. **State Machine Transitions**:
   - `DHCP_STATE_INIT`: Generates transaction ID (`xid`), builds `DHCPDISCOVER` with options 53 (Message Type 1), 55 (Parameter Request List), and transmits via UDP broadcast (`255.255.255.255:67`). Transitions to `DHCP_STATE_SELECTING`.
   - `DHCP_STATE_SELECTING`: Listens for `DHCPOFFER`. Extracts offered `yiaddr`, server ID (option 54), router (option 3), subnet mask (option 1), DNS servers (option 6), and lease time (option 51). Builds and broadcasts `DHCPREQUEST` (option 53 = 3) referencing offered IP and server ID. Transitions to `DHCP_STATE_REQUESTING`.
   - `DHCP_STATE_REQUESTING`: Awaits `DHCPACK` matching `xid`. On receipt, applies lease: sets interface IPv4 address, subnet, gateway, registers DNS server, and transitions to `DHCP_STATE_BOUND`. If `DHCPNAK` is received, transitions back to `DHCP_STATE_INIT`.
   - `DHCP_STATE_BOUND`: Lease active. Tracks renewal timer ($T_1 = 0.5 \times \text{lease}$) and rebinding timer ($T_2 = 0.875 \times \text{lease}$).
4. **Option Parsing Engine**:
   - Freestanding bounded parser scanning TLV options up to `DHCP_OPTION_END` (255) with length bounds validation.

### 2. DNS Stub Resolver Engine (RFC 1035)

1. **Wire Frame Structure**:
   - Packed structure `dns_header_t` (12 octets): `id`, `flags` (QR, Opcode, AA, TC, RD, RA, Z, RCODE), `qdcount`, `ancount`, `nscount`, `arcount`.
2. **Domain Name Encoding & Label Compression**:
   - Encoding: Converts dotted string (e.g. `zefite.os`) into length-prefixed labels (`\x06zefite\x02os\x00`).
   - Compression: RFC 1035 pointer format `0xC000 | offset`. The parser resolves pointers with loop/recursion prevention (max depth 8 hops).
3. **Query Engine**:
   - Constructs standard recursive query (`RD = 1`, `Opcode = 0`, `Type = A (1)`, `Class = IN (1)`).
   - Generates monotonic/pseudo-random 16-bit transaction IDs.
4. **Response Parsing & Cache**:
   - Extracts IPv4 addresses from Type A answer records.
   - Bounded in-memory DNS cache (`DNS_CACHE_CAPACITY = 32`) storing hostname, resolved IPv4, expiry monotonic timestamp, and hit counters.

### 3. Centralized Diagnostics Subsystem

1. **Telemetry Snapshot (`net_diag_snapshot_t`)**:
   - Aggregates metrics from:
     - Ethernet L2 (frames TX/RX, drops, unknown ethertypes)
     - ARP (lookups, hits, misses, table utilization)
     - IPv4 (packets TX/RX, forward, checksum drops, routing hits/misses)
     - ICMP (echo requests/replies, dest unreachables, time exceeded)
     - UDP & TCP (active sockets/TCBs, bytes TX/RX, connection states)
     - Sockets (active table count, VFS file descriptor bridges)
     - DHCP (current state, lease seconds remaining, assigned IP, gateway, DNS)
     - DNS (queries dispatched, cache hits, cache misses, resolution errors)
2. **Formatted Summary Generator**:
   - Formats human-readable ASCII diagnostic dumps for debugging and shell commands.

## Invariants and Safety Controls

1. **Zero Dynamic Allocation**:
   - Static buffers and bounded tables for DHCP states and DNS cache entries.
2. **Thread Safety**:
   - Spinlock synchronization protecting DHCP client state and DNS cache.
3. **Robust Input Validation**:
   - Strict length and bounds checks on all incoming DHCP options and DNS resource records to prevent buffer overflows or decompression infinite loops.
4. **Clean Abstraction**:
   - Operates above the existing UDP and socket subsystems without modifying underlying driver ABI.

## Consequences

- Zefite OS can boot in automated QEMU network environments (`-netdev user -device virtio-net-pci`) and configure its IP stack automatically without manual intervention.
- User and kernel programs can resolve human-readable domain names to IPv4 addresses.
- System diagnostics are inspectable via unified in-memory snapshot APIs.
