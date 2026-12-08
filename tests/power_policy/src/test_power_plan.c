/*
 * Power plan (src/power_plan.c): modes, poll stretching, low notice timing.
 */
#include <zephyr/ztest.h>

#include "power_plan.h"

static const struct power_plan_cfg cfg = {
	.active_window_ms = 120000u,
	.idle_poll_ms = 300000,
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
	zassert_equal(power_plan_poll_ms(POWER_MODE_MAINS, 5000, &cfg), 5000);
	zassert_equal(power_plan_poll_ms(POWER_MODE_ACTIVE, 5000, &cfg), 5000);
	zassert_equal(power_plan_poll_ms(POWER_MODE_IDLE, 5000, &cfg), 300000);
	/* Never shorter than what the server asked for. */
	zassert_equal(power_plan_poll_ms(POWER_MODE_IDLE, 600000, &cfg), 600000);
	zassert_equal(power_plan_poll_ms(POWER_MODE_CRITICAL, 5000, &cfg), 300000);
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
