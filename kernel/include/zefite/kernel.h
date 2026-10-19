#ifndef ZEFITE_KERNEL_H
#define ZEFITE_KERNEL_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/kstring.h"
#include "zefite/sync.h"
#include "zefite/panic.h"
#include "zefite/serial.h"
#include "zefite/bootinfo.h"
#include "zefite/timer.h"
#include "zefite/irq.h"

/* Memory Management */
#include "zefite/mm/pmm.h"
#include "zefite/mm/vmm.h"
#include "zefite/mm/aspace.h"
#include "zefite/mm/heap.h"
#include "zefite/mm/mmap.h"

/* Concurrency & Multitasking */
#include "zefite/thread.h"
#include "zefite/sched.h"
#include "zefite/process.h"
#include "zefite/service.h"

/* System Call & IPC Subsystem */
#include "zefite/syscall.h"
#include "zefite/ipc.h"
#include "zefite/capability.h"
#include "zefite/uaccess.h"

/* Devices & Storage Subsystem */
#include "zefite/device.h"
#include "zefite/devmgr.h"
#include "zefite/bcache.h"
#include "zefite/vfs.h"
#include "zefite/fs/ext2.h"
#include "zefite/drivers/vblk.h"
#include "zefite/drivers/ata.h"
#include "zefite/drivers/part.h"
#include "zefite/drivers/vinput.h"

/* Networking Subsystem */
#include "zefite/net/net.h"
#include "zefite/drivers/loopback.h"
#include "zefite/drivers/virtio_net.h"

/* Video & Display Subsystem */
#include "zefite/video/surface.h"
#include "zefite/video/framebuffer.h"
#include "zefite/video/damage.h"
#include "zefite/video/font.h"
#include "zefite/video/input_pipeline.h"
#include "zefite/video/compositor.h"
#include "zefite/video/winproto.h"
#include "zefite/video/compositor_service.h"
#include "zefite/video/winclient.h"
#include "zefite/video/app_manifest.h"
#include "zefite/video/app_launch.h"
#include "zefite/video/shell.h"
#include "zefite/video/accessories.h"
#include "zefite/video/settings.h"
#include "zefite/video/notification.h"
#include "zefite/video/lockscreen.h"
#include "zefite/video/clipboard.h"
#include "zefite/video/workspace.h"
#include "zefite/video/multimon.h"

/* Applications & Packaging Subsystem */
#include "zefite/apps/app_contract.h"

#endif /* ZEFITE_KERNEL_H */
