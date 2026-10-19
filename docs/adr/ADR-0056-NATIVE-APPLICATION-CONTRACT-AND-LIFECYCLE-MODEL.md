# ADR-0056: Native Application Contract, Packaging Metadata, IPC Interfaces, and Lifecycle Model

- **Status**: ACCEPTED
- **Date**: 2026-10-19
- **Deciders**: Core Architecture Team, Antigravity Agent
- **Consulted**: Operating System Architecture, Application Packaging WG, Security Subsystem
- **Informed**: All Engineering Agents, Contributor Community

---

## 1. Context and Problem Statement

Zefite OS has completed Stage G (Graphics and Desktop Subsystem), delivering a complete double-buffered compositor, desktop shell, window management protocol, notification daemon, clipboard, and desktop accessories.

As Zefite transitions into **Stage A (Native Application Contract, Capability Sandbox, and Package Manager)**, applications and installable capabilities require a formal, standardized, and enforceable **Native Application Contract**.

Prior to Phase A01:
1. Applications relied on provisional in-kernel launch stubs and basic manifest representations (`app_manifest_t`) defined primarily for desktop shell shortcuts and in-kernel demonstration accessories.
2. There was no formal semantic versioning schema or runtime compatibility negotiation standard between applications and OS runtime ABI versions.
3. The application lifecycle lacked deterministic state transition validation, formalized error codes, crash recovery policies, supervisor restart backoff, and heartbeat health monitoring.
4. IPC communication lacked a standardized, capability-verified application message envelope format for cross-application and client-to-system-service communication.

A unified Native Application Contract is required to establish unambiguous boundaries, ABI stability, reproducible packaging, and deterministic lifecycle control for all third-party and built-in native applications.

---

## 2. Decision Drivers

1. **Deterministic Lifecycle Governance**: Application instances must transition through a strictly validated state machine (`UNINSTALLED`, `INSTALLED`, `STARTING`, `RUNNING`, `SUSPENDED`, `STOPPING`, `STOPPED`, `CRASHED`). Illegal state transitions must be rejected with standardized error codes.
2. **Semantic Versioning & ABI Compatibility**: Applications must declare semantic versions (`MAJOR.MINOR.PATCH`) alongside minimum required OS runtime ABI levels. The system must verify compatibility prior to launch.
3. **Supervisor Restart Policies**: Background daemons and critical utilities require configurable restart semantics (`RESTART_NEVER`, `RESTART_ON_FAILURE`, `RESTART_ALWAYS`) with bounded retry limits and exponential backoff to prevent crash loops.
4. **Standardized IPC Message Envelope**: All native application IPC messages must use a unified, checksummed envelope (`app_ipc_envelope_t`) carrying sequence numbers, message types, sender/target application IDs, and capability rights tokens.
5. **Freestanding and Size-Constrained**: Must adhere to strict freestanding C conventions, zero dynamic allocation in validation paths, zero reliance on external host libraries, and strict zero-emoji policy.

---

## 3. Considered Options

### Option 1: Ad-hoc POSIX Process Model
- Rely solely on Unix-style fork/exec, SIGTERM/SIGKILL signals, and raw pipes/sockets without application-level metadata or structured state contracts.
- *Pros*: Familiar to traditional Unix developers.
- *Cons*: Fails to provide capability-based security, structured metadata, packaging integration, deterministic sandboxing, or ABI version negotiation.

### Option 2: Full Monolithic Container / Virtual Machine Runtime
- Encapsulate every application in a heavy virtual machine or container image with bundled runtimes.
- *Pros*: Extreme isolation.
- *Cons*: Violates the <= 5 GiB Stage A footprint target and the <= 30 GB overall General Purpose ceiling; excessive memory overhead on constrained PC targets.

### Option 3: Unified Native Application Contract and Lifecycle Subsystem (Selected)
- Define a lightweight, freestanding Native Application Contract (`app_contract_t`), Semantic Versioning engine (`app_contract_version_t`), Deterministic Lifecycle State Machine (`app_lifecycle_state_t`), Supervisor Restart Policy (`app_restart_policy_t`), and Checksummed IPC Envelope Protocol (`app_ipc_envelope_t`).
- *Pros*: Perfectly aligns with Zefite capability architecture, provides deterministic lifecycle governance, guarantees ABI version negotiation, enforces size and memory budgets, and supports both GUI and headless background services.

---

## 4. Architectural Specification

### 4.1 Semantic Versioning & Compatibility Schema

