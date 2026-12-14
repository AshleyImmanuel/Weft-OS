#include <stdbool.h>
#include <stddef.h>
#include "zefite/ipc.h"
#include "zefite/mm/heap.h"
#include "zefite/kstring.h"
#include "zefite/timer.h"
#include "zefite/sched.h"
#include "zefite/arch/x86_64/cpu.h"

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
    uint32_t ref_count;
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
    ep_a->ref_count = 1;

    ep_b->channel = chan;
    ep_b->is_endpoint_a = false;
    ep_b->ref_count = 1;

    *out_ep_a = ep_a;
    *out_ep_b = ep_b;
    return 0;
}

int channel_endpoint_ref(channel_endpoint_t *ep) {
    if (ep == NULL || ep->channel == NULL) {
        return -EINVAL;
    }

    channel_t *chan = ep->channel;
    uint64_t flags = spinlock_irqsave(&chan->lock);
    if (ep->ref_count == 0) {
        spinlock_irqrestore(&chan->lock, flags);
        return -EBADF;
    }
    ep->ref_count++;
    spinlock_irqrestore(&chan->lock, flags);
    return 0;
}

uint32_t channel_endpoint_get_ref_count(channel_endpoint_t *ep) {
    if (ep == NULL || ep->channel == NULL) {
        return 0;
    }

    channel_t *chan = ep->channel;
    uint64_t flags = spinlock_irqsave(&chan->lock);
    uint32_t count = ep->ref_count;
    spinlock_irqrestore(&chan->lock, flags);
    return count;
}

static size_t drain_queue_caps_locked(channel_queue_t *q, capability_t *out_caps, size_t max_caps) {
    size_t n = 0;
    while (q->count > 0) {
        channel_msg_entry_t *entry = &q->entries[q->head];
        for (uint32_t i = 0; i < entry->msg.handle_count && i < IPC_MAX_ATTACHED_HANDLES; i++) {
            if (entry->attached_caps[i].type != CAP_TYPE_NONE && n < max_caps) {
                out_caps[n++] = entry->attached_caps[i];
            }
            entry->attached_caps[i].type = CAP_TYPE_NONE;
            entry->attached_caps[i].rights = CAP_RIGHT_NONE;
            entry->attached_caps[i].object = NULL;
        }
        q->head = (q->head + 1) % IPC_CHANNEL_QUEUE_CAPACITY;
        q->count--;
    }
    q->head = 0;
    q->tail = 0;
    return n;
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

    if (ep->ref_count > 1) {
        ep->ref_count--;
        spinlock_irqrestore(&chan->lock, flags);
        return 0;
    }
    ep->ref_count = 0;

    capability_t dropped_caps[IPC_CHANNEL_QUEUE_CAPACITY * IPC_MAX_ATTACHED_HANDLES];
    size_t dropped_count = 0;

    if (ep->is_endpoint_a) {
        chan->ep_a_open = false;
        dropped_count = drain_queue_caps_locked(&chan->queue_to_a, dropped_caps,
                                                IPC_CHANNEL_QUEUE_CAPACITY * IPC_MAX_ATTACHED_HANDLES);
    } else {
        chan->ep_b_open = false;
        dropped_count = drain_queue_caps_locked(&chan->queue_to_b, dropped_caps,
                                                IPC_CHANNEL_QUEUE_CAPACITY * IPC_MAX_ATTACHED_HANDLES);
    }

    chan->ref_count--;
    bool should_free_chan = (chan->ref_count == 0);

    spinlock_irqrestore(&chan->lock, flags);

    if (should_free_chan) {
        kfree(chan);
    }

    kfree(ep);

    for (size_t i = 0; i < dropped_count; i++) {
        capability_release(&dropped_caps[i]);
    }

    return 0;
}

