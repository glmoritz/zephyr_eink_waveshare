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
	case POWER_MODE_ACTIVE:
	default:
		wait_ms = server_ms;
		break;
	}
	return wait_ms;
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
