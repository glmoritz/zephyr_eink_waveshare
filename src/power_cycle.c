/*
 * Battery cycle: see power_cycle.h and docs/POWER.md. The timing rules are
 * pure and tested (power_plan_cycle_sleep_ms, power_plan_clock_only_wake).
 */
#include "power_cycle.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include <zephyr/device.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/retention/retention.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/clock.h>

#include "deep_sleep.h"
#include "display_thread.h"
#include "ntp_sync.h"
#include "power_monitor.h"
#include "power_plan.h"
#include "system_flags.h"

LOG_MODULE_REGISTER(power_cycle, LOG_LEVEL_INF);

#define CYCLE_RET DEVICE_DT_GET(DT_NODELABEL(cycle_retention))

/* Poll period while waiting for the UI to settle before a sleep, ms. */
#define SETTLE_POLL_MS 20

/* Poll period while waiting for a due NTP sync before a sleep, ms. */
#define NTP_POLL_MS 100

/* What one wake leaves the next. */
struct cycle_rec {
	char frame_id[DISPLAY_FRAME_ID_LEN]; /* newest frame known */
	struct saver_resume saver;           /* the screensaver */
	uint32_t slept_ms;                   /* the sleep that ends in the next wake */
	uint32_t aim_min;                    /* the minute it wakes for, since the epoch */
	uint16_t ready_ms;                   /* smoothed wake-to-first-poll, 0 = none */
	uint8_t clock_only;                  /* the next wake skips the network */
	uint8_t wakes_since_net;             /* clock-only wakes since the network */
	uint8_t frame_changed;               /* network wakes left that wait for a late frame */
	uint8_t critical;                    /* a critical-battery sleep */
	struct power_keep power;             /* the power monitor's state */
};

/* The area holds the record, its 2-byte prefix and its CRC32. */
BUILD_ASSERT(sizeof(struct cycle_rec) + 2U + 4U <=
	     DT_REG_SIZE(DT_NODELABEL(cycle_retention)),
	     "cycle_retention too small for struct cycle_rec");

static struct cycle_rec boot_rec; /* read at boot */
static bool resumed;              /* boot_rec is from the last cycle's sleep */
static uint32_t ready_now_ms;     /* this wake's wake-to-first-poll, 0 = none */
static int64_t first_poll_ms = -1; /* wall clock of this wake's first poll */

/* `power stay on`: the battery cycle never sleeps (bench work on battery).
 * Kept in settings ("power/stay") so it survives a power-off. */
static bool stay_awake;
static bool stay_loaded;

static int stay_load_cb(const char *key, size_t len, settings_read_cb read_cb,
			void *cb_arg, void *param)
{
	uint8_t v;

	ARG_UNUSED(param);
	if ((key == NULL) || (strcmp(key, "stay") != 0) || (len != sizeof(v))) {
		return 0;
	}
	if (read_cb(cb_arg, &v, sizeof(v)) == sizeof(v)) {
		stay_awake = (v != 0U);
	}
	return 0;
}

bool power_cycle_stay(void)
{
	/* Lazy: settings come up in main(), after this file's SYS_INIT. */
	if (!stay_loaded &&
	    (settings_load_subtree_direct("power", stay_load_cb, NULL) == 0)) {
		stay_loaded = true;
		if (stay_awake) {
			LOG_WRN("power stay on: the battery cycle won't sleep");
		}
	}
	return stay_awake;
}

int power_cycle_stay_set(bool on)
{
	uint8_t v = on ? 1U : 0U;
	int err = settings_save_one("power/stay", &v, sizeof(v));

	if (err == 0) {
		stay_awake = on;
		stay_loaded = true;
	}
	return err;
}

static int power_cycle_boot(void)
{
	const struct device *ret = CYCLE_RET;

	if (!device_is_ready(ret) || (retention_is_valid(ret) != 1)) {
		return 0;
	}
	/* One wake per record: a reset or a button wake starts fresh. */
	if (deep_sleep_timer_wake() &&
	    (retention_read(ret, 0, (uint8_t *)&boot_rec, sizeof(boot_rec)) == 0)) {
		boot_rec.frame_id[sizeof(boot_rec.frame_id) - 1U] = '\0';
		resumed = true;
	}
	(void)retention_clear(ret);
	if (resumed && (boot_rec.critical != 0U)) {
		LOG_INF("Critical battery wake after %u ms: checking for USB",
			boot_rec.slept_ms);
	} else if (resumed) {
		LOG_INF("Battery cycle wake: %s, saver %s, slept %u ms",
			(boot_rec.clock_only != 0U) ? "clock only" : "network",
			(boot_rec.saver.up != 0U) ? "up" : "down", boot_rec.slept_ms);
	}
	return 0;
}

