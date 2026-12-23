#ifndef INPUT_EVENTS_H_
#define INPUT_EVENTS_H_

/*
 * System-wide input semantics.
 *
 * Buttons travel through the firmware as enums, never strings.  The ONLY
 * place an enum becomes a string is the LLSS API boundary (llss_send_input),
 * via ui_btn_llss_name() / ui_evt_llss_name().  Everything else — routing,
 * the device-UI menu, the long-press state machine — switches on the enum.
 * This keeps comparisons to integer equality instead of strcmp().
 *
 * (Prefix is UI_BTN_ rather than INPUT_BTN_ to avoid colliding with Zephyr's
 *  input-event-codes.h, which already defines INPUT_BTN_* gamepad macros.)
 */

/*
 * Keys are named by position, the same names on every layer (firmware, LLSS,
 * HLSS): the 8 cells of the bottom strip are btn1..btn8, the 8 cells of the
 * top strip btn9..btn16, left to right.
 *   btn9          : top cell 0, no key
 *   btn10 (MENU)  : the device-menu chevron. Local, never forwarded to LLSS
 *                   (ui_btn_llss_name returns NULL).
 *   btn11..btn16  : top cells 2..7, the app's keys (device_ui takes them
 *                   while the device menu owns the top strip)
 */
enum ui_btn {
	UI_BTN_NONE = -1,
	UI_BTN_1 = 0,
	UI_BTN_2,
	UI_BTN_3,
	UI_BTN_4,
	UI_BTN_5,
	UI_BTN_6,
	UI_BTN_7,
	UI_BTN_8,
	UI_BTN_10,
	UI_BTN_11,
	UI_BTN_12,
	UI_BTN_13,
	UI_BTN_14,
	UI_BTN_15,
	UI_BTN_16,
	UI_BTN_COUNT,
};

#define UI_BTN_MENU UI_BTN_10

/* Top-strip cell (1..7) of a key UI_BTN_10..UI_BTN_16. */
#define UI_BTN_TOP_SLOT(b) ((int)(b) - (int)UI_BTN_10 + 1)

enum ui_evt {
	UI_EVT_PRESS = 0,
	UI_EVT_LONG_PRESS,
};

/** Map a Zephyr INPUT_KEY_* code to a logical button, or UI_BTN_NONE. */
enum ui_btn ui_btn_from_keycode(int keycode);

/** Map a logical button to its Zephyr INPUT_KEY_* code, or -1. */
int ui_btn_to_keycode(enum ui_btn btn);

/** Map a key number (1..8, 10..16) to a logical button, or UI_BTN_NONE. */
enum ui_btn ui_btn_from_number(long n);

/** Map a key name ("BTN_13", "13" or "menu") to a logical button. */
enum ui_btn ui_btn_from_name(const char *name);

/** LLSS wire name for a button ("BTN_1".."BTN_8", "BTN_11".."BTN_16"), or
 *  NULL for the menu key and out of range. */
const char *ui_btn_llss_name(enum ui_btn btn);

/** LLSS wire name for an event type ("PRESS" / "LONG_PRESS"). */
const char *ui_evt_llss_name(enum ui_evt evt);

#endif /* INPUT_EVENTS_H_ */
