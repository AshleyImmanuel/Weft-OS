#include "zefite/input.h"
#include "zefite/kstring.h"

void input_queue_init(input_queue_t* q) {
    if (!q) {
        return;
    }
    kmemset(q, 0, sizeof(*q));
    spinlock_init(&q->lock);
    q->head = 0;
    q->tail = 0;
    q->count = 0;
    q->dropped_count = 0;
    q->overflow_flag = false;
}

int input_queue_push(input_queue_t* q, const input_event_t* ev) {
    if (!q || !ev) {
        return -EINVAL;
    }

    spinlock_acquire(&q->lock);

    if (q->count >= INPUT_QUEUE_CAPACITY) {
        q->dropped_count++;
        q->overflow_flag = true;
        spinlock_release(&q->lock);
        return -ENOSPC;
    }

    q->events[q->tail] = *ev;
    q->tail = (q->tail + 1) % INPUT_QUEUE_CAPACITY;
    q->count++;

    spinlock_release(&q->lock);
    return EOK;
}

int input_queue_pop(input_queue_t* q, input_event_t* out_ev) {
    if (!q || !out_ev) {
        return -EINVAL;
    }

    spinlock_acquire(&q->lock);

    if (q->count == 0) {
        spinlock_release(&q->lock);
        return -ENOENT;
    }

    *out_ev = q->events[q->head];
    q->head = (q->head + 1) % INPUT_QUEUE_CAPACITY;
    q->count--;

    spinlock_release(&q->lock);
    return EOK;
}

int input_queue_peek(input_queue_t* q, input_event_t* out_ev) {
    if (!q || !out_ev) {
        return -EINVAL;
    }

    spinlock_acquire(&q->lock);

    if (q->count == 0) {
        spinlock_release(&q->lock);
        return -ENOENT;
    }

    *out_ev = q->events[q->head];

    spinlock_release(&q->lock);
    return EOK;
}

size_t input_queue_count(input_queue_t* q) {
    if (!q) {
        return 0;
    }
    spinlock_acquire(&q->lock);
    size_t cnt = q->count;
    spinlock_release(&q->lock);
    return cnt;
}

size_t input_queue_dropped(input_queue_t* q) {
    if (!q) {
        return 0;
    }
    spinlock_acquire(&q->lock);
    size_t dropped = q->dropped_count;
    spinlock_release(&q->lock);
    return dropped;
}

void input_queue_clear(input_queue_t* q) {
    if (!q) {
        return;
    }
    spinlock_acquire(&q->lock);
    q->head = 0;
    q->tail = 0;
    q->count = 0;
    q->dropped_count = 0;
    q->overflow_flag = false;
    spinlock_release(&q->lock);
}

bool input_queue_is_empty(input_queue_t* q) {
    if (!q) {
        return true;
    }
    spinlock_acquire(&q->lock);
    bool empty = (q->count == 0);
    spinlock_release(&q->lock);
    return empty;
}

bool input_queue_is_full(input_queue_t* q) {
    if (!q) {
        return false;
    }
    spinlock_acquire(&q->lock);
    bool full = (q->count >= INPUT_QUEUE_CAPACITY);
    spinlock_release(&q->lock);
    return full;
}
