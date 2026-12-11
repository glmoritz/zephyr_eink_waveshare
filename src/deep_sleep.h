#ifndef DEEP_SLEEP_H
#define DEEP_SLEEP_H

#include <stdint.h>

/* Deep sleep (docs/POWER.md phase 4). A wake is a reset. */

#include <stdbool.h>

/* Disconnect WiFi, arm the timer wake and power off. Returns only on error. */
int deep_sleep_enter(uint32_t seconds);

/* The same, for a sleep given in ms. */
int deep_sleep_enter_ms(uint32_t ms);

/* Prepare as for a sleep (WiFi off, panel suspended), then `cut()` the
 * board's power (the PMIC). Should it stay on, deep sleep for `fallback_ms`
 * instead; if `cut()` refused with -EAGAIN, for 1 s. Returns only on
 * error. */
int deep_sleep_power_off(int (*cut)(void), uint32_t fallback_ms);

/* WiFi is not started on this boot (yet): the sleep skips the disconnect. */
void deep_sleep_radio_unused(bool unused);

/* This boot is a timer wake from deep sleep. */
bool deep_sleep_timer_wake(void);

#endif /* DEEP_SLEEP_H */
