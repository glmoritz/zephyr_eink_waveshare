/*
 * Power monitor. See power_monitor.h and docs/POWER.md.
 *
 * Every CONFIG_POWER_MON_PERIOD_S, or at once when the quick check of USB
 * and charging (every CONFIG_POWER_VBUS_POLL_MS) sees a change:
 *   1. read the AXP2101 charger + fuel gauge (or the `power fake` sample),
 *   2. run the pure policy (power_policy.c) and plan (power_plan.c),
 *   3. act: the "charge me" lock, the low-battery notice, WiFi power save,
 *   4. publish: system flags on change only, snapshot under a spinlock,
 *   5. log transitions, and the charge whenever it moves on battery.
 *
 * The poll cadence is not pushed from here: LLSS asks power_poll_interval_ms()
 * right before each wait, so a button press takes effect at once.
 *
 * Without the PMIC (native_sim) every sample is "not read", which the policy
 * maps to external power: the device behaves as before battery support.
 */
#include "power_monitor.h"

#include <stdlib.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/kernel.h>
#include <zephyr/retention/retention.h>
#include <zephyr/logging/log.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/util.h>

#include "display_thread.h"
#include "material_icons.h"
#include "sys_zone.h"
#include "system_flags.h"
#if defined(CONFIG_POWER_DEEP_SLEEP)
#include "deep_sleep.h"
#endif
#if defined(CONFIG_POWER_CYCLE)
#include "power_cycle.h"
#endif

#if defined(CONFIG_LLSS_OTA)
#include "llss_ota.h"
#endif

LOG_MODULE_REGISTER(power, LOG_LEVEL_INF);

#define CHARGER_NODE DT_NODELABEL(charger)
#define GAUGE_NODE   DT_NODELABEL(fuel_gauge)

#if DT_NODE_HAS_STATUS_OKAY(CHARGER_NODE) && \
	DT_NODE_HAS_STATUS_OKAY(GAUGE_NODE) && \
	defined(CONFIG_CHARGER) && defined(CONFIG_FUEL_GAUGE)
#define POWER_HAVE_PMIC 1
#include <zephyr/drivers/charger.h>
#include <zephyr/drivers/fuel_gauge.h>
#else
#define POWER_HAVE_PMIC 0
#endif

#if defined(CONFIG_POWER_WIFI_PS) && defined(CONFIG_WIFI_ESP32)
#define POWER_HAVE_WIFI_PS 1
#include <esp_wifi.h>
#else
#define POWER_HAVE_WIFI_PS 0
#endif

#define POWER_THREAD_STACK    1280 /* peak 688 B measured on hardware */
#define POWER_THREAD_PRIORITY 11

#define POWER_FLAGS (SYS_FLAG_EXT_POWER | SYS_FLAG_BATTERY_LOW | \
		     SYS_FLAG_BATTERY_CRITICAL | SYS_FLAG_CHARGING)

static const struct power_thresholds thresholds = {
	.low_pct = CONFIG_POWER_LOW_PCT,
	.low_mv = CONFIG_POWER_LOW_MV,
	.critical_pct = CONFIG_POWER_CRITICAL_PCT,
	.critical_mv = CONFIG_POWER_CRITICAL_MV,
	.hyst_pct = CONFIG_POWER_HYST_PCT,
	.hyst_mv = CONFIG_POWER_HYST_MV,
	.confirm = (uint8_t)CONFIG_POWER_CONFIRM_SAMPLES,
};

static const struct power_plan_cfg plan_cfg = {
	.active_window_ms = (uint32_t)CONFIG_POWER_ACTIVE_WINDOW_S * MSEC_PER_SEC,
	.idle_poll_ms = CONFIG_POWER_IDLE_POLL_S * (int32_t)MSEC_PER_SEC,
	.mains_poll_ms = CONFIG_POWER_MAINS_POLL_MS,
	.low_notice_repeat_ms = (int64_t)CONFIG_POWER_LOW_NOTICE_REPEAT_MIN * 60 *
				MSEC_PER_SEC,
};

/* k_uptime_get_32() of the last button, ms. Boot counts as activity, so the
 * device starts ACTIVE; a timer wake does not (power_thread_fn). The 32-bit
 * clock wraps after 49.7 days; elapsed time is computed modulo 2^32. */
