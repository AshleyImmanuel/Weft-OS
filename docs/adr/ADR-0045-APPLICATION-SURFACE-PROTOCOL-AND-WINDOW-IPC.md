# ADR-0045: Application Surface Protocol, Window IPC Messages, and Client Library Abstraction

## Status
Accepted

## Context
In Phase G05 ([ADR-0044](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0044-WINDOW-SURFACES-AND-COMPOSITOR-ARCHITECTURE.md)), Zefite OS established the core multi-surface compositor, server-side decorations, Z-order stacking, and dirty damage-driven composition. However, the compositor engine currently operates within the kernel display subsystem.

In a modern microkernel architecture:
1. Graphical applications execute in user space processes (or isolated tasks) with restricted privileges.
2. Direct function calls to kernel compositor structures from user space violate process isolation boundaries and kernel privilege separation ([ADR-0004](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0004-KERNEL-USER-BOUNDARY-AND-PRIVILEGE-MODEL.md)).
3. Applications must communicate with the compositor service via capability-checked IPC channels ([ADR-0007](file:///c:/Users/USER/Downloads/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/Zefite_OS_Antigravity_Complete_Plan_Pack_v1.0/docs/adr/ADR-0007-INTER-PROCESS-COMMUNICATION-AND-CHANNELS.md)).
4. Client applications require an ergonomic, high-level client library abstraction so that application developers do not write raw message packing and parsing routines.

## Decision
We establish the **Application Surface Protocol (ASP)** and **Window Client Library (`winclient_t`)** utilizing Zefite IPC channels:

1. **Transport Mechanism**:
   - Communication between client applications and the compositor service occurs across bidirectional capability-checked channel pairs (`channel_endpoint_t`).
   - All protocol messages fit within the bounded IPC payload envelope (`IPC_MAX_PAYLOAD_SIZE = 1024` bytes) with zero dynamic allocation on the wire.

2. **Protocol Wire Format (`winproto.h`)**:
   - Structured message headers containing an opcode, sequence number, target window ID, and status code.
   - **Request Opcodes (Client to Server)**:
     - `WINPROTO_REQ_CREATE_WINDOW`: Window title, desired geometry, and decoration flags.
     - `WINPROTO_REQ_DESTROY_WINDOW`: Window destruction.
     - `WINPROTO_REQ_SET_TITLE`: Window title update.
     - `WINPROTO_REQ_MOVE_WINDOW`: Position relocation.
     - `WINPROTO_REQ_RESIZE_WINDOW`: Geometric resizing.
     - `WINPROTO_REQ_COMMIT_DAMAGE`: Submitting dirty rectangles to schedule screen redrawing.
     - `WINPROTO_REQ_SET_VISIBILITY`, `WINPROTO_REQ_MINIMIZE`, `WINPROTO_REQ_MAXIMIZE`, `WINPROTO_REQ_RESTORE`.
   - **Response Opcodes (Server to Client)**:
     - `WINPROTO_RESP_CREATE_WINDOW`: Returns allocated window ID, frame bounds, client interior bounds, and pixel format.
     - `WINPROTO_RESP_STATUS`: Generic status acknowledgment.
   - **Event Opcodes (Server to Client)**:
     - `WINPROTO_EVENT_UI`: Normalized keyboard, mouse, and focus transitions directed to the client window.
     - `WINPROTO_EVENT_CONFIGURE`: Notification of window movement, resize, or state change driven by the window manager or user drag.
     - `WINPROTO_EVENT_CLOSE_REQ`: Notification that the user clicked the titlebar close button, allowing graceful application shutdown.

3. **Server-Side Compositor Service (`compositor_service_t`)**:
   - Maintains a bounded registry of client connections (`COMPOSITOR_SERVICE_MAX_CLIENTS = 16`).
   - Tracks window ownership per client connection: clients may only mutate windows they created.
   - Implements automated resource cleanup: if a client process terminates, crashes, or disconnects its channel endpoint, the service automatically destroys all windows owned by that client and cleans up backing stores.

4. **Client Library Abstraction (`winclient_t`)**:
   - Encapsulates channel communication behind high-level C functions:
     - `winclient_init` / `winclient_destroy`
     - `winclient_create_window` / `winclient_destroy_window`
     - `winclient_commit_damage`
     - `winclient_poll_event` / `winclient_wait_event`
   - Translates raw channel messages into structured client events (`winclient_event_t`), decoupling applications from IPC byte packing.

## Consequences
- **Positive**: Complete process isolation between GUI applications and the display server; capability security enforcement; automatic orphan window cleanup on application crash; clean event routing and standard client library.
- **Negative**: Adds message serialization overhead compared to direct in-kernel function invocation.
- **Mitigation**: Compact binary structs and memory-copy-based message transport avoid parsing overhead and maintain sub-millisecond dispatch latencies.
