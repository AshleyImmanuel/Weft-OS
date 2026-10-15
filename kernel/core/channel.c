#include <stdbool.h>
#include <stddef.h>
#include "zefite/ipc.h"
#include "zefite/mm/heap.h"
#include "zefite/kstring.h"
#include "zefite/timer.h"
#include "zefite/sched.h"

/*
 * Channel Message Entry inside the Kernel Queue
 */
typedef struct channel_msg_entry {
    zefite_msg_t msg;
    capability_t attached_caps[IPC_MAX_ATTACHED_HANDLES];
} channel_msg_entry_t;

/*
 * Unidirectional Message Ring Buffer
 */
typedef struct channel_queue {
    channel_msg_entry_t entries[IPC_CHANNEL_QUEUE_CAPACITY];
    size_t head;
    size_t tail;
    size_t count;
} channel_queue_t;

/*
 * Shared Channel State between the two connected endpoints
 */
struct channel {
    spinlock_t lock;
    uint32_t ref_count;
    bool ep_a_open;
    bool ep_b_open;
    channel_queue_t queue_to_a; /* Messages sent from B to A */
    channel_queue_t queue_to_b; /* Messages sent from A to B */
};

/*
 * Endpoint Handle Descriptor
 */
struct channel_endpoint {
    channel_t *channel;
    bool is_endpoint_a;
};

static void queue_init(channel_queue_t *q) {
    kmemset(q, 0, sizeof(channel_queue_t));
    q->head = 0;
    q->tail = 0;
    q->count = 0;
}

int channel_create_pair(channel_endpoint_t **out_ep_a, channel_endpoint_t **out_ep_b) {
    if (out_ep_a == NULL || out_ep_b == NULL) {
        return -EINVAL;
    }

    channel_t *chan = kmalloc(sizeof(channel_t));
    if (chan == NULL) {
        return -ENOMEM;
    }
    kmemset(chan, 0, sizeof(channel_t));

    channel_endpoint_t *ep_a = kmalloc(sizeof(channel_endpoint_t));
    if (ep_a == NULL) {
        kfree(chan);
        return -ENOMEM;
    }

    channel_endpoint_t *ep_b = kmalloc(sizeof(channel_endpoint_t));
    if (ep_b == NULL) {
        kfree(ep_a);
        kfree(chan);
        return -ENOMEM;
    }

    spinlock_init(&chan->lock);
    chan->ref_count = 2;
    chan->ep_a_open = true;
    chan->ep_b_open = true;
    queue_init(&chan->queue_to_a);
    queue_init(&chan->queue_to_b);

    ep_a->channel = chan;
    ep_a->is_endpoint_a = true;

    ep_b->channel = chan;
    ep_b->is_endpoint_a = false;

    *out_ep_a = ep_a;
    *out_ep_b = ep_b;
    return 0;
}

int channel_endpoint_close(channel_endpoint_t *ep) {
    if (ep == NULL) {
        return -EINVAL;
    }

    channel_t *chan = ep->channel;
    if (chan == NULL) {
        kfree(ep);
        return 0;
    }

    uint64_t flags = spinlock_irqsave(&chan->lock);

    if (ep->is_endpoint_a) {
        chan->ep_a_open = false;
        /* Clear messages that were waiting for A */
        chan->queue_to_a.count = 0;
        chan->queue_to_a.head = 0;
        chan->queue_to_a.tail = 0;
    } else {
        chan->ep_b_open = false;
        /* Clear messages that were waiting for B */
        chan->queue_to_b.count = 0;
        chan->queue_to_b.head = 0;
        chan->queue_to_b.tail = 0;
    }

    chan->ref_count--;
    bool should_free_chan = (chan->ref_count == 0);

    spinlock_irqrestore(&chan->lock, flags);

    if (should_free_chan) {
        kfree(chan);
    }

    kfree(ep);
    return 0;
}

