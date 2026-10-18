#include <stdio.h>
#include <assert.h>
#include <string.h>
#include "zefite/capability.h"
#include "zefite/ipc.h"
#include "zefite/vfs.h"
#include "zefite/errno.h"

#include "zefite/socket.h"

int channel_endpoint_close(channel_endpoint_t *ep) {
    (void)ep;
    return 0;
}

int vfs_close(vfs_file_t *file) {
    (void)file;
    return 0;
}

int socket_close(zefite_socket_t *sock) {
    (void)sock;
    return 0;
}

static void test_handle_table_lifecycle(void) {
    handle_table_t table;
    handle_table_init(&table);

    assert(handle_count(&table) == 0);

    capability_t cap;
    assert(handle_lookup(&table, 0, CAP_RIGHT_NONE, &cap) == -EBADF);
    assert(handle_lookup(&table, 1, CAP_RIGHT_NONE, &cap) == -EBADF);

    handle_table_destroy(&table);
    assert(handle_count(&table) == 0);
}

static void test_standard_handles(void) {
    handle_table_t table;
    handle_table_init_standard(&table);

    assert(handle_count(&table) == 3);

    capability_t cap;

    /* Stdin: Slot 0 must have read and transfer rights, but not write */
    assert(handle_lookup(&table, CAP_STDIN_HANDLE, CAP_RIGHT_READ, &cap) == 0);
    assert(cap.type == CAP_TYPE_CONSOLE);
    assert((cap.rights & CAP_RIGHT_TRANSFER) != 0);
    assert(handle_lookup(&table, CAP_STDIN_HANDLE, CAP_RIGHT_WRITE, &cap) == -EPERM);

    /* Stdout: Slot 1 must have write and transfer rights, but not read */
    assert(handle_lookup(&table, CAP_STDOUT_HANDLE, CAP_RIGHT_WRITE, &cap) == 0);
    assert(cap.type == CAP_TYPE_CONSOLE);
    assert((cap.rights & CAP_RIGHT_TRANSFER) != 0);
    assert(handle_lookup(&table, CAP_STDOUT_HANDLE, CAP_RIGHT_READ, &cap) == -EPERM);

    /* Stderr: Slot 2 must have write and transfer rights, but not read */
    assert(handle_lookup(&table, CAP_STDERR_HANDLE, CAP_RIGHT_WRITE, &cap) == 0);
    assert(cap.type == CAP_TYPE_CONSOLE);
    assert((cap.rights & CAP_RIGHT_TRANSFER) != 0);
    assert(handle_lookup(&table, CAP_STDERR_HANDLE, CAP_RIGHT_READ, &cap) == -EPERM);

    /* Unallocated Slot 3 */
    assert(handle_lookup(&table, 3, CAP_RIGHT_NONE, &cap) == -EBADF);

    handle_table_destroy(&table);
}

static void test_handle_allocation_and_lookup(void) {
    handle_table_t table;
    handle_table_init(&table);

    capability_t cap1 = {
        .type = CAP_TYPE_MEMORY,
        .rights = CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_MAP | CAP_RIGHT_TRANSFER,
        .object = (void *)0xdeadbeef
    };

    handle_t h1 = handle_allocate(&table, cap1);
    assert(h1 == 0);
    assert(handle_count(&table) == 1);

    capability_t lookup_cap;
    assert(handle_lookup(&table, h1, CAP_RIGHT_READ, &lookup_cap) == 0);
    assert(lookup_cap.type == CAP_TYPE_MEMORY);
    assert(lookup_cap.object == (void *)0xdeadbeef);

    /* Combined rights lookup */
    assert(handle_lookup(&table, h1, CAP_RIGHT_READ | CAP_RIGHT_WRITE, &lookup_cap) == 0);

    /* Missing rights must fail-closed with -EPERM */
    assert(handle_lookup(&table, h1, CAP_RIGHT_EXEC, &lookup_cap) == -EPERM);
    assert(handle_lookup(&table, h1, CAP_RIGHT_READ | CAP_RIGHT_EXEC, &lookup_cap) == -EPERM);

    /* Out of bounds and negative handles must fail with -EBADF */
    assert(handle_lookup(&table, -1, CAP_RIGHT_READ, &lookup_cap) == -EBADF);
    assert(handle_lookup(&table, CAP_MAX_HANDLES, CAP_RIGHT_READ, &lookup_cap) == -EBADF);
    assert(handle_lookup(&table, 100, CAP_RIGHT_READ, &lookup_cap) == -EBADF);

    handle_table_destroy(&table);
}

