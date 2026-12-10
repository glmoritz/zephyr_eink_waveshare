/*
 * DHCPv4 lease kept across deep sleep: is the kept address worth asking for?
 *
 * Zephyr's DHCP client keeps nothing across a reboot, and a wake from deep
 * sleep is a reboot. Given the address back (net_dhcpv4_set_reboot_hint),
 * the stock client starts in INIT-REBOOT: one REQUEST, no start delay, and
 * the ACK configures everything (netmask, router, DNS) as a normal bind does.
 * It falls back to DISCOVER by itself on a NAK or no answer, but no answer
 * costs a retransmit timeout, and RFC 2131 3.2 lets a server that no longer
 * knows the client stay silent. So the hint is given only on the network the
 * lease came from, while the lease is still running.
 *
 * The bind time is kept in raw RTC timer ticks, not seconds: the RC slow
 * clock's frequency is calibrated again at every boot and moves by ~1 %, so
 * ticks / hz taken on two boots disagrees by ~1 % of the whole time since
 * power-on (minutes after a day), while the tick count itself only grows.
 * Converting only the age bounds that error to ~1 % of the age.
 *
 * Pure: no I/O, no clock. lease_cache.c is the glue.
 */
#ifndef LEASE_PLAN_H_
#define LEASE_PLAN_H_

#include <stdbool.h>
#include <stdint.h>

/** Longest SSID (IEEE 802.11). */
#define LEASE_SSID_MAX 32U
/** IPv4 address length. */
#define LEASE_IPV4_LEN 4U

/** One DHCPv4 lease, as kept in retention. Stored as is: change it and the
 *  retention prefix in the board dts, so old records read as invalid. */
struct lease_record {
	uint64_t bound_at_ticks;      /**< RTC timer at the bind, ticks */
	uint32_t lease_s;             /**< lease time granted by the server, s */
	uint8_t addr[LEASE_IPV4_LEN]; /**< leased address, network order */
	uint8_t ssid[LEASE_SSID_MAX]; /**< network it was leased on (not NUL-terminated) */
	uint8_t ssid_len;             /**< bytes used in ssid */
};

/**
 * Whether to ask for the kept address on this connect.
 *
 * @param rec       the kept lease, or NULL if there is none
 * @param ssid      the network about to be joined, ssid_len bytes
 * @param ssid_len  bytes in ssid
 * @param now_ticks RTC timer now, same clock as bound_at_ticks, ticks
 * @param hz        RTC timer frequency now, Hz (0: unknown)
 * @return true to give the DHCP client rec->addr as its reboot hint
 */
bool lease_plan_reuse(const struct lease_record *rec, const uint8_t *ssid,
		      uint32_t ssid_len, uint64_t now_ticks, uint32_t hz);

#endif /* LEASE_PLAN_H_ */
