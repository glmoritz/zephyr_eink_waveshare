/*
 * Battery state policy: a pure function from one PMIC sample (and the previous
 * state) to the next state. No I/O, no time source, no threads, so the
 * ztest suite in tests/power_policy drives it directly.
 *
 * See docs/POWER.md.
 */
#ifndef POWER_POLICY_H_
#define POWER_POLICY_H_

#include <stdbool.h>
#include <stdint.h>

/* A reading of the AXP2101 that the policy does not know about. */
#define POWER_UNKNOWN (-1)

/* One reading of the PMIC. */
struct power_sample {
	bool read_ok;        /* the PMIC answered; false = no gauge on this board */
	bool vbus_good;      /* USB VBUS is present and good */
	bool charging;       /* the charger is in trickle / constant current / voltage */
	bool battery_present; /* the gauge sees a cell */
	int32_t battery_mv;  /* cell voltage in mV, or POWER_UNKNOWN */
	int32_t battery_pct; /* gauge state of charge 0..100, or POWER_UNKNOWN */
};

/* Thresholds, from Kconfig. A level is "reached" when either the charge or
 * the voltage is at or below its value. */
struct power_thresholds {
	int32_t low_pct;      /* LOW at or below this charge, % */
	int32_t low_mv;       /* LOW at or below this voltage, mV */
	int32_t critical_pct; /* CRITICAL at or below this charge, % */
	int32_t critical_mv;  /* CRITICAL at or below this voltage, mV */
	int32_t hyst_pct;     /* a level clears only this many % above its threshold */
	int32_t hyst_mv;      /* ... or this many mV above it */
	uint8_t confirm;      /* consecutive samples needed to raise LOW / CRITICAL */
};

/* What is true now. Zero-initialised = on battery, nothing low; the first
 * sample sets it right. */
struct power_state {
	bool ext_power;     /* on USB (or no gauge: assumed USB) */
	bool charging;      /* charging the cell (only ever true on USB) */
	bool low;           /* on battery, charge low; implied by critical */
	bool critical;      /* on battery, charge critical */
	uint8_t low_votes;  /* consecutive samples at or below LOW, saturating */
	uint8_t crit_votes; /* consecutive samples at or below CRITICAL, saturating */
};

/* The next state from sample `s` and the previous state `prev`.
 *
 * - No PMIC reading: external power, nothing low (a board without a working
 *   gauge must keep behaving as it does on USB today).
 * - External power clears LOW and CRITICAL at once, whatever the charge.
 * - On battery, LOW / CRITICAL rise after `confirm` consecutive samples at or
 *   below the threshold (a radio burst sags the voltage for one sample), and
 *   clear only above threshold + hysteresis.
 * - CRITICAL implies LOW. */
struct power_state power_policy_next(const struct power_sample *s,
				     const struct power_state *prev,
				     const struct power_thresholds *t);

#endif /* POWER_POLICY_H_ */