static atomic_t last_activity_ms32 = ATOMIC_INIT(0);

/* The mode the monitor last acted on (WiFi power save), for
 * power_note_activity() to know whether to act again at once. */
static atomic_t acted_mode = ATOMIC_INIT(POWER_MODE_MAINS);

/* Releases the monitor thread every tick (the quick USB check, or the full
 * period without it); power_monitor_kick() restarts it with no delay and
 * asks for a full sample. */
K_TIMER_DEFINE(power_timer, NULL, NULL);
static atomic_t full_req = ATOMIC_INIT(1);

#if CONFIG_POWER_VBUS_POLL_MS > 0
#define POWER_TICK K_MSEC(CONFIG_POWER_VBUS_POLL_MS)
#else
#define POWER_TICK K_SECONDS(CONFIG_POWER_MON_PERIOD_S)
#endif
#define POWER_FULL_MS ((int64_t)CONFIG_POWER_MON_PERIOD_S * MSEC_PER_SEC)

/* Guards `status`, `fake` and `fake_on`: written by the monitor thread and
 * the shell, read by any thread through power_monitor_get(). */
static struct k_spinlock status_lock;
static struct power_status status;  /* last published sample + verdict */
static struct power_sample fake;    /* `power fake` sample */
static bool fake_on;                /* use `fake` instead of the PMIC */

/* Bench: `power fake` survives deep sleep, so a kit on USB can run the
 * battery cycle (a wake would otherwise read USB again and stay awake). */
#if DT_NODE_HAS_STATUS_OKAY(DT_NODELABEL(power_fake_retention))
#define FAKE_RET DEVICE_DT_GET(DT_NODELABEL(power_fake_retention))
#else
#define FAKE_RET NULL
#endif

static __maybe_unused void fake_keep(void)
{
	const struct device *ret = FAKE_RET;

	if ((ret == NULL) || !device_is_ready(ret)) {
		return;
	}
	if (fake_on) {
		(void)retention_write(ret, 0, (const uint8_t *)&fake, sizeof(fake));
	} else {
		(void)retention_clear(ret);
	}
}

static void fake_restore(void)
{
	const struct device *ret = FAKE_RET;

	if ((ret == NULL) || !device_is_ready(ret) || (retention_is_valid(ret) != 1)) {
		return;
	}
	if (retention_read(ret, 0, (uint8_t *)&fake, sizeof(fake)) == 0) {
		fake_on = true;
		LOG_WRN("power fake kept across the sleep: usb=%d %d%% %d mV",
			fake.vbus_good, fake.battery_pct, fake.battery_mv);
	}
}

static struct power_sample read_pmic(void)
{
	struct power_sample s = {
		.read_ok = false,
		.vbus_good = false,
		.charging = false,
		.battery_present = false,
		.battery_mv = POWER_UNKNOWN,
		.battery_pct = POWER_UNKNOWN,
	};

#if POWER_HAVE_PMIC
	const struct device *const chg = DEVICE_DT_GET(CHARGER_NODE);
	const struct device *const gauge = DEVICE_DT_GET(GAUGE_NODE);
	union charger_propval cv = {0};
	union fuel_gauge_prop_val gv = {0};

	if (!device_is_ready(chg) || !device_is_ready(gauge)) {
		return s;
	}
	if (charger_get_prop(chg, CHARGER_PROP_ONLINE, &cv) != 0) {
		return s;
	}
	s.read_ok = true;
	s.vbus_good = (cv.online != CHARGER_ONLINE_OFFLINE);

	if (charger_get_prop(chg, CHARGER_PROP_STATUS, &cv) == 0) {
		s.charging = (cv.status == CHARGER_STATUS_CHARGING);
	}

	/* Battery detection may be unsupported (-ENOTSUP): then assume a
	 * cell; on USB the policy ignores the levels anyway. */
	s.battery_present = true;
	if (fuel_gauge_get_prop(gauge, FUEL_GAUGE_PRESENT_STATE, &gv) == 0) {
		s.battery_present = gv.present_state;
	}
	if (fuel_gauge_get_prop(gauge, FUEL_GAUGE_VOLTAGE, &gv) == 0) {
		s.battery_mv = gv.voltage / 1000; /* µV -> mV */
	}
	if (fuel_gauge_get_prop(gauge, FUEL_GAUGE_RELATIVE_STATE_OF_CHARGE,
				&gv) == 0) {
		s.battery_pct = CLAMP((int32_t)gv.relative_state_of_charge,
				      0, 100);
	}
#endif
	return s;
}