/* After deep_sleep's wake cause (APPLICATION 0), before main(). */
SYS_INIT(power_cycle_boot, APPLICATION, 1);

bool power_cycle_resumed(void)
{
	return resumed;
}

bool power_cycle_clock_only(void)
{
	return resumed && (boot_rec.clock_only != 0U) && !power_cycle_stay();
}

const struct power_keep *power_cycle_power_keep(uint32_t *slept_ms)
{
	if (!resumed) {
		return NULL;
	}
	if (slept_ms != NULL) {
		*slept_ms = boot_rec.slept_ms;
	}
	return &boot_rec.power;
}

bool power_cycle_critical_wake(void)
{
	return resumed && (boot_rec.critical != 0U);
}

const char *power_cycle_frame_id(void)
{
	return resumed ? boot_rec.frame_id : "";
}

const struct saver_resume *power_cycle_saver(uint32_t *slept_ms)
{
	if (!resumed) {
		return NULL;
	}
	if (slept_ms != NULL) {
		*slept_ms = boot_rec.slept_ms;
	}
	return &boot_rec.saver;
}

bool power_cycle_due(void)
{
	return (power_mode_now() == POWER_MODE_IDLE) &&
	       ((sys_flag_get() & SYS_FLAG_TIME_VALID) != 0u) &&
	       !power_cycle_stay();
}

static int64_t wall_ms(void)
{
	struct timespec ts;

	if (sys_clock_gettime(SYS_CLOCK_REALTIME, &ts) != 0) {
		return -1;
	}
	return ((int64_t)ts.tv_sec * MSEC_PER_SEC) + (ts.tv_nsec / NSEC_PER_MSEC);
}

int power_cycle_sleep_critical(void)
{
	const struct device *ret = CYCLE_RET;
	struct cycle_rec rec = {0};
	int32_t waited = 0;

	/* The "charge me" screen reaches the glass first. */
	while (!display_idle() && (waited < CONFIG_POWER_CYCLE_SETTLE_MS)) {
		k_msleep(SETTLE_POLL_MS);
		waited += SETTLE_POLL_MS;
	}
	rec.critical = 1U;
	rec.clock_only = 1U; /* the wake leaves the radio off */
	power_monitor_keep(&rec.power);
	rec.slept_ms = (uint32_t)CONFIG_POWER_CRITICAL_SLEEP_MIN * 60U * MSEC_PER_SEC;
	if (!device_is_ready(ret) ||
	    (retention_write(ret, 0, (const uint8_t *)&rec, sizeof(rec)) < 0)) {
		LOG_WRN("Critical sleep: state not kept; the wake starts fresh");
	}
#if defined(CONFIG_POWER_CRITICAL_PMIC_OFF)
	/* Off at the PMIC: plugging USB in starts the board at once, and
	 * nothing drains the cell meanwhile. Not while USB is really in (only
	 * `power fake` gets here then): nothing would start it again. */
	if (!power_usb_present()) {
		LOG_WRN("Battery critical: power off until USB is plugged in");
		return deep_sleep_power_off(power_pmic_off, rec.slept_ms);
	}
#endif
	LOG_WRN("Battery critical: deep sleep, USB checked every %d min",
		CONFIG_POWER_CRITICAL_SLEEP_MIN);
	return deep_sleep_enter_ms(rec.slept_ms);
}

uint32_t power_cycle_poll_hold_ms(void)
{
	int64_t now;
	int64_t hold;

	if (!resumed || (boot_rec.clock_only != 0U) || (ready_now_ms != 0U)) {
		return 0U;
	}
	ready_now_ms = MAX(k_uptime_get_32(), 1U);
	now = wall_ms();
	hold = ((int64_t)boot_rec.aim_min * 60000) + CONFIG_POWER_CYCLE_POLL_DELAY_MS - now;
	/* A clock off by more than the lead is not worth waiting on. */
	if ((now < 0) || (hold <= 0) || (hold > CONFIG_POWER_CYCLE_MAX_LEAD_MS)) {
		hold = 0;
	}
	first_poll_ms = now + hold;
	LOG_INF("Battery cycle: ready %u ms after the wake; first poll in %lld ms",
		ready_now_ms, hold);
	return (uint32_t)hold;
}

bool power_cycle_frame_late(const char *frame_id)
{
	int64_t now = wall_ms();

	return resumed && (boot_rec.clock_only == 0U) && (boot_rec.frame_changed != 0U) &&
	       (first_poll_ms >= 0) && (now >= 0) &&
	       (now < (first_poll_ms + CONFIG_POWER_CYCLE_FRAME_WAIT_MS)) &&
	       (strcmp((frame_id != NULL) ? frame_id : "", boot_rec.frame_id) == 0);
}

