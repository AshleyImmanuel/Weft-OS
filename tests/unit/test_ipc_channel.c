#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <assert.h>
#include "zefite/ipc.h"
#include "zefite/capability.h"
#include "zefite/syscall.h"
#include "zefite/process.h"
#include "zefite/thread.h"
#include "zefite/sched.h"
#include "zefite/timer.h"
#include "zefite/mm/aspace.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/heap.h"
#include "zefite/errno.h"

/* Serial stubs for host test execution */
void serial_puts(const char *str) { (void)str; }
void serial_put_hex(uint64_t val) { (void)val; }
void serial_put_dec(uint64_t val) { (void)val; }
void serial_write(const char *buf, size_t len) { (void)buf; (void)len; }
void pit_init(uint32_t frequency_hz) { (void)frequency_hz; }

#define MOCK_FRAMES 1024
static uint8_t host_phys_pool[MOCK_FRAMES * 4096] __attribute__((aligned(4096)));
static uint8_t host_bitmap[MOCK_FRAMES / 8];
static uint8_t host_heap_pool[256 * 1024] __attribute__((aligned(16)));

static void setup_test_environment(void) {
    pmm_init(host_bitmap, MOCK_FRAMES);
    pmm_set_base_address((uint64_t)host_phys_pool);
    for (int i = 1; i < MOCK_FRAMES; i++) {
        pmm_free_frame((uint64_t)host_phys_pool + (uint64_t)i * PAGE_SIZE);
    }
    kmalloc_init(host_heap_pool, sizeof(host_heap_pool));
    vmm_init();
    aspace_init_subsystem();
    timer_init(100);
    thread_init_subsystem();
    process_init_subsystem();
}

static void test_channel_create_and_destroy(void) {
    channel_endpoint_t *ep_a = NULL;
    channel_endpoint_t *ep_b = NULL;

    assert(channel_create_pair(&ep_a, &ep_b) == 0);
    assert(ep_a != NULL);
    assert(ep_b != NULL);

    assert(channel_endpoint_is_connected(ep_a) == true);
    assert(channel_endpoint_is_connected(ep_b) == true);
    assert(channel_endpoint_pending_count(ep_a) == 0);
    assert(channel_endpoint_pending_count(ep_b) == 0);

    /* Closing ep_a should disconnect peer ep_b */
    assert(channel_endpoint_close(ep_a) == 0);
    assert(channel_endpoint_is_connected(ep_b) == false);

    /* Closing ep_b finishes channel reclamation */
    assert(channel_endpoint_close(ep_b) == 0);
}

static void test_channel_send_and_recv_basic(void) {
    channel_endpoint_t *ep_a = NULL;
    channel_endpoint_t *ep_b = NULL;
    assert(channel_create_pair(&ep_a, &ep_b) == 0);

    process_t *kproc = process_get_kernel_process();

    zefite_msg_t send_msg;
    memset(&send_msg, 0, sizeof(send_msg));
    send_msg.opcode = 0x101;
    send_msg.flags = IPC_FLAG_NONE;
    const char *payload_text = "hello zefite ipc";
    send_msg.payload_size = strlen(payload_text) + 1;
    memcpy(send_msg.payload, payload_text, send_msg.payload_size);

    /* Send from A to B */
    assert(channel_send(ep_a, &send_msg, IPC_FLAG_NONE, kproc) == 0);
    assert(channel_endpoint_pending_count(ep_b) == 1);
    assert(channel_endpoint_pending_count(ep_a) == 0);

    /* Receive on B */
    zefite_msg_t recv_msg;
    memset(&recv_msg, 0, sizeof(recv_msg));
    assert(channel_recv(ep_b, &recv_msg, 0, kproc) == 0);

    assert(recv_msg.opcode == 0x101);
    assert(recv_msg.sender_pid == kproc->pid);
    assert(recv_msg.payload_size == send_msg.payload_size);
    assert(strcmp((const char *)recv_msg.payload, payload_text) == 0);
    assert(channel_endpoint_pending_count(ep_b) == 0);

    channel_endpoint_close(ep_a);
    channel_endpoint_close(ep_b);
}

