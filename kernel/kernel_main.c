#include <stdint.h>
#include "zefite/bootinfo.h"
#include "zefite/core/ssp.h"
#include "zefite/serial.h"
#include "zefite/kstring.h"
#include "zefite/arch/x86_64/gdt.h"
#include "zefite/arch/x86_64/tss.h"
#include "zefite/arch/x86_64/idt.h"
#include "zefite/arch/x86_64/boundary.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/arch/x86_64/pic.h"
#include "zefite/irq.h"
#include "zefite/mm/mmap.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/vmm.h"
#include "zefite/mm/aspace.h"
#include "zefite/mm/heap.h"
#include "zefite/mm/fault.h"
#include "zefite/uaccess.h"
#include "zefite/timer.h"
#include "zefite/sync.h"
#include "zefite/thread.h"
#include "zefite/process.h"
#include "zefite/identity.h"
#include "zefite/sched.h"
#include "zefite/vfs.h"
#include "zefite/device.h"
#include "zefite/devmgr.h"
#include "zefite/bcache.h"
#include "zefite/drivers/ata.h"
#include "zefite/drivers/part.h"
#include "zefite/drivers/vinput.h"
#include "zefite/drivers/ps2.h"
#include "zefite/drivers/pci.h"
#include "zefite/drivers/ahci.h"
#include "zefite/drivers/nvme.h"
#include "zefite/drivers/virtio_blk.h"
#if ZEFITE_COMPONENT_NET
#include "zefite/net/net.h"
#include "zefite/drivers/loopback.h"
#include "zefite/drivers/virtio_net.h"
#include "zefite/drivers/virtio_net_pci.h"
#include "zefite/drivers/e1000_pci.h"
#endif
#include "zefite/video/surface.h"
#include "zefite/video/framebuffer.h"
#include "zefite/video/app_manifest.h"
#if ZEFITE_COMPONENT_DESKTOP
#include "zefite/video/desktop_session.h"
#endif
#include "zefite/live/live_policy.h"
#include "zefite/live/root_snapshot.h"
#include "zefite/hw/hw_matrix.h"
#include "zefite/hw/hw_display_input.h"
#include "zefite/hw/hw_storage_guard.h"
#include "zefite/hw/hw_power.h"
#include "zefite/hw/disk_write_selftest.h"
#if ZEFITE_COMPONENT_NET
#include "zefite/net/net_wire_selftest.h"
#endif
#include "zefite/hw/hw_diag_log.h"
#include "zefite/hw/hw_probe.h"
#ifdef ZEFITE_RING3_SELFTEST
#include "zefite/arch/x86_64/ring3_selftest.h"
#endif
#ifdef ZEFITE_TIMER_DRIFT_SELFTEST
#include "zefite/core/timer_drift.h"
#endif

/* Modular Initialization Stages */

static void init_arch(void) {
    /* Initialize early hardware serial diagnostics */
    serial_init();

    kprintf("Zefite OS x86-64 Kernel Baseline\n");
    kprintf("Status: Running in 64-bit Long Mode\n");

    /* Initialize CPU segmentation, exception handling, and privilege boundary */
    gdt_init();
    idt_init();
    boundary_init();

    /* Initialize interrupt controller abstraction and PIC */
    irq_set_controller(&pic_controller);
    irq_init();
    kprintf("[IRQ] Interrupt subsystem and 8259 PIC initialized\n");

    /* Probe Local APIC capability. Detection only: no APIC timer or IPI
       implementation exists, so the system tick stays on the 8254 PIT
       regardless of the CPUID result (IR04). */
    if (apic_supported()) {
        kprintf("[CPU] Local APIC detected via CPUID (not used as system timer; 8254 PIT in use)\n");
    } else {
        kprintf("[CPU] Local APIC not detected (8254 PIT provides the system tick)\n");
    }

    /* Verify kernel spinlock primitives */
    spinlock_t boot_lock = SPINLOCK_INIT;
    spinlock_acquire(&boot_lock);
    if (spinlock_is_locked(&boot_lock)) {
        kprintf("[SYNC] Spinlock acquire and locking verified OK\n");
    }
    spinlock_release(&boot_lock);
    if (!spinlock_is_locked(&boot_lock)) {
        kprintf("[SYNC] Spinlock release verified OK\n");
    }
}

