#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <assert.h>
#include "zefite/ipc.h"
#include "zefite/capability.h"
#include "zefite/syscall.h"
#include "zefite/socket.h"
#include "zefite/vfs.h"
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

static void test_channel_endpoint_clone_transfer_and_revoke_lifetime(void) {
    vfs_init();
    socket_subsystem_init();

    process_t *p1 = process_create("cp01_p1", NULL, NULL);
    process_t *p2 = process_create("cp01_p2", NULL, NULL);
    process_t *p3 = process_create("cp01_p3", NULL, NULL);
    assert(p1 != NULL && p2 != NULL && p3 != NULL);

    /* 1. Channel endpoint cloned, queued, revoked, and closed in distinct orders */
    channel_endpoint_t *x_a = NULL;
    channel_endpoint_t *x_b = NULL;
    assert(channel_create_pair(&x_a, &x_b) == 0);
    assert(channel_endpoint_get_ref_count(x_a) == 1);

    capability_t x_cap = {
        .type = CAP_TYPE_CHANNEL,
        .rights = CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_TRANSFER,
        .object = x_a
    };
    handle_t h_p1 = handle_allocate(&p1->handles, x_cap);
    assert(h_p1 >= 0);

    handle_table_t cloned;
    assert(handle_table_clone(&cloned, &p1->handles) == 0);
    assert(channel_endpoint_get_ref_count(x_a) == 2);
    assert(channel_endpoint_is_connected(x_b) == true);

    /* Closing one clone preserves remaining owner and peer connectivity */
    assert(handle_close(&p1->handles, h_p1) == 0);
    assert(channel_endpoint_get_ref_count(x_a) == 1);
    assert(channel_endpoint_is_connected(x_b) == true);

    /* Move cloned handle into p2 and transfer x_a over transport channel (t_a -> t_b) */
    handle_t h_p2 = handle_allocate(&p2->handles, x_cap);
    assert(h_p2 >= 0);
    assert(channel_endpoint_ref(x_a) == 0);
    assert(channel_endpoint_get_ref_count(x_a) == 2);
    handle_table_destroy(&cloned);
    assert(channel_endpoint_get_ref_count(x_a) == 1);

    channel_endpoint_t *t_a = NULL;
    channel_endpoint_t *t_b = NULL;
    assert(channel_create_pair(&t_a, &t_b) == 0);

    zefite_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.opcode = 0x55;
    msg.handle_count = 1;
    msg.handles[0] = h_p2;
    assert(channel_send(t_a, &msg, IPC_FLAG_NONE, p2) == 0);
    assert(channel_endpoint_get_ref_count(x_a) == 2);

    /* Full revocation in p2 drops p2's ref, while queued entry retains x_a */
    assert(handle_revoke(&p2->handles, h_p2, CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_TRANSFER) == 0);
    assert(channel_endpoint_get_ref_count(x_a) == 1);
    assert(channel_endpoint_is_connected(x_b) == true);

    /* Receiving in p3 moves queued ownership into p3; closing p3 disconnects x_b */
    zefite_msg_t rx;
    memset(&rx, 0, sizeof(rx));
    assert(channel_recv(t_b, &rx, 0, p3) == 0);
    assert(rx.handle_count == 1 && rx.handles[0] >= 0);
    assert(channel_endpoint_get_ref_count(x_a) == 1);
    assert(channel_endpoint_is_connected(x_b) == true);

    assert(handle_close(&p3->handles, rx.handles[0]) == 0);
    assert(channel_endpoint_is_connected(x_b) == false);
    assert(channel_endpoint_close(x_b) == 0);

    /* 2. Queued capability released when unread receiver endpoint closes */
    channel_endpoint_t *q_a = NULL;
    channel_endpoint_t *q_b = NULL;
    assert(channel_create_pair(&q_a, &q_b) == 0);
    capability_t q_cap = {
        .type = CAP_TYPE_CHANNEL,
        .rights = CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_TRANSFER,
        .object = q_a
    };
    handle_t h_q = handle_allocate(&p2->handles, q_cap);
    assert(h_q >= 0);
    msg.handles[0] = h_q;
    assert(channel_send(t_a, &msg, IPC_FLAG_NONE, p2) == 0);
    assert(channel_endpoint_get_ref_count(q_a) == 2);
    assert(handle_close(&p2->handles, h_q) == 0);
    assert(channel_endpoint_get_ref_count(q_a) == 1);
    assert(channel_endpoint_is_connected(q_b) == true);

    assert(channel_endpoint_close(t_b) == 0);
    assert(channel_endpoint_is_connected(q_b) == false);
    assert(channel_endpoint_close(q_b) == 0);
    assert(channel_endpoint_close(t_a) == 0);

    /* 3. Socket capability clone + final revoke lifetime */
    zefite_socket_t *sock = NULL;
    assert(socket_create(AF_INET, SOCK_DGRAM, 0, &sock) == EOK);
    assert(socket_get_ref_count(sock) == 1);

    capability_t sock_cap = {
        .type = CAP_TYPE_SOCKET,
        .rights = CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_TRANSFER,
        .object = sock
    };
    handle_t h_s = handle_allocate(&p1->handles, sock_cap);
    assert(h_s >= 0);
    handle_table_t sock_clone;
    assert(handle_table_clone(&sock_clone, &p1->handles) == 0);
    assert(socket_get_ref_count(sock) == 2);
    assert(handle_close(&p1->handles, h_s) == 0);
    assert(sock->active == true);
    assert(socket_get_ref_count(sock) == 1);
    assert(handle_revoke(&sock_clone, h_s, CAP_RIGHT_READ | CAP_RIGHT_WRITE | CAP_RIGHT_TRANSFER) == 0);
    assert(sock->active == false);
    handle_table_destroy(&sock_clone);

    process_destroy(p1);
    process_destroy(p2);
    process_destroy(p3);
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
    test_channel_endpoint_clone_transfer_and_revoke_lifetime();

    printf("[TEST] All 8 IPC Channel test suites PASSED successfully!\n");
    return 0;
}
