/*
 * Firmware update over LLSS (OTA). See llss_ota.h for the flow.
 *
 * Safety rules this file exists to keep:
 *
 *  1. Never write slot1 while the running image is unconfirmed. Right after a
 *     test swap, slot1 holds the PREVIOUS image — the one MCUboot rolls back
 *     to. Downloading over it would destroy the way back.
 *  2. The version reported to LLSS is APP_VERSION_STRING, the same VERSION
 *     file imgtool writes into the image header. If they differed, LLSS would
 *     see a device that is never up to date and offer the same image forever.
 *  3. No reboot because the network is down. Confirmation waits for LLSS; an
 *     unconfirmed image with no network just keeps running. Only a reset
 *     (crash, power cut) before confirmation rolls back.
 *  4. Bounded retries per version on the device itself, so a server that
 *     never records a revert cannot drive a download/test/revert loop.
 *
 * Flash I/O note: settings values are read straight into the static buffers
 * below, which must stay in internal DRAM (.bss), never RTC RAM or PSRAM —
 * see the ESP32-S3 esp_flash restriction documented in llss_storage.c. The
 * download slice buffer is only memcpy'd into flash_img's own (DRAM) block
 * buffer, so it may live in PSRAM.
 */

#include "llss_ota.h"

#include <zephyr/app_version.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/dfu/flash_img.h>
#include <zephyr/dfu/mcuboot.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/sys/clock.h>
#include <zephyr/sys/util.h>
#include <time.h>

#include "device_ui.h"
#include "display_thread.h"
#include "llss_client.h"
#include "material_icons.h"
#include "section_attrs.h"
#include "system_flags.h"

LOG_MODULE_REGISTER(llss_ota, LOG_LEVEL_INF);

#define OTA_MS(s) ((int64_t)(s) * 1000)

enum ota_phase {
	OTA_IDLE,
	OTA_DOWNLOADING,
	OTA_REBOOT_PENDING,
};

/* ---- Persistent state (settings "ota/...") — DRAM only, see header. ---- */
static char pending_ver[LLSS_FW_VERSION_MAX];  /* version a TEST boot was requested for */
static char reverted_ver[LLSS_FW_VERSION_MAX]; /* to report; cleared once LLSS took it */
static char attempt_ver[LLSS_FW_VERSION_MAX];  /* version attempt_count refers to */
static uint8_t attempt_count;

/* ---- Runtime state ---- */
static enum ota_phase phase = OTA_IDLE;
static struct llss_fw_offer offer;
static struct flash_img_context img_ctx;
static uint32_t dl_offset;
static int64_t next_check_ms;   /* 0 = check at the first opportunity */
static int64_t last_activity_ms;
static bool check_ok_since_boot;
static bool blocked_logged;

#define CHUNK_CAP (CONFIG_LLSS_OTA_CHUNK_SIZE + 1) /* +1: HTTP layer NUL */
static uint8_t chunk_buf[CHUNK_CAP] LLSS_EXT_RAM_NOINIT("ota_chunk");

/* ------------------------------------------------------------------------ */
/* Settings                                                                  */
/* ------------------------------------------------------------------------ */

static int read_str(settings_read_cb read_cb, void *cb_arg, size_t len,
		    char *dst, size_t cap)
{
	if (len >= cap) {
		return -ENOMEM;
	}
	ssize_t n = read_cb(cb_arg, dst, len);

	if (n < 0) {
		return (int)n;
	}
	dst[n] = '\0';
	return 0;
}

static int ota_settings_set(const char *key, size_t len,
			    settings_read_cb read_cb, void *cb_arg)
{
	if (strcmp(key, "pending") == 0) {
		return read_str(read_cb, cb_arg, len, pending_ver, sizeof(pending_ver));
	}
	if (strcmp(key, "reverted") == 0) {
		return read_str(read_cb, cb_arg, len, reverted_ver, sizeof(reverted_ver));
	}
	if (strcmp(key, "att_ver") == 0) {
		return read_str(read_cb, cb_arg, len, attempt_ver, sizeof(attempt_ver));
	}
	if (strcmp(key, "att_n") == 0 && len == sizeof(attempt_count)) {
		ssize_t n = read_cb(cb_arg, &attempt_count, sizeof(attempt_count));

		return (n == (ssize_t)sizeof(attempt_count)) ? 0 : -EIO;
	}
	return -ENOENT;
}

