/*
 * Power plan (pure). See power_plan.h and docs/POWER.md.
 */
#include "power_plan.h"

enum power_mode power_plan_mode(const struct power_state *st, uint32_t idle_ms,
				const struct power_plan_cfg *cfg)
{
	enum power_mode mode = POWER_MODE_IDLE;

	if (st->ext_power) {
		mode = POWER_MODE_MAINS;
	} else if (st->critical) {
		mode = POWER_MODE_CRITICAL;
	} else if (idle_ms < cfg->active_window_ms) {
		mode = POWER_MODE_ACTIVE;
	} else {
		mode = POWER_MODE_IDLE;
	}
	return mode;
}

int32_t power_plan_poll_ms(enum power_mode mode, int32_t server_ms,
			   const struct power_plan_cfg *cfg)
{
	int32_t wait_ms = server_ms;

	switch (mode) {
	case POWER_MODE_IDLE:
	case POWER_MODE_CRITICAL:
		if (cfg->idle_poll_ms > server_ms) {
			wait_ms = cfg->idle_poll_ms;
		}
		break;
	case POWER_MODE_MAINS:
		if (cfg->mains_poll_ms > 0) {
			wait_ms = cfg->mains_poll_ms;
		}
		break;
	case POWER_MODE_ACTIVE:
	default:
		wait_ms = server_ms;
		break;
	}
	return wait_ms;
}

#define MINUTE_MS 60000

uint32_t power_plan_cycle_sleep_ms(int64_t now_ms, uint32_t lead_ms,
				   uint32_t min_ms)
{
	int64_t minute_start = now_ms - (now_ms % MINUTE_MS);
	int64_t wake = (minute_start + MINUTE_MS) - (int64_t)lead_ms;

	while ((wake - now_ms) < (int64_t)min_ms) {
		wake += MINUTE_MS;
	}
	return (uint32_t)(wake - now_ms);
}

bool power_plan_clock_only_wake(bool saver_up, uint32_t wakes_since_net,
				uint32_t net_every)
{
	return saver_up && (net_every > 1U) && ((wakes_since_net + 1U) < net_every);
}

uint32_t power_plan_ready_avg(uint32_t avg_ms, uint32_t sample_ms)
{
	uint32_t avg = sample_ms;

	if (avg_ms != 0U) {
		avg = ((3U * avg_ms) + sample_ms) / 4U;
	}
	return avg;
}

uint32_t power_plan_cycle_lead_ms(uint32_t ready_avg_ms, uint32_t margin_ms,
				  uint32_t min_ms, uint32_t max_ms)
{
	uint32_t lead = min_ms;

	if (ready_avg_ms != 0U) {
		lead = ready_avg_ms + margin_ms;
	}
	if (lead < min_ms) {
		lead = min_ms;
	}
	if (lead > max_ms) {
		lead = max_ms;
	}
	return lead;
}

bool power_plan_low_notice_due(const struct power_state *st, int64_t now_ms,
			       int64_t last_notice_ms,
			       const struct power_plan_cfg *cfg)
{
	bool due = false;

	if (!st->low || st->critical || st->ext_power) {
		due = false;
	} else if (last_notice_ms < 0) {
		due = true;
	} else {
		due = ((now_ms - last_notice_ms) >= cfg->low_notice_repeat_ms);
	}
	return due;
}

bool power_plan_wifi_max_ps(enum power_mode mode)
{
	return (mode == POWER_MODE_IDLE) || (mode == POWER_MODE_CRITICAL);
}

const char *power_plan_mode_name(enum power_mode mode)
{
	const char *name = "?";

	switch (mode) {
	case POWER_MODE_MAINS:
		name = "mains";
		break;
	case POWER_MODE_ACTIVE:
		name = "battery-active";
		break;
	case POWER_MODE_IDLE:
		name = "battery-idle";
		break;
	case POWER_MODE_CRITICAL:
		name = "battery-critical";
		break;
	default:
		name = "?";
		break;
	}
	return name;
}
