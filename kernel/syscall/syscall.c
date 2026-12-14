#include "zefite/syscall.h"
#include "zefite/uaccess.h"
#include "zefite/arch/x86_64/boundary.h"
#include "zefite/arch/x86_64/cpu.h"
#include "zefite/sched.h"
#include "zefite/thread.h"
#include "zefite/process.h"
#include "zefite/identity.h"
#include "zefite/timer.h"
#include "zefite/mm/aspace.h"
#include "zefite/mm/pmm.h"
#include "zefite/capability.h"
#include "zefite/vfs.h"
#include "zefite/ipc.h"
#include "zefite/service.h"
#include "zefite/serial.h"
#include "zefite/kstring.h"
#include "zefite/socket.h"

static int64_t sys_version_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                  uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    return (int64_t)SYS_ABI_VERSION;
}

static int64_t sys_exit_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                               uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    process_t *proc = process_get_current();
    if (proc != NULL) {
        process_exit(proc, (int)a0);
    }
    return 0;
}

static int64_t sys_yield_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    sched_yield();
    return 0;
}

static int64_t sys_getpid_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                 uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    process_t *proc = process_get_current();
    if (proc != NULL && proc->pid > 0) {
        return (int64_t)proc->pid;
    }
    return 1; /* Default root user process */
}

static int64_t sys_gettid_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                 uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    thread_t *curr = thread_get_current();
    return curr ? (int64_t)curr->tid : 1;
}

static int check_user_write_mapping(const aspace_t *aspace, virt_addr_t uptr, size_t size) {
    if (aspace == NULL || size == 0) {
        return 0;
    }

    uint64_t start_page = (uint64_t)uptr & ~((uint64_t)PAGE_SIZE - 1);
    uint64_t end_addr = (uint64_t)uptr + (uint64_t)size - 1;
    uint64_t end_page = end_addr & ~((uint64_t)PAGE_SIZE - 1);

    for (uint64_t page = start_page; ; page += PAGE_SIZE) {
        uint64_t page_flags = 0;
        if (aspace_get_page_flags(aspace, page, &page_flags) == ASPACE_OK) {
            if ((page_flags & VMM_FLAG_PRESENT) == 0 ||
                (page_flags & VMM_FLAG_USER) == 0 ||
                (page_flags & VMM_FLAG_WRITABLE) == 0) {
                return -EFAULT;
            }
        }
        if (page == end_page) {
            break;
        }
    }
    return 0;
}

static int64_t sys_waitpid_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                  uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a2; (void)a3; (void)a4; (void)a5;
    pid_t target_pid = (pid_t)a0;
    virt_addr_t status_uptr = (virt_addr_t)a1;

    process_t *parent = process_get_current();
    if (parent == NULL) {
        return -ECHILD;
    }

    if (status_uptr == 0) {
        return (int64_t)(int32_t)process_wait(parent, target_pid, NULL);
    }

    int ptr_rc = validate_user_ptr((const void *)status_uptr, sizeof(int),
                                   UACCESS_WRITE | UACCESS_ALIGNED_4);
    if (ptr_rc != 0) {
        return (int64_t)ptr_rc;
    }

    if (check_user_write_mapping(parent->aspace, status_uptr, sizeof(int)) != 0) {
        return -EFAULT;
    }

    /* Observe zombie child without reaping so status copy failure preserves child for retry */
    int kernel_status = 0;
    int32_t candidate = (int32_t)process_wait_peek(parent, target_pid, &kernel_status);
    if (candidate <= 0) {
        return (int64_t)candidate;
    }

    if (copy_to_user((void *)status_uptr, &kernel_status, sizeof(kernel_status)) != 0) {
        return -EFAULT;
    }

    return (int64_t)(int32_t)process_wait(parent, (pid_t)candidate, NULL);
}

static int64_t sys_time_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                               uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a0; (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    return (int64_t)timer_get_uptime_ms();
}

static int64_t sys_sleep_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    uint64_t ms = a0;
    if (ms == 0) {
        sched_yield();
        return 0;
    }

    uint64_t target_ms = timer_compute_sleep_deadline(timer_get_uptime_ms(), ms);
    while (timer_get_uptime_ms() < target_ms) {
        if (sched_get_ready_count() > 0) {
            sched_yield();
        } else if (cpu_interrupts_enabled()) {
            hlt();
        } else {
            pause();
        }
    }
    return 0;
}

int syscall_prot_to_vmm_flags(uint64_t prot, uint64_t *out_vmm_flags) {
    if (out_vmm_flags == NULL) {
        return -EINVAL;
    }
    if ((prot & ~((uint64_t)SYS_PROT_MASK)) != 0) {
        return -EINVAL;
    }
    /* Enforce W^X: reject simultaneous write and execute permission */
    if ((prot & SYS_PROT_WRITE) && (prot & SYS_PROT_EXEC)) {
        return -EINVAL;
    }

    uint64_t vmm_flags = 0;
    if (prot & SYS_PROT_WRITE) {
        vmm_flags |= VMM_FLAG_WRITABLE;
    }
    if ((prot & SYS_PROT_EXEC) == 0) {
        vmm_flags |= VMM_FLAG_NO_EXEC;
    }

    *out_vmm_flags = vmm_flags;
    return 0;
}

static int64_t sys_mmap_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                               uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a3; (void)a4; (void)a5;
    uint64_t addr = a0;
    size_t length = (size_t)a1;
    uint64_t prot = a2;

    if (length == 0 || length > (USER_SPACE_MAX_ADDR - USER_SPACE_MIN_ADDR)) {
        return -EINVAL;
    }

    size_t aligned_len = (length + PAGE_SIZE - 1) & ~((size_t)PAGE_SIZE - 1);
    if (aligned_len < length) {
        return -EINVAL;
    }

    uint64_t vmm_flags = 0;
    int prot_rc = syscall_prot_to_vmm_flags(prot, &vmm_flags);
    if (prot_rc != 0) {
        return prot_rc;
    }

    process_t *proc = process_get_current();
    aspace_t *aspace = (proc != NULL) ? proc->aspace : NULL;
    if (aspace == NULL) {
        return -ENOMEM;
    }

    bool hintless = (addr == 0);
    if (hintless) {
        uint64_t hint = ASPACE_USER_MMAP_BASE;
        if (proc != NULL) {
            uint64_t flags = spinlock_irqsave(&proc->lock);
            hint = proc->mmap_next_addr;
            spinlock_irqrestore(&proc->lock, flags);
        }

        int find_rc = aspace_find_free_region(aspace, hint, aligned_len, &addr);
        if (find_rc != ASPACE_OK) {
            return (find_rc == ASPACE_ERR_OOM) ? -ENOMEM : -EINVAL;
        }
    } else if ((addr & (PAGE_SIZE - 1)) != 0) {
        return -EINVAL;
    }

    if (!boundary_is_user_range(addr, length)) {
        return -EINVAL;
    }

    int rc = aspace_alloc(aspace, addr, length, vmm_flags);
    if (rc != ASPACE_OK) {
        return (rc == ASPACE_ERR_OOM) ? -ENOMEM : -EINVAL;
    }

    if (hintless && proc != NULL) {
        uint64_t next_addr = addr + (uint64_t)aligned_len;
        if (next_addr < addr || next_addr >= ASPACE_USER_MMAP_LIMIT) {
            next_addr = ASPACE_USER_MMAP_BASE;
        }
        uint64_t flags = spinlock_irqsave(&proc->lock);
        proc->mmap_next_addr = next_addr;
        spinlock_irqrestore(&proc->lock, flags);
    }

    return (int64_t)addr;
}

