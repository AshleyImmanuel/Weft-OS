# ADR-0035: Transmission Control Protocol (TCP) Wire Protocol, State Machine, and Flow Control

- Status: Accepted
- Date: 18 October 2026
- Deciders: Core Architecture Team, Antigravity Agent
- Consulted: RFC 793 (Transmission Control Protocol), RFC 1122 (Requirements for Internet Hosts -- Communication Layers), RFC 1071 (Computing the Internet Checksum)
- Informs: Phase N08 (Transmission Control Protocol Stack Implementation)

---

## 1. Context and Problem Statement

Zefite OS requires a reliable, connection-oriented, full-duplex stream transport protocol for network communication, inter-service control, and remote access. While User Datagram Protocol (UDP, RFC 768) provides low-latency connectionless datagram transport (Phase N07), applications requiring reliable ordered delivery, connection lifecycle governance, and flow control necessitate Transmission Control Protocol (TCP, RFC 793 / RFC 1122).

The transport engine must operate in a freestanding x86_64 microkernel environment with bounded static memory allocation, zero dynamic heap dependencies in the critical packet path, strict sequence number arithmetic, and thread-safe socket locking.

---

## 2. Decision Drivers

1. **RFC 793 and RFC 1122 Compliance**: Strict conformance with the standard 20-byte base TCP header, 11-state connection finite state machine, and 3-way handshake / connection teardown.
2. **Freestanding Safe and Bounded Footprint**: No runtime dynamic heap allocation in the packet processing fast path. All Transmission Control Blocks (TCBs) and packet queues must reside in bounded static arrays.
3. **Sequence Number Arithmetic**: RFC 793 modular sequence comparison (`SEQ_LT`, `SEQ_LEQ`, `SEQ_GT`, `SEQ_GEQ`) using 32-bit unsigned wrapping arithmetic.
4. **Flow Control and Window Management**: Sliding window flow control with sender and receiver window variables (`SND.UNA`, `SND.NXT`, `SND.WND`, `RCV.NXT`, `RCV.WND`).
5. **Robust Error and Reset Handling**: Autonomous generation of RFC 793 `RST` segments for non-existent connections or out-of-order segment resets to prevent half-open state accumulation.
6. **Thread-Safe Synchronization**: Per-socket spinlock granular isolation combined with a global TCB table lock.

---

## 3. Architectural Design

### 3.1 RFC 793 TCP Header Layout

The TCP header is serialized as a 20-byte packed structure (plus optional options up to 60 bytes total):

```
 0                   1                   2                   3
 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|          Source Port          |       Destination Port        |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                        Sequence Number                        |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                    Acknowledgment Number                      |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|  Data |           |U|A|P|R|S|F|                               |
| Offset| Reserved  |R|C|S|S|Y|I|            Window             |
|       |           |G|K|H|T|N|N|                               |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|           Checksum            |         Urgent Pointer        |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                    Options                    |    Padding    |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
```

### 3.2 RFC 793 Connection State Machine

The TCP engine implements the full 11-state connection machine:

```
                              +---------+ ---------\      active OPEN
                              |  CLOSED |            \    -----------
                              +---------+<---------\   \   create TCB
                                |     ^              \   \  snd SYN
                   passive OPEN |     |   CLOSE        \   \
                   -----------  |     | ----------       \   \
                    create TCB  |     | delete TCB         \   \
                                V     |                      \   \
                              +---------+            CLOSE    |   \
                              |  LISTEN |          ---------- |     |
                              +---------+          delete TCB |     |
                         rcv SYN|     |     SEND              |     |
                        -----------   |  -------              |     V
                       snd SYN,ACK    |  snd SYN            +---------+
                                |     V                     | SYN_SENT|
                                |  +---------+              +---------+
                                |  |         |<-------------------+ |
                                |  | SYN_RCVD|     rcv SYN,ACK     |
                                |  |         |     -----------     |
                                |  +---------+     snd ACK         |
                                |     |                            |
                                V     V                            |
                              +---------+                          |
                              |   ESTAB |<-------------------------+
                              +---------+
```

