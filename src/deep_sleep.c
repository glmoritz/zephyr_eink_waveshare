/*
 * Deep sleep (docs/POWER.md phase 4).
 *
 * First step: `power sleep <s>` puts the board into deep sleep with a timer
 * wake, and the boot logs why it woke. Enough to measure the deep-sleep
 * current and the cost of a wake on the bench. Wake buttons, the resume
 * state and keeping the panel image come later.
 *
 * Only CONFIG_POWEROFF: soc/espressif/common/poweroff.c keeps the RTC
 * domain on and calls esp_deep_sleep_start(). CONFIG_PM stays off.
 */
#include "deep_sleep.h"

#include <errno.h>

#include <zephyr/device.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/logging/log_ctrl.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/wifi_mgmt.h>
#include <zephyr/pm/device.h>
#include <zephyr/sys/poweroff.h>

#include <esp_sleep.h>
#include <driver/gpio.h>

#include "display_thread.h"

#define EPD_NODE DT_CHOSEN(zephyr_display)

LOG_MODULE_REGISTER(deep_sleep, LOG_LEVEL_INF);

static const char *wake_cause_name(uint32_t causes)
{
	/* No wake source: 0 on older HALs, BIT(ESP_SLEEP_WAKEUP_UNDEFINED) on
	 * the one in Zephyr 4.6. */
	causes &= ~BIT(ESP_SLEEP_WAKEUP_UNDEFINED);
	if (causes == 0u) {
		return "power-on or reset";
	}
	switch ((esp_sleep_wakeup_cause_t)__builtin_ctz(causes)) {
	case ESP_SLEEP_WAKEUP_TIMER:
		return "timer";
	case ESP_SLEEP_WAKEUP_EXT0:
	case ESP_SLEEP_WAKEUP_EXT1:
	case ESP_SLEEP_WAKEUP_GPIO:
		return "button";
	default:
		return "other";
	}
}

static bool timer_wake;
static bool radio_unused;

void deep_sleep_radio_unused(bool unused)
{
	radio_unused = unused;
}

static int deep_sleep_log_wake(void)
{
	uint32_t causes = esp_sleep_get_wakeup_causes();

	timer_wake = (causes & BIT(ESP_SLEEP_WAKEUP_TIMER)) != 0U;
	LOG_INF("Wake cause: %s (0x%x)", wake_cause_name(causes), causes);
	return 0;
}

bool deep_sleep_timer_wake(void)
{
	return timer_wake;
}

/* Early: the battery cycle and the power monitor ask at their init. */
SYS_INIT(deep_sleep_log_wake, APPLICATION, 0);

/* Pads whose level must survive deep sleep, where an unheld digital pad
 * floats: the speaker amplifier's CTRL (board DT amp_ctrl_hog, driven low
 * from boot). The hold outlives the wake, which is fine: the pad stays low. */
#define AMP_CTRL_HOG DT_NODELABEL(amp_ctrl_hog)

static void hold_sleep_pads(void)
{
#if DT_NODE_EXISTS(AMP_CTRL_HOG)
	const uint32_t pad = DT_PROP_BY_IDX(AMP_CTRL_HOG, gpios, 0) +
			     (DT_SAME_NODE(DT_PARENT(AMP_CTRL_HOG), DT_NODELABEL(gpio1)) ? 32U : 0U);

	(void)gpio_hold_en((gpio_num_t)pad);
	gpio_deep_sleep_hold_en();
#endif
}

int deep_sleep_enter(uint32_t seconds)
{
	if ((seconds == 0u) || (seconds > (UINT32_MAX / MSEC_PER_SEC))) {
		return -EINVAL;
	}
	return deep_sleep_enter_ms(seconds * MSEC_PER_SEC);
}

/* What a sleep and a power off share: WiFi off, the panel suspended (its
 * image and refresh state kept), the pads held. */
static void sleep_prepare(void)
{
	struct net_if *sta = net_if_get_wifi_sta();

	/* Deauthenticate first, so the AP doesn't keep a session for us.
	 * Ignore the result: sleeping is the point, connected or not. */
	if ((sta != NULL) && !radio_unused) {
		(void)net_mgmt(NET_REQUEST_WIFI_DISCONNECT, sta, NULL, 0);
		k_msleep(CONFIG_POWER_SLEEP_DISCONNECT_MS);
	}

	/* The panel keeps the image unpowered; suspending it keeps the
	 * controller RAM and the driver's refresh state too, so the wake goes
	 * on with partial refreshes instead of a flash. lvgl_mutex is never
	 * released: nothing may touch the panel after this. */
#if DT_NODE_EXISTS(EPD_NODE)
	k_mutex_lock(&lvgl_mutex, K_FOREVER);
	int err = pm_device_action_run(DEVICE_DT_GET(EPD_NODE), PM_DEVICE_ACTION_SUSPEND);

	if (err < 0) {
		LOG_WRN("Panel suspend: %d (the wake will refresh fully)", err);
	}
#endif

	hold_sleep_pads();
}

int deep_sleep_enter_ms(uint32_t ms)
{
	if (ms == 0u) {
		return -EINVAL;
	}
	sleep_prepare();

	LOG_INF("Deep sleep for %u ms", ms);
	LOG_PANIC();

	if (esp_sleep_enable_timer_wakeup((uint64_t)ms * USEC_PER_MSEC) != ESP_OK) {
		return -EINVAL;
	}
	sys_poweroff();
	return -EIO; /* not reached */
}

int deep_sleep_power_off(int (*cut)(void), uint32_t fallback_ms)
{
	int err;

	if ((cut == NULL) || (fallback_ms == 0u)) {
		return -EINVAL;
	}
	sleep_prepare();

	LOG_WRN("Power off (the PMIC); deep sleep for %u ms if it stays on",
		fallback_ms);
	LOG_PANIC();

	err = cut();
	if (err == -EAGAIN) {
		/* Refused (USB came in): a quick reboot finds it. */
		fallback_ms = MSEC_PER_SEC;
	} else {
		/* The rails fall within a few ms; still here means the PMIC
		 * refused. */
		k_busy_wait(500U * USEC_PER_MSEC);
	}
	LOG_ERR("PMIC power off not done (%d): deep sleep %u ms instead", err,
		fallback_ms);
	if (esp_sleep_enable_timer_wakeup((uint64_t)fallback_ms * USEC_PER_MSEC) != ESP_OK) {
		return -EINVAL;
	}
	sys_poweroff();
	return -EIO; /* not reached */
}