static int64_t sys_munmap_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                 uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a2; (void)a3; (void)a4; (void)a5;
    uint64_t addr = a0;
    size_t length = (size_t)a1;

    if (length == 0) {
        return -EINVAL;
    }
    if ((addr & (PAGE_SIZE - 1)) != 0) {
        return -EINVAL;
    }
    if (!boundary_is_user_range(addr, length)) {
        return -EFAULT;
    }

    process_t *proc = process_get_current();
    aspace_t *aspace = (proc != NULL) ? proc->aspace : NULL;
    if (aspace == NULL) {
        return -EINVAL;
    }

    int rc = aspace_unmap(aspace, addr, length, true);
    return (rc == ASPACE_OK) ? 0 : -EINVAL;
}

static int64_t sys_mprotect_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                   uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a3; (void)a4; (void)a5;
    uint64_t addr = a0;
    size_t length = (size_t)a1;
    uint64_t prot = a2;

    if (length == 0) {
        return -EINVAL;
    }
    if ((addr & (PAGE_SIZE - 1)) != 0) {
        return -EINVAL;
    }
    if (!boundary_is_user_range(addr, length)) {
        return -EFAULT;
    }

    process_t *proc = process_get_current();
    aspace_t *aspace = (proc != NULL) ? proc->aspace : NULL;
    if (aspace == NULL) {
        return -EINVAL;
    }

    uint64_t vmm_flags = 0;
    int prot_rc = syscall_prot_to_vmm_flags(prot, &vmm_flags);
    if (prot_rc != 0) {
        return prot_rc;
    }

    int rc = aspace_set_permissions(aspace, addr, length, vmm_flags);
    return (rc == ASPACE_OK) ? 0 : -EINVAL;
}

#define SYS_WRITE_CHUNK_SIZE 256

static int64_t sys_write_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a3; (void)a4; (void)a5;
    handle_t h = (handle_t)a0;
    virt_addr_t uptr = (virt_addr_t)a1;
    size_t count = (size_t)a2;

    if (count == 0) {
        return 0;
    }

    process_t *proc = process_get_current();
    capability_t cap;
    kmemset(&cap, 0, sizeof(cap));
    bool retained = false;
    int rc;

    if (proc != NULL) {
        rc = handle_lookup_retain(&proc->handles, h, CAP_RIGHT_WRITE, &cap);
        retained = (rc == 0);
    } else {
        if (h == CAP_STDOUT_HANDLE || h == CAP_STDERR_HANDLE) {
            cap.type = CAP_TYPE_CONSOLE;
            cap.rights = CAP_RIGHT_WRITE;
            rc = 0;
        } else {
            rc = -EBADF;
        }
    }

    if (rc != 0) {
        return (int64_t)rc;
    }

    int64_t ret = -EINVAL;
    int val = validate_user_ptr((const void *)uptr, count, UACCESS_READ);
    if (val != 0) {
        ret = (int64_t)val;
        goto out;
    }

    if (cap.type == CAP_TYPE_CONSOLE) {
        char buf[SYS_WRITE_CHUNK_SIZE];
        size_t total_written = 0;
        while (total_written < count) {
            size_t to_copy = count - total_written;
            if (to_copy > sizeof(buf)) {
                to_copy = sizeof(buf);
            }
            if (copy_from_user(buf, (const void *)(uptr + total_written), to_copy) != 0) {
                ret = (total_written > 0) ? (int64_t)total_written : -EFAULT;
                goto out;
            }
            serial_write(buf, to_copy);
            total_written += to_copy;
        }
        ret = (int64_t)total_written;
    } else if (cap.type == CAP_TYPE_FILE) {
        vfs_file_t *file = (vfs_file_t *)cap.object;
        char buf[SYS_WRITE_CHUNK_SIZE];
        size_t total_written = 0;
        while (total_written < count) {
            size_t to_copy = count - total_written;
            if (to_copy > sizeof(buf)) {
                to_copy = sizeof(buf);
            }
            if (copy_from_user(buf, (const void *)(uptr + total_written), to_copy) != 0) {
                ret = (total_written > 0) ? (int64_t)total_written : -EFAULT;
                goto out;
            }
            size_t written_now = 0;
            int w_rc = vfs_write(file, buf, to_copy, &written_now);
            if (w_rc != 0) {
                ret = (total_written > 0) ? (int64_t)total_written : (int64_t)w_rc;
                goto out;
            }
            if (written_now == 0) {
                break;
            }
            total_written += written_now;
        }
        ret = (int64_t)total_written;
    } else if (cap.type == CAP_TYPE_SOCKET) {
        zefite_socket_t *sock = (zefite_socket_t *)cap.object;
        char buf[SYS_WRITE_CHUNK_SIZE];
        size_t total_written = 0;
        while (total_written < count) {
            size_t to_copy = count - total_written;
            if (to_copy > sizeof(buf)) {
                to_copy = sizeof(buf);
            }
            if (copy_from_user(buf, (const void *)(uptr + total_written), to_copy) != 0) {
                ret = (total_written > 0) ? (int64_t)total_written : -EFAULT;
                goto out;
            }
            size_t written_now = 0;
            int w_rc = socket_send(sock, buf, to_copy, 0, &written_now);
            if (w_rc != 0) {
                ret = (total_written > 0) ? (int64_t)total_written : (int64_t)w_rc;
                goto out;
            }
            if (written_now == 0) {
                break;
            }
            total_written += written_now;
        }
        ret = (int64_t)total_written;
    }

out:
    if (retained) {
        capability_release(&cap);
    }
    return ret;
}

