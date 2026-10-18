#ifndef ZEFITE_NET_NETCLI_H
#define ZEFITE_NET_NETCLI_H

#include "zefite/types.h"
#include "zefite/identity.h"
#include "zefite/net/netdev.h"
#include "zefite/net/ipv4.h"
#include "zefite/net/icmp.h"
#include "zefite/net/dhcp.h"
#include "zefite/net/dns.h"
#include "zefite/net/diag.h"

/* Network CLI Utilities */
int netcli_ifconfig(int argc, char **argv, char *out_buf, size_t out_size, uid_t caller_uid);
int netcli_ping(const char *target, uint32_t count, char *out_buf, size_t out_size, uid_t caller_uid);
int netcli_netstat(const char *options, char *out_buf, size_t out_size, uid_t caller_uid);
int netcli_nslookup(const char *hostname, const char *server_override, char *out_buf, size_t out_size, uid_t caller_uid);
int netcli_dhcpclient(int argc, char **argv, char *out_buf, size_t out_size, uid_t caller_uid);

/* Centralized command line dispatcher */
int netcli_dispatch(const char *cmdline, char *out_buf, size_t out_size, uid_t caller_uid);

/* Network Service Daemon (netd) */
typedef struct netd_status {
    bool running;
    uint64_t uptime_ticks;
    uint32_t maintenance_cycles;
    uint32_t leases_managed;
    uint32_t dns_evictions;
    uint32_t arp_evictions;
} netd_status_t;

int netd_init(void);
int netd_periodic_maintenance(void);
void netd_get_status(netd_status_t *out_status);

#endif /* ZEFITE_NET_NETCLI_H */
