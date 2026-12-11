/*
 * Power plan: what the device does in each power situation. Pure functions
 * (no I/O, no time source, no threads), tested in tests/power_policy.
 *
 * The mode is the hinge between "awake on battery" (now) and the deep-sleep
 * cycle (phase 4): today POWER_MODE_IDLE stretches the wait between polls;
 * phase 4 turns that same wait into deep sleep. See docs/POWER.md.
 */
#ifndef POWER_PLAN_H_
#define POWER_PLAN_H_

#include <stdbool.h>
#include <stdint.h>

#include "power_policy.h"

enum power_mode {
	POWER_MODE_MAINS = 0, /* external power: behave as always */
	POWER_MODE_ACTIVE,    /* battery, a button within the active window */
	POWER_MODE_IDLE,      /* battery, left alone: stretch polls (phase 4: sleep) */
	POWER_MODE_CRITICAL,  /* battery critical: "charge me" screen, no polling */
};

struct power_plan_cfg {
	uint32_t active_window_ms;  /* a button keeps the device ACTIVE this long, ms */
	int32_t idle_poll_ms;       /* poll interval when IDLE, ms */
	int32_t mains_poll_ms;      /* poll interval on external power, ms; 0 = the server's */
	int64_t low_notice_repeat_ms; /* repeat the low-battery notice this often, ms */
};

/* The mode from the battery state and the time since the last button
 * (`idle_ms`). Critical wins over activity: pressing buttons doesn't bring
 * back polling on an empty cell. */
enum power_mode power_plan_mode(const struct power_state *st, uint32_t idle_ms,
				const struct power_plan_cfg *cfg);

/* The wait before the next poll, given the server's requested interval.
 * MAINS: `mains_poll_ms` when set (USB power costs nothing: poll fast),
 * else the server's. ACTIVE: the server's cadence, unchanged. IDLE / CRITICAL: at least
 * `idle_poll_ms` (LLSS doesn't poll at all while CRITICAL; the value only
 * matters if it is ever asked). */
int32_t power_plan_poll_ms(enum power_mode mode, int32_t server_ms,
			   const struct power_plan_cfg *cfg);

/* Whether to show the low-battery notice now. `last_notice_ms` is the time of
 * the last notice, or a negative value if none since LOW last rose. Never
 * while CRITICAL (the lock screen says it all). */
bool power_plan_low_notice_due(const struct power_state *st, int64_t now_ms,
			       int64_t last_notice_ms,
			       const struct power_plan_cfg *cfg);

/* Whether WiFi should be in maximum modem power save (listen-interval sleep)
 * instead of the default: only when no one is waiting on the device. */
bool power_plan_wifi_max_ps(enum power_mode mode);

/* Battery cycle (docs/POWER.md, phase 4): how long to deep sleep so that the
 * device wakes `lead_ms` before the next wall-clock minute (the wake renders
 * the new minute as it starts), from `now_ms`, wall-clock ms since the epoch.
 * A boundary nearer than `min_ms` after the lead is skipped for the next
 * one. */
uint32_t power_plan_cycle_sleep_ms(int64_t now_ms, uint32_t lead_ms,
				   uint32_t min_ms);

/* Whether the wake after this sleep can skip the network: only while the
 * screensaver is up (no server frame to show), and the network comes back
 * every `net_every` wakes. `wakes_since_net` counts the clock-only wakes
 * since the last network wake. net_every <= 1: never. */
bool power_plan_clock_only_wake(bool saver_up, uint32_t wakes_since_net,
				uint32_t net_every);

/* The wake-to-ready time (wake until the first poll can go out), smoothed
 * over wakes: the first sample as it is (avg_ms 0 = none yet), then 3/4 of
 * the average plus 1/4 of the sample. */
uint32_t power_plan_ready_avg(uint32_t avg_ms, uint32_t sample_ms);

/* How long before the minute a network wake must start for the device to be
 * ready at the minute: the smoothed ready time plus `margin_ms`, within
 * [min_ms, max_ms]; min_ms while nothing was measured (ready_avg_ms 0). */
uint32_t power_plan_cycle_lead_ms(uint32_t ready_avg_ms, uint32_t margin_ms,
				  uint32_t min_ms, uint32_t max_ms);

/* Short name for logs and the shell. */
const char *power_plan_mode_name(enum power_mode mode);

#endif /* POWER_PLAN_H_ */