static void test_channel_bidirectional_traffic(void) {
    channel_endpoint_t *ep_a = NULL;
    channel_endpoint_t *ep_b = NULL;
    assert(channel_create_pair(&ep_a, &ep_b) == 0);

    process_t *kproc = process_get_kernel_process();

    zefite_msg_t msg_a2b;
    memset(&msg_a2b, 0, sizeof(msg_a2b));
    msg_a2b.opcode = 1;
    msg_a2b.payload_size = 4;
    memcpy(msg_a2b.payload, "PING", 4);

    zefite_msg_t msg_b2a;
    memset(&msg_b2a, 0, sizeof(msg_b2a));
    msg_b2a.opcode = 2;
    msg_b2a.payload_size = 4;
    memcpy(msg_b2a.payload, "PONG", 4);

    assert(channel_send(ep_a, &msg_a2b, IPC_FLAG_NONE, kproc) == 0);
    assert(channel_send(ep_b, &msg_b2a, IPC_FLAG_NONE, kproc) == 0);

    zefite_msg_t out_b;
    assert(channel_recv(ep_b, &out_b, 0, kproc) == 0);
    assert(memcmp(out_b.payload, "PING", 4) == 0);

    zefite_msg_t out_a;
    assert(channel_recv(ep_a, &out_a, 0, kproc) == 0);
    assert(memcmp(out_a.payload, "PONG", 4) == 0);

    channel_endpoint_close(ep_a);
    channel_endpoint_close(ep_b);
}

static void test_channel_peer_disconnection(void) {
    channel_endpoint_t *ep_a = NULL;
    channel_endpoint_t *ep_b = NULL;
    assert(channel_create_pair(&ep_a, &ep_b) == 0);

    process_t *kproc = process_get_kernel_process();

    zefite_msg_t send_msg;
    memset(&send_msg, 0, sizeof(send_msg));
    send_msg.opcode = 0xAA;
    send_msg.payload_size = 4;
    memcpy(send_msg.payload, "data", 4);

    assert(channel_send(ep_a, &send_msg, IPC_FLAG_NONE, kproc) == 0);

    /* Close sender endpoint */
    assert(channel_endpoint_close(ep_a) == 0);

    /* Receiver can still read already-queued message */
    zefite_msg_t recv_msg;
    assert(channel_recv(ep_b, &recv_msg, 0, kproc) == 0);
    assert(recv_msg.opcode == 0xAA);

    /* After queue drains, subsequent receive returns -EPIPE */
    assert(channel_recv(ep_b, &recv_msg, 0, kproc) == -EPIPE);

    /* Attempting to send on disconnected endpoint returns -EPIPE */
    assert(channel_send(ep_b, &send_msg, IPC_FLAG_NONE, kproc) == -EPIPE);

    channel_endpoint_close(ep_b);
}

static void test_channel_queue_capacity_limit(void) {
    channel_endpoint_t *ep_a = NULL;
    channel_endpoint_t *ep_b = NULL;
    assert(channel_create_pair(&ep_a, &ep_b) == 0);

    process_t *kproc = process_get_kernel_process();

    zefite_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.payload_size = 1;

    /* Saturate queue (16 items) */
    for (size_t i = 0; i < IPC_CHANNEL_QUEUE_CAPACITY; i++) {
        msg.opcode = (uint32_t)i;
        assert(channel_send(ep_a, &msg, IPC_FLAG_NONE, kproc) == 0);
    }
    assert(channel_endpoint_pending_count(ep_b) == IPC_CHANNEL_QUEUE_CAPACITY);

    /* 17th message must fail with -EAGAIN */
    assert(channel_send(ep_a, &msg, IPC_FLAG_NONE, kproc) == -EAGAIN);

    /* Consume one message */
    zefite_msg_t out;
    assert(channel_recv(ep_b, &out, 0, kproc) == 0);
    assert(out.opcode == 0);

    /* Now send succeeds */
    msg.opcode = 999;
    assert(channel_send(ep_a, &msg, IPC_FLAG_NONE, kproc) == 0);

    channel_endpoint_close(ep_a);
    channel_endpoint_close(ep_b);
}

