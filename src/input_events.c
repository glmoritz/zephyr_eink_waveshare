/*
 * Input semantic conversions — the single translation point between Zephyr
 * keycodes, logical buttons (enum), and LLSS wire strings.
 *
 * Keycodes follow the position: bottom keys are INPUT_KEY_1..8, top keys are
 * INPUT_KEY_F10..F16 for btn10..btn16, so a devicetree `zephyr,code` reads
 * as the key's number.
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/input/input.h>

#include "input_events.h"

/* Logical button → Zephyr keycode.  Indexed by enum ui_btn. */
static const int32_t btn_keycode[UI_BTN_COUNT] = {
	[UI_BTN_1]  = INPUT_KEY_1,
	[UI_BTN_2]  = INPUT_KEY_2,
	[UI_BTN_3]  = INPUT_KEY_3,
	[UI_BTN_4]  = INPUT_KEY_4,
	[UI_BTN_5]  = INPUT_KEY_5,
	[UI_BTN_6]  = INPUT_KEY_6,
	[UI_BTN_7]  = INPUT_KEY_7,
	[UI_BTN_8]  = INPUT_KEY_8,
	[UI_BTN_10] = INPUT_KEY_F10,
	[UI_BTN_11] = INPUT_KEY_F11,
	[UI_BTN_12] = INPUT_KEY_F12,
	[UI_BTN_13] = INPUT_KEY_F13,
	[UI_BTN_14] = INPUT_KEY_F14,
	[UI_BTN_15] = INPUT_KEY_F15,
	[UI_BTN_16] = INPUT_KEY_F16,
};

/* Logical button → LLSS wire name.  Indexed by enum ui_btn.  BTN_10 has
 * none: the device menu key is local and never forwarded. */
static const char *const btn_name[UI_BTN_COUNT] = {
	[UI_BTN_1]  = "BTN_1",
	[UI_BTN_2]  = "BTN_2",
	[UI_BTN_3]  = "BTN_3",
	[UI_BTN_4]  = "BTN_4",
	[UI_BTN_5]  = "BTN_5",
	[UI_BTN_6]  = "BTN_6",
	[UI_BTN_7]  = "BTN_7",
	[UI_BTN_8]  = "BTN_8",
	[UI_BTN_11] = "BTN_11",
	[UI_BTN_12] = "BTN_12",
	[UI_BTN_13] = "BTN_13",
	[UI_BTN_14] = "BTN_14",
	[UI_BTN_15] = "BTN_15",
	[UI_BTN_16] = "BTN_16",
};

enum ui_btn ui_btn_from_keycode(int keycode)
{
	for (int32_t i = 0; i < UI_BTN_COUNT; i++) {
		if (btn_keycode[i] == keycode) {
			return (enum ui_btn)i;
		}
	}
	return UI_BTN_NONE;
}

int ui_btn_to_keycode(enum ui_btn btn)
{
	if (btn < 0 || btn >= UI_BTN_COUNT) {
		return -1;
	}
	return btn_keycode[btn];
}

/* Key number 1..16 → logical button; 9 (no key) and anything else → NONE. */
static enum ui_btn btn_from_number(long n)
{
	if (n >= 1 && n <= 8) {
		return (enum ui_btn)(UI_BTN_1 + (n - 1));
	}
	if (n >= 10 && n <= 16) {
		return (enum ui_btn)(UI_BTN_10 + (n - 10));
	}
	return UI_BTN_NONE;
}

enum ui_btn ui_btn_from_name(const char *name)
{
	if (name == NULL || name[0] == '\0') {
		return UI_BTN_NONE;
	}
	if (strcmp(name, "menu") == 0) {
		return UI_BTN_MENU;
	}

	/* "13" or "BTN_13". */
	const char *digits = (strncmp(name, "BTN_", 4) == 0) ? name + 4 : name;
	char *end = NULL;
	long n = strtol(digits, &end, 10);

	if (end == digits || *end != '\0') {
		return UI_BTN_NONE;
	}
	return btn_from_number(n);
}

const char *ui_btn_llss_name(enum ui_btn btn)
{
	if (btn < 0 || btn >= UI_BTN_COUNT) {
		return NULL;
	}
	return btn_name[btn];
}

const char *ui_evt_llss_name(enum ui_evt evt)
{
	return (evt == UI_EVT_LONG_PRESS) ? "LONG_PRESS" : "PRESS";
}