/* The quick check: USB and charging only (two charger reads, no gauge).
 * `real`: the PMIC even under `power fake`. False when it can't be read. */
static bool read_source_from(bool real, bool *vbus, bool *charging)
{
	bool ok = false;
	k_spinlock_key_t key = k_spin_lock(&status_lock);

	if (fake_on && !real) {
		*vbus = fake.vbus_good;
		*charging = fake.charging;
		ok = true;
	}
	k_spin_unlock(&status_lock, key);
	if (ok) {
		return true;
	}
#if POWER_HAVE_PMIC
	const struct device *const chg = DEVICE_DT_GET(CHARGER_NODE);
	union charger_propval cv = {0};

	if (!device_is_ready(chg) ||
	    (charger_get_prop(chg, CHARGER_PROP_ONLINE, &cv) != 0)) {
		return false;
	}
	*vbus = (cv.online != CHARGER_ONLINE_OFFLINE);
	*charging = false;
	if (charger_get_prop(chg, CHARGER_PROP_STATUS, &cv) == 0) {
		*charging = (cv.status == CHARGER_STATUS_CHARGING);
	}
	ok = true;
#else
	ARG_UNUSED(vbus);
	ARG_UNUSED(charging);
#endif
	return ok;
}

static bool read_source(bool *vbus, bool *charging)
{
	return read_source_from(false, vbus, charging);
}

bool power_usb_present(void)
{
	bool vbus = false;
	bool charging = false;

	/* Unreadable: assume USB, so nothing cuts the power on a guess. */
	return !read_source_from(true, &vbus, &charging) || vbus;
}

/* AXP2101 "common configuration" register; bit 0 powers every rail off
 * (XPowersLib shutdown()). No stock Zephyr driver exposes it (no ship mode).
 * The PMIC powers on again on a VBUS *insert* or the power key: switched off
 * with USB already in, it stays off (seen on the pccasav4 kit, 2026-12-11). */
#define AXP2101_REG_COMMON_CFG 0x10U
#define AXP2101_SOFT_PWROFF    BIT(0)

int power_pmic_off(void)
{
#if DT_NODE_HAS_STATUS_OKAY(DT_NODELABEL(axp2101))
	static const struct i2c_dt_spec pmic = I2C_DT_SPEC_GET(DT_NODELABEL(axp2101));

	if (!i2c_is_ready_dt(&pmic)) {
		return -ENODEV;
	}
	/* Last look, right before the cut: USB plugged in since the
	 * decision would never start the board again. */
	if (power_usb_present()) {
		return -EAGAIN;
	}
	return i2c_reg_update_byte_dt(&pmic, AXP2101_REG_COMMON_CFG,
				      AXP2101_SOFT_PWROFF, AXP2101_SOFT_PWROFF);
#else
	return -ENOTSUP;
#endif
}

#if POWER_HAVE_WIFI_PS
/* Maximum modem power save only while nobody waits on the device (IDLE /
 * CRITICAL). Otherwise restore the mode found before the first change:
 * ESP-IDF's default (minimum modem sleep). Zephyr's NET_REQUEST_WIFI_PS can't
 * be used: its "disabled" is WIFI_PS_NONE, worse than that default. */
static void wifi_ps_apply(enum power_mode mode)
{
	static bool max_applied;          /* WIFI_PS_MAX_MODEM is in force */
	static wifi_ps_type_t saved = WIFI_PS_MIN_MODEM; /* mode to restore */
	bool want = power_plan_wifi_max_ps(mode);
	esp_err_t rc = ESP_OK;

	if (want == max_applied) {
		return;
	}
	if (want) {
		if (esp_wifi_get_ps(&saved) != ESP_OK) {
			saved = WIFI_PS_MIN_MODEM;
		}
		rc = esp_wifi_set_ps(WIFI_PS_MAX_MODEM);
	} else {
		rc = esp_wifi_set_ps(saved);
	}
	if (rc == ESP_OK) {
		max_applied = want;
		LOG_INF("WiFi power save: %s", want ? "max modem" : "default");
	} else {
		LOG_WRN("esp_wifi_set_ps failed: %d", (int)rc);
	}
}
#else
static void wifi_ps_apply(enum power_mode mode)
{
	ARG_UNUSED(mode);
}
#endif