static void test_handle_exact_allocation(void) {
    handle_table_t table;
    handle_table_init(&table);

    capability_t cap = {
        .type = CAP_TYPE_CHANNEL,
        .rights = CAP_RIGHT_READ | CAP_RIGHT_WRITE,
        .object = NULL
    };

    handle_t h = handle_allocate_exact(&table, 5, cap);
    assert(h == 5);
    assert(handle_count(&table) == 1);

    /* Slot 5 is occupied; re-allocating exact slot 5 must return -EBUSY */
    assert(handle_allocate_exact(&table, 5, cap) == -EBUSY);

    /* Invalid handle bounds */
    assert(handle_allocate_exact(&table, -1, cap) == -EINVAL);
    assert(handle_allocate_exact(&table, CAP_MAX_HANDLES, cap) == -EINVAL);

    handle_table_destroy(&table);
}

static void test_handle_revocation(void) {
    handle_table_t table;
    handle_table_init(&table);

    capability_t cap = {
        .type = CAP_TYPE_PROCESS,
        .rights = CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_INSPECT,
        .object = (void *)0x2000
    };

    handle_t h = handle_allocate(&table, cap);
    assert(h >= 0);

    /* Verify initial rights */
    assert(handle_lookup(&table, h, CAP_RIGHT_WRITE, NULL) == 0);
    assert(handle_lookup(&table, h, CAP_RIGHT_READ, NULL) == 0);

    /* Revoke WRITE right */
    assert(handle_revoke(&table, h, CAP_RIGHT_WRITE) == 0);

    /* Write right must now be denied with -EPERM */
    assert(handle_lookup(&table, h, CAP_RIGHT_WRITE, NULL) == -EPERM);

    /* Read right still remains active */
    assert(handle_lookup(&table, h, CAP_RIGHT_READ, NULL) == 0);

    /* Revoke all remaining rights: strips remaining rights and closes the handle */
    assert(handle_revoke(&table, h, CAP_RIGHT_READ | CAP_RIGHT_INSPECT) == 0);

    /* Handle is now completely closed */
    assert(handle_lookup(&table, h, CAP_RIGHT_NONE, NULL) == -EBADF);
    assert(handle_count(&table) == 0);

    handle_table_destroy(&table);
}

static void test_handle_close(void) {
    handle_table_t table;
    handle_table_init(&table);

    capability_t cap = {
        .type = CAP_TYPE_MEMORY,
        .rights = CAP_RIGHT_ALL,
        .object = NULL
    };

    handle_t h0 = handle_allocate(&table, cap);
    handle_t h1 = handle_allocate(&table, cap);
    assert(h0 == 0);
    assert(h1 == 1);
    assert(handle_count(&table) == 2);

    /* Close slot 0 */
    assert(handle_close(&table, h0) == 0);
    assert(handle_count(&table) == 1);

    /* Second close on slot 0 must return -EBADF */
    assert(handle_close(&table, h0) == -EBADF);

    /* Next allocation should reuse the lowest freed slot (0) */
    handle_t h_new = handle_allocate(&table, cap);
    assert(h_new == 0);
    assert(handle_count(&table) == 2);

    handle_table_destroy(&table);
}

