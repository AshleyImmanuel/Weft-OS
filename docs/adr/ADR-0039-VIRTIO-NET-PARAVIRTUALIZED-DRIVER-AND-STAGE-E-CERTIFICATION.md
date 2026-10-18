# ADR-0039: VirtIO-Net Paravirtualized Driver and Stage E Network Stack Certification

## Status
ACCEPTED

## Context
Following the completion of Phases N01 through N11:
1. Low-level interface contracts (`net_device_t`, `net_queue_t`, `net_pkt_t`) and universal software loopback driver (`lo0`) were established in Phases N01–N02.
2. Layer 2 Ethernet frame encapsulation/dispatch and Address Resolution Protocol (ARP) were implemented in Phases N03–N04.
3. Layer 3 Internet Protocol version 4 (IPv4) engine with Longest Prefix Match (LPM) routing table was implemented in Phase N05.
4. Layer 4 protocols (ICMPv4, UDP, TCP) and unified POSIX-style socket abstraction with VFS file descriptor binding were implemented across Phases N06–N09.
5. Application-layer services (DHCP client RFC 2131/2132, DNS stub resolver RFC 1035, centralized network diagnostics telemetry) were delivered in Phase N10.
6. Administrative identity boundaries, process credentials, and command-line utilities (`ifconfig`, `ping`, `netstat`, `nslookup`, `dhcpclient`, `netd`) were delivered in Phase N11.

To complete Stage E (Networking Stack, Sockets, and Core Services) as planned in ADR-0025, Zefite OS requires:
1. Implementation of the **VirtIO-Net Paravirtualized Driver (`net0`)** conforming to the OASIS VirtIO 1.2 standard.
2. Standard split-ring virtqueue descriptor management (Descriptor Table, Available Ring, Used Ring) with bounded in-memory buffer pools.
3. Prepending and parsing of the `virtio_net_hdr` header over Ethernet frames.
4. Full integration with the unified `device_t` hierarchy (`DEV_CLASS_NET`) and Ethernet dispatch pipeline.
5. Deterministic hardware-independent host simulation hooks allowing full regression testing in unit tests and automated CI without requiring host TAP/TUN devices.
6. Final Stage E network stack certification verifying interoperability, security invariants, memory bounds, and 100% test coverage across all test targets.

## Decision

### 1. VirtIO-Net Device Abstraction and Naming
The driver will register as `net0` with `dev_class = DEV_CLASS_NET` and flags `DEV_FLAG_NONE` in the unified device registry (`device_register`).
- Device Name: `"net0"`
- Default MTU: 1500 bytes (standard Ethernet)
- Maximum Frame: 1518 bytes (1536 bytes buffer capacity)
- Link Speed: 10000 Mbps (10 Gbps virtual paravirtualized link)

### 2. Split Virtqueue Ring Architecture
Conforming to OASIS VirtIO 1.2 Chapter 2 (Basic Facilities of a VirtIO Device):
- **Ring Size**: 16 descriptors per virtqueue (bounded static footprint).
- **Paired Virtqueues**:
  1. Queue 0: Receive Queue (`RX`)
  2. Queue 1: Transmit Queue (`TX`)
- **Memory Layout**:
  - `vring_desc_t` (16 bytes): `uint64_t addr`, `uint32_t len`, `uint16_t flags`, `uint16_t next`.
  - `vring_avail_t`: `uint16_t flags`, `uint16_t idx`, `uint16_t ring[16]`, `uint16_t used_event`.
  - `vring_used_elem_t` (8 bytes): `uint32_t id`, `uint32_t len`.
  - `vring_used_t`: `uint16_t flags`, `uint16_t idx`, `vring_used_elem_t ring[16]`, `uint16_t avail_event`.
- **Descriptor Flags**:
  - `VRING_DESC_F_NEXT` (1): Buffer continues via `next` descriptor index.
  - `VRING_DESC_F_WRITE` (2): Buffer is write-only for the device (device writes to guest memory on RX).
  - `VRING_DESC_F_INDIRECT` (4): Buffer contains a list of buffer descriptors.

### 3. VirtIO Network Header (`virtio_net_hdr_t`)
Conforming to OASIS VirtIO 1.2 Chapter 5.1.6:
- 10-byte legacy/standard header:
  - `uint8_t flags`: e.g. `VIRTIO_NET_HDR_F_NEEDS_CSUM` (1), `VIRTIO_NET_HDR_F_DATA_VALID` (2).
  - `uint8_t gso_type`: `VIRTIO_NET_HDR_GSO_NONE` (0), `VIRTIO_NET_HDR_GSO_TCPV4` (1), etc.
  - `uint16_t hdr_len`: Size of protocol header.
  - `uint16_t gso_size`: Size of GSO segment.
  - `uint16_t csum_start`: Byte offset where checksum starts.
  - `uint16_t csum_offset`: Byte offset from csum_start to store checksum.
  - Optional `uint16_t num_buffers`: Merged receive buffers counter (when `VIRTIO_NET_F_MRG_RXBUF` negotiated).

### 4. Device Lifecycle and Status State Machine
- `VIRTIO_STATUS_ACKNOWLEDGE` (1): Guest OS has noticed the device.
- `VIRTIO_STATUS_DRIVER` (2): Guest OS knows how to drive the device.
- `VIRTIO_STATUS_FEATURES_OK` (8): Feature bits negotiated and validated.
- `VIRTIO_STATUS_DRIVER_OK` (4): Driver is fully operational and virtqueues are live.
- `VIRTIO_STATUS_FAILED` (128): Error state.

### 5. Deterministic Host Testing Transport Hooks
To allow 100% deterministic unit and integration testing without requiring root privileges or physical hypervisor execution:
- The driver supports a clean transport abstraction (`virtio_net_backend_t`).
- In host tests, a mock backend handles virtqueue kicks:
  - When the driver kicks TX, the backend pops the descriptor, validates `virtio_net_hdr` and the Ethernet frame, and can loop it into the simulated wire or RX queue.
  - When simulating incoming network traffic, the backend writes to the RX virtqueue descriptors, updates `used->idx`, and signals the driver.

## Consequences
- Completes the Stage E Networking Stack milestone (Phases N01 through N12).
- Provides a clean-room, standard OASIS VirtIO-Net 1.2 driver adhering to zero-dynamic-heap, bounded memory limits.
- Fully compatible with QEMU parameters: `-netdev user,id=net0 -device virtio-net-pci,netdev=net0`.