/* Uptime of the last low notice, or -1 since LOW rose (monitor thread; read
 * by power_monitor_keep() right before a sleep, when the thread is idle). */
static int64_t last_notice_ms = -1;

/* Stage 3: act on the new state. */
static void actuate(const struct power_state *prev,
		    const struct power_state *next,
		    const struct power_sample *s, int64_t now_ms)
{
	uint32_t idle_ms = k_uptime_get_32() -
			   (uint32_t)atomic_get(&last_activity_ms32);
	enum power_mode mode = power_plan_mode(next, idle_ms, &plan_cfg);

	if (next->critical && !prev->critical) {
		/* Title chicago_18 (accents ok), body geneva_14 (ASCII). */
		ui_power_lock(ICON_WARNING, "Bateria esgotada",
			      "Conecte o carregador para continuar.");
	} else if (!next->critical && prev->critical) {
		ui_power_unlock();
	} else {
		/* no change */
	}

	if (!next->low) {
		last_notice_ms = -1;
	} else if (power_plan_low_notice_due(next, now_ms, last_notice_ms,
					     &plan_cfg)) {
		char text[64];

		(void)snprintk(text, sizeof(text),
			       "Bateria fraca (%d%%). Conecte o carregador.",
			       s->battery_pct);
		ui_notice_show(text);
		LOG_INF("Notice: %s", text);
		last_notice_ms = now_ms;
	} else {
		/* not due */
	}

	wifi_ps_apply(mode);
	if ((enum power_mode)atomic_get(&acted_mode) != mode) {
		LOG_INF("Power mode: %s", power_plan_mode_name(mode));
	}
	atomic_set(&acted_mode, (atomic_val_t)mode);
}

static uint32_t flags_of(const struct power_state *st)
{
	uint32_t f = 0u;

	if (st->ext_power) {
		f |= SYS_FLAG_EXT_POWER;
	}
	if (st->low) {
		f |= SYS_FLAG_BATTERY_LOW;
	}
	if (st->critical) {
		f |= SYS_FLAG_BATTERY_CRITICAL;
	}
	if (st->charging) {
		f |= SYS_FLAG_CHARGING;
	}
	return f;
}

/* Flags only on change: sys_flag_set/clear raise system_flags_changed, which
 * wakes the display status renderer. */
static void publish_flags(const struct power_state *st)
{
	uint32_t want = flags_of(st);
	uint32_t have = sys_flag_get() & POWER_FLAGS;
	uint32_t to_set = want & ~have;
	uint32_t to_clear = have & ~want;

	if (to_set != 0u) {
		sys_flag_set(to_set);
	}
	if (to_clear != 0u) {
		sys_flag_clear(to_clear);
	}
}

static void log_edges(bool first, const struct power_state *prev,
		      const struct power_state *next,
		      const struct power_sample *s, int32_t last_pct)
{
	if (first || (prev->ext_power != next->ext_power)) {
		LOG_INF("%s (battery %s, %d%%, %d mV)",
			next->ext_power ? "External power" : "On battery",
			s->battery_present ? "present" : "absent",
			s->battery_pct, s->battery_mv);
	}
	if (!first && (prev->charging != next->charging)) {
		LOG_INF("Charging %s", next->charging ? "started" : "stopped");
	}
	if (prev->low != next->low) {
		LOG_WRN("Battery low %s (%d%%, %d mV)",
			next->low ? "SET" : "cleared",
			s->battery_pct, s->battery_mv);
	}
	if (prev->critical != next->critical) {
		LOG_WRN("Battery CRITICAL %s (%d%%, %d mV)",
			next->critical ? "SET" : "cleared",
			s->battery_pct, s->battery_mv);
	}
	/* On battery, one line per percent: a discharge curve in the log. */
	if (!next->ext_power && (s->battery_pct != last_pct)) {
		LOG_INF("Battery %d%%, %d mV", s->battery_pct, s->battery_mv);
	}
}

