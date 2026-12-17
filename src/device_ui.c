/*
 * Device-local UI — the device menu (a launcher on the top strip), boot log
 * console, network status, clock / timezone, and the screensaver.
 *
 * LVGL screen objects (log, network, clock, saver) are created at init and
 * swapped in/out with lv_screen_load(); the launcher is an overlay on
 * lv_layer_top() over top slots 2..7. A dedicated low-priority thread renders
 * on signal (button press) or every 30 s (clock tick).
 *
 * Button routing (menu_nav.c holds the rules and their tests):
 *   chevron (top slot 1) → the device takes the top strip (launcher, chevron
 *     up); the server frame stays and the bottom row still goes to LLSS.
 *   launcher: slot 2 Registro, 3 Rede, 4 Relogio (timezone), 5 Descanso
 *     (the screensaver now).
 *   a setup screen owns every key: the launcher switches screens, slot 7 is
 *     ESC, BTN_* are the screen's own actions.
 *   chevron up, or ESC in a screen → back to the app.
 */

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/sys/clock.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/dns_resolve.h>

#include <lvgl.h>

LV_FONT_DECLARE(dseg_bold_italic_200);
LV_FONT_DECLARE(chicago_18);   /* Mac chrome / titles + emphasis values        */
LV_FONT_DECLARE(geneva_14);    /* Mac body / labels / soft-keys                */
LV_FONT_DECLARE(geneva_9);     /* dense log console                            */
#ifdef CONFIG_LLSS_SAVER_BOARD /* scripts/saver_board.py */
LV_FONT_DECLARE(dseg_bold_italic_160);
LV_FONT_DECLARE(dseg_halo_160);    /* the same glyphs, grown on every side */
LV_FONT_DECLARE(chicago_halo_18);
LV_FONT_DECLARE(material_halo_40);
LV_IMAGE_DECLARE(saver_board);
#endif

#include "device_ui.h"
#include "display_thread.h"
#include "llss_thread.h"
#include "material_icons.h"
#include "menu_nav.h"
#include "power_monitor.h"
#include "shtc3_thread.h"
#include "system_flags.h"
#include "wifi_prov.h"

LOG_MODULE_REGISTER(device_ui, LOG_LEVEL_INF);

/* =========================================================================
 * Log ring buffer
 * ========================================================================= */

/* 16 lines of montserrat_14 fit the content band (480 − header − footer)
 * without clipping the newest entries at the bottom. */
#define LOG_ENTRIES  16
#define LOG_MSG_LEN  64
#define LOG_TS_LEN   11  /* "HH:MM:SS" (8) or "T+XXXXXs" (9) + padding → 11 */

struct log_entry {
	int64_t uptime_s;
	int64_t realtime_s;  /* 0 = not yet synced */
	char    msg[LOG_MSG_LEN];
};

static struct log_entry log_buf[LOG_ENTRIES];
static int32_t log_next;
static int32_t log_count;
static K_MUTEX_DEFINE(log_mutex);

/* Pre-allocated render buffer — avoids stack pressure in render thread. */
#define LOG_TEXT_MAX (LOG_ENTRIES * (LOG_TS_LEN + 3 + LOG_MSG_LEN + 1))
static char log_text_buf[LOG_TEXT_MAX + 1];

/* =========================================================================
 * Clock state: timezone and 12/24 h (the alarm went: no speaker)
 * ========================================================================= */

static bool clock_24h = true;
static int32_t  tz_offset;        /* display time = UTC + tz_offset hours */

int32_t device_ui_tz_offset_hours(void)
{
	return tz_offset;
}
static bool settings_ready;
static K_MUTEX_DEFINE(ui_state_mutex);

/* =========================================================================
 * Screen selection
 * ========================================================================= */

enum dev_screen {
	SCR_MAIN = 0,
	SCR_LOG,
	SCR_NETWORK,
	SCR_CLOCK,
	SCR_SAVER,
};

static atomic_t active_scr = ATOMIC_INIT(SCR_MAIN);

/* The device menu owns the top strip (the launcher is up): set in the
 * launcher and on every setup screen, clear on the app's screen and the
 * saver. With active_scr it gives the menu_nav view. */
static atomic_t menu_top = ATOMIC_INIT(0);

/* The next UI flush is a full refresh (chevron long press: clear ghosting). */
static atomic_t force_full = ATOMIC_INIT(0);

/* The screen the render thread last flushed (a change is a full refresh). */
static enum dev_screen ui_prev_scr = SCR_MAIN;

/* ---- Screensaver --------------------------------------------------------
 * After SAVER_IDLE_TIMEOUT_S with no new server frame AND no keypress, the
 * server (main) screen falls back to an ambient clock; any key returns. While
 * the saver owns the screen it also owns the full-refresh cadence (the driver's
 * auto ghosting-floor is suspended via ui_auto_full_refresh(false)): SAVER_IDLE
 * flashes only on the wall-clock half-hour, SAVER_NOTIFIED (unacknowledged
 * frames pending) flashes every SAVER_NOTIFIED_FLASH_MIN and shows a banner +
 * bell.  "notified" = screensaver with frames that arrived since the last key. */
#define SAVER_IDLE_TIMEOUT_S      600  /* 10 min */
#define SAVER_IDLE_FLASH_MIN      30   /* idle: full flash on :00 / :30 */
#define SAVER_NOTIFIED_FLASH_MIN  10   /* notified: full flash every 10 min */
/* A server frame counts as "seen" if the user pressed a button within this
 * window of it being shown — before (they clicked and are watching the result)
 * or after (they reacted to it). A frame with no nearby keypress was only
 * passively shown, so the idle saver should announce it as a pending screen. */
#define SAVER_SEEN_WINDOW_S       60   /* 1 min, either side of the frame */

static atomic_t saver_last_activity_s = ATOMIC_INIT(0);
static atomic_t saver_pending_frames  = ATOMIC_INIT(0);
/* Uptime (s) of the last keypress — used for the "seen within 1 min" test. */
static atomic_t saver_last_key_s      = ATOMIC_INIT(0);

/* Battery cycle: the saver across deep sleep (device_ui_saver_*). */
static struct saver_view saver_drawn;       /* the last saver render (lvgl_mutex) */
static struct saver_view saver_glass_view;  /* on the glass after a mono flush */
static bool saver_glass_valid;              /* saver_glass_view is on the glass */
static struct saver_view saver_pin;         /* values a wake keeps until it knows */
static atomic_t saver_net_pinned = ATOMIC_INIT(0); /* keep saver_pin.net_msg */
static bool saver_env_pinned;               /* keep saver_pin's env until a sample */
static bool saver_resumed;                  /* this boot resumed the saver */
static atomic_t saver_drawn_min = ATOMIC_INIT(-1); /* wall minute of the last saver flush */
static atomic_t ui_req;  /* render requests (signal_render) */
static atomic_t ui_done; /* requests the render thread has finished */

static int64_t now_s(void)
{
	return k_uptime_get() / 1000;
}

static void saver_mark_activity(void)
{
	atomic_set(&saver_last_activity_s, (atomic_val_t)now_s());
}

/* =========================================================================
 * LVGL objects
 * ========================================================================= */

static lv_obj_t *main_scr_ref;

/* Log screen */
static lv_obj_t *log_scr;
static lv_obj_t *log_content;

/* Network screen */
static lv_obj_t *net_scr;
static lv_obj_t *net_ssid_lbl;
static lv_obj_t *net_details_lbl;

/* Clock screen */
static lv_obj_t *clk_scr;
static lv_obj_t *clk_date_lbl;
static lv_obj_t *clk_time_bg_lbl;
static lv_obj_t *clk_time_lbl;
static lv_obj_t *clk_wifi_icon_lbl;
static lv_obj_t *clk_status_lbl;
static lv_obj_t *clk_power_lbl;

struct clock_metric_widgets {
	lv_obj_t *icon;
	lv_obj_t *value;
};

static struct clock_metric_widgets clk_temp_widgets;
static struct clock_metric_widgets clk_humidity_widgets;

/* Screensaver screen */
static lv_obj_t *sav_scr;
/* A text over the board: the halo, the same text in white with the glyphs
 * grown, lies under the ink and keeps the squares off it. No halo without
 * the board (CONFIG_LLSS_SAVER_BOARD). */
struct sav_text {
	lv_obj_t *halo;           /* NULL: none */
	lv_obj_t *ink;
};
static struct sav_text sav_date;
static struct sav_text sav_time;
static struct sav_text sav_temp;
static struct sav_text sav_net_icon; /* connectivity glyph (hidden when online)    */
static struct sav_text sav_net;      /* connectivity text  (hidden when online)    */
static lv_obj_t *sav_banner;      /* solid-black notification bar (hidden in idle) */
static lv_obj_t *sav_bell_lbl;    /* bell icon inside the banner                   */
static lv_obj_t *sav_banner_lbl;  /* white knockout text inside the banner         */

#define CLK_GHOST_TEXT "88:88"

/* =========================================================================
 * Wake signal
 * ========================================================================= */

static struct k_poll_signal ui_signal = K_POLL_SIGNAL_INITIALIZER(ui_signal);

static void signal_render(void)
{
	atomic_inc(&ui_req);
	k_poll_signal_raise(&ui_signal, 0);
}

