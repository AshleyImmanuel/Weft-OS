#ifndef ZEFITE_NET_NET_WIRE_SELFTEST_H
#define ZEFITE_NET_NET_WIRE_SELFTEST_H

#include "zefite/net/netdev.h"

/* Boot-time DHCP wire self-test (AR04). Compiled only when
 * ZEFITE_NET_SELFTEST is enabled; CI runs it against QEMU user-mode
 * networking, where slirp answers DHCP on 10.0.2.2 and leases 10.0.2.15. */

/* Drives DISCOVER -> OFFER -> REQUEST -> ACK -> BOUND on the given device
 * and returns EOK when the client reached DHCP_STATE_BOUND. Prints
 * [NET_SELFTEST_OK] / [NET_SELFTEST_FAIL] markers to the serial console.
 * Never halts the machine; a failed run only reports. */
int net_wire_selftest_execute(net_device_t *dev);

/* Locates the first virtio-net NIC and runs execute() on it; safe to call
 * when no NIC probed (reports failure and returns). */
void net_wire_selftest_run(void);

#endif /* ZEFITE_NET_NET_WIRE_SELFTEST_H */