static void power_thread_fn(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	struct power_state state = {0}; /* the policy's last verdict */
	bool first = true;              /* no sample published yet */
	int32_t last_pct = POWER_UNKNOWN; /* charge at the last sample, % */

	fake_restore();

#if defined(CONFIG_POWER_DEEP_SLEEP)
	/* A timer wake is not a button: the battery cycle goes on idle. */
	if (deep_sleep_timer_wake()) {
		atomic_set(&last_activity_ms32,
			   (atomic_val_t)(k_uptime_get_32() - plan_cfg.active_window_ms - 1U));
	}
#endif

	struct power_sample last = {0}; /* the last full sample */
	int64_t next_full_ms = 0;        /* uptime of the next full sample */

#if defined(CONFIG_POWER_CYCLE)
	/* A battery-cycle wake goes on from the verdict before the sleep: the
	 * votes keep counting, a LOW or CRITICAL already set doesn't rise
	 * again (no second "charge me" screen, no notice before it is due). */
	uint32_t slept_ms = 0U;
	const struct power_keep *kept = power_cycle_power_keep(&slept_ms);

	if (kept != NULL) {
		state = kept->state;
		if (kept->notice_age_s >= 0) {
			last_notice_ms = MIN(-2, k_uptime_get() - (int64_t)slept_ms -
					 ((int64_t)kept->notice_age_s * MSEC_PER_SEC));
		}
	}
#endif

	k_timer_start(&power_timer, K_NO_WAIT, POWER_TICK);

	for (;;) {
		(void)k_timer_status_sync(&power_timer);

		bool vbus = false;
		bool charging = false;

		if (!first && (atomic_set(&full_req, 0) == 0) &&
		    (k_uptime_get() < next_full_ms) &&
		    (!read_source(&vbus, &charging) ||
		     ((vbus == last.vbus_good) && (charging == last.charging)))) {
			continue;
		}
		next_full_ms = k_uptime_get() + POWER_FULL_MS;

		struct power_sample s = read_pmic();
		bool faked = false;
		k_spinlock_key_t key = k_spin_lock(&status_lock);

		if (fake_on) {
			s = fake;
			faked = true;
		}
		k_spin_unlock(&status_lock, key);

		struct power_state next = power_policy_next(&s, &state,
							    &thresholds);
		int64_t now_ms = k_uptime_get();

		actuate(&state, &next, &s, now_ms);

		key = k_spin_lock(&status_lock);
		status.valid = true;
		status.faked = faked;
		status.sample = s;
		status.state = next;
		status.sample_ms = now_ms;
		k_spin_unlock(&status_lock, key);

		publish_flags(&next);
		log_edges(first, &state, &next, &s, last_pct);

		struct power_status shown = { .valid = true, .faked = faked,
					      .sample = s, .state = next,
					      .sample_ms = now_ms };
		struct sys_zone_state zone = sys_zone_state_of(&shown);

		ui_sys_zone_update(&zone);

		state = next;
		last = s;
		last_pct = s.battery_pct;
		first = false;
	}
}

K_THREAD_DEFINE(power_thread, POWER_THREAD_STACK, power_thread_fn,
		NULL, NULL, NULL, POWER_THREAD_PRIORITY, 0, 0);

void power_monitor_get(struct power_status *out)
{
	k_spinlock_key_t key = k_spin_lock(&status_lock);

	*out = status;
	k_spin_unlock(&status_lock, key);
}

void power_monitor_keep(struct power_keep *out)
{
	k_spinlock_key_t key = k_spin_lock(&status_lock);

	out->state = status.state;
	k_spin_unlock(&status_lock, key);
	out->notice_age_s = (last_notice_ms == -1) ? -1 :
		(int32_t)((k_uptime_get() - last_notice_ms) / MSEC_PER_SEC);
}

void power_monitor_kick(void)
{
	atomic_set(&full_req, 1);
	k_timer_start(&power_timer, K_NO_WAIT, POWER_TICK);
}

