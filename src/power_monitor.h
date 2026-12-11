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

/* USB is really in (the PMIC, even under `power fake`); true when the PMIC
 * can't be read. */
bool power_usb_present(void);

/* Power the board off at the PMIC (AXP2101 soft power off). Returns only
 * if that failed. Use deep_sleep_power_off() to get there safely. */
int power_pmic_off(void);

/* Copy the latest status. Never blocks. */
void power_monitor_get(struct power_status *out);

/* What the monitor carries across a deep sleep (battery cycle): one sample
 * per wake would never collect the votes LOW / CRITICAL need, and the low
 * notice would come back on every wake. */
struct power_keep {
	struct power_state state; /* the policy's last verdict */
	int32_t notice_age_s;     /* since the last low notice, -1 = none */
};

/* Fill `out` right before a deep sleep. */
void power_monitor_keep(struct power_keep *out);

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
