/* Key remap (src/keymap.c): off = devicetree keys, on = the pin table. */

#include <errno.h>

#include <zephyr/input/input.h>
#include <zephyr/ztest.h>

#include "keymap.h"

static void before(void *f)
{
	ARG_UNUSED(f);
	keymap_reset();
}

ZTEST(keymap, test_off_is_the_devicetree)
{
	zassert_false(keymap_enabled());
	for (int b = 0; b < UI_BTN_COUNT; b++) {
		zassert_equal(keymap_translate(ui_btn_to_keycode((enum ui_btn)b)), b);
	}
	/* GPB0 has no key in the standard wiring */
	zassert_equal(keymap_translate(INPUT_KEY_F17), UI_BTN_NONE);
}

ZTEST(keymap, test_default_table_is_the_bench_board)
{
	/* codes as logged pressing the keys left to right; 4, F16 and F17 are
	 * the three that gave no event, inferred from the wiring's order */
	static const int32_t raw[] = {
		INPUT_KEY_8, INPUT_KEY_7, INPUT_KEY_1, INPUT_KEY_2,
		INPUT_KEY_3, INPUT_KEY_4, INPUT_KEY_5, INPUT_KEY_6,
		INPUT_KEY_F11, INPUT_KEY_F12, INPUT_KEY_F13, INPUT_KEY_F16,
		INPUT_KEY_F14, INPUT_KEY_F15, INPUT_KEY_F17,
	};

	BUILD_ASSERT(ARRAY_SIZE(raw) == UI_BTN_COUNT);
	keymap_enable(true);
	for (int i = 0; i < UI_BTN_COUNT; i++) {
		zassert_equal(keymap_translate(raw[i]), i, "position %d", i);
	}
	zassert_equal(keymap_translate(INPUT_KEY_F10), UI_BTN_NONE);
	zassert_equal(keymap_translate(INPUT_KEY_ENTER), UI_BTN_NONE);
}

ZTEST(keymap, test_set_is_live_and_checked)
{
	int b7 = keymap_pin_from_name("b7");

	zassert_equal(b7, 15);
	zassert_equal(keymap_pin_from_name("A0"), 0);
	zassert_equal(keymap_pin_from_name("C0"), -1);
	zassert_equal(keymap_pin_from_name("A8"), -1);

	keymap_enable(true);
	zassert_ok(keymap_set(b7, 10));
	zassert_equal(keymap_translate(INPUT_KEY_F10), UI_BTN_MENU);
	zassert_equal(keymap_set(b7, 9), -EINVAL);
	zassert_equal(keymap_set(b7, 17), -EINVAL);
	zassert_equal(keymap_set(-1, 1), -EINVAL);
	zassert_equal(keymap_get(b7), 10);
}

ZTEST_SUITE(keymap, NULL, NULL, before, NULL, NULL);
