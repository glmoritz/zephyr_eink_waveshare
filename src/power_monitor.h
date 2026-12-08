/*
 * Power monitor: samples the AXP2101 (charger + fuel gauge), runs the
 * battery policy (power_policy.c) and publishes the result as system flags
 * (SYS_FLAG_EXT_POWER, _BATTERY_LOW, _BATTERY_CRITICAL, _CHARGING) plus a
 * snapshot with the numbers. See docs/POWER.md.
 */
#ifndef POWER_MONITOR_H_
#define POWER_MONITOR_H_

#include <stdbool.h>
#include <stdint.h>

#include "power_plan.h"
#include "power_policy.h"

struct power_status {
	bool valid;              /* at least one sample was taken */
	bool faked;              /* the sample came from `power fake`, not the PMIC */
	struct power_sample sample; /* the last reading */
	struct power_state state;   /* the policy's verdict on it */
	int64_t sample_ms;       /* uptime of the last sample, ms */
};

/* Copy the latest status. Never blocks. */
void power_monitor_get(struct power_status *out);

/* Take a sample now instead of at the next period (e.g. after a wake). */
void power_monitor_kick(void);

/* A button was pressed (any button, any screen). On battery this keeps the
 * device in POWER_MODE_ACTIVE for CONFIG_POWER_ACTIVE_WINDOW_S. */
void power_note_activity(void);

/* The power mode now: battery state + time since the last button. */
enum power_mode power_mode_now(void);

/* The wait before the next LLSS poll, given the server's interval (ms). */
int32_t power_poll_interval_ms(int32_t server_ms);

#endif /* POWER_MONITOR_H_ */