static int64_t sys_read_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                               uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a3; (void)a4; (void)a5;
    handle_t h = (handle_t)a0;
    virt_addr_t uptr = (virt_addr_t)a1;
    size_t count = (size_t)a2;

    if (count == 0) {
        return 0;
    }

    process_t *proc = process_get_current();
    capability_t cap;
    kmemset(&cap, 0, sizeof(cap));
    bool retained = false;
    int rc;

    if (proc != NULL) {
        rc = handle_lookup_retain(&proc->handles, h, CAP_RIGHT_READ, &cap);
        retained = (rc == 0);
    } else {
        if (h == CAP_STDIN_HANDLE) {
            cap.type = CAP_TYPE_CONSOLE;
            cap.rights = CAP_RIGHT_READ;
            rc = 0;
        } else {
            rc = -EBADF;
        }
    }

    if (rc != 0) {
        return (int64_t)rc;
    }

    int64_t ret = -EINVAL;
    int val = validate_user_ptr((void *)uptr, count, UACCESS_WRITE);
    if (val != 0) {
        ret = (int64_t)val;
        goto out;
    }

    if (cap.type == CAP_TYPE_CONSOLE) {
        /* Non-blocking console EOF until interactive input driver is attached */
        ret = 0;
    } else if (cap.type == CAP_TYPE_FILE) {
        vfs_file_t *file = (vfs_file_t *)cap.object;
        char buf[SYS_WRITE_CHUNK_SIZE];
        size_t total_read = 0;
        while (total_read < count) {
            size_t to_read = count - total_read;
            if (to_read > sizeof(buf)) {
                to_read = sizeof(buf);
            }
            size_t read_now = 0;
            int r_rc = vfs_read(file, buf, to_read, &read_now);
            if (r_rc != 0) {
                ret = (total_read > 0) ? (int64_t)total_read : (int64_t)r_rc;
                goto out;
            }
            if (read_now == 0) {
                break;
            }
            if (copy_to_user((void *)(uptr + total_read), buf, read_now) != 0) {
                ret = (total_read > 0) ? (int64_t)total_read : -EFAULT;
                goto out;
            }
            total_read += read_now;
        }
        ret = (int64_t)total_read;
    } else if (cap.type == CAP_TYPE_SOCKET) {
        zefite_socket_t *sock = (zefite_socket_t *)cap.object;
        char buf[SYS_WRITE_CHUNK_SIZE];
        size_t total_read = 0;
        while (total_read < count) {
            size_t to_read = count - total_read;
            if (to_read > sizeof(buf)) {
                to_read = sizeof(buf);
            }
            size_t read_now = 0;
            int r_rc = socket_recv(sock, buf, to_read, 0, &read_now);
            if (r_rc != 0) {
                ret = (total_read > 0) ? (int64_t)total_read : (int64_t)r_rc;
                goto out;
            }
            if (read_now == 0) {
                break;
            }
            if (copy_to_user((void *)(uptr + total_read), buf, read_now) != 0) {
                ret = (total_read > 0) ? (int64_t)total_read : -EFAULT;
                goto out;
            }
            total_read += read_now;
        }
        ret = (int64_t)total_read;
    }

out:
    if (retained) {
        capability_release(&cap);
    }
    return ret;
}

static int64_t sys_open_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                               uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a3; (void)a4; (void)a5;
    virt_addr_t upath = (virt_addr_t)a0;
    uint32_t flags = (uint32_t)a1;
    uint16_t mode = (uint16_t)a2;

    process_t *proc = process_get_current();
    if (proc == NULL) {
        return -EPERM;
    }

    size_t path_len = 0;
    int val = validate_user_string((const char *)upath, SYS_MAX_PATH_LEN, &path_len);
    if (val != 0) {
        return (int64_t)val;
    }

    char kpath[SYS_MAX_PATH_LEN];
    if (copy_from_user(kpath, (const void *)upath, path_len + 1) != 0) {
        return -EFAULT;
    }

    vfs_file_t *file = NULL;
    int rc = vfs_open(kpath, flags, mode, &file);
    if (rc != 0) {
        return (int64_t)rc;
    }

    capability_t cap;
    cap.type = CAP_TYPE_FILE;
    cap.rights = CAP_RIGHT_TRANSFER;
    if ((flags & VFS_O_RDWR) == VFS_O_RDWR) {
        cap.rights |= CAP_RIGHT_READ | CAP_RIGHT_WRITE;
    } else if (flags & VFS_O_WRONLY) {
        cap.rights |= CAP_RIGHT_WRITE;
    } else {
        cap.rights |= CAP_RIGHT_READ;
    }
    cap.object = file;

    handle_t h = handle_allocate(&proc->handles, cap);
    if (h < 0) {
        vfs_close(file);
        return (int64_t)h;
    }

    return (int64_t)h;
}

static int64_t sys_close_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    handle_t h = (handle_t)a0;

    process_t *proc = process_get_current();
    if (proc == NULL) {
        return (h == CAP_STDIN_HANDLE || h == CAP_STDOUT_HANDLE || h == CAP_STDERR_HANDLE) ? 0 : -EBADF;
    }

    return (int64_t)handle_close(&proc->handles, h);
}

static int64_t sys_mount_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a4; (void)a5;
    virt_addr_t udev = (virt_addr_t)a0;
    virt_addr_t umount_point = (virt_addr_t)a1;
    virt_addr_t ufs_type = (virt_addr_t)a2;
    uint32_t flags = (uint32_t)a3;

    char kmount_point[SYS_MAX_PATH_LEN];
    size_t mp_len = 0;
    int val = validate_user_string((const char *)umount_point, SYS_MAX_PATH_LEN, &mp_len);
    if (val != 0) {
        return (int64_t)val;
    }
    if (copy_from_user(kmount_point, (const void *)umount_point, mp_len + 1) != 0) {
        return -EFAULT;
    }

    if (flags & VFS_MNT_REMOUNT) {
        process_t *proc = process_get_current();
        if (proc == NULL || proc->uid != UID_ROOT) {
            return -EPERM;
        }
        return (int64_t)vfs_remount(kmount_point, flags);
    }

    process_t *proc = process_get_current();
    if (proc == NULL || proc->uid != UID_ROOT) {
        return -EPERM;
    }

    char kdev[64];
    size_t dev_len = 0;
    val = validate_user_string((const char *)udev, sizeof(kdev), &dev_len);
    if (val != 0) {
        return (int64_t)val;
    }
    if (copy_from_user(kdev, (const void *)udev, dev_len + 1) != 0) {
        return -EFAULT;
    }

    char kfs_type[32];
    size_t fs_len = 0;
    val = validate_user_string((const char *)ufs_type, sizeof(kfs_type), &fs_len);
    if (val != 0) {
        return (int64_t)val;
    }
    if (copy_from_user(kfs_type, (const void *)ufs_type, fs_len + 1) != 0) {
        return -EFAULT;
    }

    return (int64_t)vfs_mount(kdev, kmount_point, kfs_type, flags);
}

static int64_t sys_umount_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                 uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    virt_addr_t umount_point = (virt_addr_t)a0;

    char kmount_point[SYS_MAX_PATH_LEN];
    size_t mp_len = 0;
    int val = validate_user_string((const char *)umount_point, SYS_MAX_PATH_LEN, &mp_len);
    if (val != 0) {
        return (int64_t)val;
    }
    if (copy_from_user(kmount_point, (const void *)umount_point, mp_len + 1) != 0) {
        return -EFAULT;
    }

    process_t *proc = process_get_current();
    if (proc == NULL || proc->uid != UID_ROOT) {
        return -EPERM;
    }

    return (int64_t)vfs_unmount(kmount_point);
}

