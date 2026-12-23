/*
 * Key remap, see keymap.h.
 */

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

#include "keymap.h"

/* zephyr,code of each expander pin: mirrors the gpio-keys nodes in
 * boards/eink_llss_esp32_procpu.overlay. */
static const int32_t pin_code[KEYMAP_PINS] = {
	INPUT_KEY_6,   INPUT_KEY_5,   INPUT_KEY_4,   INPUT_KEY_3,   /* GPA0..3 */
	INPUT_KEY_2,   INPUT_KEY_1,   INPUT_KEY_7,   INPUT_KEY_8,   /* GPA4..7 */
	INPUT_KEY_F17, INPUT_KEY_F15, INPUT_KEY_F14, INPUT_KEY_F16, /* GPB0..3 */
	INPUT_KEY_F13, INPUT_KEY_F12, INPUT_KEY_F11, INPUT_KEY_F10, /* GPB4..7 */
};

/* The remap to start from: both rows wired straight, left to right
 * GPA7..GPA0 for keys 1-8 and GPB6..GPB0 for keys 10-16 (the bench board). */
static const uint8_t default_key[KEYMAP_PINS] = {
	8, 7, 6, 5, 4, 3, 2, 1,
	16, 15, 14, 13, 12, 11, 10, 0,
};

/* Single bytes, written by the shell and read by the input thread. In
 * internal DRAM (.bss/.data): flash I/O needs it, see llss_storage.c. */
static uint8_t pin_key[KEYMAP_PINS] = {
	8, 7, 6, 5, 4, 3, 2, 1,
	16, 15, 14, 13, 12, 11, 10, 0,
};
static atomic_t enabled;

enum ui_btn keymap_translate(int32_t raw_code)
{
	if (atomic_get(&enabled) == 0) {
		return ui_btn_from_keycode(raw_code);
	}
	for (int pin = 0; pin < KEYMAP_PINS; pin++) {
		if (pin_code[pin] == raw_code) {
			return ui_btn_from_number(pin_key[pin]);
		}
	}
	return UI_BTN_NONE;
}

int keymap_pin_from_name(const char *name)
{
	if ((name == NULL) || (strlen(name) != 2U) ||
	    (name[1] < '0') || (name[1] > '7')) {
		return -1;
	}

	int port = toupper((unsigned char)name[0]) - 'A';

	if ((port != 0) && (port != 1)) {
		return -1;
	}
	return (port * 8) + (name[1] - '0');
}

bool keymap_enabled(void)
{
	return atomic_get(&enabled) != 0;
}

void keymap_enable(bool on)
{
	atomic_set(&enabled, on ? 1 : 0);
}

uint8_t keymap_get(int pin)
{
	return ((pin >= 0) && (pin < KEYMAP_PINS)) ? pin_key[pin] : 0U;
}

int keymap_set(int pin, uint8_t key)
{
	if ((pin < 0) || (pin >= KEYMAP_PINS)) {
		return -EINVAL;
	}
	if ((key != 0U) && (ui_btn_from_number(key) == UI_BTN_NONE)) {
		return -EINVAL;
	}
	pin_key[pin] = key;
	return 0;
}

void keymap_reset(void)
{
	keymap_enable(false);
	memcpy(pin_key, default_key, sizeof(pin_key));
}

#if defined(CONFIG_SETTINGS)
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>

LOG_MODULE_REGISTER(keymap, LOG_LEVEL_INF);

static int keymap_settings_set(const char *name, size_t len,
			       settings_read_cb read_cb, void *cb_arg)
{
	static uint8_t buf[KEYMAP_PINS];

	if (strcmp(name, "on") == 0) {
		if ((len == 1U) && (read_cb(cb_arg, buf, 1) == 1)) {
			keymap_enable(buf[0] != 0U);
		}
	} else if (strcmp(name, "pins") == 0) {
		if ((len == sizeof(buf)) &&
		    (read_cb(cb_arg, buf, sizeof(buf)) == (ssize_t)sizeof(buf))) {
			for (int pin = 0; pin < KEYMAP_PINS; pin++) {
				(void)keymap_set(pin, buf[pin]);
			}
		}
	} else {
		return -ENOENT;
	}
	return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(keymap, "keymap", NULL, keymap_settings_set,
			       NULL, NULL);

int keymap_load(void)
{
	int rc = settings_load_subtree("keymap");

	if (rc != 0) {
		LOG_ERR("settings_load_subtree(keymap): %d", rc);
	} else if (keymap_enabled()) {
		LOG_INF("Key remap on");
	} else {
		/* standard wiring, nothing to say */
	}
	return rc;
}

#if defined(CONFIG_SHELL)
#include <zephyr/shell/shell.h>

static int keymap_save(const struct shell *sh)
{
	static uint8_t on;
	int rc = settings_save_one("keymap/pins", pin_key, sizeof(pin_key));

	on = keymap_enabled() ? 1U : 0U;
	if (rc == 0) {
		rc = settings_save_one("keymap/on", &on, sizeof(on));
	}
	if (rc != 0) {
		shell_error(sh, "Not saved: %d (active until reboot)", rc);
	}
	return rc;
}

static int cmd_keymap_show(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	shell_print(sh, "Key remap: %s", keymap_enabled() ? "on" : "off");
	for (int pin = 0; pin < KEYMAP_PINS; pin++) {
		shell_print(sh, "  %c%d -> %u", (pin < 8) ? 'A' : 'B', pin % 8,
			    pin_key[pin]);
	}
	return 0;
}

static int cmd_keymap_on(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	keymap_enable(true);
	shell_print(sh, "Key remap: on");
	return keymap_save(sh);
}

static int cmd_keymap_off(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	keymap_enable(false);
	shell_print(sh, "Key remap: off");
	return keymap_save(sh);
}

static int cmd_keymap_set(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);

	char *end = NULL;
	long key = strtol(argv[2], &end, 10);

	if ((end == argv[2]) || (*end != '\0') || (key < 0) || (key > 16) ||
	    (keymap_set(keymap_pin_from_name(argv[1]), (uint8_t)key) != 0)) {
		shell_error(sh, "Usage: keymap set <A0..A7|B0..B7> "
			    "<1..8|10..16, 0 = no key>");
		return -EINVAL;
	}
	return keymap_save(sh);
}

static int cmd_keymap_reset(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	keymap_reset();
	shell_print(sh, "Key remap: off, default table");
	return keymap_save(sh);
}

SHELL_STATIC_SUBCMD_SET_CREATE(sub_keymap,
	SHELL_CMD_ARG(show, NULL, "State and table", cmd_keymap_show, 1, 0),
	SHELL_CMD_ARG(on, NULL, "Use the remap", cmd_keymap_on, 1, 0),
	SHELL_CMD_ARG(off, NULL, "Standard wiring", cmd_keymap_off, 1, 0),
	SHELL_CMD_ARG(set, NULL, "<pin A0..B7> <key 1..8|10..16|0>",
		      cmd_keymap_set, 3, 0),
	SHELL_CMD_ARG(reset, NULL, "Default table, off", cmd_keymap_reset, 1, 0),
	SHELL_SUBCMD_SET_END
);

SHELL_CMD_REGISTER(keymap, &sub_keymap,
		   "Key remap for a board wired in another order (saved)", NULL);
#endif /* CONFIG_SHELL */
#endif /* CONFIG_SETTINGS */