/* Wall-clock minutes since the epoch, or -1 without a clock. */
static int64_t wall_minute(void)
{
	struct timespec ts;

	if (((sys_flag_get() & SYS_FLAG_TIME_VALID) == 0u) ||
	    (sys_clock_gettime(SYS_CLOCK_REALTIME, &ts) != 0)) {
		return -1;
	}
	return (int64_t)ts.tv_sec / 60;
}

/* =========================================================================
 * Settings — clock persistence (timezone, 12/24 h)
 * ========================================================================= */

static int alarm_settings_set(const char *key, size_t len,
			       settings_read_cb read_cb, void *cb_arg)
{
	int32_t val;

	if (len != sizeof(val)) {
		return -EINVAL;
	}
	read_cb(cb_arg, &val, sizeof(val));

	/* "hour", "min", "enabled" were the alarm's: ignored since it went
	 * (this version has no speaker). The subtree keeps its name so the
	 * stored timezone and 12/24 h survive. */
	if (!strcmp(key, "clock_24h")) {
		clock_24h = (val != 0);
	} else if (!strcmp(key, "tz")) {
		tz_offset = val;
	}
	return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(device_alarm, "alarm", NULL,
				alarm_settings_set, NULL, NULL);

static void save_clock_locked(void)
{
	/* ui_state_mutex held by caller */
	if (!settings_ready) {
		return;
	}
	int32_t v;

	v = clock_24h;     (void)settings_save_one("alarm/clock_24h", &v, sizeof(v));
	v = tz_offset;     (void)settings_save_one("alarm/tz",        &v, sizeof(v));
}

/* =========================================================================
 * Log helpers
 * ========================================================================= */

static void fmt_ts(int64_t uptime_s, int64_t realtime_s,
		   char *out, size_t outlen)
{
	if (realtime_s > 0) {
		time_t t = (time_t)realtime_s;
		struct tm tm;

		gmtime_r(&t, &tm);
		snprintf(out, outlen, "%02d:%02d:%02d",
			 tm.tm_hour, tm.tm_min, tm.tm_sec);
	} else {
		snprintf(out, outlen, "T+%" PRIi64 "s", uptime_s);
	}
}

void device_ui_log_push(const char *msg)
{
	int64_t uptime_s   = k_uptime_get() / 1000;
	int64_t realtime_s = 0;

	if (sys_flag_get() & SYS_FLAG_TIME_VALID) {
		struct timespec ts;

		if (sys_clock_gettime(SYS_CLOCK_REALTIME, &ts) == 0) {
			realtime_s = ts.tv_sec;
		}
	}

	k_mutex_lock(&log_mutex, K_FOREVER);

	struct log_entry *e = &log_buf[log_next];

	e->uptime_s   = uptime_s;
	e->realtime_s = realtime_s;
	strncpy(e->msg, msg, LOG_MSG_LEN - 1);
	e->msg[LOG_MSG_LEN - 1] = '\0';

	log_next = (log_next + 1) % LOG_ENTRIES;
	if (log_count < LOG_ENTRIES) {
		log_count++;
	}

	k_mutex_unlock(&log_mutex);

	if ((enum dev_screen)atomic_get(&active_scr) == SCR_LOG) {
		signal_render();
	}
}

/* =========================================================================
 * Render functions — called from device_ui_thread with lvgl_mutex held
 * ========================================================================= */

static void render_log_locked(void)
{
	int32_t pos = 0;
	char ts[LOG_TS_LEN + 2];

	k_mutex_lock(&log_mutex, K_FOREVER);

	int32_t n = log_count;
	int32_t start = (log_count < LOG_ENTRIES) ? 0 : log_next;

	for (int32_t i = 0; i < n && pos < LOG_TEXT_MAX; i++) {
		int32_t idx = (start + i) % LOG_ENTRIES;
		const struct log_entry *e = &log_buf[idx];

		fmt_ts(e->uptime_s, e->realtime_s, ts, sizeof(ts));
		int32_t w = snprintf(log_text_buf + pos, LOG_TEXT_MAX - pos,
				 "%s > %s\n", ts, e->msg);
		if (w > 0) {
			pos += w;
		}
	}

	k_mutex_unlock(&log_mutex);

	/* Trim trailing newline */
	if (pos > 0 && log_text_buf[pos - 1] == '\n') {
		log_text_buf[pos - 1] = '\0';
	} else {
		log_text_buf[pos] = '\0';
	}

	lv_label_set_text(log_content, n ? log_text_buf : "(sem mensagens)");
	lv_screen_load(log_scr);
}

/* Append printf-style text into buf at *pos, never overflowing len. */
static void ni_add(char *buf, size_t len, size_t *pos, const char *fmt, ...)
{
	if (*pos + 1 >= len) {
		return;
	}
	va_list ap;

	va_start(ap, fmt);
	int n = vsnprintf(buf + *pos, len - *pos, fmt, ap);

	va_end(ap);
	if (n > 0) {
		*pos += MIN((size_t)n, len - *pos - 1);
	}
}

struct ni_ctx {
	char   *buf;
	size_t  len;
	size_t *pos;
};

static void ni_v4_cb(struct net_if *iface, struct net_if_addr *a, void *ud)
{
	struct ni_ctx *c = ud;
	char ip[NET_IPV4_ADDR_LEN];
	char nm[NET_IPV4_ADDR_LEN];

	if (!net_addr_ntop(AF_INET, &a->address.in_addr, ip, sizeof(ip))) {
		return;
	}

	struct net_in_addr mask =
		net_if_ipv4_get_netmask_by_addr(iface, &a->address.in_addr);

	if (net_addr_ntop(AF_INET, &mask, nm, sizeof(nm)) && nm[0]) {
		ni_add(c->buf, c->len, c->pos, "IPv4: %s / %s\n", ip, nm);
	} else {
		ni_add(c->buf, c->len, c->pos, "IPv4: %s\n", ip);
	}
}

static void ni_v6_cb(struct net_if *iface, struct net_if_addr *a, void *ud)
{
	ARG_UNUSED(iface);
	struct ni_ctx *c = ud;
	char ip[NET_IPV6_ADDR_LEN];

	if (net_addr_ntop(AF_INET6, &a->address.in6_addr, ip, sizeof(ip))) {
		ni_add(c->buf, c->len, c->pos, "IPv6: %s\n", ip);
	}
}

/* Collect the interface detail block (like `net iface` + DNS) into buf. */
static void net_collect_details(char *buf, size_t len)
{
	size_t pos = 0;

	buf[0] = '\0';

	struct net_if *iface = net_if_get_default();

	if (!iface) {
		snprintf(buf, len, "Interface indisponivel");
		return;
	}

	struct ni_ctx c = { buf, len, &pos };

	ni_add(buf, len, &pos, "Estado: %s\n",
	       net_if_is_up(iface) ? "ATIVA" : "INATIVA");

	if (IS_ENABLED(CONFIG_NET_IPV4)) {
		net_if_ipv4_addr_foreach(iface, ni_v4_cb, &c);

		struct net_in_addr gw = net_if_ipv4_get_gw(iface);
		char gws[NET_IPV4_ADDR_LEN];

		if (!net_ipv4_is_addr_unspecified(&gw) &&
		    net_addr_ntop(AF_INET, &gw, gws, sizeof(gws))) {
			ni_add(buf, len, &pos, "Gateway: %s\n", gws);
		}
	}

	if (IS_ENABLED(CONFIG_NET_IPV6)) {
		net_if_ipv6_addr_foreach(iface, ni_v6_cb, &c);
	}

	struct net_linkaddr *ll = net_if_get_link_addr(iface);

	if (ll && ll->len >= 6) {
		ni_add(buf, len, &pos, "MAC: %02x:%02x:%02x:%02x:%02x:%02x\n",
		       ll->addr[0], ll->addr[1], ll->addr[2],
		       ll->addr[3], ll->addr[4], ll->addr[5]);
	}

	ni_add(buf, len, &pos, "MTU: %u\n", net_if_get_mtu(iface));

	struct dns_resolve_context *dns = dns_resolve_get_default();

	if (dns) {
		for (int i = 0; i < CONFIG_DNS_RESOLVER_MAX_SERVERS; i++) {
			struct sockaddr *sa = &dns->servers[i].dns_server;
			char ds[NET_IPV6_ADDR_LEN];

			if (sa->sa_family == AF_INET &&
			    net_addr_ntop(AF_INET, &net_sin(sa)->sin_addr,
					  ds, sizeof(ds))) {
				ni_add(buf, len, &pos, "DNS: %s\n", ds);
			} else if (sa->sa_family == AF_INET6 &&
				   net_addr_ntop(AF_INET6, &net_sin6(sa)->sin6_addr,
						 ds, sizeof(ds))) {
				ni_add(buf, len, &pos, "DNS: %s\n", ds);
			}
		}
	}

	/* Trim trailing newline. */
	if (pos > 0 && buf[pos - 1] == '\n') {
		buf[pos - 1] = '\0';
	}
}

static void render_net_locked(void)
{
	const char *ssid = wifi_prov_get_ssid();
	static char details[512];

	lv_label_set_text(net_ssid_lbl, (ssid && ssid[0]) ? ssid : "Sem conexao");

	net_collect_details(details, sizeof(details));
	lv_label_set_text(net_details_lbl, details);

	lv_screen_load(net_scr);
}

static const char *const wday_name[7] = {
	"Domingo", "Segunda-feira", "Terca-feira", "Quarta-feira",
	"Quinta-feira", "Sexta-feira", "Sabado",
};

static const char *const month_name[12] = {
	"Janeiro", "Fevereiro", "Marco", "Abril", "Maio", "Junho",
	"Julho", "Agosto", "Setembro", "Outubro", "Novembro", "Dezembro",
};

static void format_hhmm(int32_t hour24, int32_t min, bool use_24h,
			char *time_buf, size_t time_len,
			char *suffix_buf, size_t suffix_len)
{
	if (use_24h) {
		snprintf(time_buf, time_len, "%02d:%02d", hour24, min);
		suffix_buf[0] = '\0';
		return;
	}

	int32_t hour12 = hour24 % 12;

	if (hour12 == 0) {
		hour12 = 12;
	}

	snprintf(time_buf, time_len, "%02d:%02d", hour12, min);
	strncpy(suffix_buf, (hour24 < 12) ? "AM" : "PM", suffix_len - 1);
	suffix_buf[suffix_len - 1] = '\0';
}

static void format_tz_label(char *buf, size_t len)
{
	snprintf(buf, len, "UTC%+d", tz_offset);
}

static void update_clock_status_locked(void)
{
	uint32_t flags = sys_flag_get();
	char status_buf[24] = "";

	if (flags & SYS_FLAG_WIFI_READY) {
		lv_label_set_text(clk_wifi_icon_lbl, ICON_WIFI);
		lv_obj_remove_flag(clk_wifi_icon_lbl, LV_OBJ_FLAG_HIDDEN);
		if (flags & SYS_FLAG_LLSS_AUTHORIZED) {
			strncpy(status_buf, LV_SYMBOL_OK, sizeof(status_buf) - 1);
			status_buf[sizeof(status_buf) - 1] = '\0';
		}
	} else {
		lv_obj_add_flag(clk_wifi_icon_lbl, LV_OBJ_FLAG_HIDDEN);
	}

	lv_label_set_text(clk_status_lbl, status_buf);
	lv_label_set_text(clk_power_lbl, "");
}

static void set_clock_metric_visible(struct clock_metric_widgets *widgets,
					 bool visible)
{
	if (visible) {
		lv_obj_remove_flag(widgets->icon, LV_OBJ_FLAG_HIDDEN);
		lv_obj_remove_flag(widgets->value, LV_OBJ_FLAG_HIDDEN);
	} else {
		lv_obj_add_flag(widgets->icon, LV_OBJ_FLAG_HIDDEN);
		lv_obj_add_flag(widgets->value, LV_OBJ_FLAG_HIDDEN);
	}
}

static void update_clock_sensor_locked(void)
{
	struct shtc3_data data;
	char value_buf[24];

	if (!shtc3_get_latest(&data) || !data.has_sample) {
		set_clock_metric_visible(&clk_temp_widgets, false);
		set_clock_metric_visible(&clk_humidity_widgets, false);
		return;
	}

	if (data.status != SHTC3_DATA_VALID &&
	    data.status != SHTC3_DATA_SIMULATED) {
		set_clock_metric_visible(&clk_temp_widgets, false);
		set_clock_metric_visible(&clk_humidity_widgets, false);
		return;
	}

	snprintk(value_buf, sizeof(value_buf), "%d.%01d C",
		 data.temperature_centi_c / 100,
		 abs((data.temperature_centi_c / 10) % 10));
	lv_label_set_text(clk_temp_widgets.value, value_buf);

	snprintk(value_buf, sizeof(value_buf), "%d.%01d %%",
		 data.humidity_centi_pct / 100,
		 abs((data.humidity_centi_pct / 10) % 10));
	lv_label_set_text(clk_humidity_widgets.value, value_buf);

	set_clock_metric_visible(&clk_temp_widgets, true);
	set_clock_metric_visible(&clk_humidity_widgets, true);
}

static void render_clk_locked(void)
{
	char time_buf[8];
	char date_buf[64];
	char suffix[4];
	char tz_buf[12];

	struct timespec ts = {0};
	struct tm tm      = {0};
	bool have_time = (sys_flag_get() & SYS_FLAG_TIME_VALID) &&
			 sys_clock_gettime(SYS_CLOCK_REALTIME, &ts) == 0;

	format_tz_label(tz_buf, sizeof(tz_buf));
	if (have_time) {
		time_t local = ts.tv_sec + (time_t)(tz_offset * 3600);

		gmtime_r(&local, &tm);
		format_hhmm(tm.tm_hour, tm.tm_min, clock_24h,
			    time_buf, sizeof(time_buf), suffix, sizeof(suffix));
		snprintk(date_buf, sizeof(date_buf), "%s, %d de %s de %d%s%s  %s",
			 wday_name[tm.tm_wday % 7], tm.tm_mday,
			 month_name[tm.tm_mon % 12], tm.tm_year + 1900,
			 suffix[0] ? "  " : "", suffix, tz_buf);
	} else {
		strncpy(time_buf, "--:--", sizeof(time_buf));
		snprintk(date_buf, sizeof(date_buf), "Aguardando horario...  %s",
			 tz_buf);
	}

	lv_label_set_text(clk_date_lbl,  date_buf);
	lv_label_set_text(clk_time_lbl, time_buf);
	update_clock_status_locked();
	update_clock_sensor_locked();
	lv_screen_load(clk_scr);
}

/* True if this minute is a scheduled full-refresh "flash" mark for the saver:
 * every 30 min (:00/:30) when idle, every 10 min when notified. */
static bool saver_flash_due(bool notified)
{
	struct timespec ts;

	if (!(sys_flag_get() & SYS_FLAG_TIME_VALID) ||
	    sys_clock_gettime(SYS_CLOCK_REALTIME, &ts) != 0) {
		/* No clock to schedule against — rely on the entry/exit fulls. */
		return false;
	}

	time_t local = ts.tv_sec + (time_t)(tz_offset * 3600);
	struct tm tm;

	gmtime_r(&local, &tm);
	int32_t step = notified ? SAVER_NOTIFIED_FLASH_MIN : SAVER_IDLE_FLASH_MIN;

	return (tm.tm_min % step) == 0;
}

/* What the saver would draw now. */
static void saver_view_now(struct saver_view *v)
{
	struct timespec ts = {0};
	struct tm tm = {0};
	struct shtc3_data sd;

	memset(v, 0, sizeof(*v));
	if ((sys_flag_get() & SYS_FLAG_TIME_VALID) &&
	    (sys_clock_gettime(SYS_CLOCK_REALTIME, &ts) == 0)) {
		time_t local = ts.tv_sec + (time_t)(tz_offset * 3600);

		gmtime_r(&local, &tm);
		v->have_time = 1U;
		v->hour = (uint8_t)tm.tm_hour;
		v->min = (uint8_t)tm.tm_min;
		v->wday = (uint8_t)(tm.tm_wday % 7);
		v->mday = (uint8_t)tm.tm_mday;
		v->mon = (uint8_t)(tm.tm_mon % 12);
	}
	v->h24 = clock_24h ? 1U : 0U;

	if (shtc3_get_latest(&sd) && sd.has_sample &&
	    (sd.status == SHTC3_DATA_VALID || sd.status == SHTC3_DATA_SIMULATED)) {
		v->have_env = 1U;
		v->t_centi = (int16_t)sd.temperature_centi_c;
		v->h_centi = (int16_t)sd.humidity_centi_pct;
		saver_env_pinned = false;
	} else if (saver_env_pinned) {
		v->have_env = saver_pin.have_env;
		v->t_centi = saver_pin.t_centi;
		v->h_centi = saver_pin.h_centi;
	}

	v->pending = (uint16_t)CLAMP(atomic_get(&saver_pending_frames), 0, UINT16_MAX);

	uint32_t net_flags = sys_flag_get();

	if (atomic_get(&saver_net_pinned) != 0) {
		v->net_msg = saver_pin.net_msg;
	} else if (net_flags & SYS_FLAG_WIFI_PROVISIONING) {
		v->net_msg = SAVER_NET_SETUP;
	} else if (!(net_flags & SYS_FLAG_WIFI_READY)) {
		v->net_msg = SAVER_NET_NO_WIFI;
	} else if (!(net_flags & SYS_FLAG_SERVER_ONLINE)) {
		v->net_msg = SAVER_NET_NO_SERVER;
	} else {
		v->net_msg = SAVER_NET_OK;
	}
	v->zone = sys_zone_shown_locked();
}

static void sav_text_set(const struct sav_text *t, const char *text)
{
	if (t->halo != NULL) {
		lv_label_set_text(t->halo, text);
	}
	lv_label_set_text(t->ink, text);
}

static void sav_text_hide(const struct sav_text *t, bool hidden)
{
	if (t->halo != NULL) {
		lv_obj_set_hidden(t->halo, hidden);
	}
	lv_obj_set_hidden(t->ink, hidden);
}

/* Set the saver's widgets to v. Only from v: a wake draws the same pixels. */
static void saver_view_draw(const struct saver_view *v)
{
	char time_buf[8];
	char date_buf[48];
	char suffix[4];

	if (v->have_time != 0U) {
		format_hhmm(v->hour, v->min, v->h24 != 0U,
			    time_buf, sizeof(time_buf), suffix, sizeof(suffix));
		snprintf(date_buf, sizeof(date_buf), "%s, %d de %s%s%s",
			 wday_name[v->wday % 7], v->mday, month_name[v->mon % 12],
			 suffix[0] ? "  " : "", suffix);
	} else {
		strncpy(time_buf, "--:--", sizeof(time_buf));
		strncpy(date_buf, "Aguardando horario...", sizeof(date_buf));
	}
	sav_text_set(&sav_date, date_buf);
	sav_text_set(&sav_time, time_buf);

	if (v->have_env != 0U) {
		char tbuf[32];

		snprintk(tbuf, sizeof(tbuf), "%d.%01d C    %d.%01d %%",
			 v->t_centi / 100, abs((v->t_centi / 10) % 10),
			 v->h_centi / 100, abs((v->h_centi / 10) % 10));
		sav_text_set(&sav_temp, tbuf);
	} else {
		sav_text_set(&sav_temp, "");
	}

	if (v->pending > 0U) {
		char nbuf[56];

		if (v->pending == 1U) {
			snprintf(nbuf, sizeof(nbuf),
				 "Nova tela  -  pressione qualquer tecla");
		} else {
			snprintf(nbuf, sizeof(nbuf),
				 "%u novas telas  -  pressione qualquer tecla",
				 (unsigned int)v->pending);
		}
		lv_label_set_text(sav_banner_lbl, nbuf);
		lv_obj_set_hidden(sav_banner, false);
	} else {
		lv_obj_set_hidden(sav_banner, true);
	}

	/* Connectivity — distinguish Wi-Fi loss from server loss, in the
	 * bottom band only when offline AND the pending-frames banner isn't
	 * already there (an outage means no new frames are arriving anyway).
	 * ICON_WIFI is the only connectivity glyph in the 40px font subset, so
	 * the glyph is constant and the text tells the three states apart. */
	static const char *const net_text[] = {
		[SAVER_NET_OK] = NULL,
		[SAVER_NET_SETUP] = "Configure o Wi-Fi",
		[SAVER_NET_NO_WIFI] = "Sem conexao Wi-Fi",
		[SAVER_NET_NO_SERVER] = "Servidor indisponivel",
	};
	const char *net_msg = (v->net_msg < ARRAY_SIZE(net_text)) ?
			      net_text[v->net_msg] : NULL;

	if ((net_msg != NULL) && (v->pending == 0U)) {
		sav_text_set(&sav_net_icon, ICON_WIFI);
		sav_text_set(&sav_net, net_msg);
		sav_text_hide(&sav_net_icon, false);
		sav_text_hide(&sav_net, false);
	} else {
		sav_text_hide(&sav_net_icon, true);
		sav_text_hide(&sav_net, true);
	}
}

static void render_saver_locked(void)
{
	saver_view_now(&saver_drawn);
	saver_view_draw(&saver_drawn);
	lv_screen_load(sav_scr);
}

/* Theme colours, defined with the layout helpers below. */
static lv_color_t c_ink(void);
static lv_color_t c_paper(void);

/* The menu_nav view of what the device shows now. */
static enum menu_view current_view(void)
{
	switch ((enum dev_screen)atomic_get(&active_scr)) {
	case SCR_LOG:     return MENU_SCR_LOG;
	case SCR_NETWORK: return MENU_SCR_NET;
	case SCR_CLOCK:   return MENU_SCR_CLOCK;
	case SCR_MAIN:
		return (atomic_get(&menu_top) != 0) ? MENU_LAUNCHER : MENU_CLOSED;
	case SCR_SAVER:
	default:
		return MENU_CLOSED;
	}
}

static void apply_view(enum menu_view view)
{
	enum dev_screen scr;

	switch (view) {
	case MENU_SCR_LOG:   scr = SCR_LOG;     break;
	case MENU_SCR_NET:   scr = SCR_NETWORK; break;
	case MENU_SCR_CLOCK: scr = SCR_CLOCK;   break;
	case MENU_LAUNCHER:
	case MENU_CLOSED:
	default:             scr = SCR_MAIN;    break;
	}
	atomic_set(&menu_top, menu_nav_owns_top(view) ? 1 : 0);
	atomic_set(&active_scr, scr);
}

/* The launcher: one key cap per top slot 2..7, on lv_layer_top() so it
 * covers the frame's top strip and the setup screens alike. Framed like the
 * system zone and the HLSS top bars: a 2 px box, no shadow, on the apps'
 * 8-cell grid (slot k spans x k*100+6 .. k*100+97, rows 4..48), Geneva 14
 * centred in the cell. */
#define LAUNCH_FIRST_SLOT 2
#define LAUNCH_SLOTS      6
#define LAUNCH_CELL_W     (SCR_W / 8)
#define LAUNCH_GAP        6                          /* cell edge to box */
#define LAUNCH_BOX_W      (LAUNCH_CELL_W - 8)        /* 92: gaps of 6 + 2 */
#define LAUNCH_BOX_Y      4
#define LAUNCH_BOX_H      45                         /* rows 4..48 */

static lv_obj_t *launch_bar;                  /* the whole strip, white */
static lv_obj_t *launch_cap[LAUNCH_SLOTS];    /* key caps, slot 2..7 */
static lv_obj_t *launch_lbl[LAUNCH_SLOTS];
static const char *const launch_text[LAUNCH_SLOTS] = {
	"Registro", "Rede", "Relogio", "Descanso", "", "ESC"
};

static void launcher_cap_style(int32_t i, bool shown, bool selected)
{
	lv_obj_set_hidden(launch_cap[i], !shown);
	lv_obj_set_hidden(launch_lbl[i], !shown);
	lv_obj_set_style_bg_color(launch_cap[i], selected ? c_ink() : c_paper(), 0);
	lv_obj_set_style_text_color(launch_lbl[i], selected ? c_paper() : c_ink(), 0);
}

/* Draw the launcher for `view`: hidden while the app owns the strip; the
 * open screen's cap inverted; ESC only on a setup screen. lvgl_mutex held. */
static void launcher_update_locked(enum menu_view view)
{
	const bool up = menu_nav_owns_top(view);
	const bool screen = menu_nav_is_screen(view);

	(void)sys_zone_set_chevron_locked(up);
	lv_obj_set_hidden(launch_bar, !up);
	if (!up) {
		return;
	}
	for (int32_t i = 0; i < LAUNCH_SLOTS; i++) {
		const uint8_t slot = (uint8_t)(i + LAUNCH_FIRST_SLOT);
		bool shown = (launch_text[i][0] != '\0');
		bool selected = false;

		if (slot == MENU_SLOT_ESC) {
			shown = screen;
		}
		selected = ((slot == MENU_SLOT_LOG) && (view == MENU_SCR_LOG)) ||
			   ((slot == MENU_SLOT_NET) && (view == MENU_SCR_NET)) ||
			   ((slot == MENU_SLOT_CLOCK) && (view == MENU_SCR_CLOCK));
		launcher_cap_style(i, shown, selected);
	}
}

static void device_ui_render_locked(void)
{
	switch ((enum dev_screen)atomic_get(&active_scr)) {
	case SCR_LOG:     render_log_locked();               break;
	case SCR_NETWORK: render_net_locked();               break;
	case SCR_CLOCK:   render_clk_locked();               break;
	case SCR_SAVER:   render_saver_locked();             break;
	case SCR_MAIN:    lv_screen_load(main_scr_ref);      break;
	}
	launcher_update_locked(current_view());
}

/* =========================================================================
 * Input handler
 * ========================================================================= */

/* Clock screen keys: timezone and 12/24 h. Returns true if a value changed
 * (caller persists + re-renders). ui_state_mutex held. */
static bool clock_apply_key_locked(uint8_t key)
{
	switch (key) {
	case 1U:
		if (tz_offset > -12) {
			tz_offset--;
			return true;
		}
		break;
	case 2U:
		if (tz_offset < 14) {
			tz_offset++;
			return true;
		}
		break;
	case 3U:
		clock_24h = !clock_24h;
		return true;
	default:
		break;
	}
	return false;
}

/* A bottom key on a setup screen: the screen's own action. */
static void screen_key(enum menu_view view, uint8_t key)
{
	switch (view) {
	case MENU_SCR_LOG:
		if (key == 1U) {
			k_mutex_lock(&log_mutex, K_FOREVER);
			log_next  = 0;
			log_count = 0;
			k_mutex_unlock(&log_mutex);
			signal_render();
		}
		break;

	case MENU_SCR_NET:
		if (key == 1U) {
			/* Soft recovery: start AP without wiping credentials */
			wifi_prov_start_ap();
			apply_view(MENU_SCR_LOG);
			signal_render();
		} else if (key == 2U) {
			/* Hard reset: wipe credentials + cold reboot */
			device_ui_log_push("Esquecendo credenciais WiFi...");
			wifi_prov_clear_credentials();
			k_msleep(100);
			sys_reboot(SYS_REBOOT_COLD);
		} else {
			/* no action on this key */
		}
		break;

	case MENU_SCR_CLOCK: {
		k_mutex_lock(&ui_state_mutex, K_FOREVER);
		bool dirty = clock_apply_key_locked(key);

		if (dirty) {
			save_clock_locked();
		}
		k_mutex_unlock(&ui_state_mutex);
		if (dirty) {
			signal_render();
		}
		break;
	}

	default:
		break;
	}
}

/* Where a key is, for menu_nav: the chevron, a top slot, a bottom key. */
static struct menu_key menu_key_of(enum ui_btn btn)
{
	struct menu_key k = { .kind = MENU_KEY_BOTTOM, .index = 0U };

	switch (btn) {
	case UI_BTN_MENU:     k.kind = MENU_KEY_CHEVRON; k.index = 1U; break;
	case UI_BTN_TOP2:     k.kind = MENU_KEY_TOP;     k.index = 2U; break;
	case UI_BTN_TOP3:     k.kind = MENU_KEY_TOP;     k.index = 3U; break;
	case UI_BTN_HL_LEFT:  k.kind = MENU_KEY_TOP;     k.index = 4U; break;
	case UI_BTN_HL_RIGHT: k.kind = MENU_KEY_TOP;     k.index = 5U; break;
	case UI_BTN_ENTER:    k.kind = MENU_KEY_TOP;     k.index = 6U; break;
	case UI_BTN_ESC:      k.kind = MENU_KEY_TOP;     k.index = 7U; break;
	default:
		/* UI_BTN_1..UI_BTN_8 are 0..7 */
		k.index = (uint8_t)((int32_t)btn - (int32_t)UI_BTN_1 + 1);
		break;
	}
	return k;
}

static void enter_saver(void)
{
	ui_auto_full_refresh(false);  /* the saver owns the flash cadence */
	atomic_set(&menu_top, 0);
	atomic_set(&active_scr, SCR_SAVER);
	signal_render();
}

bool device_ui_handle_input(enum ui_btn btn, enum ui_evt evt)
{
	enum dev_screen scr = (enum dev_screen)atomic_get(&active_scr);

	/* Any input is user activity: defer the screensaver, stamp the keypress
	 * time (so a frame arriving within SAVER_SEEN_WINDOW_S counts as seen), and
	 * acknowledge any pending frames — the user is engaged and caught up. */
	saver_mark_activity();
	atomic_set(&saver_last_key_s, (atomic_val_t)now_s());
	atomic_set(&saver_pending_frames, 0);

	/* Screensaver is up: any key dismisses it back to the server screen and is
	 * NOT forwarded (the wake key just brings the device back). */
	if (scr == SCR_SAVER) {
		ui_auto_full_refresh(true);  /* restore the driver ghosting floor */
		apply_view(MENU_CLOSED);
		/* After a sleep the saver covered no frame: fetch the newest. */
		if (!ui_has_server_frame()) {
			llss_request_frame();
		}
		signal_render();
		return true;
	}

	const enum menu_view view = current_view();
	const struct menu_key key = menu_key_of(btn);
	const struct menu_step step =
		menu_nav_step(view, key, evt == UI_EVT_LONG_PRESS);

	if (!step.consumed) {
		return false;
	}
	if (step.action == MENU_ACT_SAVER) {
		enter_saver();
		return true;
	}
	if (step.action == MENU_ACT_FULL_REFRESH) {
		atomic_set(&force_full, 1);
		signal_render();
	}
	if (step.action == MENU_ACT_SCREEN_KEY) {
		screen_key(view, key.index);
	}
	if (step.next != view) {
		apply_view(step.next);
		signal_render();
	}
	return true;
}

bool device_ui_is_active(void)
{
	return (enum dev_screen)atomic_get(&active_scr) != SCR_MAIN;
}

bool device_ui_menu_owns_top(void)
{
	return atomic_get(&menu_top) != 0;
}

/* =========================================================================
 * Theme + layout
 *
 * 800x480, 4-gray panel (full refresh).  The driver dithers UI screens, so
 * intermediate grays render as believable shades.  Layout is a fixed three-
 * band grid: dark header, white content, soft-key footer whose 8 cells sit
 * directly under the physical BTN_1..8 below the screen.
 * ========================================================================= */

#define SCR_W      800
#define SCR_H      480
#define HDR_H      64
#define FTR_H      72
#define CONTENT_Y  HDR_H
#define CLOCK_CENTER_Y_OFF (HDR_H / 2)

static lv_color_t c_ink(void)   { return lv_color_hex(0x000000); }
static lv_color_t c_paper(void) { return lv_color_hex(0xffffff); }
static lv_color_t c_gray(uint8_t v)
{
	return lv_color_hex(((uint32_t)v << 16) | ((uint32_t)v << 8) | v);
}

/* Bare rectangle child — no border/padding/scroll, opaque fill. */
static lv_obj_t *panel(lv_obj_t *parent, int32_t w, int32_t h)
{
	lv_obj_t *o = lv_obj_create(parent);

	lv_obj_remove_style_all(o);
	lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_set_size(o, w, h);
	lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
	return o;
}

static lv_obj_t *new_screen(void)
{
	lv_obj_t *s = lv_obj_create(NULL);

	lv_obj_remove_flag(s, LV_OBJ_FLAG_SCROLLABLE);
	lv_obj_set_style_bg_color(s, c_paper(), 0);
	lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
	return s;
}

/* Hard Mac drop-shadow box: a black shadow panel offset behind a white,
 * black-bordered panel.  Returns the white box — add children to it.  The
 * shadow is a solid offset (not a blur) so it stays deterministic on the EPD. */
static lv_obj_t *mac_box(lv_obj_t *parent, int32_t x, int32_t y,
			 int32_t w, int32_t h)
{
	lv_obj_t *sh = panel(parent, w, h);

	lv_obj_set_pos(sh, x + 3, y + 3);
	lv_obj_set_style_bg_color(sh, c_ink(), 0);

	lv_obj_t *b = panel(parent, w, h);

	lv_obj_set_pos(b, x, y);
	lv_obj_set_style_bg_color(b, c_paper(), 0);
	lv_obj_set_style_border_width(b, 2, 0);
	lv_obj_set_style_border_color(b, c_ink(), 0);
	lv_obj_set_style_border_opa(b, LV_OPA_COVER, 0);
	return b;
}

/* Bottom soft-key strip — a light dithered-gray band (classic Mac desktop)
 * carrying white Mac key-caps under the physical BTN_1..8.  The gray is a
 * single deterministic level; empty slots show the bare band. */
static void build_softkeys(lv_obj_t *scr, const char *const labels[8])
{
	const int32_t cw  = SCR_W / 8; /* 100 px per key */
	const int32_t gap = 8;

	lv_obj_t *strip = panel(scr, SCR_W, FTR_H);

	lv_obj_align(strip, LV_ALIGN_BOTTOM_MID, 0, 0);
	lv_obj_set_style_bg_color(strip, c_gray(0xB0), 0);

	lv_obj_t *edge = panel(strip, SCR_W, 2);

	lv_obj_set_style_bg_color(edge, c_ink(), 0);
	lv_obj_set_pos(edge, 0, 0);

	for (int32_t i = 0; i < 8; i++) {
		if (!(labels[i] && labels[i][0])) {
			continue;
		}

		int32_t kw = cw - 2 * gap;
		int32_t kh = FTR_H - 2 * gap - 4;
		lv_obj_t *cap = mac_box(strip, i * cw + gap, gap + 2, kw, kh);

		lv_obj_t *l = lv_label_create(cap);

		lv_obj_set_style_text_color(l, c_ink(), 0);
		lv_obj_set_style_text_font(l, &geneva_14, 0);
		lv_obj_set_width(l, kw - 10);
		lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
		lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
		lv_label_set_text(l, labels[i]);
		lv_obj_center(l);
	}
}

/* =========================================================================
 * LVGL screen construction — called from device_ui_init (lvgl_mutex held)
 * ========================================================================= */

static void build_log_scr(void)
{
	static const char *const keys[8] = { "Limpar", 0, 0, 0, 0, 0, 0, 0 };

	log_scr = new_screen();
	build_softkeys(log_scr, keys);

	log_content = lv_label_create(log_scr);
	lv_obj_set_style_text_color(log_content, c_ink(), 0);
	lv_obj_set_style_text_font(log_content, &geneva_9, 0);
	lv_obj_set_size(log_content, SCR_W - 32, SCR_H - HDR_H - FTR_H - 16);
	lv_label_set_long_mode(log_content, LV_LABEL_LONG_WRAP);
	lv_obj_set_pos(log_content, 16, CONTENT_Y + 8);
	lv_label_set_text(log_content, "Iniciando...");
}

static void build_field(lv_obj_t *scr, const char *caption, int32_t y,
			lv_obj_t **value_out)
{
	lv_obj_t *cap = lv_label_create(scr);

	lv_obj_set_style_text_color(cap, c_gray(0x66), 0);
	lv_obj_set_style_text_font(cap, &geneva_14, 0);
	lv_label_set_text(cap, caption);
	lv_obj_set_pos(cap, 40, y);

	lv_obj_t *val = lv_label_create(scr);

	lv_obj_set_style_text_color(val, c_ink(), 0);
	lv_obj_set_style_text_font(val, &chicago_18, 0);
	lv_label_set_text(val, "-");
	lv_obj_set_pos(val, 40, y + 22);
	*value_out = val;
}

static void build_net_scr(void)
{
	static const char *const keys[8] = {
		"Modo AP", "Esquecer WiFi", 0, 0, 0, 0, 0, 0
	};

	net_scr = new_screen();
	build_softkeys(net_scr, keys);

	build_field(net_scr, "REDE WI-FI", CONTENT_Y + 30, &net_ssid_lbl);

	/* Interface detail block — multi-line, denser body font: state,
	 * IPv4 (+netmask), gateway, IPv6, MAC, MTU, DNS — like `net iface`. */
	lv_obj_t *cap = lv_label_create(net_scr);

	lv_obj_set_style_text_color(cap, c_gray(0x66), 0);
	lv_obj_set_style_text_font(cap, &geneva_14, 0);
	lv_label_set_text(cap, "DETALHES DA INTERFACE");
	lv_obj_set_pos(cap, 40, CONTENT_Y + 100);

	net_details_lbl = lv_label_create(net_scr);
	lv_obj_set_style_text_color(net_details_lbl, c_ink(), 0);
	lv_obj_set_style_text_font(net_details_lbl, &geneva_14, 0);
	lv_obj_set_style_text_line_space(net_details_lbl, 4, 0);
	lv_obj_set_width(net_details_lbl, SCR_W - 80);
	lv_label_set_long_mode(net_details_lbl, LV_LABEL_LONG_WRAP);
	lv_label_set_text(net_details_lbl, "-");
	lv_obj_set_pos(net_details_lbl, 40, CONTENT_Y + 124);
}

static void build_clk_scr(void)
{
	int32_t metrics_band_top;
	int32_t metrics_band_bottom;
	int32_t metrics_center_y;
	int32_t metrics_icon_top;

	static const char *const keys[8] = {
		"Fuso -", "Fuso +", "12/24h", 0, 0, 0, 0, 0
	};

	clk_scr = new_screen();
	build_softkeys(clk_scr, keys);

	clk_date_lbl = lv_label_create(clk_scr);
	lv_obj_set_width(clk_date_lbl, SCR_W);
	lv_obj_set_style_text_color(clk_date_lbl, c_gray(0x66), 0);
	lv_obj_set_style_text_font(clk_date_lbl, &chicago_18, 0);
	lv_obj_set_style_text_align(clk_date_lbl, LV_TEXT_ALIGN_CENTER, 0);
	lv_label_set_text(clk_date_lbl, "-");

	clk_time_bg_lbl = lv_label_create(clk_scr);
	lv_obj_set_style_text_color(clk_time_bg_lbl, c_gray(0xD0), 0);
	lv_obj_set_style_text_opa(clk_time_bg_lbl, LV_OPA_70, 0);
	lv_obj_set_style_text_font(clk_time_bg_lbl, &dseg_bold_italic_200, 0);
	lv_obj_set_style_text_letter_space(clk_time_bg_lbl, 0, 0);
	lv_label_set_text(clk_time_bg_lbl, CLK_GHOST_TEXT);
	lv_obj_align(clk_time_bg_lbl, LV_ALIGN_CENTER, 0, CLOCK_CENTER_Y_OFF);
	lv_obj_update_layout(clk_scr);
	lv_obj_align(clk_date_lbl, LV_ALIGN_TOP_MID, 0,
		lv_obj_get_y(clk_time_bg_lbl) - lv_obj_get_height(clk_date_lbl) - 22);

	clk_time_lbl = lv_label_create(clk_scr);
	lv_obj_set_style_text_color(clk_time_lbl, c_ink(), 0);
	lv_obj_set_style_text_font(clk_time_lbl, &dseg_bold_italic_200, 0);
	lv_obj_set_style_text_letter_space(clk_time_lbl, 0, 0);
	lv_label_set_text(clk_time_lbl, "--:--");
	lv_obj_align_to(clk_time_lbl, clk_time_bg_lbl, LV_ALIGN_CENTER, 0, 0);
	lv_obj_update_layout(clk_scr);
	metrics_band_top = lv_obj_get_y(clk_time_lbl) + lv_obj_get_height(clk_time_lbl);
	metrics_band_bottom = SCR_H - FTR_H;
	metrics_center_y = metrics_band_top + (metrics_band_bottom - metrics_band_top) / 2;

	clk_wifi_icon_lbl = lv_label_create(clk_scr);
	lv_obj_set_style_text_color(clk_wifi_icon_lbl, c_ink(), 0);
	lv_obj_set_style_text_font(clk_wifi_icon_lbl, &material_design_40, 0);
	lv_label_set_text(clk_wifi_icon_lbl, "");
	lv_obj_add_flag(clk_wifi_icon_lbl, LV_OBJ_FLAG_HIDDEN);
	lv_obj_align(clk_wifi_icon_lbl, LV_ALIGN_TOP_RIGHT, -44, CONTENT_Y + 13);

	clk_status_lbl = lv_label_create(clk_scr);
	lv_obj_set_style_text_color(clk_status_lbl, c_ink(), 0);
	lv_obj_set_style_text_font(clk_status_lbl, &geneva_14, 0);
	lv_label_set_text(clk_status_lbl, "");
	lv_obj_align(clk_status_lbl, LV_ALIGN_TOP_RIGHT, -20, CONTENT_Y + 14);

	clk_power_lbl = lv_label_create(clk_scr);
	lv_obj_set_style_text_color(clk_power_lbl, c_gray(0x66), 0);
	lv_obj_set_style_text_font(clk_power_lbl, &geneva_14, 0);
	lv_label_set_text(clk_power_lbl, "");
	lv_obj_align(clk_power_lbl, LV_ALIGN_TOP_RIGHT, -94, CONTENT_Y + 14);

	clk_temp_widgets.icon = lv_label_create(clk_scr);
	lv_obj_set_style_text_color(clk_temp_widgets.icon, c_ink(), 0);
	lv_obj_set_style_text_font(clk_temp_widgets.icon, &material_design_40, 0);
	lv_label_set_text(clk_temp_widgets.icon, ICON_TEMP);
	lv_obj_add_flag(clk_temp_widgets.icon, LV_OBJ_FLAG_HIDDEN);

	clk_temp_widgets.value = lv_label_create(clk_scr);
	lv_obj_set_style_text_color(clk_temp_widgets.value, c_ink(), 0);
	lv_obj_set_style_text_font(clk_temp_widgets.value, &chicago_18, 0);
	lv_label_set_text(clk_temp_widgets.value, "");
	lv_obj_add_flag(clk_temp_widgets.value, LV_OBJ_FLAG_HIDDEN);

	clk_humidity_widgets.icon = lv_label_create(clk_scr);
	lv_obj_set_style_text_color(clk_humidity_widgets.icon, c_ink(), 0);
	lv_obj_set_style_text_font(clk_humidity_widgets.icon, &material_design_40, 0);
	lv_label_set_text(clk_humidity_widgets.icon, ICON_HUMIDITY);
	lv_obj_add_flag(clk_humidity_widgets.icon, LV_OBJ_FLAG_HIDDEN);

	clk_humidity_widgets.value = lv_label_create(clk_scr);
	lv_obj_set_style_text_color(clk_humidity_widgets.value, c_ink(), 0);
	lv_obj_set_style_text_font(clk_humidity_widgets.value, &chicago_18, 0);
	lv_label_set_text(clk_humidity_widgets.value, "");
	lv_obj_add_flag(clk_humidity_widgets.value, LV_OBJ_FLAG_HIDDEN);

	lv_obj_update_layout(clk_scr);
	metrics_icon_top = metrics_center_y - lv_obj_get_height(clk_temp_widgets.icon) / 2;
	lv_obj_align(clk_temp_widgets.icon, LV_ALIGN_TOP_MID, -118, metrics_icon_top);
	lv_obj_align_to(clk_humidity_widgets.value, clk_humidity_widgets.icon,
			LV_ALIGN_OUT_RIGHT_MID, 8, 0);
	lv_obj_align_to(clk_temp_widgets.value, clk_temp_widgets.icon,
			LV_ALIGN_OUT_RIGHT_MID, 8, 0);
	lv_obj_align(clk_humidity_widgets.icon, LV_ALIGN_TOP_MID, 26, metrics_icon_top);
	lv_obj_align_to(clk_humidity_widgets.value, clk_humidity_widgets.icon,
			LV_ALIGN_OUT_RIGHT_MID, 8, 0);
}

/* The saver's layout. On the board the date and the temperature stand close
 * to the digits, where the hatching is light (the CLOCK box of
 * scripts/saver_board.py is drawn around them). */
#ifdef CONFIG_LLSS_SAVER_BOARD
#define SAV_TIME_FONT (&dseg_bold_italic_160)
#define SAV_TIME_DY   0
#define SAV_DATE_Y    116
#define SAV_TEMP_DY   111
#define SAV_ICON_DY   (-52) /* clear of the halo of the text under it */
#define SAV_HALO(f)   (&(f))
#else
#define SAV_TIME_FONT (&dseg_bold_italic_200)
#define SAV_TIME_DY   (-20)
#define SAV_DATE_Y    56
#define SAV_TEMP_DY   130
#define SAV_ICON_DY   (-44)
#define SAV_HALO(f)   NULL
#endif

static lv_obj_t *sav_label(const lv_font_t *font, lv_color_t color,
			   lv_align_t align, int32_t dy)
{
	lv_obj_t *l = lv_label_create(sav_scr);

	lv_obj_set_width(l, SCR_W);
	lv_obj_set_style_text_color(l, color, 0);
	lv_obj_set_style_text_font(l, font, 0);
	lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
	lv_label_set_text(l, "");
	lv_obj_align(l, align, 0, dy);
	return l;
}

/* A centred line of text, `dy` from `align`. halo: the font grown, or NULL. */
static void sav_text_build(struct sav_text *t, const lv_font_t *font,
			   const lv_font_t *halo, lv_align_t align, int32_t dy)
{
	t->halo = NULL;
	if (halo != NULL) {
		/* The halo's line is taller by the same amount above and
		 * below: move it out by that much, so the baselines meet. */
		const int32_t grown = halo->base_line - font->base_line;
		int32_t halo_dy = dy;

		if (align == LV_ALIGN_TOP_MID) {
			halo_dy -= grown;
		} else if (align == LV_ALIGN_BOTTOM_MID) {
			halo_dy += grown;
		} else {
			/* Centred: the middle of both lines is the same. */
		}
		t->halo = sav_label(halo, c_paper(), align, halo_dy);
	}
	t->ink = sav_label(font, c_ink(), align, dy);
}

/* Screensaver: a full-bleed ambient clock (no Mac chrome), over the shell's
 * chessboard (CONFIG_LLSS_SAVER_BOARD), with a reserved bottom notification
 * band — a solid-black bar + bell + white text shown only when frames are
 * pending (SAVER_NOTIFIED). */
static void build_saver_scr(void)
{
	sav_scr = new_screen();

#ifdef CONFIG_LLSS_SAVER_BOARD
	lv_obj_t *board = lv_image_create(sav_scr);

	lv_image_set_src(board, &saver_board);
	lv_obj_center(board);
#endif

	sav_text_build(&sav_time, SAV_TIME_FONT, SAV_HALO(dseg_halo_160),
		       LV_ALIGN_CENTER, SAV_TIME_DY);
	sav_text_build(&sav_date, &chicago_18, SAV_HALO(chicago_halo_18),
		       LV_ALIGN_TOP_MID, SAV_DATE_Y);
	sav_text_build(&sav_temp, &chicago_18, SAV_HALO(chicago_halo_18),
		       LV_ALIGN_CENTER, SAV_TEMP_DY);
	sav_text_set(&sav_time, "--:--");
	sav_text_set(&sav_date, "-");

	/* Connectivity status — glyph + text stacked in the bottom space, shown
	 * only when offline (Wi-Fi or server). Hidden when online or when the
	 * pending-frames banner owns the bottom band. */
	sav_text_build(&sav_net_icon, &material_design_40, SAV_HALO(material_halo_40),
		       LV_ALIGN_BOTTOM_MID, SAV_ICON_DY);
	sav_text_build(&sav_net, &chicago_18, SAV_HALO(chicago_halo_18),
		       LV_ALIGN_BOTTOM_MID, -12);
	sav_text_hide(&sav_net_icon, true);
	sav_text_hide(&sav_net, true);

	/* Notification band — hidden in idle mode. */
	sav_banner = panel(sav_scr, SCR_W, 76);
	lv_obj_set_style_bg_color(sav_banner, c_ink(), 0);
	lv_obj_align(sav_banner, LV_ALIGN_BOTTOM_MID, 0, 0);
	lv_obj_add_flag(sav_banner, LV_OBJ_FLAG_HIDDEN);

	sav_bell_lbl = lv_label_create(sav_banner);
	lv_obj_set_style_text_color(sav_bell_lbl, c_paper(), 0);
	lv_obj_set_style_text_font(sav_bell_lbl, &material_design_40, 0);
	lv_label_set_text(sav_bell_lbl, ICON_NOTIFICATION);
	lv_obj_align(sav_bell_lbl, LV_ALIGN_LEFT_MID, 28, 0);

	sav_banner_lbl = lv_label_create(sav_banner);
	lv_obj_set_style_text_color(sav_banner_lbl, c_paper(), 0);
	lv_obj_set_style_text_font(sav_banner_lbl, &chicago_18, 0);
	lv_label_set_text(sav_banner_lbl, "Nova tela");
	lv_obj_center(sav_banner_lbl);
}

/* =========================================================================
 * Render thread
 * ========================================================================= */

/* Was 4096 — observed 4080/4096 (99%) live; bumped to leave headroom. */
#define DEVICE_UI_STACK    8192
#define DEVICE_UI_PRIORITY 14

/* A burst of rapid log pushes (e.g. during boot) must not each trigger a
 * separate ~2 s full e-paper refresh.  After a signal wakes us, settle for
 * this long so the burst collapses into a single render. */
#define UI_COALESCE_MS     350

/* How long to wait when we have no real-time clock yet (retry the tick). */
#define UI_TICK_NO_TIME_MS 30000

/* Timeout until the next render tick.  On a valid clock we wake just after the
 * minute boundary (the clock shows HH:MM, so per-minute is the right cadence
 * for e-paper); alarm checks ride the same tick.  Without a clock we poll. */
static k_timeout_t ui_next_tick(void)
{
	struct timespec ts;

	/* A resumed saver draws as soon as it has the clock and the settings
	 * (24 h, time zone), not at the next 30 s retry. */
	if (saver_resumed && (atomic_get(&active_scr) == SCR_SAVER) &&
	    (!(sys_flag_get() & SYS_FLAG_TIME_VALID) || !settings_ready)) {
		return K_MSEC(100);
	}

	if ((sys_flag_get() & SYS_FLAG_TIME_VALID) &&
	    sys_clock_gettime(SYS_CLOCK_REALTIME, &ts) == 0) {
		int32_t into_min_ms = (int32_t)(ts.tv_sec % 60) * 1000 +
				  (int32_t)(ts.tv_nsec / 1000000);
		int32_t to_boundary = 60000 - into_min_ms + 100; /* +100ms margin */

		return K_MSEC(to_boundary);
	}
	return K_MSEC(UI_TICK_NO_TIME_MS);
}

static void device_ui_thread_fn(void *a, void *b, void *c)
{
	ARG_UNUSED(a);
	ARG_UNUSED(b);
	ARG_UNUSED(c);

	struct k_poll_event evt = K_POLL_EVENT_INITIALIZER(
		K_POLL_TYPE_SIGNAL,
		K_POLL_MODE_NOTIFY_ONLY,
		&ui_signal);

	while (true) {
		int32_t rc = k_poll(&evt, 1, ui_next_tick());
		bool signaled = (rc == 0);
		atomic_val_t seen = atomic_get(&ui_req);

		k_poll_signal_reset(&ui_signal);
		evt.state = K_POLL_STATE_NOT_READY;

		if (signaled) {
			/* Collapse a burst of updates into one refresh. */
			k_sleep(K_MSEC(UI_COALESCE_MS));
			k_poll_signal_reset(&ui_signal);
			evt.state = K_POLL_STATE_NOT_READY;
		}

		/* A bare clock tick only needs to repaint the time-bearing screens;
		 * other screens are static until the next input signal. */
		enum dev_screen scr = (enum dev_screen)atomic_get(&active_scr);

		/* Idle fallback: from the server screen, after SAVER_IDLE_TIMEOUT_S
		 * with no new frame and no keypress, drop into the screensaver — but
		 * only once real content has been shown (don't hide boot/auth status). */
		bool entering_saver = false;

		if (scr == SCR_MAIN && ui_has_server_frame() &&
		    !ui_power_locked() && /* the "charge me" screen stays */
		    (now_s() - (int64_t)atomic_get(&saver_last_activity_s)) >=
			    SAVER_IDLE_TIMEOUT_S) {
			ui_auto_full_refresh(false);  /* saver owns the flash cadence */
			/* Enter notified or idle based on saver_pending_frames, which now
			 * counts only frames that were shown without a keypress within
			 * SAVER_SEEN_WINDOW_S (i.e. passively shown, not seen). Frames that
			 * arrive later while the saver is up auto-return to main to show
			 * themselves; if still unacknowledged 10 min on, the saver re-enters
			 * notified. */
			atomic_set(&menu_top, 0);
			atomic_set(&active_scr, SCR_SAVER);
			scr = SCR_SAVER;
			entering_saver = true;
		}

		bool is_ticking = (scr == SCR_CLOCK || scr == SCR_SAVER);

		/* A resumed saver waits for the clock and the settings: its
		 * first draw is a partial over the minute on the glass. */
		bool saver_unready = (scr == SCR_SAVER) && saver_resumed &&
				     (!(sys_flag_get() & SYS_FLAG_TIME_VALID) ||
				      !settings_ready);

		if ((!signaled && !is_ticking) || saver_unready) {
			if (!saver_unready) {
				atomic_set(&ui_done, seen);
			}
			continue;
		}

		k_mutex_lock(&lvgl_mutex, K_FOREVER);
		device_ui_render_locked();

		/* Full refresh only when the screen actually changes. An in-place
		 * update (clock tick, new log line) is a fast partial — the panel
		 * diffs the framebuffer itself, so it doesn't matter that LVGL
		 * repaints the whole screen. */
		bool switched = (scr != ui_prev_scr);

		ui_prev_scr = scr;

		/* Dither only screens that use real gray (clock/saver ghost
		 * segments); pure-text screens stay crisp B/W since dithering
		 * muddies small anti-aliased text. */
		bool dither = (scr == SCR_CLOCK || scr == SCR_SAVER);

		enum ui_refresh_ctx ctx;

		if (scr == SCR_SAVER) {
			/* The saver owns its flashes: full on entry and on the
			 * scheduled wall-clock mark; partial for plain minute ticks. */
			bool notified = atomic_get(&saver_pending_frames) > 0;

			ctx = (entering_saver || switched ||
			       saver_flash_due(notified)) ? UI_CTX_SWITCH : UI_CTX_UI;
		} else {
			const bool full = atomic_cas(&force_full, 1, 0);

			ctx = (switched || full) ? UI_CTX_SWITCH : UI_CTX_UI;
		}

		if ((scr == SCR_SAVER) && (power_mode_now() == POWER_MODE_MAINS)) {
			/* Saver flush = BW baseline + incremental gray pass:
			 * the big digits get real gray anti-aliasing. */
			ui_lvgl_flush_saver(ctx);
			saver_glass_valid = false;
		} else if ((scr == SCR_SAVER) && (ctx != UI_CTX_SWITCH) &&
			   saver_glass_valid &&
			   (memcmp(&saver_drawn, &saver_glass_view,
				   sizeof(saver_drawn)) == 0)) {
			/* The glass already shows this view: no refresh. */
		} else if (scr == SCR_SAVER) {
			/* On battery: plain mono, so the next wake can draw
			 * this view again as the partial's previous image. */
			ui_lvgl_flush(false, ctx);
			saver_glass_view = saver_drawn;
			saver_glass_valid = true;
		} else {
			ui_lvgl_flush(dither, ctx);
		}
		if (scr == SCR_SAVER) {
			atomic_set(&saver_drawn_min, (atomic_val_t)wall_minute());
		}
		k_mutex_unlock(&lvgl_mutex);
		atomic_set(&ui_done, seen);
	}
}

K_THREAD_DEFINE(device_ui_thread, DEVICE_UI_STACK,
		device_ui_thread_fn, NULL, NULL, NULL,
		DEVICE_UI_PRIORITY, 0, 0);

static void build_launcher(void)
{
	const int32_t x0 = SYS_ZONE_W;

	launch_bar = panel(lv_layer_top(), SCR_W - x0, SYS_ZONE_H);
	lv_obj_set_pos(launch_bar, x0, 0);
	lv_obj_set_style_bg_color(launch_bar, c_paper(), 0);

	const int32_t line_h = lv_font_get_line_height(&geneva_14);
	const int32_t text_y = LAUNCH_BOX_Y + (LAUNCH_BOX_H / 2) - (line_h / 2);

	for (int32_t i = 0; i < LAUNCH_SLOTS; i++) {
		const int32_t slot = i + LAUNCH_FIRST_SLOT;
		const int32_t box_x = (slot * LAUNCH_CELL_W) + LAUNCH_GAP - x0;
		lv_obj_t *cap = panel(launch_bar, LAUNCH_BOX_W, LAUNCH_BOX_H);

		lv_obj_set_pos(cap, box_x, LAUNCH_BOX_Y);
		lv_obj_set_style_border_width(cap, 2, 0);
		lv_obj_set_style_border_color(cap, c_ink(), 0);
		lv_obj_set_style_border_opa(cap, LV_OPA_COVER, 0);

		/* The label is the cap's sibling, the box's full width with
		 * the text centred in it: placed by the font's line height,
		 * not by its own measured size. */
		lv_obj_t *l = lv_label_create(launch_bar);

		lv_obj_set_style_text_font(l, &geneva_14, 0);
		lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
		lv_obj_set_width(l, LAUNCH_BOX_W);
		lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_CLIP);
		lv_obj_set_pos(l, box_x, text_y);
		lv_label_set_text(l, launch_text[i]);
		launch_cap[i] = cap;
		launch_lbl[i] = l;
	}
	launcher_update_locked(MENU_CLOSED);
}