static int64_t sys_channel_create_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                         uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    virt_addr_t uptr = (virt_addr_t)a0;

    if (uptr != 0) {
        int val = validate_user_ptr((void *)uptr, sizeof(handle_t) * 2, UACCESS_WRITE | UACCESS_ALIGNED_4);
        if (val != 0) {
            return (int64_t)val;
        }
    }

    process_t *proc = process_get_current();
    if (proc == NULL) {
        return -EINVAL;
    }

    channel_endpoint_t *ep_a = NULL;
    channel_endpoint_t *ep_b = NULL;
    int rc = channel_create_pair(&ep_a, &ep_b);
    if (rc != 0) {
        return (int64_t)rc;
    }

    capability_t cap_a = {
        .type = CAP_TYPE_CHANNEL,
        .rights = CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_TRANSFER | CAP_RIGHT_REVOKE,
        .object = ep_a
    };
    capability_t cap_b = {
        .type = CAP_TYPE_CHANNEL,
        .rights = CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_TRANSFER | CAP_RIGHT_REVOKE,
        .object = ep_b
    };

    handle_t h_a = handle_allocate(&proc->handles, cap_a);
    if (h_a < 0) {
        channel_endpoint_close(ep_a);
        channel_endpoint_close(ep_b);
        return (int64_t)h_a;
    }

    handle_t h_b = handle_allocate(&proc->handles, cap_b);
    if (h_b < 0) {
        handle_close(&proc->handles, h_a);
        channel_endpoint_close(ep_b);
        return (int64_t)h_b;
    }

    if (uptr != 0) {
        handle_t user_ends[2] = { h_a, h_b };
        if (copy_to_user((void *)uptr, user_ends, sizeof(user_ends)) != 0) {
            handle_close(&proc->handles, h_a);
            handle_close(&proc->handles, h_b);
            return -EFAULT;
        }
        return 0;
    }

    return (int64_t)(((uint64_t)(uint32_t)h_b << 32) | (uint32_t)h_a);
}

static int64_t sys_channel_send_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                       uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a3; (void)a4; (void)a5;
    handle_t ch = (handle_t)a0;
    virt_addr_t uptr = (virt_addr_t)a1;
    uint32_t flags = (uint32_t)a2;

    int val = validate_user_ptr((const void *)uptr, sizeof(zefite_msg_t), UACCESS_READ);
    if (val != 0) {
        return (int64_t)val;
    }

    process_t *proc = process_get_current();
    if (proc == NULL) {
        return -EINVAL;
    }

    capability_t cap;
    int rc = handle_lookup_retain(&proc->handles, ch, CAP_RIGHT_WRITE, &cap);
    if (rc != 0) {
        return (int64_t)rc;
    }

    if (cap.type != CAP_TYPE_CHANNEL || cap.object == NULL) {
        capability_release(&cap);
        return -EINVAL;
    }

    zefite_msg_t kmsg;
    if (copy_from_user(&kmsg, (const void *)uptr, sizeof(zefite_msg_t)) != 0) {
        capability_release(&cap);
        return -EFAULT;
    }

    int64_t send_rc = (int64_t)channel_send((channel_endpoint_t *)cap.object, &kmsg, flags, proc);
    capability_release(&cap);
    return send_rc;
}

static int64_t sys_channel_recv_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                       uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a3; (void)a4; (void)a5;
    handle_t ch = (handle_t)a0;
    virt_addr_t uptr = (virt_addr_t)a1;
    uint64_t timeout_ms = a2;

    int val = validate_user_ptr((void *)uptr, sizeof(zefite_msg_t), UACCESS_WRITE);
    if (val != 0) {
        return (int64_t)val;
    }

    process_t *proc = process_get_current();
    if (proc == NULL) {
        return -EINVAL;
    }

    if (check_user_write_mapping(proc->aspace, uptr, sizeof(zefite_msg_t)) != 0) {
        return -EFAULT;
    }

    capability_t cap;
    int rc = handle_lookup_retain(&proc->handles, ch, CAP_RIGHT_READ, &cap);
    if (rc != 0) {
        return (int64_t)rc;
    }

    if (cap.type != CAP_TYPE_CHANNEL || cap.object == NULL) {
        capability_release(&cap);
        return -EINVAL;
    }

    zefite_msg_t kmsg;
    kmemset(&kmsg, 0, sizeof(kmsg));

    rc = channel_recv((channel_endpoint_t *)cap.object, &kmsg, timeout_ms, proc);
    capability_release(&cap);
    if (rc != 0) {
        return (int64_t)rc;
    }

    if (copy_to_user((void *)uptr, &kmsg, sizeof(zefite_msg_t)) != 0) {
        for (uint32_t i = 0; i < kmsg.handle_count && i < IPC_MAX_ATTACHED_HANDLES; i++) {
            if (kmsg.handles[i] >= 0) {
                handle_close(&proc->handles, kmsg.handles[i]);
            }
        }
        return -EFAULT;
    }

    return 0;
}

static int64_t sys_service_ctrl_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                       uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a3; (void)a4; (void)a5;
    uint32_t op = (uint32_t)a0;
    service_id_t id = (service_id_t)a1;
    virt_addr_t uptr = (virt_addr_t)a2;

    switch (op) {
        case SERVICE_CTRL_START: {
            process_t *proc = process_get_current();
            if (proc == NULL || proc->uid != UID_ROOT) {
                return -EPERM;
            }
            return (int64_t)service_start(id);
        }

        case SERVICE_CTRL_STOP: {
            process_t *proc = process_get_current();
            if (proc == NULL || proc->uid != UID_ROOT) {
                return -EPERM;
            }
            return (int64_t)service_stop(id, (int)a2);
        }

        case SERVICE_CTRL_RESTART: {
            process_t *proc = process_get_current();
            if (proc == NULL || proc->uid != UID_ROOT) {
                return -EPERM;
            }
            return (int64_t)service_restart(id);
        }

        case SERVICE_CTRL_STATUS: {
            if (uptr == 0) {
                return -EINVAL;
            }
            int val = validate_user_ptr((void *)uptr, sizeof(service_status_t), UACCESS_WRITE);
            if (val != 0) {
                return (int64_t)val;
            }
            service_status_t status;
            int rc = service_get_status(id, &status);
            if (rc != 0) {
                return (int64_t)rc;
            }
            if (copy_to_user((void *)uptr, &status, sizeof(status)) != 0) {
                return -EFAULT;
            }
            return 0;
        }

        default:
            return -EINVAL;
    }
}

static int64_t sys_sysinfo_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                  uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    virt_addr_t uptr = (virt_addr_t)a0;

    int val = validate_user_ptr((void *)uptr, sizeof(struct zefite_sysinfo), UACCESS_WRITE);
    if (val != 0) {
        return (int64_t)val;
    }

    struct zefite_sysinfo info;
    kmemset(&info, 0, sizeof(info));
    info.uptime_ms = timer_get_uptime_ms();
    info.total_ram_bytes = pmm_get_total_frames() * PAGE_SIZE;
    info.free_ram_bytes = pmm_get_free_frames() * PAGE_SIZE;
    uint32_t pcount = (uint32_t)process_get_count();
    info.process_count = (pcount > 0) ? pcount : 1;
    info.thread_count = (uint32_t)sched_get_ready_count() + 1;

    if (copy_to_user((void *)uptr, &info, sizeof(info)) != 0) {
        return -EFAULT;
    }
    return 0;
}