States Supported:
- `TCP_STATE_CLOSED`: Connection closed; TCB inactive or ready for reuse.
- `TCP_STATE_LISTEN`: Passive waiting for connection requests from remote peers.
- `TCP_STATE_SYN_SENT`: Active connection initiation; SYN transmitted, awaiting SYN-ACK.
- `TCP_STATE_SYN_RECEIVED`: SYN received and SYN-ACK dispatched; awaiting ACK.
- `TCP_STATE_ESTABLISHED`: Open connection; bidirectional stream data transfer active.
- `TCP_STATE_FIN_WAIT_1`: Local application initiated close; FIN sent, awaiting ACK or FIN.
- `TCP_STATE_FIN_WAIT_2`: Peer acknowledged our FIN; waiting for peer FIN.
- `TCP_STATE_CLOSE_WAIT`: Peer sent FIN; local application notified, awaiting local close.
- `TCP_STATE_CLOSING`: Simultaneous close; waiting for ACK of our FIN.
- `TCP_STATE_LAST_ACK`: Passive close; local FIN dispatched, awaiting final ACK.
- `TCP_STATE_TIME_WAIT`: Final state ensuring remote peer received ACK of its FIN (2*MSL).

### 3.3 Sequence Number Comparison Macros

Sequence numbers wrap at $2^{32}$. Comparisons must use signed difference arithmetic per RFC 793:
- `SEQ_LT(a, b)`: `((int32_t)((a) - (b)) < 0)`
- `SEQ_LEQ(a, b)`: `((int32_t)((a) - (b)) <= 0)`
- `SEQ_GT(a, b)`: `((int32_t)((a) - (b)) > 0)`
- `SEQ_GEQ(a, b)`: `((int32_t)((a) - (b)) >= 0)`

### 3.4 Bounded Memory Layout and Sockets

- Maximum Concurrent TCP Sockets: `TCP_MAX_SOCKETS = 32`.
- Ephemeral Port Range: `49152` through `65535`.
- Per-socket Receive FIFO Buffer: `TCP_RX_BUFFER_SIZE = 8192` bytes.
- Default MSS: `TCP_DEFAULT_MSS = 1460` bytes (Ethernet MTU 1500 - 20 IP - 20 TCP).
- Default Receive Window: `TCP_DEFAULT_WINDOW = 8192` bytes.

The advertised receive window follows the unused capacity in the receive ring. A cumulative ACK advances for contiguous bytes retained by the receiver and for an in-order FIN within the window. Duplicate bytes are skipped and a gap elicits the current ACK. Application reads reopen ring capacity. When the window was zero, the receiver immediately sends an updated ACK. [Design source](../research/TCP_RECEIVE_WINDOW.md)

### 3.5 Local acceptance of stream writes

One synchronous data send can own a connection's next sequence range at a time. The network driver runs outside the TCP and descriptor locks. A successful submission commits `snd_nxt` and the payload counters. A rejected submission reports zero bytes, so the caller can retry the same data at the same sequence. A second writer arriving during submission receives `-EAGAIN`.

An ACK covering pending bytes takes effect when submission succeeds. A close requested during submission uses the committed sequence position for FIN once the driver returns. Success from the send API means local acceptance. Accepted unacknowledged stream bytes are retained in a bounded per-socket circular buffer (`TCP_TX_BUFFER_SIZE = 8192`) alongside `tx_fin_pending` for pending `FIN` control positions; `tcp_socket_retransmit` and `tcp_retransmit_tick` retransmit the oldest unacknowledged span up to `TCP_DATA_MAX_RETRIES = 4` (respecting `snd_wnd` with 1-byte zero-window probing) and abort with `-ETIMEDOUT` upon exhaustion.

### 3.6 Initial sequence numbers and handshake recovery

Initial sequence numbers follow `ISN = M + F(local_ip, local_port, remote_ip, remote_port, secret)` using a monotonic sequence clock `M`, CPU timestamp entropy mixed at initialization and each connection, and a SHA-256 keyed hash over the 4-tuple. Failed initial `SYN` dispatch in `tcp_socket_connect` and failed `SYN-ACK` dispatch on a single-socket listener roll back connection state to `CLOSED` or `LISTEN` respectively. Duplicate `SYN` in `SYN_RECEIVED` and duplicate `SYN-ACK` in `ESTABLISHED` resend `SYN-ACK` or `ACK`, non-ACK `RST` segments in `SYN_SENT` and out-of-window `RST` segments in `SYN_RECEIVED` are ignored, and `tcp_socket_retry_handshake` / `tcp_handshake_tick` bound handshake retries (`TCP_HANDSHAKE_MAX_RETRIES = 4`) before reclaiming `SYN_SENT` sockets and listener half-open backlog slots.

---

## 4. Consequences and Invariants

- **Zero Dynamic Allocation**: All structures allocated statically at kernel initialization.
- **Layer 3 Demux**: Dispatched by `ipv4_rx_handler` when `protocol == IP_PROTO_TCP` (6).
- **ICMP Integration**: Unreachable port notifications or TTL exceed signals integrated cleanly.
- **Independence**: Clean-room implementation derived solely from RFC 793 and RFC 1122 standards. Zero code copied from external operating systems.
