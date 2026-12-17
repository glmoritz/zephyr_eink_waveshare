/*
 * Key contract: every key named by position, the same on every layer.
 * BTN_9 has no key, BTN_10 is the device-local menu key (no wire name),
 * BTN_11..BTN_16 are the apps' top keys.
 */

#include <string.h>

#include <zephyr/input/input.h>
#include <zephyr/ztest.h>

#include "input_events.h"

ZTEST(input_events, test_names_round_trip)
{
	static const char *const names[] = {
		"BTN_1", "BTN_2", "BTN_3", "BTN_4", "BTN_5", "BTN_6", "BTN_7",
		"BTN_8", "BTN_11", "BTN_12", "BTN_13", "BTN_14", "BTN_15", "BTN_16",
	};

	for (size_t i = 0; i < ARRAY_SIZE(names); i++) {
		enum ui_btn b = ui_btn_from_name(names[i]);

		zassert_not_equal(b, UI_BTN_NONE, "%s", names[i]);
		zassert_str_equal(ui_btn_llss_name(b), names[i]);
		/* and through the keycode */
		zassert_equal(ui_btn_from_keycode(ui_btn_to_keycode(b)), b, "%s", names[i]);
	}
}

ZTEST(input_events, test_bare_numbers_and_menu)
{
	zassert_equal(ui_btn_from_name("1"), UI_BTN_1);
	zassert_equal(ui_btn_from_name("13"), UI_BTN_13);
	zassert_equal(ui_btn_from_name("10"), UI_BTN_MENU);
	zassert_equal(ui_btn_from_name("BTN_10"), UI_BTN_MENU);
	zassert_equal(ui_btn_from_name("menu"), UI_BTN_MENU);
}

ZTEST(input_events, test_menu_key_is_local)
{
	zassert_is_null(ui_btn_llss_name(UI_BTN_MENU));
	zassert_equal(ui_btn_from_keycode(INPUT_KEY_F10), UI_BTN_MENU);
}

ZTEST(input_events, test_keycodes_follow_position)
{
	zassert_equal(ui_btn_to_keycode(UI_BTN_1), INPUT_KEY_1);
	zassert_equal(ui_btn_to_keycode(UI_BTN_8), INPUT_KEY_8);
	zassert_equal(ui_btn_to_keycode(UI_BTN_11), INPUT_KEY_F11);
	zassert_equal(ui_btn_to_keycode(UI_BTN_16), INPUT_KEY_F16);
}

ZTEST(input_events, test_top_slots)
{
	zassert_equal(UI_BTN_TOP_SLOT(UI_BTN_10), 1);
	zassert_equal(UI_BTN_TOP_SLOT(UI_BTN_11), 2);
	zassert_equal(UI_BTN_TOP_SLOT(UI_BTN_16), 7);
}

ZTEST(input_events, test_rejects_what_has_no_key)
{
	static const char *const bad[] = {
		"BTN_9", "9", "BTN_0", "BTN_17", "17", "ENTER", "ESC", "HL_LEFT",
		"HL_RIGHT", "BTN_", "BTN_1x", "",
	};

	for (size_t i = 0; i < ARRAY_SIZE(bad); i++) {
		zassert_equal(ui_btn_from_name(bad[i]), UI_BTN_NONE, "'%s'", bad[i]);
	}
	zassert_equal(ui_btn_from_name(NULL), UI_BTN_NONE);
	zassert_equal(ui_btn_from_keycode(INPUT_KEY_ENTER), UI_BTN_NONE);
	zassert_is_null(ui_btn_llss_name(UI_BTN_NONE));
}

ZTEST_SUITE(input_events, NULL, NULL, NULL, NULL, NULL);
