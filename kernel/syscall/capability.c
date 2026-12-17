#include "zefite/capability.h"
#include "zefite/ipc.h"
#include "zefite/vfs.h"
#include "zefite/socket.h"
#include "zefite/kstring.h"
#include "zefite/errno.h"

int capability_retain(const capability_t *cap) {
    if (cap == NULL) {
        return -EINVAL;
    }
    if (cap->object == NULL) {
        return 0;
    }

    if (cap->type == CAP_TYPE_CHANNEL) {
        return channel_endpoint_ref((channel_endpoint_t *)cap->object);
    }
    if (cap->type == CAP_TYPE_FILE) {
        return vfs_file_ref((vfs_file_t *)cap->object);
    }
#if ZEFITE_COMPONENT_NET
    if (cap->type == CAP_TYPE_SOCKET) {
        return socket_ref((zefite_socket_t *)cap->object);
    }
#endif
    return 0;
}

void capability_release(const capability_t *cap) {
    if (cap == NULL || cap->object == NULL) {
        return;
    }

    if (cap->type == CAP_TYPE_CHANNEL) {
        channel_endpoint_close((channel_endpoint_t *)cap->object);
    } else if (cap->type == CAP_TYPE_FILE) {
        vfs_close((vfs_file_t *)cap->object);
#if ZEFITE_COMPONENT_NET
    } else if (cap->type == CAP_TYPE_SOCKET) {
        socket_close((zefite_socket_t *)cap->object);
#endif
    }
}

void handle_table_init(handle_table_t *table) {
    if (table == NULL) {
        return;
    }
    spinlock_init(&table->lock);
    kmemset(table->entries, 0, sizeof(table->entries));
    kmemset(table->reserved, 0, sizeof(table->reserved));
    table->count = 0;
}

void handle_table_init_standard(handle_table_t *table) {
    if (table == NULL) {
        return;
    }
    handle_table_init(table);

    table->entries[CAP_STDIN_HANDLE].type = CAP_TYPE_CONSOLE;
    table->entries[CAP_STDIN_HANDLE].rights = CAP_RIGHT_READ | CAP_RIGHT_TRANSFER;
    table->entries[CAP_STDIN_HANDLE].object = NULL;

    table->entries[CAP_STDOUT_HANDLE].type = CAP_TYPE_CONSOLE;
    table->entries[CAP_STDOUT_HANDLE].rights = CAP_RIGHT_WRITE | CAP_RIGHT_TRANSFER;
    table->entries[CAP_STDOUT_HANDLE].object = NULL;

    table->entries[CAP_STDERR_HANDLE].type = CAP_TYPE_CONSOLE;
    table->entries[CAP_STDERR_HANDLE].rights = CAP_RIGHT_WRITE | CAP_RIGHT_TRANSFER;
    table->entries[CAP_STDERR_HANDLE].object = NULL;

    table->count = 3;
}

void handle_table_destroy(handle_table_t *table) {
    if (table == NULL) {
        return;
    }
    for (size_t i = 0; i < CAP_MAX_HANDLES; i++) {
        handle_close(table, (handle_t)i);
    }
}

int handle_table_clone(handle_table_t *dst, const handle_table_t *src) {
    if (dst == NULL || src == NULL) {
        return -EINVAL;
    }

    handle_table_init(dst);

    handle_table_t *mutable_src = (handle_table_t *)(uintptr_t)src;
    uint64_t sflags = spinlock_irqsave(&mutable_src->lock);

    for (size_t i = 0; i < CAP_MAX_HANDLES; i++) {
        if (src->entries[i].type != CAP_TYPE_NONE &&
            (src->entries[i].rights & CAP_RIGHT_TRANSFER) != 0) {
            int rc = capability_retain(&src->entries[i]);
            if (rc != 0) {
                spinlock_irqrestore(&mutable_src->lock, sflags);
                handle_table_destroy(dst);
                return rc;
            }
            dst->entries[i] = src->entries[i];
            dst->count++;
        }
    }

    spinlock_irqrestore(&mutable_src->lock, sflags);
    return 0;
}

handle_t handle_allocate(handle_table_t *table, capability_t cap) {
    if (table == NULL) {
        return -EINVAL;
    }
    if (cap.type == CAP_TYPE_NONE) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&table->lock);

    for (size_t i = 0; i < CAP_MAX_HANDLES; i++) {
        if (table->entries[i].type == CAP_TYPE_NONE && !table->reserved[i]) {
            table->entries[i] = cap;
            table->count++;
            spinlock_irqrestore(&table->lock, flags);
            return (handle_t)i;
        }
    }

    spinlock_irqrestore(&table->lock, flags);
    return -ENFILE;
}

handle_t handle_allocate_exact(handle_table_t *table, handle_t exact_h, capability_t cap) {
    if (table == NULL) {
        return -EINVAL;
    }
    if (exact_h < 0 || exact_h >= CAP_MAX_HANDLES || cap.type == CAP_TYPE_NONE) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&table->lock);

    if (table->entries[exact_h].type != CAP_TYPE_NONE || table->reserved[exact_h]) {
        spinlock_irqrestore(&table->lock, flags);
        return -EBUSY;
    }

    table->entries[exact_h] = cap;
    table->count++;
    spinlock_irqrestore(&table->lock, flags);

    return exact_h;
}

