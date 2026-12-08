/*
 * Battery state policy (pure). See power_policy.h and docs/POWER.md.
 */
#include "power_policy.h"

/* True if the sample is at or below a level, given the level's thresholds
 * shifted by `margin_pct` / `margin_mv` (0 to raise, the hysteresis to stay).
 * An unknown reading never counts as below. */
static bool at_or_below(const struct power_sample *s, int32_t pct,
			int32_t mv, int32_t margin_pct, int32_t margin_mv)
{
	bool below = false;

	if ((s->battery_pct != POWER_UNKNOWN) &&
	    (s->battery_pct <= (pct + margin_pct))) {
		below = true;
	}
	if ((s->battery_mv != POWER_UNKNOWN) &&
	    (s->battery_mv <= (mv + margin_mv))) {
		below = true;
	}
	return below;
}

/* One level with debounce and hysteresis. `*votes` counts consecutive
 * samples below the raise threshold. Returns the new level. */
static bool level_next(bool was, bool raise_cond, bool stay_cond,
		       uint8_t *votes, uint8_t confirm)
{
	bool level = was;

	if (raise_cond) {
		if (*votes < UINT8_MAX) {
			(*votes)++;
		}
	} else {
		*votes = 0u;
	}

	if (was) {
		level = stay_cond;
	} else {
		level = (*votes >= confirm);
	}
	return level;
}

struct power_state power_policy_next(const struct power_sample *s,
				     const struct power_state *prev,
				     const struct power_thresholds *t)
{
	struct power_state next = *prev;

	if (!s->read_ok) {
		next.ext_power = true;
		next.charging = false;
	} else {
		next.ext_power = s->vbus_good;
		next.charging = s->vbus_good && s->charging;
	}

	if (next.ext_power || !s->read_ok || !s->battery_present) {
		next.low = false;
		next.critical = false;
		next.low_votes = 0u;
		next.crit_votes = 0u;
	} else {
		bool crit_raise = at_or_below(s, t->critical_pct,
					      t->critical_mv, 0, 0);
		bool crit_stay = at_or_below(s, t->critical_pct,
					     t->critical_mv, t->hyst_pct,
					     t->hyst_mv);
		bool low_raise = at_or_below(s, t->low_pct, t->low_mv, 0, 0);
		bool low_stay = at_or_below(s, t->low_pct, t->low_mv,
					    t->hyst_pct, t->hyst_mv);

		next.critical = level_next(prev->critical, crit_raise,
					   crit_stay, &next.crit_votes,
					   t->confirm);
		next.low = level_next(prev->low, low_raise, low_stay,
				      &next.low_votes, t->confirm);
		if (next.critical) {
			next.low = true;
		}
	}

	return next;
}
