# Weft OS — Modes & Capability Architecture Specification (Kernel: Zefite)

Version 1.0 | 15 October 2026

## 1. Architectural Model
Weft OS provides modular capabilities and dual operational modes (General Purpose and Cybersecurity) without requiring separate OS installations, dual kernels, or complex repartitioning.

```text
+-------------------------------------------------------------------+
|                     Optional Capability Packs                     |
|  +---------------------------+   +-----------------------------+  |
|  |    Cybersecurity Pack     |   |    AI Platform Services     |  |
|  | (Forensics, Labs, Tools)  |   | (Broker, Adapters, Engine)  |  |
|  +---------------------------+   +-----------------------------+  |
+-------------------------------------------------------------------+
|                     General Purpose Desktop Base                  |
|  (Compositor, Desktop Shell, Settings, Package Manager, Browser)  |
+-------------------------------------------------------------------+
|                     Core User-Space Services                      |
|  (Service Supervisor, VFS / Storage, Network Stack, Device Mgr)   |
+-------------------------------------------------------------------+
|                     Privileged Kernel Core                        |
|  (PMM, VMM, Threads, Scheduler, IPC Primitives, CPU Interrupts)   |
+-------------------------------------------------------------------+
```

---

## 2. Capability Metadata Contract
Every capability package must include a signed manifest adhering to the following schema:

| Field | Type | Description |
|---|---|---|
| `id` | String | Unique, reverse-domain capability identifier (e.g., `org.zefite.cybersecurity`). |
| `version` | SemVer | Version string conforming to Semantic Versioning. |
| `display_name` | String | Plain-language name displayed in Settings. |
| `description` | String | Human-readable explanation of capability features and purpose. |
| `download_bytes` | Integer | Exact or estimated download payload size in bytes. |
| `installed_bytes` | Integer | Estimated disk footprint when installed. |
| `dependencies` | Array | Required prerequisite capabilities or libraries. |
| `conflicts` | Array | Incompatible capabilities or packages. |
| `permissions` | Array | Explicit privilege requests (e.g., raw network capture, device access). |
| `services` | Array | Daemons or background processes managed by the service supervisor. |
| `architectures` | Array | Supported CPU targets (e.g., `["x86_64"]`). |
| `removal_plan` | Object | Rules for file deletion, shared dependency retention, and user data preservation. |
| `signature` | Object | Cryptographic publisher signature and SHA-256 package checksum. |
| `health_check` | Object | Verification command or probe ensuring healthy operation before finalizing install. |

---

## 3. Product Mode Lifecycles

### 3.1 General Purpose Mode (Default)
- Deployed during clean installation.
- Provides standard office, productivity, web, settings, and file management workflows.
- Standard footprint remains bounded within the <= 30 GB maximum install target.

### 3.2 Cybersecurity Mode (Optional Pack)
- Installed from **Settings -> Modes & Capabilities -> Cybersecurity**.
- Settings displays:
  - Download size and estimated disk footprint.
  - Included toolsets (defensive monitoring, penetration testing tools, forensics workspace).
  - Explicit list of requested permissions.
- **Transactional Installation**:
  1. Dependencies resolved against repository metadata.
  2. Cryptographic signature and checksums verified.
  3. Files unpacked into designated capability roots; configuration written transactionally.
  4. Health checks executed.
  5. State transitioned to `INSTALLED`.
- **Removal**:
  - Entire capability pack can be removed cleanly through Settings without breaking core OS services or leave orphaned background daemons.

### 3.3 AI Capability Platform
- Independent from both General Purpose and Cybersecurity modes.
- Can be added, disabled, or removed at any time.
- Operates under strict user consent:
  - Local model execution or configured cloud provider.
  - **No silent cloud fallback**: When configured in local-only mode, API failures are reported as offline rather than routing data to external cloud providers.
  - Action auditing: All actions requested by AI agents are recorded in a user-accessible audit log.
