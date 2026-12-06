#include <stdio.h>
#include <string.h>
#include <assert.h>

#include "zefite/live/usb_guard.h"

int main(void) {
    printf("[unit_tests_usb_guard] Running H03 wrong-target USB guard tests...\n");

    const uint64_t img_size = 64ULL * 1024ULL * 1024ULL;
    usb_guard_policy_t policy;
    usb_guard_policy_init_default(&policy);
    snprintf(policy.expected_target_id, sizeof(policy.expected_target_id), "build/zefite_live_usb.img");
    snprintf(policy.confirm_token, sizeof(policy.confirm_token), "%s", USB_GUARD_CONFIRM_TOKEN);

    usb_target_descriptor_t target;
    usb_guard_decision_t dec;

    /* 1. Positive: disposable .img target with matching ID and confirmation token */
    assert(usb_guard_classify_device_path("build/zefite_live_usb.img", img_size, &target) == EOK);
    assert(usb_guard_evaluate_target(&target, &policy, img_size, &dec) == EOK);
    assert(dec.allowed == true && dec.reason_code == USB_GUARD_OK);

    /* 2. Negative: Windows PhysicalDrive & Linux internal disk paths refused */
    usb_guard_policy_t p_raw = policy;
    snprintf(p_raw.expected_target_id, sizeof(p_raw.expected_target_id), "\\\\.\\PhysicalDrive0");
    assert(usb_guard_classify_device_path("\\\\.\\PhysicalDrive0", img_size, &target) == EOK);
    assert(usb_guard_evaluate_target(&target, &p_raw, img_size, &dec) == -EPERM);
    assert(dec.allowed == false && dec.reason_code == USB_GUARD_ERR_SYSTEM_DISK);

    snprintf(p_raw.expected_target_id, sizeof(p_raw.expected_target_id), "/dev/nvme0n1");
    assert(usb_guard_classify_device_path("/dev/nvme0n1", img_size, &target) == EOK);
    assert(usb_guard_evaluate_target(&target, &p_raw, img_size, &dec) == -EPERM);
    assert(dec.allowed == false);

    /* 3. Negative: physical USB /dev/sdb refused without owner_authorized_real_usb & disposable mark */
    snprintf(p_raw.expected_target_id, sizeof(p_raw.expected_target_id), "/dev/sdb");
    assert(usb_guard_classify_device_path("/dev/sdb", img_size, &target) == EOK);
    assert(usb_guard_evaluate_target(&target, &p_raw, img_size, &dec) == -EPERM);
    assert(dec.reason_code == USB_GUARD_ERR_NO_OWNER_AUTH);

    p_raw.owner_authorized_real_usb = true;
    assert(usb_guard_evaluate_target(&target, &p_raw, img_size, &dec) == -EPERM);
    assert(dec.reason_code == USB_GUARD_ERR_NOT_DISPOSABLE);

    target.is_disposable_media = true;
    assert(usb_guard_evaluate_target(&target, &p_raw, img_size, &dec) == EOK);
    assert(dec.allowed == true);

    /* 4. Negative: mounted partitions, ID mismatch, bad token, size bounds, unknown bus */
    target.has_mounted_partitions = true;
    assert(usb_guard_evaluate_target(&target, &p_raw, img_size, &dec) == -EBUSY);
    assert(dec.reason_code == USB_GUARD_ERR_MOUNTED);
    target.has_mounted_partitions = false;

    snprintf(p_raw.expected_target_id, sizeof(p_raw.expected_target_id), "/dev/sdc");
    assert(usb_guard_evaluate_target(&target, &p_raw, img_size, &dec) == -EACCES);
    assert(dec.reason_code == USB_GUARD_ERR_ID_MISMATCH);
    snprintf(p_raw.expected_target_id, sizeof(p_raw.expected_target_id), "/dev/sdb");

    snprintf(p_raw.confirm_token, sizeof(p_raw.confirm_token), "WRONG_TOKEN");
    assert(usb_guard_evaluate_target(&target, &p_raw, img_size, &dec) == -EPERM);
    assert(dec.reason_code == USB_GUARD_ERR_BAD_TOKEN);
    snprintf(p_raw.confirm_token, sizeof(p_raw.confirm_token), "%s", USB_GUARD_CONFIRM_TOKEN);

    target.capacity_bytes = img_size - 512ULL;
    assert(usb_guard_evaluate_target(&target, &p_raw, img_size, &dec) == -ENOSPC);
    assert(dec.reason_code == USB_GUARD_ERR_TOO_SMALL);

    target.capacity_bytes = USB_GUARD_DEFAULT_MAX_BYTES + 1024ULL;
    assert(usb_guard_evaluate_target(&target, &p_raw, img_size, &dec) == -EFBIG);
    assert(dec.reason_code == USB_GUARD_ERR_TOO_LARGE);

    assert(usb_guard_classify_device_path("weird_unknown_path", img_size, &target) == EOK);
    snprintf(p_raw.expected_target_id, sizeof(p_raw.expected_target_id), "weird_unknown_path");
    assert(usb_guard_evaluate_target(&target, &p_raw, img_size, &dec) == -ENODEV);
    assert(dec.reason_code == USB_GUARD_ERR_UNKNOWN_BUS);

    assert(usb_guard_evaluate_target(NULL, &policy, img_size, &dec) == -EINVAL);

    printf("[unit_tests_usb_guard] ALL TESTS PASSED\n");
    return 0;
}