SETTINGS_STATIC_HANDLER_DEFINE(llss_ota, "ota", NULL, ota_settings_set,
			       NULL, NULL);

static void save_str(const char *key, const char *val)
{
	int rc = val[0] ? settings_save_one(key, val, strlen(val))
			: settings_delete(key);

	if (rc != 0) {
		LOG_ERR("settings %s: %d", key, rc);
	}
}

/* ------------------------------------------------------------------------ */
/* Helpers                                                                   */
/* ------------------------------------------------------------------------ */

static void set_str(char *dst, size_t cap, const char *src)
{
	strncpy(dst, src, cap - 1);
	dst[cap - 1] = '\0';
}

static int hex_to_bytes(const char *hex, uint8_t *out, size_t out_len)
{
	for (size_t i = 0; i < out_len; i++) {
		unsigned int b;

		if (sscanf(&hex[2 * i], "%2x", &b) != 1) {
			return -EINVAL;
		}
		out[i] = (uint8_t)b;
	}
	return 0;
}

/* Fallback for a build without the power monitor: assume external power.
 * power_monitor.c overrides it (USB present). */
__weak bool llss_ota_power_ok(void)
{
	return true;
}

/* Nightly window: installing means a reboot, so it only happens at night.
 * Downloads are not limited to it — they are invisible to the user. */
static bool in_update_window(void)
{
	struct timespec ts;

	if (!(sys_flag_get() & SYS_FLAG_TIME_VALID) ||
	    sys_clock_gettime(SYS_CLOCK_REALTIME, &ts) != 0) {
		return false;
	}

	time_t local = ts.tv_sec + (time_t)device_ui_tz_offset_hours() * 3600;
	struct tm tm;

	gmtime_r(&local, &tm);
	return tm.tm_hour >= CONFIG_LLSS_OTA_WINDOW_START_HOUR &&
	       tm.tm_hour < CONFIG_LLSS_OTA_WINDOW_END_HOUR;
}

static void schedule_check(int64_t delay_ms)
{
	next_check_ms = k_uptime_get() + delay_ms;
}

static void abort_download(const char *why)
{
	LOG_WRN("OTA %s aborted: %s", offer.version, why);
	phase = OTA_IDLE;
	schedule_check(OTA_MS(CONFIG_LLSS_OTA_RETRY_S));
}

/* ------------------------------------------------------------------------ */
/* Init: revert detection                                                    */
/* ------------------------------------------------------------------------ */

void llss_ota_init(void)
{
	int rc = settings_load_subtree("ota");

	if (rc != 0) {
		LOG_ERR("settings_load_subtree(ota): %d", rc);
	}

	bool confirmed = boot_is_img_confirmed();

	LOG_INF("Firmware %s (%s)", APP_VERSION_STRING,
		confirmed ? "confirmed" : "TEST boot, not confirmed yet");

	if (pending_ver[0] == '\0') {
		return;
	}

	if (strcmp(pending_ver, APP_VERSION_STRING) == 0) {
		/* We are the update. Stay pending until confirmed: if we reset
		 * before that, MCUboot reverts and the old image sees the
		 * mismatch below. */
		LOG_INF("Booted into update %s; confirming after %d s + a check",
			pending_ver, CONFIG_LLSS_OTA_CONFIRM_DELAY_S);
		return;
	}

	/* A TEST boot of pending_ver was requested, but we are still (again)
	 * the old image: MCUboot rolled it back, or never swapped it in. */
	LOG_WRN("Update %s did not stick — running %s (rolled back)",
		pending_ver, APP_VERSION_STRING);
	set_str(reverted_ver, sizeof(reverted_ver), pending_ver);
	save_str("ota/reverted", reverted_ver);
	pending_ver[0] = '\0';
	save_str("ota/pending", pending_ver);
}

/* ------------------------------------------------------------------------ */
/* Confirmation                                                              */
/* ------------------------------------------------------------------------ */

static void maybe_confirm(void)
{
	if (boot_is_img_confirmed()) {
		return;
	}
	if (!check_ok_since_boot ||
	    k_uptime_get() < OTA_MS(CONFIG_LLSS_OTA_CONFIRM_DELAY_S)) {
		return;
	}

	int rc = boot_write_img_confirmed();

	if (rc != 0) {
		LOG_ERR("boot_write_img_confirmed: %d", rc);
		return;
	}
	LOG_INF("Firmware %s confirmed", APP_VERSION_STRING);
	/* Check again right away: an offer refused while we were unconfirmed
	 * (rule 1) can now be taken instead of waiting a full interval. */
	next_check_ms = 0;
	if (pending_ver[0]) {
		pending_ver[0] = '\0';
		save_str("ota/pending", pending_ver);
	}
}

