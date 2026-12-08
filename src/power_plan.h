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
	int64_t low_notice_repeat_ms; /* repeat the low-battery notice this often, ms */
};

/* The mode from the battery state and the time since the last button
 * (`idle_ms`). Critical wins over activity: pressing buttons doesn't bring
 * back polling on an empty cell. */
enum power_mode power_plan_mode(const struct power_state *st, uint32_t idle_ms,
				const struct power_plan_cfg *cfg);

/* The wait before the next poll, given the server's requested interval.
 * MAINS / ACTIVE: the server's cadence, unchanged. IDLE / CRITICAL: at least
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

/* Short name for logs and the shell. */
const char *power_plan_mode_name(enum power_mode mode);

#endif /* POWER_PLAN_H_ */