int handle_reserve(handle_table_t *table, size_t count, handle_t *out_slots) {
    if (table == NULL || out_slots == NULL || count == 0 || count > CAP_MAX_HANDLES) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&table->lock);

    size_t found = 0;
    for (size_t i = 0; i < CAP_MAX_HANDLES && found < count; i++) {
        if (table->entries[i].type == CAP_TYPE_NONE && !table->reserved[i]) {
            out_slots[found++] = (handle_t)i;
        }
    }

    if (found < count) {
        spinlock_irqrestore(&table->lock, flags);
        return -ENFILE;
    }

    for (size_t i = 0; i < count; i++) {
        table->reserved[out_slots[i]] = true;
    }

    spinlock_irqrestore(&table->lock, flags);
    return 0;
}

int handle_commit_reserved(handle_table_t *table, const handle_t *slots,
                           const capability_t *caps, size_t count) {
    if (table == NULL || slots == NULL || caps == NULL || count == 0 || count > CAP_MAX_HANDLES) {
        return -EINVAL;
    }

    uint64_t flags = spinlock_irqsave(&table->lock);

    for (size_t i = 0; i < count; i++) {
        handle_t h = slots[i];
        if (h < 0 || h >= CAP_MAX_HANDLES || !table->reserved[h] ||
            table->entries[h].type != CAP_TYPE_NONE || caps[i].type == CAP_TYPE_NONE) {
            spinlock_irqrestore(&table->lock, flags);
            return -EINVAL;
        }
    }

    for (size_t i = 0; i < count; i++) {
        handle_t h = slots[i];
        table->reserved[h] = false;
        table->entries[h] = caps[i];
        table->count++;
    }

    spinlock_irqrestore(&table->lock, flags);
    return 0;
}

void handle_unreserve(handle_table_t *table, const handle_t *slots, size_t count) {
    if (table == NULL || slots == NULL || count == 0) {
        return;
    }

    uint64_t flags = spinlock_irqsave(&table->lock);
    for (size_t i = 0; i < count; i++) {
        handle_t h = slots[i];
        if (h >= 0 && h < CAP_MAX_HANDLES && table->reserved[h]) {
            table->reserved[h] = false;
        }
    }
    spinlock_irqrestore(&table->lock, flags);
}

static int handle_lookup_impl(handle_table_t *table, handle_t h, uint32_t required_rights,
                              capability_t *out_cap, bool retain) {
    if (table == NULL) {
        return -EINVAL;
    }
    if (h < 0 || h >= CAP_MAX_HANDLES) {
        return -EBADF;
    }

    uint64_t flags = spinlock_irqsave(&table->lock);

    if (table->entries[h].type == CAP_TYPE_NONE) {
        spinlock_irqrestore(&table->lock, flags);
        return -EBADF;
    }

    if ((table->entries[h].rights & required_rights) != required_rights) {
        spinlock_irqrestore(&table->lock, flags);
        return -EPERM;
    }

    capability_t found = table->entries[h];
    if (retain) {
        int rc = capability_retain(&found);
        if (rc != 0) {
            spinlock_irqrestore(&table->lock, flags);
            return rc;
        }
    }

    if (out_cap != NULL) {
        *out_cap = found;
    }

    spinlock_irqrestore(&table->lock, flags);
    return 0;
}

int handle_lookup(handle_table_t *table, handle_t h, uint32_t required_rights, capability_t *out_cap) {
    return handle_lookup_impl(table, h, required_rights, out_cap, false);
}

int handle_lookup_retain(handle_table_t *table, handle_t h, uint32_t required_rights, capability_t *out_cap) {
    if (out_cap == NULL) {
        return -EINVAL;
    }
    return handle_lookup_impl(table, h, required_rights, out_cap, true);
}

int handle_close(handle_table_t *table, handle_t h) {
    if (table == NULL) {
        return -EINVAL;
    }
    if (h < 0 || h >= CAP_MAX_HANDLES) {
        return -EBADF;
    }

    uint64_t flags = spinlock_irqsave(&table->lock);

    if (table->entries[h].type == CAP_TYPE_NONE) {
        spinlock_irqrestore(&table->lock, flags);
        return -EBADF;
    }

    capability_t old_cap = table->entries[h];

    table->entries[h].type = CAP_TYPE_NONE;
    table->entries[h].rights = CAP_RIGHT_NONE;
    table->entries[h].object = NULL;

    if (table->count > 0) {
        table->count--;
    }

    spinlock_irqrestore(&table->lock, flags);

    capability_release(&old_cap);

    return 0;
}

int handle_revoke(handle_table_t *table, handle_t h, uint32_t rights_to_strip) {
    if (table == NULL) {
        return -EINVAL;
    }
    if (h < 0 || h >= CAP_MAX_HANDLES) {
        return -EBADF;
    }

    uint64_t flags = spinlock_irqsave(&table->lock);

    if (table->entries[h].type == CAP_TYPE_NONE) {
        spinlock_irqrestore(&table->lock, flags);
        return -EBADF;
    }

    table->entries[h].rights &= ~rights_to_strip;

    capability_t old_cap = { .type = CAP_TYPE_NONE, .rights = CAP_RIGHT_NONE, .object = NULL };
    bool released = false;
    if (table->entries[h].rights == 0) {
        old_cap = table->entries[h];
        table->entries[h].type = CAP_TYPE_NONE;
        table->entries[h].object = NULL;
        if (table->count > 0) {
            table->count--;
        }
        released = true;
    }

    spinlock_irqrestore(&table->lock, flags);

    if (released) {
        capability_release(&old_cap);
    }

    return 0;
}

size_t handle_count(handle_table_t *table) {
    if (table == NULL) {
        return 0;
    }
    uint64_t flags = spinlock_irqsave(&table->lock);
    size_t count = table->count;
    spinlock_irqrestore(&table->lock, flags);
    return count;
}
