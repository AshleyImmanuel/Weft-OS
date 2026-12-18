#ifndef ZEFITE_HW_DISK_WRITE_SELFTEST_H
#define ZEFITE_HW_DISK_WRITE_SELFTEST_H

/* Boot disk write+flush self-test (ZEFITE_DISK_SELFTEST builds only).
 * arm() registers the scratch-device exemptions before storage probes;
 * run() writes, flushes, verifies and restores the last sector of exactly
 * one registered writable scratch block device, reporting via serial
 * markers consumed by scripts/test_qemu_usb.ps1. */

void disk_write_selftest_arm(void);
void disk_write_selftest_run(void);

#endif /* ZEFITE_HW_DISK_WRITE_SELFTEST_H */