/* =========================================================================
 * Public API
 * ========================================================================= */

void device_ui_init(lv_obj_t *main_scr)
{
	main_scr_ref = main_scr;

	/* lvgl_mutex already held by ui_init() caller */
	build_log_scr();
	build_net_scr();
	build_clk_scr();
	build_saver_scr();
	build_launcher();

	atomic_set(&active_scr, SCR_MAIN);
	saver_mark_activity();   /* start the idle timer from boot, not from 0 */
	lv_screen_load(main_scr_ref);
}

#ifdef CONFIG_LLSS_EPD_TEST_SHELL
void device_ui_force_saver(void)
{
	/* Test hook (`epd saver`): enter the screensaver immediately instead
	 * of waiting out SAVER_IDLE_TIMEOUT_S. Mirrors the idle-fallback path. */
	enter_saver();
}
#endif

void device_ui_request_render(void)
{
	signal_render();
}

void device_ui_show_main(void)
{
	/* Called with lvgl_mutex held by the display thread: the caller loads
	 * the screen itself. The menu closes with it. */
	apply_view(MENU_CLOSED);
	launcher_update_locked(MENU_CLOSED);
}

bool device_ui_note_server_frame(void)
{
	/* Display thread holds lvgl_mutex. A new frame is backend activity: reset
	 * the idle timer. Count it as a pending (unseen) frame ONLY if the user
	 * hasn't pressed a button within SAVER_SEEN_WINDOW_S before it — if they
	 * just clicked, this frame is the result they're watching, i.e. seen. A
	 * keypress within the window *after* the frame clears pending via the input
	 * handler. */
	saver_mark_activity();
	if ((now_s() - (int64_t)atomic_get(&saver_last_key_s)) > SAVER_SEEN_WINDOW_S) {
		atomic_inc(&saver_pending_frames);
	}

	if ((enum dev_screen)atomic_get(&active_scr) == SCR_SAVER) {
		/* Auto-return: leave the screensaver to show the new frame. */
		ui_auto_full_refresh(true);   /* restore the driver ghosting floor */
		apply_view(MENU_CLOSED);
		return true;
	}
	return false;
}

