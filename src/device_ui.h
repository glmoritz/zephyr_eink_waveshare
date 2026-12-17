#ifndef DEVICE_UI_H_
#define DEVICE_UI_H_

#include <stdbool.h>
#include <lvgl.h>

#include "input_events.h"
#include "sys_zone.h"

/*
 * Device-local UI — the device menu, boot log console, network status,
 * clock / timezone, and the screensaver. See device_ui.c and menu_nav.h.
 *
 * Button routing: enqueue_event() in llss_thread calls
 * device_ui_handle_input() first; returning true means "consumed, do not
 * forward to the LLSS server." The chevron (top slot 1) opens the launcher on
 * the top strip; its slots open the setup screens; the chevron again, or ESC
 * on a screen, returns to the app.
 */

/**
 * Initialise LVGL screen objects and start on the log screen.
 * Must be called from ui_init() after LVGL is up, with lvgl_mutex held.
 * @param main_scr  The pre-existing LVGL screen that will hold server frames.
 */
void device_ui_init(lv_obj_t *main_scr);

/**
 * Thread-safe.  Appends msg to the ring buffer; if the log screen is
 * currently active, signals the render thread to refresh.
 */
void device_ui_log_push(const char *msg);

/**
 * Local time offset from UTC in whole hours, as set on the clock screen
 * (persisted as settings "alarm/tz"). Local time = UTC + this * 3600.
 */
int32_t device_ui_tz_offset_hours(void);

/**
 * Called from enqueue_event() before a button goes to the LLSS server.
 * Returns true if the event was consumed (must not be forwarded).
 */
bool device_ui_handle_input(enum ui_btn btn, enum ui_evt evt);

/**
 * Returns true while any device-local screen is active (not the main screen).
 */
bool device_ui_is_active(void);

/**
 * Returns true while the device menu owns the top strip (the launcher is
 * drawn over it, on the main screen too): the frame's top band is hidden.
 */
bool device_ui_menu_owns_top(void);

/**
 * Switch the active screen back to main (server frame).
 * Called by the display thread on the first received server frame.
 * Must be called with lvgl_mutex held.
 */
void device_ui_show_main(void);

/** Redraw the device-local screen showing now (e.g. the system zone changed). */
void device_ui_request_render(void);

#ifdef CONFIG_LLSS_EPD_TEST_SHELL
/** Test hook (`epd saver`): enter the screensaver immediately. */
void device_ui_force_saver(void);
#endif

/**
 * Called by the display thread (lvgl_mutex held) on every new server frame.
 * Resets the screensaver idle timer and counts the frame as pending
 * (unacknowledged until a keypress).  If the screensaver is currently showing,
 * switches back to the main screen (auto-return) and returns true so the caller
 * loads the main screen and does a full refresh.  Returns false otherwise.
 */
bool device_ui_note_server_frame(void);

/* ---- Screensaver across deep sleep (battery cycle, power_cycle.c) -------- */

/* What the screensaver draws: enough to draw the same pixels again after a
 * wake (the partial's previous image). Local time as drawn. */
struct saver_view {
	uint8_t have_time;    /* time and date drawn, not "--:--" */
	uint8_t hour;         /* 0..23 */
	uint8_t min;          /* 0..59 */
	uint8_t wday;         /* 0 = Sunday */
	uint8_t mday;         /* 1..31 */
	uint8_t mon;          /* 0..11 */
	uint8_t h24;          /* 24-hour format */
	uint8_t have_env;     /* temperature and humidity drawn */
	int16_t t_centi;      /* temperature, 0.01 C */
	int16_t h_centi;      /* humidity, 0.01 % */
	uint16_t pending;     /* new screens announced in the banner */
	uint8_t net_msg;      /* SAVER_NET_* */
	struct sys_zone_state zone; /* the system zone over it */
};

enum {
	SAVER_NET_OK = 0,
	SAVER_NET_SETUP,     /* "Configure o Wi-Fi" */
	SAVER_NET_NO_WIFI,   /* "Sem conexao Wi-Fi" */
	SAVER_NET_NO_SERVER, /* "Servidor indisponivel" */
};

/* The screensaver's state for the next wake. */
struct saver_resume {
	uint8_t up;          /* the saver shows */
	uint8_t glass;       /* the glass shows exactly `view` (a mono flush) */
	uint16_t pending;    /* frames produced and not seen */
	uint32_t idle_s;     /* seconds since the last key or new frame */
	struct saver_view view;
};

/** Snapshot for the next wake. Takes lvgl_mutex. */
void device_ui_saver_get(struct saver_resume *out);

/**
 * At boot, after a battery-cycle wake (lvgl_mutex held, from ui_init()):
 * carry the idle time over the sleep and, if the saver was up, show it
 * again. When the glass still shows its last view (glass_kept), that view
 * is drawn without a refresh and made the partial's previous image.
 */
void device_ui_saver_resume_locked(const struct saver_resume *in,
				   uint32_t slept_ms, bool glass_kept);

/** The screensaver shows. */
bool device_ui_saver_up(void);

/**
 * The server has a frame newer than the one the saver covers, not fetched
 * (on battery the saver only announces it): count it in the banner.
 */
void device_ui_saver_frame_pending(void);

/**
 * The LLSS thread knows whether the server answered this wake: the saver's
 * connectivity line follows the live flags from now on (until then a wake
 * keeps the one it drew, so a radio still connecting doesn't show as lost).
 */
void device_ui_net_settled(void);

/**
 * Nothing left to draw: no render pending and, with the saver up, this
 * wall-clock minute already drawn. The battery cycle sleeps only then.
 */
bool device_ui_ready_to_sleep(void);

/**
 * Called from the LLSS thread after settings_subsys_init() + settings_load().
 * Enables alarm persistence (settings_save_one calls before this are no-ops).
 */
void device_ui_settings_ready(void);

#endif /* DEVICE_UI_H_ */