int channel_send(channel_endpoint_t *ep, const zefite_msg_t *msg, uint32_t flags, process_t *sender_proc) {
    if (ep == NULL || msg == NULL) {
        return -EINVAL;
    }
    if ((flags & ~IPC_FLAG_VALID_MASK) != 0) {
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

    /* Validate and retain attached capabilities before queueing */
    capability_t resolved_caps[IPC_MAX_ATTACHED_HANDLES];
    kmemset(resolved_caps, 0, sizeof(resolved_caps));
    uint32_t retained_count = 0;

    if (msg->handle_count > 0 && sender_proc != NULL) {
        for (uint32_t i = 0; i < msg->handle_count; i++) {
            handle_t h = msg->handles[i];
            int rc = handle_lookup_retain(&sender_proc->handles, h, CAP_RIGHT_TRANSFER, &resolved_caps[i]);
            if (rc != 0) {
                for (uint32_t j = 0; j < retained_count; j++) {
                    capability_release(&resolved_caps[j]);
                }
                return rc; /* Fails closed with -EBADF or -EPERM */
            }
            retained_count++;
        }
    }

    uint64_t sflags = spinlock_irqsave(&chan->lock);

    /* Check peer connection state */
    bool peer_open = ep->is_endpoint_a ? chan->ep_b_open : chan->ep_a_open;
    if (!peer_open) {
        spinlock_irqrestore(&chan->lock, sflags);
        for (uint32_t j = 0; j < retained_count; j++) {
            capability_release(&resolved_caps[j]);
        }
        return -EPIPE;
    }

    channel_queue_t *dest_q = ep->is_endpoint_a ? &chan->queue_to_b : &chan->queue_to_a;

    if (dest_q->count >= IPC_CHANNEL_QUEUE_CAPACITY) {
        spinlock_irqrestore(&chan->lock, sflags);
        for (uint32_t j = 0; j < retained_count; j++) {
            capability_release(&resolved_caps[j]);
        }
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

    uint64_t deadline = timer_compute_sleep_deadline(timer_get_uptime_ms(), timeout_ms);

    while (1) {
        uint64_t sflags = spinlock_irqsave(&chan->lock);

        if (my_q->count > 0) {
            uint32_t needed_handles = my_q->entries[my_q->head].msg.handle_count;
            if (needed_handles > IPC_MAX_ATTACHED_HANDLES) {
                spinlock_irqrestore(&chan->lock, sflags);
                return -EINVAL;
            }

            if (needed_handles == 0) {
                channel_msg_entry_t popped = my_q->entries[my_q->head];
                kmemset(&my_q->entries[my_q->head], 0, sizeof(channel_msg_entry_t));
                my_q->head = (my_q->head + 1) % IPC_CHANNEL_QUEUE_CAPACITY;
                my_q->count--;
                spinlock_irqrestore(&chan->lock, sflags);

                kmemcpy(msg_out, &popped.msg, sizeof(zefite_msg_t));
                return 0;
            }

            if (receiver_proc == NULL) {
                spinlock_irqrestore(&chan->lock, sflags);
                return -EINVAL;
            }

            spinlock_irqrestore(&chan->lock, sflags);

            handle_t reserved_slots[IPC_MAX_ATTACHED_HANDLES];
            int res_rc = handle_reserve(&receiver_proc->handles, needed_handles, reserved_slots);
            if (res_rc != 0) {
                return res_rc;
            }

            sflags = spinlock_irqsave(&chan->lock);
            if (my_q->count == 0) {
                spinlock_irqrestore(&chan->lock, sflags);
                handle_unreserve(&receiver_proc->handles, reserved_slots, needed_handles);
                continue;
            }

            uint32_t actual_handles = my_q->entries[my_q->head].msg.handle_count;
            if (actual_handles > IPC_MAX_ATTACHED_HANDLES || actual_handles > needed_handles) {
                spinlock_irqrestore(&chan->lock, sflags);
                handle_unreserve(&receiver_proc->handles, reserved_slots, needed_handles);
                if (actual_handles > IPC_MAX_ATTACHED_HANDLES) {
                    return -EINVAL;
                }
                continue;
            }

            channel_msg_entry_t popped = my_q->entries[my_q->head];
            kmemset(&my_q->entries[my_q->head], 0, sizeof(channel_msg_entry_t));
            my_q->head = (my_q->head + 1) % IPC_CHANNEL_QUEUE_CAPACITY;
            my_q->count--;
            spinlock_irqrestore(&chan->lock, sflags);

            kmemcpy(msg_out, &popped.msg, sizeof(zefite_msg_t));
            if (actual_handles > 0) {
                int com_rc = handle_commit_reserved(&receiver_proc->handles, reserved_slots,
                                                    popped.attached_caps, actual_handles);
                if (com_rc != 0) {
                    for (uint32_t i = 0; i < actual_handles; i++) {
                        capability_release(&popped.attached_caps[i]);
                        msg_out->handles[i] = INVALID_HANDLE;
                    }
                    handle_unreserve(&receiver_proc->handles, reserved_slots, needed_handles);
                    return com_rc;
                }
                for (uint32_t i = 0; i < actual_handles; i++) {
                    msg_out->handles[i] = reserved_slots[i];
                }
            }
            if (needed_handles > actual_handles) {
                handle_unreserve(&receiver_proc->handles,
                                 &reserved_slots[actual_handles],
                                 needed_handles - actual_handles);
            }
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

        if (sched_get_ready_count() > 0) {
            sched_yield();
        } else if (cpu_interrupts_enabled()) {
            hlt();
        } else {
            pause();
        }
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
