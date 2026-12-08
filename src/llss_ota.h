/*
 * Firmware update over LLSS (OTA) — runs inside the LLSS thread.
 *
 * Flow: check -> download slot1 a slice at a time between polls -> verify
 * SHA-256 -> request a TEST boot -> reboot when the user is idle -> the new
 * image confirms itself once it has stayed up CONFIG_LLSS_OTA_CONFIRM_DELAY_S
 * and completed a firmware check with LLSS. A reset before that makes
 * MCUboot roll back; the old image then reports the revert to LLSS, which
 * stops offering that version to this device.
 *
 * All functions must be called from the LLSS thread (they share its HTTP
 * session and access token). Without CONFIG_LLSS_OTA (native_sim, non-MCUboot
 * builds) they compile to no-ops.
 */

#ifndef LLSS_OTA_H_
#define LLSS_OTA_H_

#include <stdbool.h>

#if defined(CONFIG_LLSS_OTA)

/** Load OTA state from settings and detect an MCUboot revert. Call once,
 *  after settings_subsys_init(). */
void llss_ota_init(void);

/**
 * Do whatever OTA work is due: a firmware check, a bounded slice of
 * download, confirming the running image, or the reboot into an update.
 * Call between polls, with the session open.
 *
 * @return -EACCES if the access token was refused (caller refreshes), else 0.
 */
int llss_ota_service(const char *access_token, const char *device_id);

/** A button was pressed: postpones the reboot into a downloaded update. */
void llss_ota_note_user_activity(void);

/**
 * Whether the device may start an update download or reboot into one.
 * The default (weak) definition returns true: no battery management yet, so
 * the board is assumed to be on external power. A power-management module
 * provides a real definition ("on external power, battery not low").
 */
bool llss_ota_power_ok(void);

#else

static inline void llss_ota_init(void) {}
static inline int llss_ota_service(const char *access_token,
				   const char *device_id)
{
	(void)access_token;
	(void)device_id;
	return 0;
}
static inline void llss_ota_note_user_activity(void) {}

#endif /* CONFIG_LLSS_OTA */

#endif /* LLSS_OTA_H_ */