static int init_memory(struct zefite_boot_info *info, uintptr_t image_start, uintptr_t image_end) {
    if (info == 0) {
        kprintf("Boot Info: None provided (standalone direct boot)\n");
        return -1;
    }

    kprintf("Boot Info Address: %p\n", (void *)info);

    int valid = bootinfo_validate(info);
    if (valid != BOOTINFO_OK) {
        kprintf("Boot Info Invalid, code: %d\n", valid);
        return -1;
    }

    uint64_t usable = bootinfo_get_usable_memory(info);
    kprintf("Boot Info Validated. Raw usable bytes: 0x%llx\n", (unsigned long long)usable);

    int mmap_rc = mmap_parse(info, image_start, image_end);
    if (mmap_rc != MMAP_OK) {
        kprintf("[MMAP] Error parsing memory map: %d\n", mmap_rc);
        return -1;
    }

    kprintf("[MMAP] Kernel image [0x%llx, 0x%llx)\n",
            (unsigned long long)image_start, (unsigned long long)image_end);
    mmap_dump_summary();

    /* Initialize Physical Page Allocator */
    int pmm_rc = pmm_init_from_mmap();
    if (pmm_rc != 0) {
        kprintf("[PMM] Error initializing physical memory allocator: %d\n", pmm_rc);
        return -1;
    }

    uint64_t test_frame = pmm_alloc_frame();
    if (test_frame != PMM_FRAME_INVALID) {
        kprintf("[PMM] Verified frame allocation at: 0x%llx\n", (unsigned long long)test_frame);
        pmm_free_frame(test_frame);
        kprintf("[PMM] Verified frame release OK\n");
    }

    /* Initialize Virtual Memory Manager: build, verify and activate the
       kernel-owned root per ADR-0135 (live set + direct map + guard page). */
    struct vmm_handoff handoff = {
        .image_start = (uint64_t)image_start,
        .image_end = (uint64_t)image_end,
        .framebuffer_base = 0,
        .framebuffer_bytes = 0,
        .snapshot_base = 0,
        .snapshot_bytes = 0
    };
    if (info->fb.base_address != 0 && info->fb.pitch != 0 && info->fb.height != 0 &&
        info->fb.pitch <= UINT64_MAX / info->fb.height) {
        handoff.framebuffer_base = info->fb.base_address;
        handoff.framebuffer_bytes = (uint64_t)info->fb.pitch * info->fb.height;
    }
    if (live_root_snapshot.data != NULL && live_root_snapshot.bytes != 0) {
        handoff.snapshot_base = (uint64_t)(uintptr_t)live_root_snapshot.data;
        handoff.snapshot_bytes = live_root_snapshot.bytes;
    }

    int vmm_rc = vmm_init(&handoff);
    if (vmm_rc != VMM_OK) return vmm_rc;

    /* Dynamically size initial kernel heap based on discovered physical memory */
#define HEAP_MIN_FRAMES     16
#define HEAP_BASE_FRAMES    64
#define HEAP_MAX_FRAMES     4096
#define HEAP_DISCOVERY_DIV  8

    uint64_t free_frames = pmm_get_free_frames();
    size_t heap_frames = free_frames / HEAP_DISCOVERY_DIV;
    if (heap_frames < HEAP_BASE_FRAMES) {
        heap_frames = (free_frames > HEAP_MIN_FRAMES) ? (free_frames / 2) : HEAP_MIN_FRAMES;
    }
    if (heap_frames > HEAP_MAX_FRAMES) {
        heap_frames = HEAP_MAX_FRAMES;
    }

    uint64_t heap_phys = pmm_alloc_frames(heap_frames);
    if (heap_phys == PMM_FRAME_INVALID) {
        serial_puts("[HEAP] Initial frame allocation failed\n");
        return -1;
    }
    /* Heap access goes through the direct map alias: the arena may reach
       beyond the retired low identity window (ADR-0135). */
    if (kmalloc_init(vmm_phys_to_virt(heap_phys), heap_frames * PAGE_SIZE) != 0) {
        pmm_free_frames(heap_phys, heap_frames);
        serial_puts("[HEAP] Initial arena rejected\n");
        return -1;
    }
    kprintf("[HEAP] Initialized with %llu KiB arena (%llu frames)\n",
            (unsigned long long)((heap_frames * PAGE_SIZE) / 1024),
            (unsigned long long)heap_frames);

    /* Initialize Address Space Subsystem */
    int aspace_rc = aspace_init_subsystem();
    if (aspace_rc != ASPACE_OK) {
        kprintf("[ASPACE] Initialization failed: %d\n", aspace_rc);
        return aspace_rc;
    }
    serial_puts("[ASPACE] Kernel address-space descriptor initialized\n");

    if (page_fault_register_handler(uaccess_page_fault_handler) != 0) {
        serial_puts("[FAULT] Failed to register default uaccess page-fault handler\n");
        return -1;
    }
    serial_puts("[FAULT] Registered recoverable uaccess page-fault handler\n");

    return 0;
}

