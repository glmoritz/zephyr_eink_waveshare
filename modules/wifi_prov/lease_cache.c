/*
 * DHCPv4 lease kept across deep sleep. See lease_cache.h and lease_plan.h.
 *
 * Stock pieces only:
 *   - the record lives in a zephyr,retention area (prefix + CRC32) on
 *     zephyr,retained-ram in RTC slow RAM: it survives deep sleep and soft
 *     resets, and reads as invalid after a power-on;
 *   - its age is measured on the RTC timer (counter driver), which has the
 *     same lifetime: it stops only at a power-on reset;
 *   - the stock DHCP client does the asking and the configuring; it gets the
 *     address through net_dhcpv4_set_reboot_hint, and every bind is kept from
 *     NET_EVENT_IPV4_DHCP_BOUND.
 */
#include "lease_cache.h"
#include "lease_plan.h"

#include <string.h>

#include <zephyr/device.h>
#include <zephyr/drivers/counter.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/net/dhcpv4.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/retention/retention.h>

LOG_MODULE_REGISTER(lease_cache, LOG_LEVEL_INF);

#define LEASE_AREA DT_NODELABEL(dhcp_lease_retention)

/* The record must fit the area after the prefix and the checksum. */
BUILD_ASSERT(sizeof(struct lease_record) <=
	     (DT_REG_SIZE(LEASE_AREA) - DT_PROP_LEN(LEASE_AREA, prefix) -
	      DT_PROP(LEASE_AREA, checksum)),
	     "dhcp_lease_retention too small for struct lease_record");

/* Retention area holding the record. */
static const struct device *const lease_area = DEVICE_DT_GET(LEASE_AREA);
/* RTC timer: the clock bound_at_ticks is read on. */
static const struct device *const rtc_clock = DEVICE_DT_GET(DT_NODELABEL(rtc_timer));

/* Guards lease_iface and lease_ssid: written before a connect (wifi_prov's
 * thread), read at a bind (net_mgmt thread). */
static K_MUTEX_DEFINE(lease_lock);
/* Interface whose binds are kept; NULL until the first connect. */
static struct net_if *lease_iface;
/* Network those binds belong to (not NUL-terminated). */
static uint8_t lease_ssid[LEASE_SSID_MAX];
/* Bytes used in lease_ssid. */
static uint8_t lease_ssid_len;

/* RTC timer now, in ticks, and its frequency this boot, Hz. */
static bool rtc_now(uint64_t *ticks, uint32_t *hz)
{
	bool ok = false;

	if (device_is_ready(rtc_clock) && (counter_get_value_64(rtc_clock, ticks) == 0)) {
		*hz = counter_get_frequency(rtc_clock);
		ok = (*hz != 0U);
	}
	return ok;
}

void lease_cache_before_connect(struct net_if *iface, const char *ssid)
{
	struct lease_record rec = {0};
	struct net_in_addr hint = {0};
	uint64_t now = 0U;
	uint32_t hz = 0U;
	size_t ssid_len = strnlen(ssid, LEASE_SSID_MAX);
	bool have = false;
	bool reuse = false;
	int valid = -ENODEV;
	int ret;

	k_mutex_lock(&lease_lock, K_FOREVER);
	lease_iface = iface;
	memcpy(lease_ssid, ssid, ssid_len);
	lease_ssid_len = (uint8_t)ssid_len;
	k_mutex_unlock(&lease_lock);

	if (device_is_ready(lease_area)) {
		valid = retention_is_valid(lease_area);
	}
	if (valid == 1) {
		have = (retention_read(lease_area, 0, (uint8_t *)&rec, sizeof(rec)) == 0);
	}
	if (have) {
		if (rtc_now(&now, &hz)) {
			reuse = lease_plan_reuse(&rec, (const uint8_t *)ssid, (uint32_t)ssid_len,
						 now, hz);
		} else {
			LOG_WRN("DHCP: no RTC time; not reusing the kept lease");
		}
	}
	if (reuse) {
		memcpy(hint.s4_addr, rec.addr, LEASE_IPV4_LEN);
	}

	/* Also when not reusing: clear a hint left by another network. */
	ret = net_dhcpv4_set_reboot_hint(iface, &hint);
	if (ret < 0) {
		LOG_WRN("DHCP reboot hint: %d", ret);
	} else if (reuse) {
		LOG_INF("DHCP: asking for the kept address (lease %u s, %u s old)",
			rec.lease_s, (uint32_t)((now - rec.bound_at_ticks) / hz));
	} else {
		/* Nothing usable kept: DISCOVER. Say why, once per connect. */
		LOG_INF("DHCP: no kept lease (valid %d, bound %llu, now %llu ticks at %u Hz, "
			"lease %u s)", valid, rec.bound_at_ticks, now, hz, rec.lease_s);
	}
}

static void dhcp_bound_handler(uint64_t mgmt_event, struct net_if *iface, void *info,
			       size_t info_length, void *user_data)
{
	const struct net_if_dhcpv4 *dhcp = &iface->config.dhcpv4;
	struct lease_record rec = {0};
	uint32_t hz = 0U;
	bool ours;
	int ret;

	ARG_UNUSED(mgmt_event);
	ARG_UNUSED(user_data);

	if ((info != NULL) && (info_length == sizeof(*dhcp))) {
		dhcp = (const struct net_if_dhcpv4 *)info;
	}

	k_mutex_lock(&lease_lock, K_FOREVER);
	ours = (iface == lease_iface);
	memcpy(rec.ssid, lease_ssid, lease_ssid_len);
	rec.ssid_len = lease_ssid_len;
	k_mutex_unlock(&lease_lock);

	if (!ours) {
		return;
	}
	if (!device_is_ready(lease_area) || !rtc_now(&rec.bound_at_ticks, &hz)) {
		LOG_WRN("Keeping the DHCP lease: no retention area or RTC time");
		return;
	}
	memcpy(rec.addr, dhcp->requested_ip.s4_addr, LEASE_IPV4_LEN);
	rec.lease_s = dhcp->lease_time;

	ret = retention_write(lease_area, 0, (const uint8_t *)&rec, sizeof(rec));
	if (ret < 0) {
		LOG_WRN("Keeping the DHCP lease: %d", ret);
	}
}

NET_MGMT_REGISTER_EVENT_HANDLER(lease_cache_bound, NET_EVENT_IPV4_DHCP_BOUND,
				dhcp_bound_handler, NULL);
