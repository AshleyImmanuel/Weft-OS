# ADR-0036: POSIX-Style Socket API, VFS Virtual Inode Integration, and Network Event Polling

- Status: Accepted
- Date: 18 October 2026
- Deciders: Core Architecture Team, Antigravity Agent
- Consulted: POSIX.1-2017 (IEEE Std 1003.1-2017 Sockets Interface), RFC 793 (TCP), RFC 768 (UDP), RFC 1122 (Host Requirements)
- Informs: Phase N09 (Socket Subsystem and File Descriptor Integration)

---

## 1. Context and Problem Statement

Zefite OS provides low-level network protocol engines for Ethernet (Phase N04), ARP (Phase N05), IPv4 and ICMP (Phases N06, N07), UDP (Phase N07), and TCP (Phase N08). However, applications, system services, and userspace processes require a standardized, ergonomic, and secure programming interface to conduct network communication.

Specifically, Zefite OS requires:
1. A POSIX-compliant Berkeley socket API covering stream sockets (`SOCK_STREAM` via TCP), datagram sockets (`SOCK_DGRAM` via UDP), and raw network sockets (`SOCK_RAW` via IPv4/ICMP).
2. Transparent integration between network socket descriptors and the Virtual Filesystem (VFS) / Capability Handle security model, allowing standard file operations (`read()`, `write()`, `close()`) to operate seamlessly on network sockets.
3. Synchronous multiplexing and readiness event inspection via `poll()` / `struct pollfd` (`POLLIN`, `POLLOUT`, `POLLERR`, `POLLHUP`).
4. Strict confinement to freestanding x86_64 microkernel constraints: bounded static tables, zero dynamic heap allocations in the critical I/O path, and thread-safe spinlock synchronization.

---

## 2. Decision Drivers

1. **POSIX Socket Semantics**: Industry-standard socket lifecycle functions (`socket`, `bind`, `connect`, `listen`, `accept`, `send`, `recv`, `sendto`, `recvfrom`, `shutdown`, `getsockopt`, `setsockopt`).
2. **Unified VFS File Descriptor Model**: A socket descriptor must be representable as a `vfs_file_t` backed by a `vfs_node_t` of type `VFS_NODE_SOCKET`, as well as a capability entry of type `CAP_TYPE_SOCKET`.
3. **Capability Security and Rights Attenuation**: Socket handles must enforce capability rights (`CAP_RIGHT_READ` for receiving, `CAP_RIGHT_WRITE` for transmitting, `CAP_RIGHT_TRANSFER` for passing across process boundaries).
4. **Non-Blocking I/O and Polling**: Deterministic event notification supporting both blocking and non-blocking operation modes without unbounded kernel execution delays.
5. **Freestanding Safety**: Zero dynamic heap allocations in packet processing or socket dispatch paths. Bounded static socket table capacity (64 sockets).

---

## 3. Architectural Design

### 3.1 Socket Subsystem Architecture

The Socket Subsystem acts as a bridge between high-level application system calls and the underlying transport protocol state engines:

```
+-------------------------------------------------------------------------+
|                         Userspace Applications                          |
+-------------------------------------------------------------------------+
       |                  |                    |                  |
   SYS_socket         SYS_read             SYS_write           SYS_poll
       |                  |                    |                  |
       v                  v                    v                  v
+-------------------------------------------------------------------------+
|                   Capability & Syscall Dispatch Engine                  |
|          (Rights validation, boundary checks, handle lookup)            |
+-------------------------------------------------------------------------+
                                   |
                                   v
+-------------------------------------------------------------------------+
|                         Unified Socket Layer                            |
|             (Static table: g_socket_table[64], spinlock)                |
+-------------------------------------------------------------------------+
         |                         |                         |
         v                         v                         v
+-----------------+       +-----------------+       +-----------------+
|   TCP Engine    |       |   UDP Engine    |       |   Raw IPv4/ICMP |
| (RFC 793 TCBs)  |       | (RFC 768 Ports) |       |   (Direct IP)   |
+-----------------+       +-----------------+       +-----------------+
```

### 3.2 POSIX Address Representation

IPv4 addressing is represented using standard packed structures:

```c
typedef uint32_t socklen_t;
typedef uint16_t sa_family_t;
typedef uint32_t in_addr_t;
typedef uint16_t in_port_t;

struct in_addr {
    in_addr_t s_addr;
};

struct sockaddr {
    sa_family_t sa_family;
    char        sa_data[14];
};

struct sockaddr_in {
    sa_family_t    sin_family;  /* AF_INET */
    in_port_t      sin_port;    /* Network byte order */
    struct in_addr sin_addr;    /* Network byte order */
    uint8_t        sin_zero[8];
};
```