static int init_tasks(void) {
    /* Initialize Timer Subsystem (100 Hz = 10 ms per tick) */
    timer_init(TIMER_DEFAULT_FREQ_HZ);
    page_fault_set_clock_hook(timer_get_uptime_ms);

    /* Initialize Thread Subsystem */
    if (thread_init_subsystem() != 0) return -1;
    kprintf("[THREAD] Subsystem initialized; main thread active (TID 1)\n");

    /* Initialize Process Subsystem */
    if (process_init_subsystem() != 0) return -1;
    kprintf("[PROCESS] Subsystem initialized; Kernel PCB active (PID 0)\n");

    /* Initialize Identity and User Account Subsystem */
    if (identity_init() != 0) return -1;
    kprintf("[IDENTITY] User accounts and permission model initialized (root, netd, user)\n");

    /* Initialize Cooperative Scheduler */
    int sched_rc = sched_init();
    if (sched_rc == 0) {
        sched_set_rsp0_hook(tss_set_rsp0, tss_get_rsp0());
        kprintf("[SCHED] Cooperative round-robin scheduler and idle thread initialized\n");
    }

    return sched_rc;
}

static char g_boot_root_status[64] = "Memory-only baseline";
static vinput_device_t g_kbd0;
static vinput_device_t g_mouse0;
#if ZEFITE_COMPONENT_DESKTOP
static desktop_session_t g_desktop_session;
#endif