void power_note_activity(void)
{
	atomic_set(&last_activity_ms32, (atomic_val_t)k_uptime_get_32());
	/* Leaving IDLE: restore WiFi power save now, not at the next sample,
	 * so the interaction isn't slowed by listen-interval sleep. */
	if ((enum power_mode)atomic_get(&acted_mode) == POWER_MODE_IDLE) {
		power_monitor_kick();
	}
}

enum power_mode power_mode_now(void)
{
	struct power_state st = {0};
	bool valid = false;
	k_spinlock_key_t key = k_spin_lock(&status_lock);

	st = status.state;
	valid = status.valid;
	k_spin_unlock(&status_lock, key);

	uint32_t idle_ms = k_uptime_get_32() -
			   (uint32_t)atomic_get(&last_activity_ms32);

	/* Before the first sample: behave as on mains (as before battery
	 * support). */
	return valid ? power_plan_mode(&st, idle_ms, &plan_cfg)
		     : POWER_MODE_MAINS;
}

int32_t power_poll_interval_ms(int32_t server_ms)
{
	return power_plan_poll_ms(power_mode_now(), server_ms, &plan_cfg);
}

#if defined(CONFIG_LLSS_OTA)
/* OTA downloads and installs only on external power (docs/OTA.md). Overrides
 * the weak always-true default in llss_ota.c. */
bool llss_ota_power_ok(void)
{
	return (sys_flag_get() & SYS_FLAG_EXT_POWER) != 0u;
}
#endif

#if defined(CONFIG_SHELL)
/* ---- shell: `power`, `power fake <usb 0|1> <pct> <mv>`, `power fake off` ---- */

static int parse_int(const char *str, long min, long max, int32_t *out)
{
	char *end = NULL;
	long v = strtol(str, &end, 10);

	if ((end == str) || (*end != '\0') || (v < min) || (v > max)) {
		return -EINVAL;
	}
	*out = (int32_t)v;
	return 0;
}

static int cmd_power_show(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);

	struct power_status st;
	uint32_t f = sys_flag_get();

	power_monitor_get(&st);
	if (!st.valid) {
		shell_print(sh, "no sample yet");
		return 0;
	}
	shell_print(sh, "source:   %s%s", st.sample.read_ok ? "AXP2101" : "none (assumed USB)",
		    st.faked ? " [FAKE]" : "");
	shell_print(sh, "usb:      %s", st.sample.vbus_good ? "yes" : "no");
	shell_print(sh, "charging: %s", st.sample.charging ? "yes" : "no");
	shell_print(sh, "battery:  %s, %d%%, %d mV",
		    st.sample.battery_present ? "present" : "absent",
		    st.sample.battery_pct, st.sample.battery_mv);
	shell_print(sh, "flags:    EXT_POWER=%d CHARGING=%d LOW=%d CRITICAL=%d",
		    (f & SYS_FLAG_EXT_POWER) != 0u, (f & SYS_FLAG_CHARGING) != 0u,
		    (f & SYS_FLAG_BATTERY_LOW) != 0u,
		    (f & SYS_FLAG_BATTERY_CRITICAL) != 0u);
	shell_print(sh, "mode:     %s (poll %d s when the server asks 5 s)",
		    power_plan_mode_name(power_mode_now()),
		    power_poll_interval_ms(5000) / (int32_t)MSEC_PER_SEC);
#if POWER_HAVE_WIFI_PS
	wifi_ps_type_t ps = WIFI_PS_NONE;

	if (esp_wifi_get_ps(&ps) == ESP_OK) {
		shell_print(sh, "wifi ps:  %s", (ps == WIFI_PS_NONE) ? "none" :
			    (ps == WIFI_PS_MIN_MODEM) ? "min modem" : "max modem");
	}
#endif
	shell_print(sh, "age:      %lld ms", k_uptime_get() - st.sample_ms);
	return 0;
}