Supported Address Families:
- `AF_UNSPEC` (0)
- `AF_INET` (2)

Supported Socket Types:
- `SOCK_STREAM` (1): Sequential, reliable, two-way, connection-based byte streams (backed by TCP).
- `SOCK_DGRAM` (2): Connectionless, unreliable datagrams of fixed maximum length (backed by UDP).
- `SOCK_RAW` (3): Direct network layer datagram access (backed by IPv4/ICMP).

### 3.3 Virtual Filesystem (VFS) and Capability Integration

To satisfy POSIX "everything is a file" semantics while maintaining Zefite OS capability guarantees:

1. **Vnode Allocation**: When a socket is created via `socket_create`, a dedicated `vfs_node_t` is allocated from the kernel vnode pool (`vfs_node_alloc()`) with type `VFS_NODE_SOCKET`.
2. **Vnode Dispatch Operations**: The vnode's `ops` table is assigned to `g_socket_vfs_ops`:
   - `read`: Dispatches to `socket_recv`.
   - `write`: Dispatches to `socket_send`.
   - `close`: Dispatches to `socket_close`.
   - `stat`: Reports file size as the current buffered receive octets.
3. **Open File Session**: A `vfs_file_t` descriptor is allocated via `vfs_file_alloc()` with `VFS_O_RDWR` flags and linked to the socket vnode.
4. **Capability Handle**: The socket is registered in the calling process's handle table (`proc->handles`) as a capability of type `CAP_TYPE_SOCKET`, holding rights `CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_TRANSFER`.
5. **Dual Syscall Compatibility**:
   - Calling `SYS_read` / `SYS_write` on a socket handle transparently delegates to the socket receive/send operations.
   - Calling `SYS_close` safely decrements the capability handle and triggers `socket_close`.

### 3.4 Connection Handling and Accept Semantics

A stream listener keeps its original TCP endpoint and bound address through every accept. TCP reserves one child control block per incoming connection. For a wildcard bind, each child records the local destination address from the SYN. Packets for that four-tuple go to the child while new peers can still reach the listener.

The backlog counts half-open and completed, unaccepted children together. The socket API accepts depths 1 through `SOCKET_MAX_BACKLOG` (8) and uses 8 for other values. When the backlog or TCP table is full, TCP drops the new SYN. A rejected local SYN-ACK submission or a peer reset releases the pending slot.

A completed handshake makes the listener readable. Accept takes the oldest arrival that has completed its handshake, including a peer that has already half-closed. An empty queue returns `-EAGAIN`. The descriptor and VFS resources are reserved before TCP transfers ownership, so an allocation error leaves the connection available for retry. Closing the listener discards its pending children. Previously accepted descriptors retain their streams.

### 3.5 Event Polling Engine

Synchronous I/O multiplexing is implemented via `socket_poll` and `socket_poll_fds`:

```c
struct pollfd {
    int     fd;
    int16_t events;
    int16_t revents;
};
```

Event Bitmasks:
- `POLLIN` (0x0001): Data ready to read (or connection ready to accept on listening stream socket; or EOF on connection close).
- `POLLPRI` (0x0002): Exceptional condition or urgent data.
- `POLLOUT` (0x0004): Socket ready for writing without blocking.
- `POLLERR` (0x0008): Error condition present on socket (`SO_ERROR`).
- `POLLHUP` (0x0010): Peer has hung up / closed connection (`FIN` received).
- `POLLNVAL` (0x0020): Invalid file descriptor.

Readiness Evaluation:
- Stream sockets: `POLLIN` is signaled if `rx_count > 0`, state is `TCP_STATE_CLOSE_WAIT`, or listening with connection ready. `POLLOUT` is signaled if state is `TCP_STATE_ESTABLISHED`.
- Datagram sockets: `POLLIN` is signaled if `rx_queue.count > 0`. `POLLOUT` is always signaled for active sockets.

---

## 4. Consequences and Invariants

### Positive Consequences
- Applications and test suites can use standard socket function signatures and semantics.
- Seamless compatibility with existing file descriptors, VFS pipelines, and capability rights mechanisms.
- Clean separation of protocol mechanics from user-facing handle management.
- Zero dynamic allocations in fast-path network I/O.

### Invariants
1. Maximum total sockets across the kernel is strictly bounded to `SOCKET_MAX_TABLE = 64`.
2. Thread safety is guaranteed through a global socket table spinlock (`g_socket_lock`) and per-socket spinlocks (`sock->lock`).
3. Capability handles require `CAP_RIGHT_READ` for receive/read and `CAP_RIGHT_WRITE` for send/write.
4. User pointer safety is strictly enforced via `validate_user_ptr` and `copy_from_user` / `copy_to_user` before referencing userspace buffers.
