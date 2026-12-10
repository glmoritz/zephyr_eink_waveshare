#ifndef DEEP_SLEEP_H
#define DEEP_SLEEP_H

#include <stdint.h>

/* Deep sleep (docs/POWER.md phase 4). A wake is a reset. */

/* Disconnect WiFi, arm the timer wake and power off. Returns only on error. */
int deep_sleep_enter(uint32_t seconds);

#endif /* DEEP_SLEEP_H */