static void mount_legacy_root(void) {
    /* Enforce RO internal-disk policy before probing/mounting when live USB media is present */
    live_policy_state_t *live_pol = live_policy_global();
    device_t *live_usb_dev = device_acquire_by_name("usb0");
    if (live_usb_dev == NULL) {
        live_usb_dev = device_acquire_by_name("live0");
    }
    if (live_usb_dev != NULL) {
        live_policy_activate(live_pol, true);
        live_policy_register_device(live_pol, live_usb_dev, LIVE_MEDIA_BOOT_USB);
        kprintf("[LIVE] Live media detected (%s); internal fixed disks locked read-only by provenance\n",
                live_usb_dev->name);
        device_release(live_usb_dev);
    }

    /* Probe MBR partitions on primary storage */
    device_t* hda_dev = device_acquire_by_name("hda");
    if (hda_dev != NULL) {
        size_t parts_found = 0;
        mbr_probe_partitions(hda_dev, &parts_found);
        kprintf("[MBR] Partition scan on hda: %u partition(s) detected\n", (unsigned int)parts_found);
        device_release(hda_dev);
    }

    /* Mount Root Filesystem if storage is present */
    uint32_t root_mount_flags = VFS_MNT_RDONLY;
    live_policy_validate_mount_flags(live_pol, "hda1", &root_mount_flags);
    int mount_rc = vfs_mount("hda1", "/", "ext2", root_mount_flags);
    if (mount_rc == EOK) {
        kstrlcpy(g_boot_root_status, "Root / mounted (hda1 ext2, ro)", sizeof(g_boot_root_status));
        kprintf("[VFS] Mounted root filesystem / from hda1 (ext2, ro)\n");
    } else {
        /* Fallback attempt to mount unpartitioned hda */
        root_mount_flags = VFS_MNT_RDONLY;
        live_policy_validate_mount_flags(live_pol, "hda", &root_mount_flags);
        mount_rc = vfs_mount("hda", "/", "ext2", root_mount_flags);
        if (mount_rc == EOK) {
            kstrlcpy(g_boot_root_status, "Root / mounted (hda ext2, ro)", sizeof(g_boot_root_status));
            kprintf("[VFS] Mounted root filesystem / from hda (ext2, ro)\n");
        } else {
            kstrlcpy(g_boot_root_status, "Memory-only baseline", sizeof(g_boot_root_status));
            kprintf("[VFS] No boot filesystem mounted; running in memory-only baseline\n");
        }
    }
}

static void init_storage_and_devices(void) {
    /* Initialize Virtual Filesystem Subsystem */
    vfs_init();
    kprintf("[VFS] Virtual filesystem and ext2 driver initialized\n");

    /* Initialize Device Subsystem and Topology Manager */
    device_subsystem_init();
    kprintf("[DEVMGR] Device abstraction and topology manager initialized\n");

    /* Initialize Unified Block Cache */
    bcache_init();
    kprintf("[BCACHE] Unified block buffer cache initialized\n");

    /* Arm read-only internal-disk provenance policy BEFORE storage controller
       probing whenever live root media is active. */
#ifdef ZEFITE_DISK_SELFTEST
    disk_write_selftest_arm();
#endif
    if (live_root_snapshot.data || live_root_snapshot.bytes) {
        live_policy_activate(live_policy_global(), true);
        kprintf("[LIVE] Armed pre-discovery read-only internal-disk policy across storage buses\n");
    }

    /* Enumerate PCI configuration space */
    if (pci_init() == EOK) {
        size_t pci_cnt = pci_get_device_count();
        kprintf("[PCI] Enumerated %u PCI function(s)\n", (unsigned int)pci_cnt);
        for (size_t i = 0; i < pci_cnt && i < 8U; i++) {
            const pci_device_t *pd = pci_get_device(i);
            if (pd) {
                kprintf("[PCI]   %x:%x.%u vendor=0x%x device=0x%x class=%x.%x.%x irq=%u\n",
                        (unsigned int)pd->bus, (unsigned int)pd->dev, (unsigned int)pd->func,
                        (unsigned int)pd->vendor_id, (unsigned int)pd->device_id,
                        (unsigned int)pd->class_code, (unsigned int)pd->subclass,
                        (unsigned int)pd->prog_if, (unsigned int)pd->irq_line);
            }
        }
    }

    /* Probe and register hardware ATA storage controllers */
    ata_subsystem_init();
    kprintf("[ATA] IDE/ATA storage controllers probed\n");

    /* Probe and register AHCI SATA controllers discovered via PCI */
    int ahci_rc = ahci_init();
    if (ahci_rc == EOK) {
        kprintf("[AHCI] SATA controller initialized (%u drive(s))\n",
                (unsigned int)ahci_get_drive_count());
    } else {
        kprintf("[AHCI] No AHCI SATA controller present (%d)\n", ahci_rc);
    }

    /* Probe and register PCIe NVMe controllers discovered via PCI */
    int nvme_rc = nvme_init();
    if (nvme_rc == EOK) {
        kprintf("[NVME] Controller initialized (%u namespace(s))\n",
                (unsigned int)nvme_get_namespace_count());
    } else {
        kprintf("[NVME] No NVMe controller present (%d)\n", nvme_rc);
    }

    /* Probe and register Legacy/Transitional VirtIO-Blk PCI controllers */
    int vblk_rc = virtio_blk_init();
    if (vblk_rc == EOK) {
        kprintf("[VIRTIO-BLK] Initialized (%u drive(s))\n",
                (unsigned int)virtio_blk_get_drive_count());
    } else {
        kprintf("[VIRTIO-BLK] No VirtIO-Blk controller present (%d)\n", vblk_rc);
    }

    if (live_root_snapshot.data || live_root_snapshot.bytes) {
        char version[64];
        int err = live_root_mount(version, sizeof(version));
        if (err == EOK) {
            ksnprintf(g_boot_root_status, sizeof(g_boot_root_status), "Live root / (%s)", version);
            kprintf("[VFS] Mounted live root read-only\n");
            kprintf("[VFS] /etc/version: %s\n", version);
        } else {
            kprintf("[VFS] Live root mount failed (%d)\n", err);
        }
    } else {
        mount_legacy_root();
    }

    /* Initialize Virtual Input Subsystem and PS/2 i8042 hardware driver */
    vinput_device_create(&g_kbd0, "kbd0", VINPUT_TYPE_KEYBOARD, DEV_FLAG_NONE);
    vinput_device_create(&g_mouse0, "mouse0", VINPUT_TYPE_MOUSE, DEV_FLAG_NONE);
    kprintf("[INPUT] Virtual keyboard and mouse devices registered\n");

    int ps2_rc = ps2_init(&g_kbd0, &g_mouse0);
    if (ps2_rc == EOK) {
        kprintf("[PS2] i8042 keyboard (IRQ1) and mouse (IRQ12) initialized\n");
    } else {
        kprintf("[PS2] i8042 controller unavailable (%d); continuing with virtual input\n", ps2_rc);
    }
}

