#include "zefite/net/net.h"

/* Modular Network Subsystem Initialization */
int net_subsystem_init(void) {
    /* 1. Initialize Layer 2 Ethernet Frame Dispatch Registry */
    eth_registry_init(eth_get_default_registry());

    /* 2. Initialize Address Resolution Protocol Table and Handlers */
    arp_init();

    /* 3. Initialize IPv4 Routing Table and Layer 4 Dispatch Registry */
    ipv4_init();

    /* 4. Initialize Internet Control Message Protocol Engine */
    icmp_init();

    /* 5. Initialize User Datagram Protocol Engine and Socket Table */
    udp_init();

    /* 6. Initialize Transmission Control Protocol Engine and TCB Table */
    tcp_init();

    /* 7. Initialize Unified Socket Subsystem */
    socket_subsystem_init();

    /* 8. Initialize Domain Name System Resolver */
    dns_resolver_init(dns_get_default_resolver());

    /* 9. Initialize Dynamic Host Configuration Protocol Client */
    dhcp_client_init(dhcp_get_default_client(), NULL);

    /* 10. Initialize Network Service Daemon */
    netd_init();

    return EOK;
}
