#ifndef ZEFITE_SYSCALL_CAPABILITY_H
#define ZEFITE_SYSCALL_CAPABILITY_H

#include "zefite/types.h"
#include "zefite/sync.h"
#include "zefite/errno.h"

/*
 * Capability Rights Bitmask
 *
 * Rights define the operations permitted on an object through a handle.
 * Rights attenuation guarantees that a handle's privileges can only be
 * maintained or reduced when cloned or passed to child processes.
 */
#define CAP_RIGHT_NONE       0x00000000U
#define CAP_RIGHT_READ       0x00000001U
#define CAP_RIGHT_WRITE      0x00000002U
#define CAP_RIGHT_EXEC       0x00000004U
#define CAP_RIGHT_MAP        0x00000008U
#define CAP_RIGHT_TRANSFER   0x00000010U
#define CAP_RIGHT_REVOKE     0x00000020U
#define CAP_RIGHT_INSPECT    0x00000040U
#define CAP_RIGHT_ALL        0x0000007FU

/* Kernel Object Types referenced by capabilities */
typedef enum {
    CAP_TYPE_NONE = 0,
    CAP_TYPE_CONSOLE,    /* Serial/terminal console stream */
    CAP_TYPE_PROCESS,    /* Process execution and lifecycle control */
    CAP_TYPE_THREAD,     /* Thread execution control */
    CAP_TYPE_MEMORY,     /* Shared or anonymous memory object */
    CAP_TYPE_CHANNEL,    /* IPC message channel endpoint */
    CAP_TYPE_FILE,       /* Open VFS file description */
    CAP_TYPE_SOCKET      /* Network socket descriptor */
} cap_type_t;

/*
 * Capability Token
 *
 * Encapsulates an unforgeable authorization token stored exclusively in privileged
 * kernel space. User space only receives opaque handle integers indexing into the
 * calling process's handle table.
 */
typedef struct capability {
    cap_type_t type;
    uint32_t rights;
    void *object;
} capability_t;

/* Maximum handles allowed per process table */
#define CAP_MAX_HANDLES 256

/* Standard Handle Descriptors */
#define CAP_STDIN_HANDLE   0
#define CAP_STDOUT_HANDLE  1
#define CAP_STDERR_HANDLE  2

/*
 * Process-Local Handle Table
 *
 * Thread-safe table storing the capabilities held by a single process.
 */
typedef struct handle_table {
    spinlock_t lock;
    capability_t entries[CAP_MAX_HANDLES];
    bool reserved[CAP_MAX_HANDLES];
    size_t count;
} handle_table_t;

/* Handle Table Lifecycle */
void handle_table_init(handle_table_t *table);
void handle_table_init_standard(handle_table_t *table);
void handle_table_destroy(handle_table_t *table);
int handle_table_clone(handle_table_t *dst, const handle_table_t *src);

/* Capability and Handle Operations */
int capability_retain(const capability_t *cap);
void capability_release(const capability_t *cap);
handle_t handle_allocate(handle_table_t *table, capability_t cap);
handle_t handle_allocate_exact(handle_table_t *table, handle_t exact_h, capability_t cap);
int handle_reserve(handle_table_t *table, size_t count, handle_t *out_slots);
int handle_commit_reserved(handle_table_t *table, const handle_t *slots,
                           const capability_t *caps, size_t count);
void handle_unreserve(handle_table_t *table, const handle_t *slots, size_t count);
int handle_lookup(handle_table_t *table, handle_t h, uint32_t required_rights, capability_t *out_cap);
int handle_lookup_retain(handle_table_t *table, handle_t h, uint32_t required_rights, capability_t *out_cap);
int handle_close(handle_table_t *table, handle_t h);
int handle_revoke(handle_table_t *table, handle_t h, uint32_t rights_to_strip);
size_t handle_count(handle_table_t *table);

#endif /* ZEFITE_SYSCALL_CAPABILITY_H */
