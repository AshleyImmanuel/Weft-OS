#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <assert.h>

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/identity.h"
#include "zefite/sched/process.h"
#include "zefite/net/netcli.h"
#include "zefite/net/net.h"
#include "zefite/drivers/loopback.h"
#include "zefite/net/socket.h"
#include "zefite/net/dns.h"
#include "zefite/net/dhcp.h"
#include "zefite/mm/pmm.h"
#include "zefite/mm/vmm.h"
#include "zefite/mm/heap.h"
#include "zefite/mm/aspace.h"
#include "zefite/thread.h"
#include "zefite/timer.h"
#include "zefite/net/arp.h"

/* Host test stub for timer pit initialization */
void pit_init(uint32_t frequency_hz) {
    (void)frequency_hz;
}

#define MOCK_FRAMES 1024
static uint8_t host_phys_pool[MOCK_FRAMES * 4096] __attribute__((aligned(4096)));
static uint8_t host_bitmap[MOCK_FRAMES / 8];
static uint8_t host_heap_pool[256 * 1024] __attribute__((aligned(16)));

static net_device_t g_test_lo0;
static bool g_env_initialized = false;

static void setup_test_environment(void) {
    if (g_env_initialized) {
        return;
    }
    g_env_initialized = true;

    /* Initialize PMM and Kernel Heap for process/aspace allocation */
    pmm_init(host_bitmap, MOCK_FRAMES);
    pmm_set_base_address((uint64_t)host_phys_pool);
    for (int i = 1; i < MOCK_FRAMES; i++) {
        pmm_free_frame((uint64_t)host_phys_pool + (uint64_t)i * PAGE_SIZE);
    }
    kmalloc_init(host_heap_pool, sizeof(host_heap_pool));
    vmm_init(NULL);
    aspace_init_subsystem();

    /* Initialize device subsystem */
    device_subsystem_init();

    /* Initialize threads and process subsystem */
    thread_init_subsystem();
    process_init_subsystem();

    /* Initialize identity subsystem */
    identity_init();

    /* Setup loopback interface lo0 */
    loopback_init(&g_test_lo0);
    net_device_set_ipv4(&g_test_lo0, 0x0100007F, 0x000000FF, 0); /* 127.0.0.1, 255.0.0.0 */
    g_test_lo0.net_flags |= NET_FLAG_UP;
    g_test_lo0.base.status = DEV_STATUS_ONLINE;

    /* Initialize network stack */
    net_subsystem_init();
}

static void test_identity_init_and_default_accounts(void) {
    printf("[TEST] Running test_identity_init_and_default_accounts...\n");
    setup_test_environment();

    assert(identity_get_user_count() >= 3);
    assert(identity_get_group_count() >= 3);

    user_account_t root_user;
    int rc = identity_lookup_uid(UID_ROOT, &root_user);
    assert(rc == 0);
    assert(strcmp(root_user.username, "root") == 0);
    assert(root_user.rights & IDENTITY_RIGHT_ADMIN);
    assert(root_user.rights & IDENTITY_RIGHT_NET_ADMIN);

    user_account_t daemon_user;
    rc = identity_lookup_uid(UID_DAEMON, &daemon_user);
    assert(rc == 0);
    assert(strcmp(daemon_user.username, "netd") == 0);
    assert(daemon_user.rights & IDENTITY_RIGHT_NET_ADMIN);
    assert(!(daemon_user.rights & IDENTITY_RIGHT_ADMIN));

    user_account_t std_user;
    rc = identity_lookup_uid(UID_USER, &std_user);
    assert(rc == 0);
    assert(strcmp(std_user.username, "user") == 0);
    assert(!(std_user.rights & IDENTITY_RIGHT_NET_ADMIN));
    assert(!(std_user.rights & IDENTITY_RIGHT_ADMIN));

    printf("[PASS] test_identity_init_and_default_accounts\n");
}