/* ------------------------------------------------------------------------ */
/* Check                                                                     */
/* ------------------------------------------------------------------------ */

static bool version_blocked(const char *ver)
{
	return strcmp(attempt_ver, ver) == 0 &&
	       attempt_count >= CONFIG_LLSS_OTA_MAX_ATTEMPTS;
}

static int do_check(const char *token, const char *device_id)
{
	struct llss_fw_offer o;
	int rc = llss_check_firmware(token, device_id, APP_VERSION_STRING,
				     reverted_ver, &o);

	if (rc == -EACCES) {
		return rc;
	}
	if (rc != 0) {
		LOG_WRN("Firmware check failed: %d", rc);
		schedule_check(OTA_MS(CONFIG_LLSS_OTA_RETRY_S));
		return 0;
	}

	schedule_check(OTA_MS(CONFIG_LLSS_OTA_CHECK_INTERVAL_S));
	check_ok_since_boot = true;

	if (reverted_ver[0]) {
		/* LLSS has it now and is the authority from here on. */
		LOG_INF("Reported rollback of %s to LLSS", reverted_ver);
		reverted_ver[0] = '\0';
		save_str("ota/reverted", reverted_ver);
	}

	if (!o.update) {
		return 0;
	}
	if (strcmp(o.version, APP_VERSION_STRING) == 0) {
		return 0; /* server bug guard: never "update" to ourselves */
	}
	if (!boot_is_img_confirmed()) {
		/* Rule 1: slot1 holds our way back. */
		LOG_INF("Update %s offered; waiting until %s is confirmed",
			o.version, APP_VERSION_STRING);
		return 0;
	}
	if (!llss_ota_power_ok()) {
		LOG_INF("Update %s offered; waiting for external power", o.version);
		schedule_check(OTA_MS(CONFIG_LLSS_OTA_RETRY_S));
		return 0;
	}
	if (version_blocked(o.version)) {
		if (!blocked_logged) {
			LOG_WRN("Update %s refused: %u test boots already failed",
				o.version, attempt_count);
			blocked_logged = true;
		}
		return 0;
	}

	rc = flash_img_init(&img_ctx);
	if (rc != 0) {
		LOG_ERR("flash_img_init: %d", rc);
		schedule_check(OTA_MS(CONFIG_LLSS_OTA_RETRY_S));
		return 0;
	}

	offer = o;
	dl_offset = 0;
	phase = OTA_DOWNLOADING;
	LOG_INF("Downloading firmware %s (%" PRIu32 " bytes) into slot1",
		offer.version, offer.size);
	ui_log_push("Baixando atualizacao...");
	return 0;
}

/* ------------------------------------------------------------------------ */
/* Download                                                                  */
/* ------------------------------------------------------------------------ */

static int finish_download(void)
{
	int rc = flash_img_buffered_write(&img_ctx, NULL, 0, true);

	if (rc != 0) {
		LOG_ERR("flash_img flush: %d", rc);
		abort_download("flush failed");
		return 0;
	}

	uint8_t sha[32];

	if (hex_to_bytes(offer.sha256, sha, sizeof(sha)) != 0) {
		abort_download("bad sha256 in offer");
		return 0;
	}

	const struct flash_img_check fic = { .match = sha, .clen = offer.size };

	rc = flash_img_check(&img_ctx, &fic, flash_img_get_upload_slot());
	if (rc != 0) {
		LOG_ERR("slot1 SHA-256 mismatch (%d)", rc);
		abort_download("image hash mismatch");
		return 0;
	}

	/* slot1 is NOT marked for a test boot yet: that happens right before
	 * the reboot (reboot_if_idle()). Marked now, any reboot before the
	 * window (power cut, crash, USB reflash) would install it at once,
	 * outside the window and possibly on battery. Unmarked, such a reboot
	 * boots the old image and the next check downloads again. */
	LOG_INF("Firmware %s verified; installs %02d:00-%02d:00 on external "
		"power after %d s without button presses",
		offer.version, CONFIG_LLSS_OTA_WINDOW_START_HOUR,
		CONFIG_LLSS_OTA_WINDOW_END_HOUR,
		CONFIG_LLSS_OTA_IDLE_BEFORE_REBOOT_S);
	phase = OTA_REBOOT_PENDING;
	return 0;
}