static void test_channel_capability_transfer(void) {
    channel_endpoint_t *ep_a = NULL;
    channel_endpoint_t *ep_b = NULL;
    assert(channel_create_pair(&ep_a, &ep_b) == 0);

    process_t *kproc = process_get_kernel_process();

    /* Allocate a transferable memory capability in kproc */
    capability_t mem_cap = {
        .type = CAP_TYPE_MEMORY,
        .rights = CAP_RIGHT_READ | CAP_RIGHT_TRANSFER,
        .object = (void *)0x80001000
    };
    handle_t mem_h = handle_allocate(&kproc->handles, mem_cap);
    assert(mem_h >= 0);

    zefite_msg_t send_msg;
    memset(&send_msg, 0, sizeof(send_msg));
    send_msg.opcode = 0x55;
    send_msg.handle_count = 1;
    send_msg.handles[0] = mem_h;

    assert(channel_send(ep_a, &send_msg, IPC_FLAG_NONE, kproc) == 0);

    zefite_msg_t recv_msg;
    assert(channel_recv(ep_b, &recv_msg, 0, kproc) == 0);
    assert(recv_msg.handle_count == 1);
    handle_t transferred_h = recv_msg.handles[0];
    assert(transferred_h >= 0);

    /* Verify transferred capability rights in receiver table */
    capability_t looked_up;
    assert(handle_lookup(&kproc->handles, transferred_h, CAP_RIGHT_READ, &looked_up) == 0);
    assert(looked_up.type == CAP_TYPE_MEMORY);
    assert(looked_up.object == (void *)0x80001000);

    /* Transferred cap does NOT have write rights */
    assert(handle_lookup(&kproc->handles, transferred_h, CAP_RIGHT_WRITE, &looked_up) == -EPERM);

    handle_close(&kproc->handles, mem_h);
    handle_close(&kproc->handles, transferred_h);
    channel_endpoint_close(ep_a);
    channel_endpoint_close(ep_b);
}

static void test_channel_syscall_roundtrip(void) {
    /* Create user buffer for endpoints array in user space range */
    handle_t user_endpoints[2] = { INVALID_HANDLE, INVALID_HANDLE };

    int64_t create_rc = syscall_dispatch(SYS_channel_create, (uint64_t)user_endpoints, 0, 0, 0, 0, 0);
    assert(create_rc == 0);
    assert(user_endpoints[0] >= 0);
    assert(user_endpoints[1] >= 0);
    assert(user_endpoints[0] != user_endpoints[1]);

    handle_t h_a = user_endpoints[0];
    handle_t h_b = user_endpoints[1];

    /* Prepare message to send */
    zefite_msg_t send_msg;
    memset(&send_msg, 0, sizeof(send_msg));
    send_msg.opcode = 0x77;
    const char *greet = "Syscall IPC test";
    send_msg.payload_size = strlen(greet) + 1;
    memcpy(send_msg.payload, greet, send_msg.payload_size);

    /* SYS_channel_send on h_a */
    int64_t send_rc = syscall_dispatch(SYS_channel_send, (uint64_t)h_a, (uint64_t)&send_msg, 0, 0, 0, 0);
    assert(send_rc == 0);

    /* SYS_channel_recv on h_b */
    zefite_msg_t recv_msg;
    memset(&recv_msg, 0, sizeof(recv_msg));
    int64_t recv_rc = syscall_dispatch(SYS_channel_recv, (uint64_t)h_b, (uint64_t)&recv_msg, 0, 0, 0, 0);
    assert(recv_rc == 0);
    assert(recv_msg.opcode == 0x77);
    assert(strcmp((const char *)recv_msg.payload, greet) == 0);

    /* Close both endpoints via SYS_close */
    assert(syscall_dispatch(SYS_close, (uint64_t)h_a, 0, 0, 0, 0, 0) == 0);
    assert(syscall_dispatch(SYS_close, (uint64_t)h_b, 0, 0, 0, 0, 0) == 0);

    /* Double close must return -EBADF */
    assert(syscall_dispatch(SYS_close, (uint64_t)h_a, 0, 0, 0, 0, 0) == -EBADF);
}

int main(void) {
    printf("[TEST] Running IPC Channel & Message Subsystem Tests (Phase P07)...\n");

    setup_test_environment();

    test_channel_create_and_destroy();
    test_channel_send_and_recv_basic();
    test_channel_bidirectional_traffic();
    test_channel_peer_disconnection();
    test_channel_queue_capacity_limit();
    test_channel_capability_transfer();
    test_channel_syscall_roundtrip();

    printf("[TEST] All 7 IPC Channel test suites PASSED successfully!\n");
    return 0;
}
