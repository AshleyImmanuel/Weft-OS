# ADR-0038: User/Service Identity Model, Credential Boundaries, and Network Service CLI Utilities

## Status
Accepted (Stage E, Phase N11)

## Context
Following the implementation of the low-level network drivers, protocol stack (Ethernet, ARP, IPv4, ICMP, UDP, TCP), POSIX-style socket layer, and foundational application services (DHCP and DNS) across Phases N01 through N10, Zefite OS requires:
1. A unified user and service identity model establishing account credentials, security identifiers (`uid_t`, `gid_t`), permission boundaries, and cryptographic password verification (RFC 6234 SHA-256 with per-user salt).
2. Protection of administrative and network-modifying operations (such as setting interface IP addresses, changing routing rules, managing DHCP leases, and binding raw sockets) against unauthorized invocation by unprivileged processes.
3. Standard user-facing network CLI diagnostic and configuration tools (`ifconfig`, `ping`, `netstat`, `nslookup`, `dhcpclient`) operable from both kernel-level diagnostic shells and user-space service supervisors.
4. A dedicated background network service daemon (`netd`) registered with the Zefite Service Supervisor (`service_descriptor_t`) to automate background maintenance tasks (DHCP renewal, ARP cache aging, DNS TTL eviction).

## Decision Drivers
1. **Security & Principle of Least Privilege**: System processes and network daemons must run under restricted credentials (`UID_DAEMON = 1`), regular applications under unprivileged accounts (`UID_USER = 1000`), and only administrative tasks under root (`UID_ROOT = 0`).
2. **Freestanding Safety & Bounded Memory**: All identity registries, credential tables, and CLI parsing buffers must use static bounded structures without dynamic heap allocation in execution paths.
3. **Cryptographic Robustness**: Passwords must be salted with 128-bit random salts and hashed using SHA-256 before storage or authentication; plain-text passwords must never be stored.
4. **POSIX-Familiar Diagnostic Tooling**: System administrators and developers require familiar commands (`ifconfig`, `ping`, `netstat`, `nslookup`, `dhcpclient`) with predictable formatting and deterministic exit status.
5. **No Emojis Policy**: All diagnostic outputs, log messages, documentation, and error codes must be plain text with zero emojis.

## Architectural Design

### 1. Identity & Account Subsystem
The identity subsystem (`kernel/include/zefite/identity.h`, `kernel/core/identity.c`) maintains a bounded table of user accounts (`IDENTITY_MAX_USERS = 16`) and groups (`IDENTITY_MAX_GROUPS = 16`):
- `UID_ROOT = 0`: Superuser with all rights (`IDENTITY_RIGHT_ADMIN`, `IDENTITY_RIGHT_NET_ADMIN`, `IDENTITY_RIGHT_FILE_READ`, `IDENTITY_RIGHT_FILE_WRITE`, `IDENTITY_RIGHT_EXEC`).
- `UID_DAEMON = 1`: System daemon account holding network administration rights (`IDENTITY_RIGHT_NET_ADMIN`).
- `UID_USER = 1000`: Default standard user account holding standard execution and unprivileged read/write rights.

#### Password Hashing:
$$\text{hash} = \text{SHA-256}(\text{salt} \mathbin{\Vert} \text{password})$$
Verification compares the stored 32-byte digest in constant time using `kmemcmp`.

### 2. Process Credential Association
Every `process_t` structure maintains:
- `uid_t uid`: Numerical user ID.
- `gid_t gid`: Numerical primary group ID.
Child processes inherit their parent's credentials on creation. Credential modification (`process_set_credentials`) is permitted only if the calling process possesses `UID_ROOT` (`uid == 0`).

### 3. Network CLI Utilities
The CLI engine (`kernel/include/zefite/net/netcli.h`, `kernel/net/netcli.c`) provides structured execution routines:
1. `ifconfig`:
   - Argument-less query: enumerates all registered `net_device_t` instances, displaying hardware MAC, IP, Netmask, Gateway, MTU, flags (`UP`, `RUNNING`), and packet counters.
   - Interface mutation (`ifconfig <ifname> <ip> netmask <mask>`, `ifconfig <ifname> up|down`): enforces `IDENTITY_RIGHT_NET_ADMIN` on the caller.
2. `ping`:
   - Dispatches ICMPv4 Echo Requests (`ICMP_TYPE_ECHO_REQUEST`) with monotonic sequence numbers and timestamps.
   - Validates Echo Replies, computes round-trip time (RTT in microseconds/milliseconds), and aggregates summary statistics (transmitted, received, packet loss, min/avg/max RTT).
3. `netstat`:
   - Inspects TCP connection table (Local IP:Port, Foreign IP:Port, TCP State).
   - Inspects UDP socket table (Local IP:Port).
   - Dumps active routing table and interface error/drop statistics.
4. `nslookup`:
   - Queries DNS resolver stub (`dns_resolve_a`) for hostname-to-IPv4 resolution.
   - Reports DNS server address, resolved IP, TTL, and cache hit/miss status.
5. `dhcpclient`:
   - CLI actions: `status`, `discover`, `renew`, `release`.
   - Mutation actions enforce `IDENTITY_RIGHT_NET_ADMIN` on the caller.
6. `netcli_dispatch`:
   - Tokenizes a command line string, identifies the utility, checks caller permissions, and formats results into an output buffer.

### 4. Network Daemon (`netd`)
- Registers with the Service Supervisor (`service_register`) as service `"netd"` under `UID_DAEMON`.
- Periodically executes background maintenance (`netd_periodic_maintenance`):
  - Evaluates active DHCP lease lifetimes and triggers background renewal at $T_1 = 0.5 \times \text{lease\_time}$.
  - Ages out stale entries in the ARP cache table.
  - Purges expired records from the DNS resolver cache.

## Consequences
- **Positive**:
  - Secure credential segregation prevents unauthorized network reconfiguration.
  - Administrators and automated test harnesses can configure and diagnose network state via standard CLI commands.
  - Complete host testability: all CLI tools and identity verifications run deterministically in automated unit tests.
- **Negative / Constraints**:
  - Adds ~15-25 KiB to the kernel image, well within the 32 MiB budget.
  - User and group tables are statically bounded to 16 accounts (extensible in future phases if multi-user expansion requires).

## Invariant Compliance
- Freestanding C99 compliant.
- Zero heap allocations in critical CLI execution paths.
- Thread-safe spinlock protection on credential and account tables.
- Zero emojis across all source files, documentation, and error strings.