static int download_step(const char *token, const char *device_id)
{
	int64_t deadline = k_uptime_get() + CONFIG_LLSS_OTA_STEP_BUDGET_MS;

	while (dl_offset < offer.size && k_uptime_get() < deadline) {
		uint32_t want = MIN((uint32_t)CONFIG_LLSS_OTA_CHUNK_SIZE,
				    offer.size - dl_offset);
		size_t got = 0;
		int rc = llss_fetch_firmware_chunk(token, device_id,
						   offer.version, dl_offset,
						   want, chunk_buf,
						   sizeof(chunk_buf), &got);

		if (rc == -EACCES) {
			return rc;
		}
		if (rc == 404 || rc == 416) {
			abort_download("release withdrawn on the server");
			return 0;
		}
		if (rc != 0) {
			/* Network trouble: keep the offset, resume next time. */
			LOG_WRN("OTA chunk @%" PRIu32 ": %d (will resume)",
				dl_offset, rc);
			return 0;
		}

		rc = flash_img_buffered_write(&img_ctx, chunk_buf, got, false);
		if (rc != 0) {
			LOG_ERR("flash_img write @%" PRIu32 ": %d", dl_offset, rc);
			abort_download("flash write failed");
			return 0;
		}
		dl_offset += (uint32_t)got;
	}

	if (dl_offset < offer.size) {
		LOG_INF("OTA %s: %" PRIu32 "/%" PRIu32 " bytes", offer.version,
			dl_offset, offer.size);
		return 0;
	}

	return finish_download();
}

/* ------------------------------------------------------------------------ */
/* Reboot                                                                    */
/* ------------------------------------------------------------------------ */

static void reboot_if_idle(void)
{
	if (!in_update_window() || !llss_ota_power_ok()) {
		return;
	}
	if (k_uptime_get() - last_activity_ms <
	    OTA_MS(CONFIG_LLSS_OTA_IDLE_BEFORE_REBOOT_S)) {
		return;
	}

	/* Signature is MCUboot's job, at the swap: an image not signed with
	 * the product key is never booted. */
	int rc = boot_request_upgrade(BOOT_UPGRADE_TEST);

	if (rc != 0) {
		LOG_ERR("boot_request_upgrade: %d", rc);
		abort_download("could not mark slot1 for test");
		return;
	}

	if (strcmp(attempt_ver, offer.version) != 0) {
		set_str(attempt_ver, sizeof(attempt_ver), offer.version);
		attempt_count = 0;
		save_str("ota/att_ver", attempt_ver);
	}
	attempt_count++;
	(void)settings_save_one("ota/att_n", &attempt_count, sizeof(attempt_count));
	set_str(pending_ver, sizeof(pending_ver), offer.version);
	save_str("ota/pending", pending_ver);
	LOG_INF("Test boot %u/%d of %s requested", attempt_count,
		CONFIG_LLSS_OTA_MAX_ATTEMPTS, offer.version);

	char body[48];

	/* The message goes in the title: it is drawn in chicago_18, which has
	 * the accented glyphs ("não"). The body font (geneva_14) has none, so
	 * the body carries only ASCII. */
	snprintf(body, sizeof(body), "Firmware %s", offer.version);
	ui_server_status_show(ICON_SYNC,
			      "Atualizando dispositivo. Aguarde e não "
			      "desconecte do carregador...",
			      body);
	LOG_INF("Rebooting into firmware %s", offer.version);

	/* Let the panel finish drawing the notice: e-paper keeps it on screen
	 * through the swap, which shows nothing else. */
	k_msleep(4000);
	llss_session_close();
	sys_reboot(SYS_REBOOT_COLD);
}

/* ------------------------------------------------------------------------ */
/* Public                                                                    */
/* ------------------------------------------------------------------------ */

void llss_ota_note_user_activity(void)
{
	last_activity_ms = k_uptime_get();
}

int llss_ota_service(const char *access_token, const char *device_id)
{
	int rc = 0;

	switch (phase) {
	case OTA_IDLE:
		if (next_check_ms == 0 || k_uptime_get() >= next_check_ms) {
			rc = do_check(access_token, device_id);
		}
		break;
	case OTA_DOWNLOADING:
		rc = download_step(access_token, device_id);
		break;
	case OTA_REBOOT_PENDING:
		reboot_if_idle();
		break;
	}

	maybe_confirm();
	return rc;
}
