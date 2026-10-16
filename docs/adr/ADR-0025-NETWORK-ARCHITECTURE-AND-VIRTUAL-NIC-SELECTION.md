# ADR-0025: Network Architecture and Virtual NIC Selection

- Status: PROPOSED
- Date: 16 October 2026
- Deciders: Project Owner, Antigravity Engineering Agent
- Relevant Phase: N01

## Context and Problem Statement

Stage E (Phases N01 through N12) introduces network capabilities to Zefite OS:
1. Low-level network device drivers and queue lifecycles.
2. Bounded packet buffers with deterministic ownership invariants.
3. Network protocol engine (Ethernet, ARP, IPv4, UDP, TCP).
4. Application-facing socket contracts and service supervision.

Before implementing driver code in Phase N02, an architectural decision must be made regarding:
- Which virtual NIC target to adopt for VM and QEMU execution.
- How network devices integrate with the unified device abstraction (`device_t`) and device manager (`devmgr`).
- How packet buffers (`net_pkt_t`) are represented and bounded in memory.
- Where the boundary lies between the low-level device driver, protocol stack, and user-space applications.

## Decision Drivers

- **Deterministic Host-Side Testability**: The network stack must be 100% testable in unit tests without requiring privileged TAP/TUN devices on the host developer workstation.
- **Hypervisor Performance**: Virtual NIC implementation must avoid excessive VM-exit overhead in QEMU.
- **Bounded Resource Safety**: Packet queues and buffers must enforce strict static memory limits to guarantee zero memory exhaustion under network packet floods.
- **Architectural Consistency**: Network interfaces must integrate seamlessly into the existing `device_t` object model and topology manager.
- **Clean-Room Implementation**: All drivers and protocol logic must be original implementations derived strictly from open RFCs and OASIS standards.

## Decision Options

- **Option 1: Intel 82540EM (e1000)**: Emulate legacy Gigabit PCI hardware.
- **Option 2: Realtek RTL8139**: Emulate 10/100 Mbps PCI hardware.
- **Option 3: VirtIO-Net (OASIS Standard)**: Paravirtualized split-ring virtqueues.
- **Option 4: Dual-Tier Architecture (Loopback `lo0` Baseline + VirtIO-Net `net0`)**: Combine an in-memory loopback driver for universal self-contained testing with a VirtIO-Net driver for virtual machine hardware execution.

## Decision Outcome

Adopt **Option 4: Dual-Tier Architecture (Loopback `lo0` Baseline + VirtIO-Net `net0`)**.

### 1. Two-Tier Driver Strategy
1. **Tier 1 (Universal Software Loopback `lo0`)**:
   - Implemented in Phase N02 as the foundational network driver.
   - Operates in-memory with zero hardware requirements.
   - Packets submitted to `lo0` for transmission are immediately reflected into its receive queue.
   - Guarantees 100% deterministic testability in all host-based unit and integration test suites.
2. **Tier 2 (Paravirtualized VirtIO-Net `net0`)**:
   - Selected as the primary virtual hardware NIC for QEMU execution.
   - Conforms to the OASIS VirtIO 1.2 specification using split descriptor rings.
   - Configured in QEMU via `-netdev user,id=net0 -device virtio-net-pci,netdev=net0`.

### 2. Network Device Interface Contract (`net_device_t`)
Network devices extend `device_t` with `dev_class = DEV_CLASS_NET`:
```c
typedef struct net_device {
    device_t base;                     /* Base device descriptor */
    net_mac_addr_t mac_addr;           /* 6-byte IEEE 802.3 MAC address */
    uint32_t mtu;                      /* Maximum Transmission Unit (default: 1500) */
    uint32_t link_speed_mbps;          /* Reported link speed */
    uint32_t net_flags;                /* NET_FLAG_UP, NET_FLAG_LOOPBACK, NET_FLAG_PROMISC */
    
    /* Device Operations */
    int (*transmit)(struct net_device* dev, net_pkt_t* pkt);
    int (*receive)(struct net_device* dev, net_pkt_t** out_pkt);
    int (*set_link_state)(struct net_device* dev, bool up);
    
    /* Ring Buffers and Queue State */
    net_queue_t rx_queue;              /* Bounded FIFO receive queue */
    net_queue_t tx_queue;              /* Bounded FIFO transmit queue */
    
    /* Statistics */
    net_stats_t stats;                 /* rx_packets, tx_packets, rx_bytes, tx_bytes, drops */
} net_device_t;
```

### 3. Bounded Packet Buffer Contract (`net_pkt_t`)
To prevent heap fragmentation and buffer overflows:
- Standard Ethernet frame capacity: 1536 bytes (accommodating 1500-byte MTU, 14-byte Ethernet header, 4-byte 802.1Q VLAN tag, and 4-byte FCS/CRC).
- Packet descriptor structure:
```c
typedef struct net_pkt {
    uint8_t data[NET_PKT_BUFFER_SIZE]; /* 1536 bytes inline storage */
    uint32_t head;                     /* Start of valid payload (allows header push) */
    uint32_t tail;                     /* End of valid payload */
    uint32_t length;                   /* Current payload length = tail - head */
    uint32_t flags;                    /* NET_PKT_F_BROADCAST, NET_PKT_F_MULTICAST */
} net_pkt_t;
```
- Maximum queue depth: 64 packets per queue direction (enforcing static upper bound of 96 KiB per device queue).

### 4. Subsystem Integration
- Network devices register into `devmgr` via `device_register(&net_dev->base)`.
- Queryable by name (`lo0`, `net0`) or device ID.
- Network events (`DEV_EVENT_REGISTERED`, `DEV_EVENT_ONLINE`, `DEV_EVENT_OFFLINE`) dispatch to listeners.

## Consequences

- **Positive**:
  - Full end-to-end network testability without host root privileges or external TAP interfaces.
  - High hypervisor efficiency and low latency in QEMU.
  - Zero dynamic heap allocation on the hot packet transmit/receive paths.
- **Negative / Constraints**:
  - Requires maintaining two drivers (`lo0` and `virtio-net`), mitigated by both sharing the exact same `net_device_t` operations contract.
