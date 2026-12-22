#ifndef WIFI_PROV_H_
#define WIFI_PROV_H_

#include <stdbool.h>
#include <zephyr/kernel.h>

/**
 * WiFi provisioning states.
 *
 * Native_sim build: only IDLE → CONNECTING → CONNECTED are exercised.
 * AP_ACTIVE and DISCONNECTED exist for API parity with the ESP32 module.
 */
enum wifi_prov_state {
	WIFI_PROV_IDLE = 0,
	WIFI_PROV_CONNECTING,
	WIFI_PROV_CONNECTED,
	WIFI_PROV_DISCONNECTED,
	WIFI_PROV_AP_ACTIVE,
};

typedef void (*wifi_prov_cb_t)(enum wifi_prov_state state, const char *info);

/** Address of the device on its own setup AP (the captive portal). */
#define WIFI_PROV_AP_IP "192.168.4.1"

void wifi_prov_init(wifi_prov_cb_t cb);

/**
 * Start WiFi. With saved credentials: try the saved network; if that fails,
 * keep retrying in the background and open the setup AP only after
 * CONFIG_WIFI_PROV_AP_AFTER_S without a connection. Without saved
 * credentials: open the setup AP. Never blocks past the first attempt.
 */
void wifi_prov_start(void);

/**
 * Ask for the setup AP now (e.g. from a button). Non-blocking: the WiFi
 * supervisor thread switches the radio. Ignored if the AP is already up.
 */
void wifi_prov_start_ap(void);

/**
 * The app gets no service through the joined network (no internet, a login
 * page). Non-blocking: the supervisor tries the other saved networks in sight
 * and comes back to this one if none joins. Ignored with fewer than two saved
 * networks, while not connected, or while the setup AP is up.
 */
void wifi_prov_network_unusable(void);

enum wifi_prov_state wifi_prov_get_state(void);
const char *wifi_prov_get_ip(void);
const char *wifi_prov_get_ssid(void);

/** SSID of the saved network joined last, tried first at boot ("" if none). */
const char *wifi_prov_get_saved_ssid(void);

/** Number of saved networks (up to CONFIG_WIFI_PROV_SAVED_NETWORKS). */
int wifi_prov_saved_count(void);

/** SSID of the device's own setup AP ("" until it has been opened). */
const char *wifi_prov_get_ap_ssid(void);

/**
 * True while the setup AP is up because the saved network could not be
 * reached (as opposed to first-time setup or a manual request).
 */
bool wifi_prov_ap_is_recovery(void);

/** Forget every saved network. */
void wifi_prov_clear_credentials(void);

#endif /* WIFI_PROV_H_ */