static int64_t sys_socket_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                 uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a3; (void)a4; (void)a5;
    handle_t h = -1;
    int rc = socket_create_handle((int)a0, (int)a1, (int)a2, &h);
    if (rc != 0) {
        return (int64_t)rc;
    }
    return (int64_t)h;
}

static int64_t sys_bind_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                               uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a3; (void)a4; (void)a5;
    handle_t h = (handle_t)a0;
    virt_addr_t uaddr = (virt_addr_t)a1;
    socklen_t addrlen = (socklen_t)a2;

    if (addrlen < sizeof(struct sockaddr_in) || addrlen > 128) {
        return -EINVAL;
    }

    zefite_socket_t *sock = socket_from_handle(h);
    if (!sock) {
        return -ENOTSOCK;
    }

    int val = validate_user_ptr((const void *)uaddr, addrlen, UACCESS_READ);
    if (val != 0) {
        return (int64_t)val;
    }

    struct sockaddr_in kaddr;
    if (copy_from_user(&kaddr, (const void *)uaddr, sizeof(kaddr)) != 0) {
        return -EFAULT;
    }

    return (int64_t)socket_bind(sock, (const struct sockaddr *)&kaddr, addrlen);
}

static int64_t sys_connect_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                  uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a3; (void)a4; (void)a5;
    handle_t h = (handle_t)a0;
    virt_addr_t uaddr = (virt_addr_t)a1;
    socklen_t addrlen = (socklen_t)a2;

    if (addrlen < sizeof(struct sockaddr_in) || addrlen > 128) {
        return -EINVAL;
    }

    zefite_socket_t *sock = socket_from_handle(h);
    if (!sock) {
        return -ENOTSOCK;
    }

    int val = validate_user_ptr((const void *)uaddr, addrlen, UACCESS_READ);
    if (val != 0) {
        return (int64_t)val;
    }

    struct sockaddr_in kaddr;
    if (copy_from_user(&kaddr, (const void *)uaddr, sizeof(kaddr)) != 0) {
        return -EFAULT;
    }

    return (int64_t)socket_connect(sock, (const struct sockaddr *)&kaddr, addrlen);
}

static int64_t sys_listen_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                 uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a2; (void)a3; (void)a4; (void)a5;
    handle_t h = (handle_t)a0;
    int backlog = (int)a1;

    zefite_socket_t *sock = socket_from_handle(h);
    if (!sock) {
        return -ENOTSOCK;
    }

    return (int64_t)socket_listen(sock, backlog);
}

static int64_t sys_accept_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                 uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a3; (void)a4; (void)a5;
    handle_t h = (handle_t)a0;
    virt_addr_t ucli_addr = (virt_addr_t)a1;
    virt_addr_t uaddrlen = (virt_addr_t)a2;

    zefite_socket_t *sock = socket_from_handle(h);
    if (!sock) {
        return -ENOTSOCK;
    }

    socklen_t kaddrlen = sizeof(struct sockaddr_in);
    if (uaddrlen != 0) {
        int val = validate_user_ptr((void *)uaddrlen, sizeof(socklen_t), UACCESS_READ | UACCESS_WRITE);
        if (val != 0) {
            return (int64_t)val;
        }
        if (copy_from_user(&kaddrlen, (const void *)uaddrlen, sizeof(socklen_t)) != 0) {
            return -EFAULT;
        }
    }

    if (ucli_addr != 0) {
        int val = validate_user_ptr((void *)ucli_addr, kaddrlen, UACCESS_WRITE);
        if (val != 0) {
            return (int64_t)val;
        }
    }

    struct sockaddr_in kcli_addr;
    kmemset(&kcli_addr, 0, sizeof(kcli_addr));
    zefite_socket_t *client_sock = NULL;
    int rc = socket_accept(sock, (struct sockaddr *)&kcli_addr, &kaddrlen, &client_sock);
    if (rc != 0) {
        return (int64_t)rc;
    }

    process_t *proc = process_get_current();
    handle_t client_h = -1;
    if (proc != NULL) {
        capability_t cap;
        cap.type = CAP_TYPE_SOCKET;
        cap.rights = CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_TRANSFER | CAP_RIGHT_INSPECT;
        cap.object = client_sock;
        client_h = handle_allocate(&proc->handles, cap);
        if (client_h < 0) {
            socket_close(client_sock);
            return (int64_t)client_h;
        }
    } else {
        client_h = (handle_t)client_sock->id;
    }

    if (ucli_addr != 0 && copy_to_user((void *)ucli_addr, &kcli_addr, sizeof(kcli_addr)) != 0) {
        return -EFAULT;
    }
    if (uaddrlen != 0 && copy_to_user((void *)uaddrlen, &kaddrlen, sizeof(kaddrlen)) != 0) {
        return -EFAULT;
    }

    return (int64_t)client_h;
}

static int64_t sys_sendto_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                 uint64_t a3, uint64_t a4, uint64_t a5) {
    handle_t h = (handle_t)a0;
    virt_addr_t ubuf = (virt_addr_t)a1;
    size_t len = (size_t)a2;
    int flags = (int)a3;
    virt_addr_t udest_addr = (virt_addr_t)a4;
    socklen_t addrlen = (socklen_t)a5;

    if (len > 0) {
        int val = validate_user_ptr((const void *)ubuf, len, UACCESS_READ);
        if (val != 0) {
            return (int64_t)val;
        }
    }

    process_t *proc = process_get_current();
    capability_t cap;
    kmemset(&cap, 0, sizeof(cap));
    bool retained = false;
    zefite_socket_t *sock = NULL;
    if (proc != NULL) {
        int rc = handle_lookup_retain(&proc->handles, h, CAP_RIGHT_WRITE, &cap);
        if (rc != 0) {
            return (int64_t)rc;
        }
        retained = true;
        if (cap.type != CAP_TYPE_SOCKET || cap.object == NULL) {
            capability_release(&cap);
            return -ENOTSOCK;
        }
        sock = (zefite_socket_t *)cap.object;
    } else {
        sock = socket_from_handle(h);
        if (!sock) return -ENOTSOCK;
    }

    int64_t ret = 0;
    struct sockaddr_in kdest;
    const struct sockaddr *dest_ptr = NULL;
    if (udest_addr != 0) {
        if (addrlen < sizeof(struct sockaddr_in)) {
            ret = -EINVAL;
            goto out_sendto;
        }
        int val = validate_user_ptr((const void *)udest_addr, addrlen, UACCESS_READ);
        if (val != 0) {
            ret = (int64_t)val;
            goto out_sendto;
        }
        if (copy_from_user(&kdest, (const void *)udest_addr, sizeof(kdest)) != 0) {
            ret = -EFAULT;
            goto out_sendto;
        }
        dest_ptr = (const struct sockaddr *)&kdest;
    }

    char kbuf[SYS_WRITE_CHUNK_SIZE];
    size_t total_sent = 0;
    while (total_sent < len || (len == 0 && total_sent == 0)) {
        size_t to_send = len - total_sent;
        if (to_send > sizeof(kbuf)) {
            to_send = sizeof(kbuf);
        }
        if (to_send > 0 && copy_from_user(kbuf, (const void *)(ubuf + total_sent), to_send) != 0) {
            ret = (total_sent > 0) ? (int64_t)total_sent : -EFAULT;
            goto out_sendto;
        }
        size_t sent_now = 0;
        int rc = socket_sendto(sock, kbuf, to_send, flags, dest_ptr, addrlen, &sent_now);
        if (rc != 0) {
            ret = (total_sent > 0) ? (int64_t)total_sent : (int64_t)rc;
            goto out_sendto;
        }
        total_sent += sent_now;
        if (len == 0 || sent_now == 0) {
            break;
        }
    }
    ret = (int64_t)total_sent;

out_sendto:
    if (retained) {
        capability_release(&cap);
    }
    return ret;
}