#if ZEFITE_COMPONENT_NET
static void init_network(void) {
    /* Register and initialize software loopback device lo0 */
    static net_device_t default_lo0;
    int rc = loopback_init(&default_lo0);
    if (rc == EOK) {
        kprintf("[NET] Loopback device (lo0) initialized\n");
    } else {
        kprintf("[NET] Error initializing loopback: %d\n", rc);
    }

    /* Probe VirtIO-Net PCI, then e1000 PCI, then the virtual net0 fallback */
    net_device_t *hw_net_dev = NULL;
    int vnp_rc = virtio_net_pci_init();
    if (vnp_rc == EOK) {
        virtio_net_pci_nic_t *nic0 = virtio_net_pci_get_nic(0U);
        hw_net_dev = nic0 ? &nic0->base : NULL;
        char mac_str[18];
        if (nic0 && net_mac_format(&nic0->base.mac, mac_str, sizeof(mac_str)) == EOK) {
            kprintf("[VIRTIO-NET] PCI NIC initialized (%u NIC(s), net0 mac=%s link=%s)\n",
                    (unsigned int)virtio_net_pci_get_nic_count(),
                    mac_str,
                    nic0->link_up ? "up" : "down");
        } else {
            kprintf("[VIRTIO-NET] PCI NIC initialized (%u NIC(s))\n",
                    (unsigned int)virtio_net_pci_get_nic_count());
        }
    } else {
        int e1k_rc = e1000_pci_init();
        if (e1k_rc == EOK) {
            e1000_pci_nic_t *e1k0 = e1000_pci_get_nic(0U);
            hw_net_dev = e1k0 ? &e1k0->base : NULL;
            char mac_str[18];
            if (e1k0 && net_mac_format(&e1k0->base.mac, mac_str, sizeof(mac_str)) == EOK) {
                kprintf("[E1000] PCI NIC initialized (%u NIC(s), net0 mac=%s link=%s)\n",
                        (unsigned int)e1000_pci_get_nic_count(),
                        mac_str,
                        e1k0->link_up ? "up" : "down");
            } else {
                kprintf("[E1000] PCI NIC initialized (%u NIC(s))\n",
                        (unsigned int)e1000_pci_get_nic_count());
            }
        } else {
            /* Fallback paravirtualized software VirtIO-Net device net0 */
            static virtio_net_device_t default_net0;
            rc = virtio_net_init(&default_net0, NULL);
            if (rc == EOK) {
                kprintf("[NET] No hardware PCI NIC present; initialized software-emulated fallback (net0, no external link)\n");
            } else {
                kprintf("[NET] Error initializing software-emulated net0 fallback: %d\n", rc);
            }
        }
    }

    /* Initialize Network Protocol Stack (Ethernet, ARP, IPv4, ICMP, UDP, TCP, DHCP, DNS, netd) */
    net_subsystem_init();
    kprintf("[NET] Network protocol stack and service daemon initialized\n");

#if !defined(ZEFITE_NET_SELFTEST)
    if (hw_net_dev && (hw_net_dev->net_flags & NET_FLAG_UP)) {
        int dhcp_rc = dhcp_auto_start(hw_net_dev);
        if (dhcp_rc == EOK) {
            kprintf("[NET] Automatic DHCP discovery started on %s\n", hw_net_dev->base.name);
        } else {
            kprintf("[NET] Automatic DHCP start failed (%d)\n", dhcp_rc);
        }
    }
#else
    (void)hw_net_dev;
#endif
}
#endif /* ZEFITE_COMPONENT_NET */

