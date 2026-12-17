/*
 * Device menu navigation: which view the device shows and who gets a key.
 * Pure (no kernel, no LVGL), unit-tested in tests/menu_nav.
 *
 * The chevron (top slot 1) gives the top strip to the device: the server's
 * frame stays below and the bottom row still goes to the app, while the top
 * slots 2..7 launch the device's setup screens. A setup screen takes the
 * whole panel and every key; its top strip keeps the launcher, with the
 * rightmost slot as ESC. The chevron, up while the device owns the strip,
 * or ESC in a screen, gives everything back to the app.
 */
#ifndef MENU_NAV_H_
#define MENU_NAV_H_

#include <stdbool.h>
#include <stdint.h>

/* What the device shows. */
enum menu_view {
	MENU_CLOSED = 0,  /* the app owns the panel and every key */
	MENU_LAUNCHER,    /* the device owns the top strip only */
	MENU_SCR_LOG,     /* setup screens: the device owns everything */
	MENU_SCR_NET,
	MENU_SCR_CLOCK,
};

/* A key, by where it is: the chevron, a top slot 2..7, a bottom key 1..8. */
enum menu_key_kind {
	MENU_KEY_CHEVRON = 0,
	MENU_KEY_TOP,
	MENU_KEY_BOTTOM,
};

struct menu_key {
	enum menu_key_kind kind;
	uint8_t index; /* MENU_KEY_TOP: slot 2..7; MENU_KEY_BOTTOM: key 1..8 */
};

/* What the device does besides changing the view. */
enum menu_action {
	MENU_ACT_NONE = 0,
	MENU_ACT_SAVER,      /* close the menu and show the screensaver now */
	MENU_ACT_SCREEN_KEY, /* a bottom key on a setup screen: its own action */
	MENU_ACT_FULL_REFRESH, /* a full refresh now, to clear ghosting */
};

struct menu_step {
	enum menu_view next;
	enum menu_action action;
	bool consumed; /* false: the key goes to the app */
};

/* Top slot that launches each entry, and the ESC slot of a setup screen. */
#define MENU_SLOT_LOG   2U
#define MENU_SLOT_NET   3U
#define MENU_SLOT_CLOCK 4U
#define MENU_SLOT_SAVER 5U
#define MENU_SLOT_ESC   7U

/* A short press (long_press = false) or a long press of `key` in view
 * `view`: the next view, the action, and whether the device keeps the key.
 * A long press of the chevron is a full refresh; other long presses of a
 * key the device owns are kept and do nothing, so none reach the app. */
struct menu_step menu_nav_step(enum menu_view view, struct menu_key key,
			       bool long_press);

/* The device owns the top strip (the launcher is drawn). */
bool menu_nav_owns_top(enum menu_view view);

/* A setup screen covers the panel. */
bool menu_nav_is_screen(enum menu_view view);

#endif /* MENU_NAV_H_ */