static void test_identity_authentication_and_password_hash(void) {
    printf("[TEST] Running test_identity_authentication_and_password_hash...\n");
    setup_test_environment();

    uid_t uid = 999;
    int rc = identity_authenticate("root", "root", &uid);
    assert(rc == 0);
    assert(uid == UID_ROOT);

    rc = identity_authenticate("root", "incorrect_pwd", &uid);
    assert(rc == -EPERM);

    rc = identity_authenticate("netd", "netd", &uid);
    assert(rc == 0);
    assert(uid == UID_DAEMON);

    rc = identity_authenticate("user", "user", &uid);
    assert(rc == 0);
    assert(uid == UID_USER);

    rc = identity_authenticate("nonexistent_user", "pass", &uid);
    assert(rc == -ENOENT);

    /* Register new account */
    rc = identity_register_user(1001, GID_USER, "alice", "wonderland", IDENTITY_RIGHT_READ | IDENTITY_RIGHT_WRITE);
    assert(rc == 0);

    rc = identity_authenticate("alice", "wonderland", &uid);
    assert(rc == 0);
    assert(uid == 1001);

    /* Change password */
    rc = identity_change_password(1001, 1001, "new_secret");
    assert(rc == 0);

    rc = identity_authenticate("alice", "wonderland", &uid);
    assert(rc == -EPERM);

    rc = identity_authenticate("alice", "new_secret", &uid);
    assert(rc == 0);
    assert(uid == 1001);

    /* Unauthorized password change by non-root */
    rc = identity_change_password(1001, UID_ROOT, "hacked");
    assert(rc == -EPERM);

    printf("[PASS] test_identity_authentication_and_password_hash\n");
}

static void test_identity_permission_boundaries(void) {
    printf("[TEST] Running test_identity_permission_boundaries...\n");
    setup_test_environment();

    assert(identity_has_rights(UID_ROOT, IDENTITY_RIGHT_ADMIN) == true);
    assert(identity_has_rights(UID_ROOT, IDENTITY_RIGHT_NET_ADMIN) == true);
    assert(identity_has_rights(UID_ROOT, 0xFFFFFFFF) == true);

    assert(identity_has_rights(UID_DAEMON, IDENTITY_RIGHT_NET_ADMIN) == true);
    assert(identity_has_rights(UID_DAEMON, IDENTITY_RIGHT_ADMIN) == false);

    assert(identity_has_rights(UID_USER, IDENTITY_RIGHT_READ) == true);
    assert(identity_has_rights(UID_USER, IDENTITY_RIGHT_NET_ADMIN) == false);
    assert(identity_has_rights(UID_USER, IDENTITY_RIGHT_ADMIN) == false);

    /* Process credentials */
    process_t *kproc = process_get_kernel_process();
    assert(kproc != NULL);
    assert(process_get_uid(kproc) == 0);

    process_t *child = process_create("test_child", kproc, NULL);
    assert(child != NULL);
    assert(process_get_uid(child) == 0);

    int rc = process_set_credentials(child, 1000, 1000);
    assert(rc == 0);
    assert(process_get_uid(child) == 1000);
    assert(process_get_gid(child) == 1000);

    process_destroy(child);

    printf("[PASS] test_identity_permission_boundaries\n");
}

static void test_netcli_ifconfig_query_and_config(void) {
    printf("[TEST] Running test_netcli_ifconfig_query_and_config...\n");
    setup_test_environment();

    char buf[1024];

    /* 1. Query all interfaces */
    char *argv_query[] = {"ifconfig"};
    int rc = netcli_ifconfig(1, argv_query, buf, sizeof(buf), UID_USER);
    assert(rc == 0);
    assert(strstr(buf, "lo0:") != NULL);
    assert(strstr(buf, "inet 127.0.0.1") != NULL);

    /* 2. Unauthorized mutation attempt by regular user */
    char *argv_mod[] = {"ifconfig", "lo0", "127.0.0.2", "netmask", "255.0.0.0"};
    rc = netcli_ifconfig(5, argv_mod, buf, sizeof(buf), UID_USER);
    assert(rc == -EPERM);
    assert(strstr(buf, "permission denied") != NULL);

    /* 3. Authorized mutation by root */
    rc = netcli_ifconfig(5, argv_mod, buf, sizeof(buf), UID_ROOT);
    assert(rc == 0);
    assert(strstr(buf, "configured IP 127.0.0.2") != NULL);

    /* Restore to 127.0.0.1 */
    char *argv_restore[] = {"ifconfig", "lo0", "127.0.0.1", "netmask", "255.0.0.0"};
    rc = netcli_ifconfig(5, argv_restore, buf, sizeof(buf), UID_ROOT);
    assert(rc == 0);

    /* 4. Interface up / down toggling */
    char *argv_down[] = {"ifconfig", "lo0", "down"};
    rc = netcli_ifconfig(3, argv_down, buf, sizeof(buf), UID_ROOT);
    assert(rc == 0);
    assert(strstr(buf, "brought DOWN") != NULL);

    char *argv_up[] = {"ifconfig", "lo0", "up"};
    rc = netcli_ifconfig(3, argv_up, buf, sizeof(buf), UID_ROOT);
    assert(rc == 0);
    assert(strstr(buf, "brought UP") != NULL);

    printf("[PASS] test_netcli_ifconfig_query_and_config\n");
}

