#ifndef ZEFITE_NET_H
#define ZEFITE_NET_H

#include "zefite/types.h"
#include "zefite/errno.h"
#include "zefite/net/netdev.h"
#include "zefite/net/ethernet.h"
#include "zefite/net/arp.h"
#include "zefite/net/ipv4.h"
#include "zefite/net/icmp.h"
#include "zefite/net/udp.h"
#include "zefite/net/tcp.h"
#include "zefite/net/socket.h"
#include "zefite/net/dhcp.h"
#include "zefite/net/dhcp_auto.h"
#include "zefite/net/dns.h"
#include "zefite/net/http.h"
#include "zefite/net/diag.h"
#include "zefite/net/netcli.h"

/* Modular Network Subsystem Lifecycle */
int net_subsystem_init(void);

#endif /* ZEFITE_NET_H */
