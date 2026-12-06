#ifndef ZEFITE_LIVE_ROOT_SNAPSHOT_H
#define ZEFITE_LIVE_ROOT_SNAPSHOT_H

#include "zefite/types.h"

/* Private to the linked firmware and kernel. LoaderData owns the backing
   storage for the lifetime of the live session. */
struct live_root_snapshot {
    void *data;
    size_t bytes;
};

extern struct live_root_snapshot live_root_snapshot;
int live_root_mount(char *version, size_t capacity);

#endif