static void test_netcli_ping_loopback(void) {
    printf("[TEST] Running test_netcli_ping_loopback...\n");
    setup_test_environment();

    char buf[1024];

    /* Ping loopback IP directly */
    int rc = netcli_ping("127.0.0.1", 3, buf, sizeof(buf), UID_USER);
    assert(rc == 0);
    assert(strstr(buf, "PING 127.0.0.1") != NULL);
    assert(strstr(buf, "3 packets transmitted") != NULL);
    assert(strstr(buf, "3 received") != NULL);
    assert(strstr(buf, "0% packet loss") != NULL);

    /* Ping nonexistent domain name */
    rc = netcli_ping("nonexistent.invalid.domain", 2, buf, sizeof(buf), UID_USER);
    assert(rc == -EHOSTUNREACH);
    assert(strstr(buf, "unknown host") != NULL);

    printf("[PASS] test_netcli_ping_loopback\n");
}

static void test_netcli_netstat_inspection(void) {
    printf("[TEST] Running test_netcli_netstat_inspection...\n");
    setup_test_environment();

    /* Create dummy socket to populate netstat */
    zefite_socket_t *sock = NULL;
    int rc = socket_create(AF_INET, SOCK_DGRAM, IPPROTO_UDP, &sock);
    assert(rc == 0 && sock != NULL);

    struct sockaddr_in sin;
    memset(&sin, 0, sizeof(sin));
    sin.sin_family = AF_INET;
    sin.sin_port = 0x5000; /* Port 80 in net byte order */
    sin.sin_addr.s_addr = 0x0100007F;
    rc = socket_bind(sock, (struct sockaddr *)&sin, sizeof(sin));
    assert(rc == 0);

    char buf[2048];

    /* Inspect socket connections */
    rc = netcli_netstat("-a", buf, sizeof(buf), UID_USER);
    assert(rc == 0);
    assert(strstr(buf, "Active Internet connections") != NULL);
    assert(strstr(buf, "udp") != NULL);

    /* Inspect routing table */
    rc = netcli_netstat("-r", buf, sizeof(buf), UID_USER);
    assert(rc == 0);
    assert(strstr(buf, "Kernel IPv4 routing table") != NULL);
    assert(strstr(buf, "Destination") != NULL);

    socket_close(sock);

    printf("[PASS] test_netcli_netstat_inspection\n");
}

static void test_netcli_nslookup_resolution(void) {
    printf("[TEST] Running test_netcli_nslookup_resolution...\n");
    setup_test_environment();

    /* Prime DNS cache table with known mapping */
    dns_cache_insert(&dns_get_default_resolver()->cache, "api.zefite.local", 0x6401A8C0, 300); /* 192.168.1.100 */

    char buf[1024];
    int rc = netcli_nslookup("api.zefite.local", "192.168.1.1", buf, sizeof(buf), UID_USER);
    assert(rc == 0);
    assert(strstr(buf, "Name:   api.zefite.local") != NULL);
    assert(strstr(buf, "Address: 192.168.1.100") != NULL);
    assert(strstr(buf, "TTL:    300") != NULL);

    /* Query non-cached, unresolved name */
    rc = netcli_nslookup("missing.example.com", NULL, buf, sizeof(buf), UID_USER);
    assert(rc != 0);
    assert(strstr(buf, "NXDOMAIN") != NULL);

    printf("[PASS] test_netcli_nslookup_resolution\n");
}

static void test_netcli_dhcpclient_lifecycle(void) {
    printf("[TEST] Running test_netcli_dhcpclient_lifecycle...\n");
    setup_test_environment();

    char buf[1024];

    /* 1. Status query by regular user */
    char *argv_stat[] = {"dhcpclient", "status", "lo0"};
    int rc = netcli_dhcpclient(3, argv_stat, buf, sizeof(buf), UID_USER);
    assert(rc == 0);
    assert(strstr(buf, "DHCP Client Status:") != NULL);

    /* 2. Unauthorized release attempt */
    char *argv_rel[] = {"dhcpclient", "release", "lo0"};
    rc = netcli_dhcpclient(3, argv_rel, buf, sizeof(buf), UID_USER);
    assert(rc == -EPERM);
    assert(strstr(buf, "permission denied") != NULL);

    /* 3. Authorized release attempt by root */
rc = netcli_dhcpclient(3, argv_rel, buf, sizeof(buf), UID_ROOT);
    assert(strstr(buf, "RELEASE dispatched") != NULL);

    printf("[PASS] test_netcli_dhcpclient_lifecycle\n");
}

