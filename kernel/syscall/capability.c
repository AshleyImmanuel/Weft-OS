#include "zefite/capability.h"
#include "zefite/ipc.h"
#include "zefite/vfs.h"
#include "zefite/socket.h"
#include "zefite/kstring.h"
#include "zefite/errno.h"

void handle_table_init(handle_table_t *table) {
    if (table == NULL) {
        return;
    }
    spinlock_init(&table->lock);
    kmemset(table->entries, 0, sizeof(table->entries));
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
        if (src->entries[i].type != CAP_TYPE_NONE) {
            if ((src->entries[i].rights & CAP_RIGHT_TRANSFER) != 0) {
                dst->entries[i] = src->entries[i];
                dst->count++;
            }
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
        if (table->entries[i].type == CAP_TYPE_NONE) {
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

    if (table->entries[exact_h].type != CAP_TYPE_NONE) {
        spinlock_irqrestore(&table->lock, flags);
        return -EBUSY;
    }

    table->entries[exact_h] = cap;
    table->count++;
    spinlock_irqrestore(&table->lock, flags);

    return exact_h;
}

int handle_lookup(handle_table_t *table, handle_t h, uint32_t required_rights, capability_t *out_cap) {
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

    if (out_cap != NULL) {
        *out_cap = table->entries[h];
    }

    spinlock_irqrestore(&table->lock, flags);
    return 0;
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

    if (old_cap.type == CAP_TYPE_CHANNEL && old_cap.object != NULL) {
        channel_endpoint_close((channel_endpoint_t *)old_cap.object);
    } else if (old_cap.type == CAP_TYPE_FILE && old_cap.object != NULL) {
        vfs_close((vfs_file_t *)old_cap.object);
    } else if (old_cap.type == CAP_TYPE_SOCKET && old_cap.object != NULL) {
        socket_close((zefite_socket_t *)old_cap.object);
    }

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

    if (table->entries[h].rights == 0) {
        table->entries[h].type = CAP_TYPE_NONE;
        table->entries[h].object = NULL;
        if (table->count > 0) {
            table->count--;
        }
    }

    spinlock_irqrestore(&table->lock, flags);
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
