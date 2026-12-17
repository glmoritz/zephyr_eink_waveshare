/*
 * The device menu's rules (src/menu_nav.c): the chevron opens and closes,
 * the launcher owns only the top strip, a setup screen owns every key, ESC
 * closes a screen, and no event of a device key ever reaches the app.
 */
#include <zephyr/ztest.h>

#include "menu_nav.h"

static const struct menu_key chevron = { .kind = MENU_KEY_CHEVRON, .index = 1U };

static struct menu_key top(uint8_t slot)
{
	return (struct menu_key){ .kind = MENU_KEY_TOP, .index = slot };
}

static struct menu_key bottom(uint8_t n)
{
	return (struct menu_key){ .kind = MENU_KEY_BOTTOM, .index = n };
}

ZTEST(menu_nav, test_chevron_opens_and_closes)
{
	struct menu_step s = menu_nav_step(MENU_CLOSED, chevron, true);

	zassert_equal(s.next, MENU_LAUNCHER);
	zassert_true(s.consumed);
	s = menu_nav_step(MENU_LAUNCHER, chevron, true);
	zassert_equal(s.next, MENU_CLOSED);
	s = menu_nav_step(MENU_SCR_CLOCK, chevron, true);
	zassert_equal(s.next, MENU_CLOSED, "the chevron closes a screen too");
}

ZTEST(menu_nav, test_chevron_never_reaches_the_app)
{
	/* A long press or release of the chevron had no wire name and the
	 * server refused it (HTTP 422): every event of it is kept. */
	const enum menu_view views[] = { MENU_CLOSED, MENU_LAUNCHER, MENU_SCR_LOG };

	for (size_t i = 0; i < ARRAY_SIZE(views); i++) {
		struct menu_step s = menu_nav_step(views[i], chevron, false);

		zassert_true(s.consumed);
		zassert_equal(s.next, views[i], "only a press moves");
	}
}

ZTEST(menu_nav, test_closed_gives_every_other_key_to_the_app)
{
	for (uint8_t slot = 2U; slot <= 7U; slot++) {
		zassert_false(menu_nav_step(MENU_CLOSED, top(slot), true).consumed);
	}
	for (uint8_t n = 1U; n <= 8U; n++) {
		zassert_false(menu_nav_step(MENU_CLOSED, bottom(n), true).consumed);
	}
}

ZTEST(menu_nav, test_launcher_owns_the_top_only)
{
	struct menu_step s = menu_nav_step(MENU_LAUNCHER, bottom(3U), true);

	zassert_false(s.consumed, "the bottom row stays the app's");
	zassert_equal(s.next, MENU_LAUNCHER);
	s = menu_nav_step(MENU_LAUNCHER, top(6U), true);
	zassert_true(s.consumed, "an empty top slot is kept");
	zassert_equal(s.next, MENU_LAUNCHER);
	zassert_true(menu_nav_step(MENU_LAUNCHER, top(4U), false).consumed);
}

ZTEST(menu_nav, test_launcher_slots)
{
	zassert_equal(menu_nav_step(MENU_LAUNCHER, top(MENU_SLOT_LOG), true).next,
		      MENU_SCR_LOG);
	zassert_equal(menu_nav_step(MENU_LAUNCHER, top(MENU_SLOT_NET), true).next,
		      MENU_SCR_NET);
	zassert_equal(menu_nav_step(MENU_LAUNCHER, top(MENU_SLOT_CLOCK), true).next,
		      MENU_SCR_CLOCK);

	struct menu_step s = menu_nav_step(MENU_LAUNCHER, top(MENU_SLOT_SAVER), true);

	zassert_equal(s.next, MENU_CLOSED);
	zassert_equal(s.action, MENU_ACT_SAVER);
}

ZTEST(menu_nav, test_esc_closes_a_screen_not_the_launcher)
{
	zassert_equal(menu_nav_step(MENU_SCR_NET, top(MENU_SLOT_ESC), true).next,
		      MENU_CLOSED);
	zassert_equal(menu_nav_step(MENU_LAUNCHER, top(MENU_SLOT_ESC), true).next,
		      MENU_LAUNCHER, "the launcher has no ESC: its slot is blank");
}

ZTEST(menu_nav, test_screen_owns_every_key)
{
	struct menu_step s = menu_nav_step(MENU_SCR_CLOCK, bottom(1U), true);

	zassert_true(s.consumed);
	zassert_equal(s.action, MENU_ACT_SCREEN_KEY);
	zassert_equal(s.next, MENU_SCR_CLOCK);
	s = menu_nav_step(MENU_SCR_CLOCK, bottom(1U), false);
	zassert_true(s.consumed);
	zassert_equal(s.action, MENU_ACT_NONE, "only a press acts");
	zassert_equal(menu_nav_step(MENU_SCR_CLOCK, top(MENU_SLOT_LOG), true).next,
		      MENU_SCR_LOG, "the launcher still switches screens");
}

ZTEST(menu_nav, test_views)
{
	zassert_false(menu_nav_owns_top(MENU_CLOSED));
	zassert_true(menu_nav_owns_top(MENU_LAUNCHER));
	zassert_false(menu_nav_is_screen(MENU_LAUNCHER));
	zassert_true(menu_nav_is_screen(MENU_SCR_LOG));
}

ZTEST_SUITE(menu_nav, NULL, NULL, NULL, NULL, NULL);