static int64_t sys_recvfrom_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                   uint64_t a3, uint64_t a4, uint64_t a5) {
    handle_t h = (handle_t)a0;
    virt_addr_t ubuf = (virt_addr_t)a1;
    size_t len = (size_t)a2;
    int flags = (int)a3;
    virt_addr_t usrc_addr = (virt_addr_t)a4;
    virt_addr_t uaddrlen = (virt_addr_t)a5;

    if (len > 0) {
        int val = validate_user_ptr((void *)ubuf, len, UACCESS_WRITE);
        if (val != 0) {
            return (int64_t)val;
        }
    }

    process_t *proc = process_get_current();
    capability_t cap;
    kmemset(&cap, 0, sizeof(cap));
    bool retained = false;
    zefite_socket_t *sock = NULL;
    if (proc != NULL) {
        int rc = handle_lookup_retain(&proc->handles, h, CAP_RIGHT_READ, &cap);
        if (rc != 0) {
            return (int64_t)rc;
        }
        retained = true;
        if (cap.type != CAP_TYPE_SOCKET || cap.object == NULL) {
            capability_release(&cap);
            return -ENOTSOCK;
        }
        sock = (zefite_socket_t *)cap.object;
    } else {
        sock = socket_from_handle(h);
        if (!sock) return -ENOTSOCK;
    }

    int64_t ret = 0;
    socklen_t kaddrlen = sizeof(struct sockaddr_in);
    if (uaddrlen != 0) {
        int val = validate_user_ptr((void *)uaddrlen, sizeof(socklen_t), UACCESS_READ | UACCESS_WRITE);
        if (val != 0) {
            ret = (int64_t)val;
            goto out_recvfrom;
        }
        if (copy_from_user(&kaddrlen, (const void *)uaddrlen, sizeof(socklen_t)) != 0) {
            ret = -EFAULT;
            goto out_recvfrom;
        }
    }

    if (usrc_addr != 0) {
        int val = validate_user_ptr((void *)usrc_addr, kaddrlen, UACCESS_WRITE);
        if (val != 0) {
            ret = (int64_t)val;
            goto out_recvfrom;
        }
    }

    char kbuf[SYS_WRITE_CHUNK_SIZE];
    size_t to_recv = (len < sizeof(kbuf)) ? len : sizeof(kbuf);
    size_t recvd = 0;
    struct sockaddr_in ksrc;
    kmemset(&ksrc, 0, sizeof(ksrc));

    int rc = socket_recvfrom(sock, kbuf, to_recv, flags, (struct sockaddr *)&ksrc, &kaddrlen, &recvd);
    if (rc != 0) {
        ret = (int64_t)rc;
        goto out_recvfrom;
    }

    if (recvd > 0 && copy_to_user((void *)ubuf, kbuf, recvd) != 0) {
        ret = -EFAULT;
        goto out_recvfrom;
    }

    if (usrc_addr != 0 && copy_to_user((void *)usrc_addr, &ksrc, sizeof(ksrc)) != 0) {
        ret = -EFAULT;
        goto out_recvfrom;
    }
    if (uaddrlen != 0 && copy_to_user((void *)uaddrlen, &kaddrlen, sizeof(kaddrlen)) != 0) {
        ret = -EFAULT;
        goto out_recvfrom;
    }

    ret = (int64_t)recvd;

out_recvfrom:
    if (retained) {
        capability_release(&cap);
    }
    return ret;
}

static int64_t sys_send_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                               uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a4; (void)a5;
    return sys_sendto_handler(a0, a1, a2, a3, 0, 0);
}

static int64_t sys_recv_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                               uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a4; (void)a5;
    return sys_recvfrom_handler(a0, a1, a2, a3, 0, 0);
}

static int64_t sys_poll_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                               uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a3; (void)a4; (void)a5;
    virt_addr_t ufds = (virt_addr_t)a0;
    size_t nfds = (size_t)a1;
    int timeout_ms = (int)a2;

    if (nfds == 0) {
        return 0;
    }
    if (nfds > 64) {
        return -EINVAL;
    }

    int val = validate_user_ptr((void *)ufds, nfds * sizeof(struct pollfd), UACCESS_READ | UACCESS_WRITE);
    if (val != 0) {
        return (int64_t)val;
    }

    struct pollfd kfds[64];
    if (copy_from_user(kfds, (const void *)ufds, nfds * sizeof(struct pollfd)) != 0) {
        return -EFAULT;
    }

    int ready = 0;
    int rc = socket_poll_fds(kfds, nfds, timeout_ms, &ready);
    if (rc != 0) {
        return (int64_t)rc;
    }

    if (copy_to_user((void *)ufds, kfds, nfds * sizeof(struct pollfd)) != 0) {
        return -EFAULT;
    }

    return (int64_t)ready;
}

static int64_t sys_setsockopt_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                     uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a5;
    handle_t h = (handle_t)a0;
    int level = (int)a1;
    int optname = (int)a2;
    virt_addr_t uoptval = (virt_addr_t)a3;
    socklen_t optlen = (socklen_t)a4;

    if (optlen == 0 || optlen > 64) {
        return -EINVAL;
    }

    zefite_socket_t *sock = socket_from_handle(h);
    if (!sock) {
        return -ENOTSOCK;
    }

    int val = validate_user_ptr((const void *)uoptval, optlen, UACCESS_READ);
    if (val != 0) {
        return (int64_t)val;
    }

    uint8_t koptval[64];
    if (copy_from_user(koptval, (const void *)uoptval, optlen) != 0) {
        return -EFAULT;
    }

    return (int64_t)socket_setsockopt(sock, level, optname, koptval, optlen);
}

static int64_t sys_getsockopt_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                     uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a5;
    handle_t h = (handle_t)a0;
    int level = (int)a1;
    int optname = (int)a2;
    virt_addr_t uoptval = (virt_addr_t)a3;
    virt_addr_t uoptlen = (virt_addr_t)a4;

    zefite_socket_t *sock = socket_from_handle(h);
    if (!sock) {
        return -ENOTSOCK;
    }

    int val = validate_user_ptr((void *)uoptlen, sizeof(socklen_t), UACCESS_READ | UACCESS_WRITE);
    if (val != 0) {
        return (int64_t)val;
    }

    socklen_t koptlen = 0;
    if (copy_from_user(&koptlen, (const void *)uoptlen, sizeof(socklen_t)) != 0) {
        return -EFAULT;
    }

    if (koptlen == 0 || koptlen > 64) {
        return -EINVAL;
    }

    val = validate_user_ptr((void *)uoptval, koptlen, UACCESS_WRITE);
    if (val != 0) {
        return (int64_t)val;
    }

    uint8_t koptval[64];
    int rc = socket_getsockopt(sock, level, optname, koptval, &koptlen);
    if (rc != 0) {
        return (int64_t)rc;
    }

    if (copy_to_user((void *)uoptval, koptval, koptlen) != 0) {
        return -EFAULT;
    }
    if (copy_to_user((void *)uoptlen, &koptlen, sizeof(koptlen)) != 0) {
        return -EFAULT;
    }

    return 0;
}