static void init_display(struct zefite_boot_info *info) {
    if (!info) {
        return;
    }
    static fb_device_t default_fb0;
    int rc = fb_device_init_from_bootinfo(&default_fb0, info);
    if (rc == EOK) {
        kprintf("[FB] Framebuffer device fb0 initialized (%ux%u, %u bpp)\n",
                (unsigned int)default_fb0.frontbuffer.width,
                (unsigned int)default_fb0.frontbuffer.height,
                (unsigned int)default_fb0.frontbuffer.bpp);

#if ZEFITE_COMPONENT_DESKTOP
        app_registry_init();
        int drc = desktop_session_init(&g_desktop_session, &default_fb0, g_boot_root_status);
        if (drc == EOK) {
            kprintf("[DESKTOP] Live desktop session rendered (%llu frame(s))\n",
                    (unsigned long long)g_desktop_session.frames_rendered);
        } else {
            kprintf("[DESKTOP] Session initialization skipped/failed: %d\n", drc);
        }
#endif /* ZEFITE_COMPONENT_DESKTOP */
    } else {
        kprintf("[FB] No framebuffer provided by bootloader or initialization failed: %d\n", rc);
    }
}

static void init_hardware_platform(void) {
    static hw_display_input_report_t di_report;
    static hw_storage_guard_t storage_guard;
    static hw_power_ctx_t power_ctx;

    hw_diag_log_t *diag = hw_diag_log_global();
    hw_diag_log_init(diag);

    hw_matrix_t *matrix = hw_matrix_global();
    hw_matrix_init(matrix);
    hw_matrix_load_defaults(matrix);

    hw_storage_guard_init(&storage_guard, diag);
    hw_power_init(&power_ctx, NULL, hw_power_default_backend(), diag);

    uint64_t now_ms = timer_get_uptime_ms();
    bool unclean_recovery = false;
    hw_power_boot_check(&power_ctx, now_ms, &unclean_recovery);

    if (nvme_get_namespace_count() > 0U) {
        (void)hw_matrix_update_state(matrix, "nvme-pcie", HW_SUPPORT_PARTIAL,
                                     EOK, "Polled NVMe queue driver probed namespace(s)",
                                     "Single I/O queue polling; MSI-X deferred", now_ms);
    }

    hw_probe_summary_t probe_summary;
    int probe_rc = hw_probe_run_all(matrix, &di_report, &storage_guard, diag,
                                    now_ms, &probe_summary);

    hw_matrix_counts_t counts;
    if (hw_matrix_get_counts(matrix, &counts) == EOK) {
        kprintf("[HW] Matrix initialized (%u entries: %u tested, %u partial, %u unsupported); probe rc=%d (scanned=%u)\n",
                (unsigned int)counts.total,
                (unsigned int)counts.tested,
                (unsigned int)counts.partial,
                (unsigned int)counts.unsupported,
                probe_rc,
                (unsigned int)probe_summary.devices_scanned);
    }
}