static int cmd_power_fake(const struct shell *sh, size_t argc, char **argv)
{
	struct power_sample s = {
		.read_ok = true,
		.vbus_good = false,
		.charging = false,
		.battery_present = true,
		.battery_mv = POWER_UNKNOWN,
		.battery_pct = POWER_UNKNOWN,
	};
	int32_t usb = 0;
	k_spinlock_key_t key;

	if ((argc == 2) && (strcmp(argv[1], "off") == 0)) {
		key = k_spin_lock(&status_lock);
		fake_on = false;
		k_spin_unlock(&status_lock, key);
		fake_keep();
		power_monitor_kick();
		shell_print(sh, "fake off: reading the PMIC again");
		return 0;
	}
	if ((argc != 4) ||
	    (parse_int(argv[1], 0, 1, &usb) != 0) ||
	    (parse_int(argv[2], 0, 100, &s.battery_pct) != 0) ||
	    (parse_int(argv[3], 2500, 4500, &s.battery_mv) != 0)) {
		shell_error(sh, "usage: power fake <usb 0|1> <pct 0-100> <mv 2500-4500> | power fake off");
		return -EINVAL;
	}
	s.vbus_good = (usb != 0);
	s.charging = s.vbus_good && (s.battery_pct < 100);

	key = k_spin_lock(&status_lock);
	fake = s;
	fake_on = true;
	k_spin_unlock(&status_lock, key);
	fake_keep();
	power_monitor_kick();
	shell_print(sh, "fake on: usb=%d %d%% %d mV (debounce: %d samples of %d s)",
		    usb, s.battery_pct, s.battery_mv,
		    CONFIG_POWER_CONFIRM_SAMPLES, CONFIG_POWER_MON_PERIOD_S);
	return 0;
}

#if defined(CONFIG_POWER_DEEP_SLEEP)
static int cmd_power_sleep(const struct shell *sh, size_t argc, char **argv)
{
	int32_t secs = 0;

	ARG_UNUSED(argc);
	if (parse_int(argv[1], 1, 86400, &secs) != 0) {
		shell_error(sh, "usage: power sleep <seconds 1-86400>");
		return -EINVAL;
	}
	shell_print(sh, "deep sleep for %d s (a wake is a reset)", secs);
	return deep_sleep_enter((uint32_t)secs);
}

static int cmd_power_off(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	if (strcmp(argv[1], "now") != 0) {
		shell_error(sh, "usage: power off now");
		return -EINVAL;
	}
	shell_warn(sh, "PMIC power off (refused while USB is in): plug USB in or "
		   "press the power key to start");
	return deep_sleep_power_off(power_pmic_off, 60U * MSEC_PER_SEC);
}
#endif

#if defined(CONFIG_POWER_CYCLE)
static int cmd_power_stay(const struct shell *sh, size_t argc, char **argv)
{
	bool on;
	int err;

	if (argc == 1) {
		shell_print(sh, "stay %s", power_cycle_stay() ? "on" : "off");
		return 0;
	}
	if (strcmp(argv[1], "on") == 0) {
		on = true;
	} else if (strcmp(argv[1], "off") == 0) {
		on = false;
	} else {
		shell_error(sh, "usage: power stay [on|off]");
		return -EINVAL;
	}
	err = power_cycle_stay_set(on);
	if (err != 0) {
		shell_error(sh, "not saved: %d", err);
		return err;
	}
	shell_print(sh, "stay %s (kept across power-off)%s", on ? "on" : "off",
		    on ? ": the battery cycle won't sleep" : "");
	return 0;
}
#endif

SHELL_STATIC_SUBCMD_SET_CREATE(sub_power,
	SHELL_CMD_ARG(fake, NULL,
		      "Inject a reading: fake <usb 0|1> <pct> <mv> | fake off",
		      cmd_power_fake, 2, 2),
#if defined(CONFIG_POWER_DEEP_SLEEP)
	SHELL_CMD_ARG(sleep, NULL, "Deep sleep with a timer wake: sleep <seconds>",
		      cmd_power_sleep, 2, 0),
	SHELL_CMD_ARG(off, NULL, "Bench: power the board off at the PMIC, on "
		      "battery only: off now (USB insert or the power key starts it)",
		      cmd_power_off, 2, 0),
#endif
#if defined(CONFIG_POWER_CYCLE)
	SHELL_CMD_ARG(stay, NULL, "Keep awake on battery (no battery-cycle sleep), "
		      "saved across power-off: stay [on|off]",
		      cmd_power_stay, 1, 1),
#endif
	SHELL_SUBCMD_SET_END);

SHELL_CMD_REGISTER(power, &sub_power, "Battery / power status", cmd_power_show);
#endif /* CONFIG_SHELL */