int channel_send(channel_endpoint_t *ep, const zefite_msg_t *msg, uint32_t flags, process_t *sender_proc) {
    (void)flags;
    if (ep == NULL || msg == NULL) {
        return -EINVAL;
    }
    if (msg->payload_size > IPC_MAX_PAYLOAD_SIZE) {
        return -EMSGSIZE;
    }
    if (msg->handle_count > IPC_MAX_ATTACHED_HANDLES) {
        return -EINVAL;
    }

    channel_t *chan = ep->channel;
    if (chan == NULL) {
        return -EBADF;
    }

    /* Validate and resolve attached capabilities before queueing */
    capability_t resolved_caps[IPC_MAX_ATTACHED_HANDLES];
    kmemset(resolved_caps, 0, sizeof(resolved_caps));

    if (msg->handle_count > 0 && sender_proc != NULL) {
        for (uint32_t i = 0; i < msg->handle_count; i++) {
            handle_t h = msg->handles[i];
            int rc = handle_lookup(&sender_proc->handles, h, CAP_RIGHT_TRANSFER, &resolved_caps[i]);
            if (rc != 0) {
                return rc; /* Fails closed with -EBADF or -EPERM */
            }
        }
    }

    uint64_t sflags = spinlock_irqsave(&chan->lock);

    /* Check peer connection state */
    bool peer_open = ep->is_endpoint_a ? chan->ep_b_open : chan->ep_a_open;
    if (!peer_open) {
        spinlock_irqrestore(&chan->lock, sflags);
        return -EPIPE;
    }

    channel_queue_t *dest_q = ep->is_endpoint_a ? &chan->queue_to_b : &chan->queue_to_a;

    if (dest_q->count >= IPC_CHANNEL_QUEUE_CAPACITY) {
        spinlock_irqrestore(&chan->lock, sflags);
        return -EAGAIN; /* Queue saturated */
    }

    channel_msg_entry_t *entry = &dest_q->entries[dest_q->tail];
    kmemcpy(&entry->msg, msg, sizeof(zefite_msg_t));
    entry->msg.sender_pid = (sender_proc != NULL) ? sender_proc->pid : 0;

    for (uint32_t i = 0; i < msg->handle_count; i++) {
        entry->attached_caps[i] = resolved_caps[i];
    }

    dest_q->tail = (dest_q->tail + 1) % IPC_CHANNEL_QUEUE_CAPACITY;
    dest_q->count++;

    spinlock_irqrestore(&chan->lock, sflags);
    return 0;
}

int channel_recv(channel_endpoint_t *ep, zefite_msg_t *msg_out, uint64_t timeout_ms, process_t *receiver_proc) {
    if (ep == NULL || msg_out == NULL) {
        return -EINVAL;
    }

    channel_t *chan = ep->channel;
    if (chan == NULL) {
        return -EBADF;
    }

    channel_queue_t *my_q = ep->is_endpoint_a ? &chan->queue_to_a : &chan->queue_to_b;

    uint64_t start_time = timer_get_uptime_ms();
    uint64_t deadline = start_time + timeout_ms;
    if (deadline < start_time) {
        deadline = UINT64_MAX;
    }

    while (1) {
        uint64_t sflags = spinlock_irqsave(&chan->lock);

        if (my_q->count > 0) {
            channel_msg_entry_t *entry = &my_q->entries[my_q->head];
            kmemcpy(msg_out, &entry->msg, sizeof(zefite_msg_t));

            /* Transfer attached capabilities into receiver process's handle table */
            if (entry->msg.handle_count > 0 && receiver_proc != NULL) {
                for (uint32_t i = 0; i < entry->msg.handle_count; i++) {
                    handle_t new_h = handle_allocate(&receiver_proc->handles, entry->attached_caps[i]);
                    msg_out->handles[i] = new_h;
                }
            }

            my_q->head = (my_q->head + 1) % IPC_CHANNEL_QUEUE_CAPACITY;
            my_q->count--;

            spinlock_irqrestore(&chan->lock, sflags);
            return 0;
        }

        bool peer_open = ep->is_endpoint_a ? chan->ep_b_open : chan->ep_a_open;
        if (!peer_open) {
            spinlock_irqrestore(&chan->lock, sflags);
            return -EPIPE; /* Peer disconnected and no remaining messages */
        }

        spinlock_irqrestore(&chan->lock, sflags);

        if (timeout_ms == 0) {
            return -EAGAIN;
        }

        if (timer_get_uptime_ms() >= deadline) {
            return -ETIMEDOUT;
        }

        sched_yield();
    }
}

bool channel_endpoint_is_connected(channel_endpoint_t *ep) {
    if (ep == NULL || ep->channel == NULL) {
        return false;
    }

    uint64_t flags = spinlock_irqsave(&ep->channel->lock);
    bool peer_open = ep->is_endpoint_a ? ep->channel->ep_b_open : ep->channel->ep_a_open;
    spinlock_irqrestore(&ep->channel->lock, flags);

    return peer_open;
}

size_t channel_endpoint_pending_count(channel_endpoint_t *ep) {
    if (ep == NULL || ep->channel == NULL) {
        return 0;
    }

    uint64_t flags = spinlock_irqsave(&ep->channel->lock);
    channel_queue_t *my_q = ep->is_endpoint_a ? &ep->channel->queue_to_a : &ep->channel->queue_to_b;
    size_t count = my_q->count;
    spinlock_irqrestore(&ep->channel->lock, flags);

    return count;
}
