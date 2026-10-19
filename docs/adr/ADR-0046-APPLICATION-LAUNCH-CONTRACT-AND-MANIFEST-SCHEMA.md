# ADR-0046: Application Launch Contract, Manifest Schema, and Process Lifecycle Integration

## Status
ACCEPTED

## Context
With the completion of Phase G05 (Window Surfaces & Compositor Engine) and Phase G06 (Application Surface Protocol, Window IPC Messages, and Client Runtime Library), Zefite OS has established a secure, multi-client, capability-checked windowing system. Client applications interact with the compositor across asynchronous IPC channels using structured protocol messages.

However, the operating system still requires a formal contract for how applications are defined, registered, discovered, launched, and managed throughout their operational lifecycle:
1. **Application Identity & Discovery**: Applications must be declaratively described with unique reverse-DNS identifiers (e.g. `org.zefite.terminal`), human-readable display names, version strings, application categories (e.g. system, utility, development, media), and icon asset identifiers.
2. **Window & Resource Constraints**: Applications require default window configurations (dimensions, minimum/maximum sizes, decorated vs. undecorated, resizable vs. fixed), preventing applications from spawning zero-sized, offscreen, or unreasonably large surfaces.
3. **Security & Privilege Validation**: Launching an application must validate its requested capability rights (`CAP_RIGHT_*`), user IDs, and sandboxing requirements before processes and IPC channels are provisioned.
4. **Lifecycle Coordination & Crash Isolation**: When an application process is launched, an IPC channel pair connecting the application's runtime client (`winclient_t`) to the compositor service (`compositor_service_t`) must be safely provisioned. If the process terminates gracefully or crashes unexpectedly, the launcher must detect the exit, notify the supervisor, and guarantee that all windows and surfaces owned by the application are immediately purged from the compositor without memory leaks or zombie surfaces.

## Decision

### 1. Application Manifest Schema (`app_manifest_t`)
Applications in Zefite OS are described by a static, bounded C99 manifest structure:

```c
#define APP_ID_MAX          64
#define APP_NAME_MAX        64
#define APP_VERSION_MAX     16
#define APP_PATH_MAX        128
#define APP_ICON_ID_MAX     32
#define APP_CATEGORY_MAX    32

typedef enum app_category {
    APP_CATEGORY_SYSTEM = 0,
    APP_CATEGORY_UTILITY,
    APP_CATEGORY_DEVELOPMENT,
    APP_CATEGORY_MEDIA,
    APP_CATEGORY_SETTINGS,
    APP_CATEGORY_CUSTOM
} app_category_t;

typedef enum app_window_flags {
    APP_WINDOW_FLAG_RESIZABLE    = (1 << 0),
    APP_WINDOW_FLAG_DECORATED    = (1 << 1),
    APP_WINDOW_FLAG_FULLSCREEN   = (1 << 2),
    APP_WINDOW_FLAG_ALWAYS_ON_TOP = (1 << 3),
    APP_WINDOW_FLAG_SINGLE_INSTANCE = (1 << 4)
} app_window_flags_t;

typedef struct app_manifest {
    char app_id[APP_ID_MAX];            /* e.g. "org.zefite.terminal" */
    char name[APP_NAME_MAX];            /* e.g. "Terminal" */
    char version[APP_VERSION_MAX];      /* e.g. "1.0.0" */
    char binary_path[APP_PATH_MAX];     /* Executable binary location on VFS */
    char icon_id[APP_ICON_ID_MAX];      /* Icon asset identifier */
    app_category_t category;

    /* Entrypoint for kernel-integrated / in-memory applications */
    void (*entry_fn)(void *arg);
    void *entry_arg;

    /* Window geometry & constraints */
    uint32_t default_width;
    uint32_t default_height;
    uint32_t min_width;
    uint32_t min_height;
    uint32_t max_width;
    uint32_t max_height;
    uint32_t window_flags;

    /* Capabilities requested */
    uint32_t required_capabilities;     /* Bitmask of CAP_RIGHT_* */
} app_manifest_t;
```

### 2. Manifest Validation Rules
Manifests undergo strict validation before registration or execution:
- `app_id` must follow lowercase alphanumeric reverse-DNS naming with at least one dot (e.g., `org.zefite.calculator`).
- `name` must be non-empty and bounded.
- `default_width` and `default_height` must be strictly positive and fit within `min_width <= default_width <= max_width` and `min_height <= default_height <= max_height`.
- Either `binary_path` must be non-empty or `entry_fn` must be non-NULL.
- `required_capabilities` must only contain valid capability bits.

### 3. Application Registry (`app_registry_t`)
The kernel maintains a static, thread-safe Application Registry (`APP_REGISTRY_MAX_APPS = 32`):
- `app_registry_register`: Registers an application manifest, verifying unique `app_id`.
- `app_registry_unregister`: Deregisters an application manifest.
- `app_registry_lookup_by_id`: Retrieves manifest by `app_id`.
- `app_registry_lookup_by_index`: Supports sequential enumeration for shells, app drawers, and launchers.

### 4. Application Lifecycle State Machine
Application instances (`app_instance_t`) transition through explicit lifecycle states:
```
 [UNINITIALIZED]
        |
        v app_launcher_spawn()
   [STARTING]
        |
        +---> IPC channel pair provisioned
        +---> Client registered with compositor_service_t
        +---> Process / Thread created
        v
    [RUNNING]
        |
        +-----------------------+-----------------------+
        |                       |                       |
        v app_terminate()       v Crash / Signal        v app_kill()
    [EXITED]                [CRASHED]               [KILLED]
        |                       |                       |
        +-----------------------+-----------------------+
        |
        v
  [COMPOSITOR RECLAMATION]
  (Channel closed, window destruction, surface memory freed)
```

### 5. IPC Handshake and Compositor Coordination
When `app_launcher_spawn` is called:
1. The launcher verifies manifest validity. If single-instance is requested and an active instance is running, the launcher focuses the existing instance's window and returns `-EEXIST`.
2. The launcher calls `channel_create_pair()` to create a bidirectional IPC channel pair (`compositor_endpoint`, `client_endpoint`).
3. `compositor_endpoint` is passed to `compositor_service_register_client()`, binding it to the display compositor with client ID assignment.
4. The application process or task is initialized with `client_endpoint` attached to its descriptor.
5. Upon process exit or crash detection (`app_launcher_on_process_exit`), the launcher marks the instance as `EXITED` or `CRASHED` with the return code, closes the client channel handle, and ensures `compositor_service_t` cleans up all surfaces owned by the client.

## Consequences
- Provides a clean, standardized contract between the graphical desktop shell, application binaries, and the display compositor.
- Prevents resource leaks or orphaned surfaces through synchronized IPC channel cleanup on process crash.
- Enforces defensive bounds and capability validation prior to process spawning.
- Fully compatible with both userland executable processes and kernel-integrated graphical tasks.
