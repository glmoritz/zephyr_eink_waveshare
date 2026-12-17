/*
 * Device menu navigation (menu_nav.h). Pure; tests in tests/menu_nav.
 */
#include "menu_nav.h"

bool menu_nav_is_screen(enum menu_view view)
{
	return (view == MENU_SCR_LOG) || (view == MENU_SCR_NET) ||
	       (view == MENU_SCR_CLOCK);
}

bool menu_nav_owns_top(enum menu_view view)
{
	return view != MENU_CLOSED;
}

/* A launcher slot pressed: the screen it opens, or the saver. */
static struct menu_step launch(enum menu_view view, uint8_t slot)
{
	struct menu_step s = { .next = view, .action = MENU_ACT_NONE,
			       .consumed = true };

	switch (slot) {
	case MENU_SLOT_LOG:
		s.next = MENU_SCR_LOG;
		break;
	case MENU_SLOT_NET:
		s.next = MENU_SCR_NET;
		break;
	case MENU_SLOT_CLOCK:
		s.next = MENU_SCR_CLOCK;
		break;
	case MENU_SLOT_SAVER:
		s.next = MENU_CLOSED;
		s.action = MENU_ACT_SAVER;
		break;
	case MENU_SLOT_ESC:
		if (menu_nav_is_screen(view)) {
			s.next = MENU_CLOSED;
		}
		break;
	default:
		break; /* an empty slot: kept, nothing happens */
	}
	return s;
}

struct menu_step menu_nav_step(enum menu_view view, struct menu_key key,
			       bool long_press)
{
	const bool press = !long_press;

	struct menu_step s = { .next = view, .action = MENU_ACT_NONE,
			       .consumed = true };

	switch (key.kind) {
	case MENU_KEY_CHEVRON:
		/* Always the device's: never sent to the app. A long press
		 * clears ghosting and leaves the view as it is. */
		if (press) {
			s.next = (view == MENU_CLOSED) ? MENU_LAUNCHER : MENU_CLOSED;
		} else {
			s.action = MENU_ACT_FULL_REFRESH;
		}
		break;

	case MENU_KEY_TOP:
		if (view == MENU_CLOSED) {
			s.consumed = false; /* the app's top strip */
		} else if (press) {
			s = launch(view, key.index);
		} else {
			/* kept: the device owns the strip */
		}
		break;

	case MENU_KEY_BOTTOM:
	default:
		if (!menu_nav_is_screen(view)) {
			s.consumed = false; /* the app's bottom row */
		} else if (press) {
			s.action = MENU_ACT_SCREEN_KEY;
		} else {
			/* kept: the screen owns the keys */
		}
		break;
	}
	return s;
}