void device_ui_settings_ready(void)
{
	k_mutex_lock(&ui_state_mutex, K_FOREVER);
	settings_ready = true;
	k_mutex_unlock(&ui_state_mutex);
}

/* =========================================================================
 * Screensaver across deep sleep (battery cycle)
 * ========================================================================= */

void device_ui_saver_get(struct saver_resume *out)
{
	k_mutex_lock(&lvgl_mutex, K_FOREVER);
	memset(out, 0, sizeof(*out));
	out->up = device_ui_saver_up() ? 1U : 0U;
	out->glass = (out->up != 0U) && saver_glass_valid;
	out->view = saver_glass_view;
	out->pending = (uint16_t)CLAMP(atomic_get(&saver_pending_frames), 0, UINT16_MAX);
	out->idle_s = (uint32_t)MAX(now_s() - (int64_t)atomic_get(&saver_last_activity_s), 0);
	k_mutex_unlock(&lvgl_mutex);
}

void device_ui_saver_resume_locked(const struct saver_resume *in,
				   uint32_t slept_ms, bool glass_kept)
{
	/* The idle time runs on through the sleep. A frame shown on this wake
	 * isn't "seen" by a key pressed before it. */
	atomic_set(&saver_last_activity_s,
		   (atomic_val_t)(now_s() - (int64_t)in->idle_s -
				  (int64_t)(slept_ms / MSEC_PER_SEC)));
	atomic_set(&saver_last_key_s, (atomic_val_t)(now_s() - SAVER_SEEN_WINDOW_S - 1));
	if (in->up == 0U) {
		return;
	}

	ui_auto_full_refresh(false);  /* the saver owns the flash cadence */
	atomic_set(&saver_pending_frames, (atomic_val_t)in->pending);
	atomic_set(&active_scr, SCR_SAVER);
	saver_resumed = true;
	saver_pin = in->view;
	saver_env_pinned = true;
	atomic_set(&saver_net_pinned, 1);

	if (glass_kept && (in->glass != 0U)) {
		struct sys_zone_state now = sys_zone_shown_locked();

		(void)sys_zone_set_locked(&in->view.zone);
		saver_view_draw(&in->view);
		lv_screen_load(sav_scr);
		if (ui_redraw_as_glass_locked() == 0) {
			saver_glass_view = in->view;
			saver_glass_valid = true;
			ui_prev_scr = SCR_SAVER;  /* the next draw is a partial */
		}
		(void)sys_zone_set_locked(&now);
	}
	lv_screen_load(sav_scr);
}

bool device_ui_saver_up(void)
{
	return (enum dev_screen)atomic_get(&active_scr) == SCR_SAVER;
}

void device_ui_saver_frame_pending(void)
{
	atomic_inc(&saver_pending_frames);
	signal_render();
}

void device_ui_net_settled(void)
{
	if (atomic_set(&saver_net_pinned, 0) != 0) {
		signal_render();
	}
}

bool device_ui_ready_to_sleep(void)
{
	int64_t minute;

	if (atomic_get(&ui_done) != atomic_get(&ui_req)) {
		return false;
	}
	if (!device_ui_saver_up()) {
		return true;
	}
	minute = wall_minute();
	return (minute < 0) || ((int64_t)atomic_get(&saver_drawn_min) == minute);
}
