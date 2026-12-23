#ifndef KEYMAP_H_
#define KEYMAP_H_

/*
 * Key remap for a board whose keys are wired to the MCP23017 in another
 * order than the devicetree says. Off by default: keys are then exactly the
 * devicetree's. Kept in flash (settings "keymap/..."), changed live with the
 * `keymap` shell command.
 *
 * It works per expander pin, not per key: a pin that has no key in the
 * standard wiring (GPB0) can get one.
 */

#include <stdbool.h>
#include <stdint.h>

#include "input_events.h"

#define KEYMAP_PINS 16 /* GPA0..GPA7 = 0..7, GPB0..GPB7 = 8..15 */

/** Logical button of a raw devicetree key code, or UI_BTN_NONE. */
enum ui_btn keymap_translate(int32_t raw_code);

/** Expander pin for "A0".."A7" / "B0".."B7" (any case), or -1. */
int keymap_pin_from_name(const char *name);

bool keymap_enabled(void);
void keymap_enable(bool on);

/** Key number the remap gives a pin: 1..8, 10..16, or 0 for no key. */
uint8_t keymap_get(int pin);

/** @return 0, or -EINVAL for a bad pin or key number. */
int keymap_set(int pin, uint8_t key);

/** Default table, remap off. */
void keymap_reset(void);

/** Load the stored remap; after settings_subsys_init(). */
int keymap_load(void);

#endif /* KEYMAP_H_ */