Every native application declares a Semantic Version:
```c
typedef struct app_contract_version {
    uint16_t major;
    uint16_t minor;
    uint16_t patch;
    char prerelease[16];
    uint32_t build_num;
} app_contract_version_t;
```

Compatibility rules:
- An application is runtime-compatible with host ABI version `H` if `app.min_runtime_version.major == H.major` and `app.min_runtime_version.minor <= H.minor`.
- Version comparison produces `-1` (less), `0` (equal), or `1` (greater), respecting major, minor, patch, and build numbers.

### 4.2 Application Classification and Metadata Contract

Applications are classified by runtime behavior:
- `APP_TYPE_GUI`: Graphical windowed client communicating with the Compositor.
- `APP_TYPE_CLI`: Console terminal utility communicating with stdin/stdout/stderr.
- `APP_TYPE_DAEMON`: Headless background daemon supervised by the Service Manager.
- `APP_TYPE_SERVICE`: System-level capability provider offering IPC endpoints to other clients.

Metadata fields include:
- `app_id`: Unique reverse-DNS identifier (e.g., `org.zefite.terminal`), max 64 chars.
- `name`: Human-readable display name, max 64 chars.
- `publisher_id`: Identity identifier of publisher/author, max 64 chars.
- `version`: Semantic application version.
- `min_runtime_version`: Minimum compatible Zefite OS runtime ABI version.
- `type`: Application classification enum.
- `binary_path`: Absolute path on the VFS executable image.
- `args` / `working_dir`: Default execution parameters.
- `required_capabilities`: Bitmask of capability rights (`CAP_RIGHT_*`).
- `restart_policy`: Supervisor restart directive.
- `max_restarts` / `backoff_ms`: Bounded recovery limits.

### 4.3 Lifecycle State Machine

The application lifecycle transitions through explicit states:
```text
  [UNINSTALLED] <-------------------+
        | (install)                 |
        v                           | (uninstall)
  [ INSTALLED ] --------------------+
        | (spawn/start)
        v
  [ STARTING  ]
        | (ready)
        v
  [  RUNNING  ] <=======> [ SUSPENDED ] (pause/resume)
        | (terminate)
        v
  [ STOPPING  ]
        |
        +---> [  STOPPED ] (normal exit 0)
        |
        +---> [  CRASHED ] (signal / fault / exit != 0)
                 |
                 +---> (restart policy triggers STARTING if under retry limit)
```

Illegal transitions (e.g. `INSTALLED` -> `RUNNING` without `STARTING`, or `STOPPED` -> `SUSPENDED`) are strictly rejected with `-EINVAL` or `-EBADF`.

### 4.4 IPC Protocol and Envelope Contract

Applications communicate across IPC channels using structured envelopes:
```c
#define APP_IPC_MAGIC 0x5A415050 /* 'ZAPP' */

typedef struct app_ipc_envelope {
    uint32_t magic;
    uint16_t protocol_version;
    uint16_t msg_id;
    uint32_t flags;             /* REQUEST, RESPONSE, ASYNC, ERROR */
    char sender_id[64];
    char target_id[64];
    uint32_t sequence_num;
    int32_t status_code;
    uint32_t payload_size;
    uint8_t payload[APP_IPC_MAX_PAYLOAD];
    uint32_t checksum;          /* CRC32 / Fletcher checksum */
} app_ipc_envelope_t;
```

---

## 5. Consequences

### Positive
- Standardizes all application metadata, execution properties, and packaging schemas.
- Prevents version mismatch failures at runtime via deterministic pre-launch ABI validation.
- Provides robust, crash-loop-protected supervisor recovery for system services and background daemons.
- Guarantees predictable, auditable IPC across all native application subsystems.
- Satisfies all requirements of Phase A01 in the Master Development Plan.

### Negative / Trade-offs
- Requires applications to supply valid metadata structures prior to execution.
- Small fixed memory footprint (~1 KB per active application contract context).

---

## 6. Implementation and Verification Plan

1. **Header**: Implement `kernel/include/zefite/apps/app_contract.h`.
2. **Implementation**: Implement `kernel/apps/app_contract.c`.
3. **Build Target**: Add `ZEFITE_APPS_SOURCES` to `CMakeLists.txt` and `kernel/CMakeLists.txt`.
4. **Test Target**: Implement `tests/unit/apps/test_app_contract.c` and register in `tests/unit/apps/CMakeLists.txt`.
5. **Verification**: Execute full CTest suite (78 tests) ensuring 100% pass rate.
6. **Hygiene**: Maintain zero warnings under strict flags, verify binary sizes, and enforce zero emoji rule.
