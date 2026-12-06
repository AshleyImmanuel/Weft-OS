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
#include "zefite/lib/sha512.h"
#include "zefite/lib/ed25519.h"
#include "zefite/apps/app_contract.h"
#include "zefite/apps/cap_manifest.h"
#include "zefite/apps/pkg_signature.h"
#include "zefite/apps/pkg_repo.h"
#include "zefite/apps/pkg_resolver.h"
#include "zefite/apps/pkg_preview.h"
#include "zefite/apps/pkg_txn.h"
#include "zefite/apps/pkg_update.h"
#include "zefite/apps/app_sandbox.h"
#include "zefite/apps/cap_ui.h"
#include "zefite/apps/ai_broker.h"
#include "zefite/apps/pkg_accounting.h"

/* General Purpose Mode & UI Subsystem */
#include "zefite/gp/gp_mode.h"
#include "zefite/gp/gp_account_ui.h"
#include "zefite/gp/gp_net_ui.h"
#include "zefite/gp/gp_display_ui.h"
#include "zefite/gp/gp_audio.h"
#include "zefite/gp/gp_updater_ui.h"
#include "zefite/gp/gp_files_ui.h"
#include "zefite/gp/gp_launcher_ui.h"
#include "zefite/gp/gp_storage_ui.h"
#include "zefite/gp/gp_recovery_ui.h"

/* AI Platform Subsystem (Stage I) */
#include "zefite/ai/ai_policy.h"
#include "zefite/ai/ai_tool_registry.h"
#include "zefite/ai/ai_perm_engine.h"
#include "zefite/ai/ai_audit.h"
#include "zefite/ai/ai_provider.h"
#include "zefite/ai/ai_cloud_adapter.h"
#include "zefite/ai/ai_local_adapter.h"
#include "zefite/ai/ai_model_select.h"
#include "zefite/ai/ai_secret_store.h"
#include "zefite/ai/ai_gui_controls.h"
#include "zefite/ai/ai_usability.h"
#include "zefite/ai/ai_milestone.h"

#endif /* ZEFITE_KERNEL_H */
