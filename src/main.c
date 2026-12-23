/*
 * LLSS e-Ink Client — boot and init only
 *
 * main() initialises the display, starts WiFi provisioning, and returns.
 * All application logic runs in two statically-defined threads:
 *   llss_thread    (llss_thread.c)   — state machine + API calls
 *   display_thread (display_thread.c) — LVGL rendering
 *
 * Board: eink_llss_esp32 (ESP32-S3 N16R8)
 * RTOS:  Zephyr 4.3.0
 */

#include <stdint.h>

#include <zephyr/app_version.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>

#include "device_ui.h"
#include "display_thread.h"
#if defined(CONFIG_POWER_DEEP_SLEEP)
#include "deep_sleep.h"
#endif
#if defined(CONFIG_POWER_CYCLE)
#include "power_cycle.h"
#endif
#include "keymap.h"
#include "llss_thread.h"
#include "wifi_prov.h"

LOG_MODULE_REGISTER(main, LOG_LEVEL_INF);

int main(void)
{
	int32_t rc;

	/* USB JTAG enumeration, so the first lines reach a fresh console. Not
	 * on a timer wake: it would cost every battery-cycle wake 1.5 s. */
#if defined(CONFIG_POWER_DEEP_SLEEP)
	if (!deep_sleep_timer_wake())
#endif
	{
		k_msleep(1500);
	}

	LOG_INF("=== LLSS e-Ink Client v%s ===", APP_VERSION_STRING);

	ui_init();
	ui_log_push("=== LLSS e-Ink Client v" APP_VERSION_STRING " ===");
	rc = settings_subsys_init();
	if (rc) {
		LOG_ERR("settings_subsys_init failed: %d", rc);
	} else {
		(void)keymap_load();
		rc = settings_load_subtree("alarm");
		if (rc) {
			LOG_ERR("settings_load_subtree(alarm) failed: %d", rc);
		} else {
			device_ui_settings_ready();
		}
	}

	wifi_prov_init(llss_on_wifi);
#if defined(CONFIG_POWER_CYCLE)
	/* A clock-only wake: the screensaver redraws, the radio stays off
	 * (the LLSS thread starts WiFi if the device stays awake after all). */
	if (power_cycle_clock_only()) {
		deep_sleep_radio_unused(true);
		return 0;
	}
#endif
	wifi_prov_start();

	return 0;
}