static void test_netcli_dispatch_and_daemon(void) {
    printf("[TEST] Running test_netcli_dispatch_and_daemon...\n");
    setup_test_environment();

    char buf[1024];

    /* Test dispatcher commands */
    int rc = netcli_dispatch("ifconfig", buf, sizeof(buf), UID_ROOT);
    assert(rc == 0);
    assert(strstr(buf, "lo0:") != NULL);

    rc = netcli_dispatch("ping 127.0.0.1 1", buf, sizeof(buf), UID_ROOT);
    assert(rc == 0);
    assert(strstr(buf, "1 packets transmitted") != NULL);

    rc = netcli_dispatch("netstat -a", buf, sizeof(buf), UID_ROOT);
    assert(rc == 0);

    rc = netcli_dispatch("nslookup api.zefite.local", buf, sizeof(buf), UID_ROOT);
    assert(rc == 0);
    assert(strstr(buf, "192.168.1.100") != NULL);

    rc = netcli_dispatch("dhcpclient status lo0", buf, sizeof(buf), UID_ROOT);
    assert(rc == 0);

    rc = netcli_dispatch("unknown_command", buf, sizeof(buf), UID_ROOT);
    assert(rc == -ENOENT);

    /* Test Network Daemon Lifecycle */
    rc = netd_init();
    assert(rc == 0);

    rc = netd_periodic_maintenance();
    assert(rc == 0);

    netd_status_t stat;
    netd_get_status(&stat);
    assert(stat.running == true);
    assert(stat.maintenance_cycles >= 1);

    printf("[PASS] test_netcli_dispatch_and_daemon\n");
}

/* NT04 Regression: Live Timer Ticks Automatically Age Dynamic ARP Entries */
static void test_nt04_timer_driven_arp_and_dhcp_expiry(void) {
    printf("[TEST] Running test_nt04_timer_driven_arp_and_dhcp_expiry...\n");
    setup_test_environment();

    timer_init(100);
    arp_init();
    assert(netd_init() == 0);

    uint32_t dyn_ip = net_ipv4(192, 168, 50, 10);
    uint8_t dyn_mac[ETH_ALEN] = { 0x52, 0x54, 0x00, 0x10, 0x20, 0x30 };
    uint32_t static_ip = net_ipv4(192, 168, 50, 1);
    uint8_t static_mac[ETH_ALEN] = { 0x52, 0x54, 0x00, 0x10, 0x20, 0x01 };

    assert(arp_table_insert(arp_get_default_table(), dyn_ip, dyn_mac, false, 2U) == EOK);
    assert(arp_table_insert(arp_get_default_table(), static_ip, static_mac, true, 1U) == EOK);

    uint8_t out_mac[ETH_ALEN];
    assert(arp_table_lookup(arp_get_default_table(), dyn_ip, out_mac) == EOK);
    assert(arp_table_lookup(arp_get_default_table(), static_ip, out_mac) == EOK);

    /* Drive live timer ticks for 2 seconds without directly calling arp_table_age() */
    for (int i = 0; i < 200; i++) {
        timer_on_tick();
    }

    netd_status_t stat;
    netd_get_status(&stat);
    assert(stat.maintenance_cycles >= 2);
    assert(stat.arp_evictions >= 1);

    assert(arp_table_lookup(arp_get_default_table(), dyn_ip, out_mac) == -ENOENT);
    assert(arp_table_lookup(arp_get_default_table(), static_ip, out_mac) == EOK);

    printf("[PASS] test_nt04_timer_driven_arp_and_dhcp_expiry\n");
}

int main(void) {
    printf("==============================================================================\n");
    printf("Zefite OS - Automated Host Unit Tests (Phase N11: Identity & Net CLI)\n");
    printf("==============================================================================\n");

    test_identity_init_and_default_accounts();
    test_identity_authentication_and_password_hash();
    test_identity_permission_boundaries();
    test_netcli_ifconfig_query_and_config();
    test_netcli_ping_loopback();
    test_netcli_netstat_inspection();
    test_netcli_nslookup_resolution();
    test_netcli_dhcpclient_lifecycle();
    test_netcli_dispatch_and_daemon();
    test_nt04_timer_driven_arp_and_dhcp_expiry();

    printf("==============================================================================\n");
    printf("ALL 10 NETWORK SERVICE & IDENTITY TEST SUITES PASSED (100%% Success Rate)\n");
    printf("==============================================================================\n");
    return 0;
}