int power_cycle_sleep(const char *frame_id)
{
	const struct device *ret = CYCLE_RET;
	struct cycle_rec rec = {0};
	int32_t waited = 0;
	int64_t now;
	uint32_t since_net;
	uint32_t lead;
	uint32_t ready;

	/* The panel and the saver finish what they draw for this minute. */
	while (!(display_idle() && device_ui_ready_to_sleep()) &&
	       (waited < CONFIG_POWER_CYCLE_SETTLE_MS)) {
		k_msleep(SETTLE_POLL_MS);
		waited += SETTLE_POLL_MS;
	}
	if (waited >= CONFIG_POWER_CYCLE_SETTLE_MS) {
		LOG_WRN("Battery cycle: the display didn't settle in %d ms",
			CONFIG_POWER_CYCLE_SETTLE_MS);
	}

	/* A clock due for NTP is synced before the sleep, on a wake with the
	 * network; one that can't sync in time tries again at the next. */
	if (!power_cycle_clock_only() && ntp_sync_due()) {
		waited = 0;
		LOG_INF("Battery cycle: the clock is due for NTP; waiting up to %d ms",
			CONFIG_POWER_CYCLE_NTP_WAIT_MS);
		while (ntp_sync_due() && (waited < CONFIG_POWER_CYCLE_NTP_WAIT_MS)) {
			k_msleep(NTP_POLL_MS);
			waited += NTP_POLL_MS;
		}
		if (ntp_sync_due()) {
			LOG_WRN("Battery cycle: no NTP sync in %d ms (last %u); the next "
				"network wake tries again",
				CONFIG_POWER_CYCLE_NTP_WAIT_MS, ntp_sync_last_s());
		}
	}

	(void)snprintf(rec.frame_id, sizeof(rec.frame_id), "%s",
		       (frame_id != NULL) ? frame_id : "");
	device_ui_saver_get(&rec.saver);
	power_monitor_keep(&rec.power);

	since_net = power_cycle_clock_only() ? boot_rec.wakes_since_net : 0U;
	rec.clock_only = power_plan_clock_only_wake(rec.saver.up != 0U, since_net,
						    CONFIG_POWER_CYCLE_NET_EVERY) ? 1U : 0U;
	rec.wakes_since_net = (rec.clock_only != 0U) ? (uint8_t)(since_net + 1U) : 0U;

	/* What the network wakes learned: their time to the first poll, and
	 * whether the server's frame changes every minute. A new frame gives
	 * the next POWER_CYCLE_FRAME_WAIT_WAKES network wakes the late-frame
	 * wait; a wake without one uses one up. One early poll (the old frame
	 * again) must not switch the wait off for the wakes after it. */
	ready = resumed ? boot_rec.ready_ms : 0U;
	rec.frame_changed = resumed ? boot_rec.frame_changed : 0U;
	if (ready_now_ms != 0U) {
		ready = MIN(power_plan_ready_avg(ready, ready_now_ms), UINT16_MAX);
		if (strcmp(rec.frame_id, boot_rec.frame_id) != 0) {
			rec.frame_changed = CONFIG_POWER_CYCLE_FRAME_WAIT_WAKES;
		} else if (rec.frame_changed != 0U) {
			rec.frame_changed--;
		} else {
			/* nothing learned: no wait */
		}
	}
	rec.ready_ms = (uint16_t)ready;
	lead = (rec.clock_only != 0U) ? CONFIG_POWER_CYCLE_WAKE_LEAD_MS :
		power_plan_cycle_lead_ms(ready, CONFIG_POWER_CYCLE_READY_MARGIN_MS,
					 CONFIG_POWER_CYCLE_WAKE_LEAD_MS,
					 CONFIG_POWER_CYCLE_MAX_LEAD_MS);
	now = wall_ms();
	rec.slept_ms = (now < 0) ? (60U * MSEC_PER_SEC) :
		power_plan_cycle_sleep_ms(now, lead, CONFIG_POWER_CYCLE_MIN_SLEEP_MS);
	rec.aim_min = (now < 0) ? 0U :
		(uint32_t)((now + (int64_t)rec.slept_ms + lead + 30000) / 60000);

	if (!device_is_ready(ret) ||
	    (retention_write(ret, 0, (const uint8_t *)&rec, sizeof(rec)) < 0)) {
		LOG_WRN("Battery cycle: state not kept; the wake starts fresh");
	}
	LOG_INF("Battery cycle: sleep %u ms (lead %u ms, ready ~%u ms), next wake %s "
		"(saver %s, frame %s, late-frame wait %u)",
		rec.slept_ms, lead, ready, (rec.clock_only != 0U) ? "clock only" : "network",
		(rec.saver.up != 0U) ? "up" : "down", rec.frame_id,
		rec.frame_changed);
	return deep_sleep_enter_ms(rec.slept_ms);
}
