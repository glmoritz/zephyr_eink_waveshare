/*
 * Battery policy (src/power_policy.c): USB / battery transitions, debounce,
 * hysteresis, unknown readings, and a full discharge-then-charge cycle.
 */
#include <zephyr/ztest.h>

#include "power_policy.h"

static const struct power_thresholds thr = {
	.low_pct = 20,
	.low_mv = 3550,
	.critical_pct = 5,
	.critical_mv = 3400,
	.hyst_pct = 3,
	.hyst_mv = 50,
	.confirm = 2u,
};

static struct power_sample bat(int32_t pct, int32_t mv)
{
	struct power_sample s = {
		.read_ok = true,
		.vbus_good = false,
		.charging = false,
		.battery_present = true,
		.battery_mv = mv,
		.battery_pct = pct,
	};
	return s;
}

static struct power_sample usb(int32_t pct, int32_t mv, bool charging)
{
	struct power_sample s = bat(pct, mv);

	s.vbus_good = true;
	s.charging = charging;
	return s;
}

/* Feed `s` `n` times, starting from `st`. */
static struct power_state feed(struct power_state st,
			       struct power_sample s, int n)
{
	for (int i = 0; i < n; i++) {
		st = power_policy_next(&s, &st, &thr);
	}
	return st;
}

ZTEST(power_policy, test_no_pmic_is_external_power)
{
	struct power_state st = {0};
	struct power_sample s = bat(1, 3000); /* would be critical */

	s.read_ok = false;
	st = feed(st, s, 5);
	zassert_true(st.ext_power);
	zassert_false(st.low);
	zassert_false(st.critical);
	zassert_false(st.charging);
}

ZTEST(power_policy, test_usb_never_low)
{
	struct power_state st = feed((struct power_state){0},
				     usb(2, 3300, true), 5);

	zassert_true(st.ext_power);
	zassert_true(st.charging);
	zassert_false(st.low);
	zassert_false(st.critical);
}

ZTEST(power_policy, test_charging_only_on_usb)
{
	struct power_sample s = bat(50, 3800);

	s.charging = true; /* bogus status bit on battery */
	struct power_state st = feed((struct power_state){0}, s, 1);

	zassert_false(st.ext_power);
	zassert_false(st.charging);
}

ZTEST(power_policy, test_low_needs_confirm)
{
	struct power_state st = feed((struct power_state){0},
				     bat(50, 3800), 1);

	st = feed(st, bat(20, 3700), 1);
	zassert_false(st.low, "one sample must not raise LOW");
	st = feed(st, bat(20, 3700), 1);
	zassert_true(st.low);
	zassert_false(st.critical);
}

ZTEST(power_policy, test_single_sag_ignored)
{
	struct power_state st = feed((struct power_state){0},
				     bat(60, 3850), 1);

	/* One radio burst sags the voltage below CRITICAL. */
	st = feed(st, bat(60, 3350), 1);
	st = feed(st, bat(60, 3850), 1);
	st = feed(st, bat(60, 3350), 1);
	st = feed(st, bat(60, 3850), 1);
	zassert_false(st.low);
	zassert_false(st.critical);
}

ZTEST(power_policy, test_low_hysteresis)
{
	struct power_state st = feed((struct power_state){0},
				     bat(19, 3700), 2);

	zassert_true(st.low);
	st = feed(st, bat(22, 3700), 3); /* inside hysteresis (20 + 3) */
	zassert_true(st.low);
	st = feed(st, bat(23, 3700), 1); /* still at threshold + hyst */
	zassert_true(st.low);
	st = feed(st, bat(24, 3700), 1);
	zassert_false(st.low);
}

ZTEST(power_policy, test_critical_by_voltage_implies_low)
{
	/* The gauge still says 30 %, the cell says otherwise. */
	struct power_state st = feed((struct power_state){0},
				     bat(30, 3390), 2);

	zassert_true(st.critical);
	zassert_true(st.low);
}

ZTEST(power_policy, test_usb_clears_at_once)
{
	struct power_state st = feed((struct power_state){0},
				     bat(3, 3380), 2);

	zassert_true(st.critical);
	st = feed(st, usb(3, 3500, true), 1);
	zassert_true(st.ext_power);
	zassert_false(st.low);
	zassert_false(st.critical);

	/* Unplugged again at 3 %: debounce starts over. */
	st = feed(st, bat(3, 3380), 1);
	zassert_false(st.critical);
	st = feed(st, bat(3, 3380), 1);
	zassert_true(st.critical);
}

ZTEST(power_policy, test_unknown_readings)
{
	struct power_state st = feed((struct power_state){0},
				     bat(POWER_UNKNOWN, POWER_UNKNOWN), 5);

	zassert_false(st.low);
	zassert_false(st.critical);

	/* Only the voltage is known: it alone decides. */
	st = feed(st, bat(POWER_UNKNOWN, 3500), 2);
	zassert_true(st.low);
	zassert_false(st.critical);
}

ZTEST(power_policy, test_no_battery_on_usb)
{
	struct power_sample s = usb(0, 0, false);

	s.battery_present = false;
	struct power_state st = feed((struct power_state){0}, s, 3);

	zassert_true(st.ext_power);
	zassert_false(st.low);
	zassert_false(st.critical);
}

/* A whole cycle: discharge 100 -> 0 % on battery, then charge on USB. */
ZTEST(power_policy, test_discharge_cycle)
{
	struct power_state st = {0};
	int low_at = -1;
	int crit_at = -1;

	for (int32_t pct = 100; pct >= 0; pct--) {
		/* Rough 1S curve: 4.20 V full, 3.30 V empty. */
		int32_t mv = 3300 + (pct * 9);

		st = feed(st, bat(pct, mv), 2);
		if (st.low && (low_at < 0)) {
			low_at = pct;
		}
		if (st.critical && (crit_at < 0)) {
			crit_at = pct;
		}
		zassert_false(st.critical && !st.low);
	}
	zassert_equal(low_at, 27, "LOW first at %d%% (3550 mV backstop at 27%%)",
		      low_at);
	zassert_equal(crit_at, 11, "CRITICAL first at %d%% (3400 mV at 11%%)",
		      crit_at);

	st = feed(st, usb(0, 3400, true), 1);
	zassert_false(st.low);
	zassert_false(st.critical);
	zassert_true(st.charging);
}

ZTEST_SUITE(power_policy, NULL, NULL, NULL, NULL, NULL);
