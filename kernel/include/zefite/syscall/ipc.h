#ifndef ZEFITE_SYSCALL_IPC_H
#define ZEFITE_SYSCALL_IPC_H

#include "zefite/types.h"
#include "zefite/sync.h"
#include "zefite/errno.h"
#include "zefite/process.h"

/*
 * IPC Message Limits and Sizing
 *
 * Messages are bounded to guarantee deterministic kernel memory consumption
 * and prevent denial-of-service via unbounded queuing.
 */
#define IPC_MAX_PAYLOAD_SIZE        1024
#define IPC_MAX_ATTACHED_HANDLES    4
#define IPC_CHANNEL_QUEUE_CAPACITY  16

/* IPC Flag Bitmasks */
#define IPC_FLAG_NONE               0x00000000U
#define IPC_FLAG_NONBLOCK           0x00000001U
#define IPC_FLAG_VALID_MASK         (IPC_FLAG_NONBLOCK)

/*
 * Standard Inter-Process Message Structure
 *
 * Transferred across capability-checked channel endpoints.
 */
typedef struct zefite_msg {
    uint32_t opcode;                  /* Service method or protocol opcode */
    uint32_t flags;                   /* IPC transmission flags */
    pid_t sender_pid;                 /* Populated and verified by kernel */
    uint32_t payload_size;            /* Length of active data payload */
    uint32_t handle_count;            /* Number of attached handles */
    handle_t handles[IPC_MAX_ATTACHED_HANDLES]; /* Capability handles transferred */
    uint8_t payload[IPC_MAX_PAYLOAD_SIZE];      /* Inline message data */
} zefite_msg_t;

/* Opaque structures for channel endpoints */
struct channel;
struct channel_endpoint;
typedef struct channel channel_t;
typedef struct channel_endpoint channel_endpoint_t;

/* IPC Channel Subsystem Interfaces */
int channel_create_pair(channel_endpoint_t **out_ep_a, channel_endpoint_t **out_ep_b);
int channel_endpoint_ref(channel_endpoint_t *ep);
uint32_t channel_endpoint_get_ref_count(channel_endpoint_t *ep);
int channel_endpoint_close(channel_endpoint_t *ep);

int channel_send(channel_endpoint_t *ep, const zefite_msg_t *msg, uint32_t flags, process_t *sender_proc);
int channel_recv(channel_endpoint_t *ep, zefite_msg_t *msg_out, uint64_t timeout_ms, process_t *receiver_proc);

bool channel_endpoint_is_connected(channel_endpoint_t *ep);
size_t channel_endpoint_pending_count(channel_endpoint_t *ep);

#endif /* ZEFITE_SYSCALL_IPC_H */
