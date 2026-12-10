#include "zefite/mm/pmm.h"

/* Linked only into the QEMU failure fixture with --wrap=pmm_alloc_frames. */
uint64_t __wrap_pmm_alloc_frames(size_t count) {
    (void)count;
    return PMM_FRAME_INVALID;
}
