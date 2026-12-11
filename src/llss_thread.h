#ifndef LLSS_THREAD_H_
#define LLSS_THREAD_H_

#include "wifi_prov.h"

/**
 * @brief WiFi event callback — pass this directly to wifi_prov_init().
 *
 * Handles all WiFi state transitions: updates the UI, signals the LLSS
 * thread when the network comes up, and tears down the TLS session on
 * disconnect.
 */
void llss_on_wifi(enum wifi_prov_state state, const char *info);

/**
 * Fetch the server's current frame at the next poll even if its id is the
 * one the device knows (the screen behind the screensaver is empty after a
 * battery-cycle wake). Any thread.
 */
void llss_request_frame(void);

#endif /* LLSS_THREAD_H_ */
