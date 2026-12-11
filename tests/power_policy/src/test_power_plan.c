/*
 * Power plan (src/power_plan.c): modes, poll stretching, low notice timing.
 */
#include <zephyr/ztest.h>

#include "power_plan.h"

static const struct power_plan_cfg cfg = {
	.active_window_ms = 120000u,
	.idle_poll_ms = 300000,
	.mains_poll_ms = 1000,
	.low_notice_repeat_ms = 1800000,
};

static const struct power_state mains = { .ext_power = true };
static const struct power_state bat = { .ext_power = false };
static const struct power_state bat_low = { .low = true };
static const struct power_state bat_crit = { .low = true, .critical = true };

ZTEST(power_plan, test_modes)
{
	zassert_equal(power_plan_mode(&mains, 0u, &cfg), POWER_MODE_MAINS);
	zassert_equal(power_plan_mode(&mains, 99999999u, &cfg), POWER_MODE_MAINS);
	zassert_equal(power_plan_mode(&bat, 0u, &cfg), POWER_MODE_ACTIVE);
	zassert_equal(power_plan_mode(&bat, 119999u, &cfg), POWER_MODE_ACTIVE);
	zassert_equal(power_plan_mode(&bat, 120000u, &cfg), POWER_MODE_IDLE);
	zassert_equal(power_plan_mode(&bat_low, 0u, &cfg), POWER_MODE_ACTIVE);
	/* Pressing buttons doesn't bring polling back on an empty cell. */
	zassert_equal(power_plan_mode(&bat_crit, 0u, &cfg), POWER_MODE_CRITICAL);
}

ZTEST(power_plan, test_poll_interval)
{
	zassert_equal(power_plan_poll_ms(POWER_MODE_MAINS, 5000, &cfg), 1000);
	zassert_equal(power_plan_poll_ms(POWER_MODE_MAINS, 500, &cfg), 1000);
	zassert_equal(power_plan_poll_ms(POWER_MODE_ACTIVE, 5000, &cfg), 5000);
	zassert_equal(power_plan_poll_ms(POWER_MODE_IDLE, 5000, &cfg), 300000);
	/* Never shorter than what the server asked for. */
	zassert_equal(power_plan_poll_ms(POWER_MODE_IDLE, 600000, &cfg), 600000);
	zassert_equal(power_plan_poll_ms(POWER_MODE_CRITICAL, 5000, &cfg), 300000);
}

/* 2026-12-11 12:00:00 UTC, a minute boundary. */
#define T0_MS 1796990400000LL

ZTEST(power_plan, test_cycle_sleep)
{
	/* Mid-minute: wake 1.5 s before the next boundary. */
	zassert_equal(power_plan_cycle_sleep_ms(T0_MS + 30000, 1500u, 5000u), 28500u);
	/* Just woke 1.5 s early for this boundary: the next one. */
	zassert_equal(power_plan_cycle_sleep_ms(T0_MS - 1500, 1500u, 5000u), 60000u);
	/* Too close to the next wake: skip to the one after. */
	zassert_equal(power_plan_cycle_sleep_ms(T0_MS + 55000, 1500u, 5000u), 63500u);
	zassert_equal(power_plan_cycle_sleep_ms(T0_MS + 53500, 1500u, 5000u), 5000u);
	/* Past the lead but before the boundary: next minute. */
	zassert_equal(power_plan_cycle_sleep_ms(T0_MS + 59000, 1500u, 5000u), 59500u);
	/* No lead: on the boundary. */
	zassert_equal(power_plan_cycle_sleep_ms(T0_MS + 1, 0u, 1000u), 59999u);
}

ZTEST(power_plan, test_clock_only_wake)
{
	/* Never without the saver, never with the network every wake. */
	zassert_false(power_plan_clock_only_wake(false, 0u, 5u));
	zassert_false(power_plan_clock_only_wake(true, 0u, 1u));
	zassert_false(power_plan_clock_only_wake(true, 0u, 0u));
	/* Every 3rd wake on the network: net, clock, clock, net... */
	zassert_true(power_plan_clock_only_wake(true, 0u, 3u));
	zassert_true(power_plan_clock_only_wake(true, 1u, 3u));
	zassert_false(power_plan_clock_only_wake(true, 2u, 3u));
}

ZTEST(power_plan, test_ready_lead)
{
	/* The first sample as it is, then a quarter of each new one. */
	zassert_equal(power_plan_ready_avg(0u, 12000u), 12000u);
	zassert_equal(power_plan_ready_avg(12000u, 8000u), 11000u);
	zassert_equal(power_plan_ready_avg(11000u, 15000u), 12000u);
	/* Lead = ready + margin, within the limits; the minimum before any. */
	zassert_equal(power_plan_cycle_lead_ms(0u, 500u, 1500u, 20000u), 1500u);
	zassert_equal(power_plan_cycle_lead_ms(12000u, 500u, 1500u, 20000u), 12500u);
	zassert_equal(power_plan_cycle_lead_ms(200u, 500u, 1500u, 20000u), 1500u);
	zassert_equal(power_plan_cycle_lead_ms(30000u, 500u, 1500u, 20000u), 20000u);
	/* The wake for a 12.5 s lead, mid-minute. */
	zassert_equal(power_plan_cycle_sleep_ms(T0_MS + 30000, 12500u, 5000u), 17500u);
}

ZTEST(power_plan, test_low_notice)
{
	/* Rising edge: at once. */
	zassert_true(power_plan_low_notice_due(&bat_low, 1000, -1, &cfg));
	/* Then every 30 min. */
	zassert_false(power_plan_low_notice_due(&bat_low, 1000 + 1799999, 1000, &cfg));
	zassert_true(power_plan_low_notice_due(&bat_low, 1000 + 1800000, 1000, &cfg));
	/* Not when fine, not on USB, not when the lock screen is up. */
	zassert_false(power_plan_low_notice_due(&bat, 1000, -1, &cfg));
	zassert_false(power_plan_low_notice_due(&mains, 1000, -1, &cfg));
	zassert_false(power_plan_low_notice_due(&bat_crit, 1000, -1, &cfg));
}

ZTEST(power_plan, test_wifi_ps)
{
	zassert_false(power_plan_wifi_max_ps(POWER_MODE_MAINS));
	zassert_false(power_plan_wifi_max_ps(POWER_MODE_ACTIVE));
	zassert_true(power_plan_wifi_max_ps(POWER_MODE_IDLE));
	zassert_true(power_plan_wifi_max_ps(POWER_MODE_CRITICAL));
}

ZTEST_SUITE(power_plan, NULL, NULL, NULL, NULL, NULL);