/* Entry exemption: this function runs before the boot-time stack-protector
 * guard exists, so it must not read one in its own prologue. Its first
 * action initializes the guard for everything that follows (see
 * zefite/core/ssp.h). */
__attribute__((no_stack_protector))
void kernel_main(struct zefite_boot_info *info, uintptr_t image_start, uintptr_t image_end) {
    ssp_init_guard();

    init_arch();

    if (init_memory(info, image_start, image_end) != 0) {
        serial_puts("[ZEFITE_KERNEL_BOOT_FAILED] memory\n");
        return;
    }
    if (init_tasks() != 0) {
        serial_puts("[ZEFITE_KERNEL_BOOT_FAILED] tasks\n");
        return;
    }
    init_storage_and_devices();
    init_display(info);
#if ZEFITE_COMPONENT_NET
    init_network();
#endif
    init_hardware_platform();

    /* All boot initialization and IRQ handlers are ready: unmask CPU
       interrupts and confirm PIT timer progress before declaring boot OK (BT02). */
    cpu_interrupts_enable();
    uint64_t t0 = timer_get_ticks();
    for (uint32_t spin = 0; timer_get_ticks() == t0 && spin < 1000000U; spin++) {
        hlt();
    }
    if (!cpu_interrupts_enabled() || timer_get_ticks() == t0) {
        serial_puts("[ZEFITE_KERNEL_BOOT_FAILED] irq\n");
        return;
    }
    serial_puts("[IRQ] Interrupts enabled (PIT tick verified)\n");
    serial_puts("[ZEFITE_KERNEL_BOOT_OK]\n");

#ifdef ZEFITE_RING3_SELFTEST
    ring3_selftest_run((uint64_t)image_start, (uint64_t)image_end);
#endif

#ifdef ZEFITE_TIMER_DRIFT_SELFTEST
    timer_drift_probe_start();
#endif

#ifdef ZEFITE_DISK_SELFTEST
    /* Writes then restores the last sector of the disposable QEMU scratch
     * disk; must precede the SSP self-test, which halts in the panic
     * handler. */
    disk_write_selftest_run();
#endif

#if defined(ZEFITE_NET_SELFTEST) && ZEFITE_COMPONENT_NET
    /* Drives a DHCP DISCOVER..BOUND exchange over the virtio-net NIC
     * against QEMU user-mode networking; must precede the SSP self-test,
     * which halts in the panic handler. */
    net_wire_selftest_run();
#endif

#ifdef ZEFITE_SSP_SELFTEST
    /* Runs last: the deliberate canary corruption ends in the panic
     * handler's halt loop, so nothing after this point would execute. */
    ssp_selftest_run();
#endif

    /* Production event pump + halt loop */
    while (1) {
        sched_reap_terminated();
        ps2_poll();
#if ZEFITE_COMPONENT_NET
        virtio_net_pci_poll_all();
        e1000_pci_poll_all();
        dhcp_auto_tick(timer_get_uptime_ms());
#endif
#if ZEFITE_COMPONENT_DESKTOP
        if (g_desktop_session.initialized) {
            (void)desktop_session_poll_input(&g_desktop_session, &g_kbd0, &g_mouse0);
        }
#endif
        hlt();
    }
}