static void test_table_cloning_and_transfer(void) {
    handle_table_t parent;
    handle_table_init(&parent);

    capability_t transferable_cap = {
        .type = CAP_TYPE_CHANNEL,
        .rights = CAP_RIGHT_READ | CAP_RIGHT_TRANSFER,
        .object = (void *)0x5000
    };

    capability_t local_cap = {
        .type = CAP_TYPE_PROCESS,
        .rights = CAP_RIGHT_READ | CAP_RIGHT_WRITE, /* No CAP_RIGHT_TRANSFER */
        .object = (void *)0x6000
    };

    handle_t h_trans = handle_allocate(&parent, transferable_cap);
    handle_t h_local = handle_allocate(&parent, local_cap);

    assert(h_trans == 0);
    assert(h_local == 1);
    assert(handle_count(&parent) == 2);

    /* Clone into child table */
    handle_table_t child;
    assert(handle_table_clone(&child, &parent) == 0);

    /* Only the transferable capability should be present in the child table */
    assert(handle_count(&child) == 1);

    capability_t cap_out;
    assert(handle_lookup(&child, h_trans, CAP_RIGHT_READ, &cap_out) == 0);
    assert(cap_out.type == CAP_TYPE_CHANNEL);
    assert(cap_out.object == (void *)0x5000);

    /* The non-transferable capability must not exist in child */
    assert(handle_lookup(&child, h_local, CAP_RIGHT_NONE, &cap_out) == -EBADF);

    handle_table_destroy(&parent);
    handle_table_destroy(&child);
}

static void test_table_exhaustion(void) {
    handle_table_t table;
    handle_table_init(&table);

    capability_t cap = {
        .type = CAP_TYPE_CONSOLE,
        .rights = CAP_RIGHT_READ,
        .object = NULL
    };

    /* Fill all 256 slots */
    for (size_t i = 0; i < CAP_MAX_HANDLES; i++) {
        handle_t h = handle_allocate(&table, cap);
        assert(h == (handle_t)i);
    }
    assert(handle_count(&table) == CAP_MAX_HANDLES);

    /* Table is now saturated; next allocation must return -ENFILE */
    assert(handle_allocate(&table, cap) == -ENFILE);

    /* Free one slot and verify reallocation succeeds */
    assert(handle_close(&table, 42) == 0);
    assert(handle_count(&table) == CAP_MAX_HANDLES - 1);

    handle_t h_realloc = handle_allocate(&table, cap);
    assert(h_realloc == 42);
    assert(handle_count(&table) == CAP_MAX_HANDLES);

    handle_table_destroy(&table);
}

static void test_null_safety(void) {
    capability_t cap = { .type = CAP_TYPE_CONSOLE, .rights = CAP_RIGHT_READ, .object = NULL };

    handle_table_init(NULL);
    handle_table_init_standard(NULL);
    handle_table_destroy(NULL);
    assert(handle_table_clone(NULL, NULL) == -EINVAL);
    assert(handle_allocate(NULL, cap) == -EINVAL);
    assert(handle_allocate_exact(NULL, 0, cap) == -EINVAL);
    assert(handle_lookup(NULL, 0, CAP_RIGHT_READ, NULL) == -EINVAL);
    assert(handle_close(NULL, 0) == -EINVAL);
    assert(handle_revoke(NULL, 0, CAP_RIGHT_READ) == -EINVAL);
    assert(handle_count(NULL) == 0);
}

int main(void) {
    printf("[TEST] Running Capability & Handle Security Subsystem Tests...\n");

    test_handle_table_lifecycle();
    test_standard_handles();
    test_handle_allocation_and_lookup();
    test_handle_exact_allocation();
    test_handle_revocation();
    test_handle_close();
    test_table_cloning_and_transfer();
    test_table_exhaustion();
    test_null_safety();

    printf("[TEST] All 9 Capability Subsystem test suites PASSED.\n");
    return 0;
}