static int64_t sys_shutdown_handler(uint64_t a0, uint64_t a1, uint64_t a2,
                                   uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a2; (void)a3; (void)a4; (void)a5;
    handle_t h = (handle_t)a0;
    int how = (int)a1;

    zefite_socket_t *sock = socket_from_handle(h);
    if (!sock) {
        return -ENOTSOCK;
    }

    return (int64_t)socket_shutdown(sock, how);
}

/* Syscall Table */
static const struct syscall_entry syscall_table[SYS_MAX_SYSCALL] = {
    [SYS_version]        = { .fn = sys_version_handler,        .nargs = 0, .name = "sys_version" },
    [SYS_exit]           = { .fn = sys_exit_handler,           .nargs = 1, .name = "sys_exit" },
    [SYS_yield]          = { .fn = sys_yield_handler,          .nargs = 0, .name = "sys_yield" },
    [SYS_sleep]          = { .fn = sys_sleep_handler,          .nargs = 1, .name = "sys_sleep" },
    [SYS_getpid]         = { .fn = sys_getpid_handler,         .nargs = 0, .name = "sys_getpid" },
    [SYS_gettid]         = { .fn = sys_gettid_handler,         .nargs = 0, .name = "sys_gettid" },
    [SYS_spawn]          = { .fn = NULL,                       .nargs = 3, .name = "sys_spawn" },
    [SYS_waitpid]        = { .fn = sys_waitpid_handler,        .nargs = 3, .name = "sys_waitpid" },
    [SYS_mmap]           = { .fn = sys_mmap_handler,           .nargs = 4, .name = "sys_mmap" },
    [SYS_munmap]         = { .fn = sys_munmap_handler,         .nargs = 2, .name = "sys_munmap" },
    [SYS_mprotect]       = { .fn = sys_mprotect_handler,       .nargs = 3, .name = "sys_mprotect" },
    [SYS_write]          = { .fn = sys_write_handler,          .nargs = 3, .name = "sys_write" },
    [SYS_read]           = { .fn = sys_read_handler,           .nargs = 3, .name = "sys_read" },
    [SYS_open]           = { .fn = sys_open_handler,           .nargs = 3, .name = "sys_open" },
    [SYS_close]          = { .fn = sys_close_handler,          .nargs = 1, .name = "sys_close" },
    [SYS_mount]          = { .fn = sys_mount_handler,          .nargs = 4, .name = "sys_mount" },
    [SYS_umount]         = { .fn = sys_umount_handler,         .nargs = 2, .name = "sys_umount" },
    [SYS_futex]          = { .fn = NULL,                       .nargs = 4, .name = "sys_futex" },
    [SYS_channel_create] = { .fn = sys_channel_create_handler, .nargs = 1, .name = "sys_channel_create" },
    [SYS_channel_send]   = { .fn = sys_channel_send_handler,   .nargs = 3, .name = "sys_channel_send" },
    [SYS_channel_recv]   = { .fn = sys_channel_recv_handler,   .nargs = 3, .name = "sys_channel_recv" },
    [SYS_service_ctrl]   = { .fn = sys_service_ctrl_handler,   .nargs = 3, .name = "sys_service_ctrl" },
    [SYS_sysinfo]        = { .fn = sys_sysinfo_handler,        .nargs = 1, .name = "sys_sysinfo" },
    [SYS_time]           = { .fn = sys_time_handler,           .nargs = 0, .name = "sys_time" },
    [SYS_socket]         = { .fn = sys_socket_handler,         .nargs = 3, .name = "sys_socket" },
    [SYS_bind]           = { .fn = sys_bind_handler,           .nargs = 3, .name = "sys_bind" },
    [SYS_connect]        = { .fn = sys_connect_handler,        .nargs = 3, .name = "sys_connect" },
    [SYS_listen]         = { .fn = sys_listen_handler,         .nargs = 2, .name = "sys_listen" },
    [SYS_accept]         = { .fn = sys_accept_handler,         .nargs = 3, .name = "sys_accept" },
    [SYS_sendto]         = { .fn = sys_sendto_handler,         .nargs = 6, .name = "sys_sendto" },
    [SYS_recvfrom]       = { .fn = sys_recvfrom_handler,       .nargs = 6, .name = "sys_recvfrom" },
    [SYS_send]           = { .fn = sys_send_handler,           .nargs = 4, .name = "sys_send" },
    [SYS_recv]           = { .fn = sys_recv_handler,           .nargs = 4, .name = "sys_recv" },
    [SYS_poll]           = { .fn = sys_poll_handler,           .nargs = 3, .name = "sys_poll" },
    [SYS_setsockopt]     = { .fn = sys_setsockopt_handler,     .nargs = 5, .name = "sys_setsockopt" },
    [SYS_getsockopt]     = { .fn = sys_getsockopt_handler,     .nargs = 5, .name = "sys_getsockopt" },
    [SYS_shutdown]       = { .fn = sys_shutdown_handler,       .nargs = 2, .name = "sys_shutdown" },
};

const struct syscall_entry *syscall_lookup(uint64_t nr) {
    if (nr >= SYS_MAX_SYSCALL) {
        return NULL;
    }
    if (syscall_table[nr].name == NULL) {
        return NULL;
    }
    return &syscall_table[nr];
}

