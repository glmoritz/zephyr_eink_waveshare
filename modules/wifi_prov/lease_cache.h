/*
 * DHCPv4 lease kept across deep sleep, so a wake asks the DHCP server for
 * the address it had (INIT-REBOOT) instead of starting over. The decision is
 * lease_plan.c; this file keeps the lease in a stock retention area (board
 * dts: dhcp_lease_retention) and hands it to the stock DHCP client.
 */
#ifndef LEASE_CACHE_H_
#define LEASE_CACHE_H_

#include <zephyr/net/net_if.h>

/**
 * Call before associating to @p ssid on @p iface. Gives the DHCP client the
 * kept address if it is still leased on that network, else clears the hint.
 * The client must be stopped (it is, between connects: the WiFi driver stops
 * it on disconnect). Every bind on @p iface from then on is kept as the
 * lease of @p ssid.
 */
void lease_cache_before_connect(struct net_if *iface, const char *ssid);

#endif /* LEASE_CACHE_H_ */
