/*
 * DHCPv4 lease kept across deep sleep: the decision. See lease_plan.h.
 */
#include "lease_plan.h"

#include <stddef.h>
#include <string.h>

bool lease_plan_reuse(const struct lease_record *rec, const uint8_t *ssid,
		      uint32_t ssid_len, uint64_t now_ticks, uint32_t hz)
{
	bool reuse = false;

	if ((rec == NULL) || (ssid == NULL)) {
		/* Nothing kept, or no network to compare with. */
	} else if ((rec->lease_s == 0U) ||
		   ((rec->addr[0] | rec->addr[1] | rec->addr[2] | rec->addr[3]) == 0U)) {
		/* Not a lease. */
	} else if ((ssid_len != (uint32_t)rec->ssid_len) || (ssid_len > LEASE_SSID_MAX) ||
		   (memcmp(rec->ssid, ssid, ssid_len) != 0)) {
		/* Another network: the address is not ours to ask for there. */
	} else if ((hz == 0U) || (now_ticks < rec->bound_at_ticks)) {
		/* No clock, or it went back: the age is unknown. */
	} else {
		/* Still running: the server must still know us. */
		reuse = ((now_ticks - rec->bound_at_ticks) / (uint64_t)hz) <
			(uint64_t)rec->lease_s;
	}
	return reuse;
}