int syscall_validate_call(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2,
                          uint64_t a3, uint64_t a4, uint64_t a5) {
    (void)a3; (void)a4; (void)a5;

    if (nr >= SYS_MAX_SYSCALL) {
        return -ENOSYS;
    }

    const struct syscall_entry *entry = &syscall_table[nr];
    if (entry->name == NULL) {
        return -ENOSYS;
    }

    switch (nr) {
        case SYS_spawn:
        case SYS_open: {
            size_t str_len = 0;
            return validate_user_string((const char *)a0, SYS_MAX_PATH_LEN, &str_len);
        }

        case SYS_mount: {
            size_t str_len = 0;
            return validate_user_string((const char *)a1, SYS_MAX_PATH_LEN, &str_len);
        }

        case SYS_umount: {
            size_t str_len = 0;
            return validate_user_string((const char *)a0, SYS_MAX_PATH_LEN, &str_len);
        }

        case SYS_waitpid: {
            if (a1 != 0) {
                return validate_user_ptr((const void *)a1, sizeof(int), UACCESS_WRITE | UACCESS_ALIGNED_4);
            }
            break;
        }

        case SYS_mmap: {
            if (a1 == 0 || a1 > USER_SPACE_MAX_ADDR) {
                return -EINVAL;
            }
            break;
        }

        case SYS_munmap:
        case SYS_mprotect: {
            if (a1 == 0) {
                return -EINVAL;
            }
            if (!boundary_is_user_range(a0, (size_t)a1)) {
                return -EFAULT;
            }
            break;
        }

        case SYS_write: {
            if (a2 > 0) {
                return validate_user_ptr((const void *)a1, (size_t)a2, UACCESS_READ);
            }
            break;
        }

        case SYS_read: {
            if (a2 > 0) {
                return validate_user_ptr((void *)a1, (size_t)a2, UACCESS_WRITE);
            }
            break;
        }

        case SYS_close: {
            if ((handle_t)a0 < 0 || (handle_t)a0 >= CAP_MAX_HANDLES) {
                return -EBADF;
            }
            break;
        }

        case SYS_futex: {
            return validate_user_ptr((const void *)a0, sizeof(uint32_t), UACCESS_READ | UACCESS_WRITE | UACCESS_ALIGNED_4);
        }

        case SYS_sysinfo: {
            return validate_user_ptr((void *)a0, sizeof(struct zefite_sysinfo), UACCESS_WRITE);
        }

        case SYS_channel_create: {
            if (a0 != 0) {
                return validate_user_ptr((void *)a0, sizeof(handle_t) * 2, UACCESS_WRITE | UACCESS_ALIGNED_4);
            }
            break;
        }

        case SYS_channel_send: {
            if ((handle_t)a0 < 0 || (handle_t)a0 >= CAP_MAX_HANDLES) {
                return -EBADF;
            }
            return validate_user_ptr((const void *)a1, sizeof(zefite_msg_t), UACCESS_READ);
        }

        case SYS_channel_recv: {
            if ((handle_t)a0 < 0 || (handle_t)a0 >= CAP_MAX_HANDLES) {
                return -EBADF;
            }
            return validate_user_ptr((void *)a1, sizeof(zefite_msg_t), UACCESS_WRITE);
        }

        case SYS_service_ctrl: {
            if (a0 == SERVICE_CTRL_STATUS && a2 != 0) {
                return validate_user_ptr((void *)a2, sizeof(service_status_t), UACCESS_WRITE);
            }
            break;
        }

        case SYS_bind:
        case SYS_connect: {
            if (a2 < sizeof(struct sockaddr_in) || a2 > 128) {
                return -EINVAL;
            }
            return validate_user_ptr((const void *)a1, (size_t)a2, UACCESS_READ);
        }

        case SYS_accept: {
            if (a1 != 0) {
                int v = validate_user_ptr((void *)a1, sizeof(struct sockaddr_in), UACCESS_WRITE);
                if (v != 0) return v;
            }
            if (a2 != 0) {
                return validate_user_ptr((void *)a2, sizeof(socklen_t), UACCESS_READ | UACCESS_WRITE);
            }
            break;
        }

        case SYS_sendto: {
            if (a2 > 0) {
                int v = validate_user_ptr((const void *)a1, (size_t)a2, UACCESS_READ);
                if (v != 0) return v;
            }
            if (a4 != 0) {
                if (a5 < sizeof(struct sockaddr_in) || a5 > 128) return -EINVAL;
                return validate_user_ptr((const void *)a4, (size_t)a5, UACCESS_READ);
            }
            break;
        }

        case SYS_recvfrom: {
            if (a2 > 0) {
                int v = validate_user_ptr((void *)a1, (size_t)a2, UACCESS_WRITE);
                if (v != 0) return v;
            }
            if (a4 != 0) {
                int v = validate_user_ptr((void *)a4, sizeof(struct sockaddr_in), UACCESS_WRITE);
                if (v != 0) return v;
            }
            if (a5 != 0) {
                return validate_user_ptr((void *)a5, sizeof(socklen_t), UACCESS_READ | UACCESS_WRITE);
            }
            break;
        }

        case SYS_send: {
            if (a2 > 0) {
                return validate_user_ptr((const void *)a1, (size_t)a2, UACCESS_READ);
            }
            break;
        }

        case SYS_recv: {
            if (a2 > 0) {
                return validate_user_ptr((void *)a1, (size_t)a2, UACCESS_WRITE);
            }
            break;
        }

        case SYS_poll: {
            if (a1 > 0) {
                if (a1 > 64) return -EINVAL;
                return validate_user_ptr((void *)a0, (size_t)a1 * sizeof(struct pollfd), UACCESS_READ | UACCESS_WRITE);
            }
            break;
        }

        case SYS_setsockopt: {
            if (a4 > 0) {
                if (a4 > 64) return -EINVAL;
                return validate_user_ptr((const void *)a3, (size_t)a4, UACCESS_READ);
            }
            break;
        }

        case SYS_getsockopt: {
            int v = validate_user_ptr((void *)a4, sizeof(socklen_t), UACCESS_READ | UACCESS_WRITE);
            if (v != 0) return v;
            if (a3 != 0) {
                return validate_user_ptr((void *)a3, sizeof(int), UACCESS_WRITE);
            }
            break;
        }

        default:
            break;
    }

    return 0;
}

int64_t syscall_dispatch(uint64_t nr, uint64_t a0, uint64_t a1, uint64_t a2,
                         uint64_t a3, uint64_t a4, uint64_t a5) {
    if (nr >= SYS_MAX_SYSCALL) {
        return -ENOSYS;
    }

    int val_rc = syscall_validate_call(nr, a0, a1, a2, a3, a4, a5);
    if (val_rc != 0) {
        return (int64_t)val_rc;
    }

    const struct syscall_entry *entry = &syscall_table[nr];
    if (entry->fn == NULL) {
        return -ENOSYS;
    }

    return entry->fn(a0, a1, a2, a3, a4, a5);
}

void syscall_dispatch_entry(struct syscall_regs *regs) {
    if (regs == NULL) {
        return;
    }

    uint64_t nr = regs->rax;
    uint64_t a0 = regs->rdi;
    uint64_t a1 = regs->rsi;
    uint64_t a2 = regs->rdx;
    uint64_t a3 = regs->r10;
    uint64_t a4 = regs->r8;
    uint64_t a5 = regs->r9;

    int64_t ret = syscall_dispatch(nr, a0, a1, a2, a3, a4, a5);
    regs->rax = (uint64_t)ret;
}

bool syscall_validate_sysret_frame(const struct syscall_regs *regs) {
    if (regs == NULL) {
        return false;
    }
    return boundary_is_user_address(regs->rcx) && boundary_is_user_address(regs->rsp);
}

void syscall_invalid_return_abort(uint64_t user_rip, uint64_t user_rsp) {
    serial_puts("[SYSCALL] Rejected unsafe Ring 3 SYSRET target: rip=");
    serial_put_hex(user_rip);
    serial_puts(" rsp=");
    serial_put_hex(user_rsp);
    serial_puts("\n");

    cpu_interrupts_disable();
#if !defined(ZEFITE_HOST_TEST)
    for (;;) {
        hlt();
    }
#endif
}
