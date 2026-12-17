/*
 * Battery cycle (docs/POWER.md, phase 4): on battery and idle, the device
 * shows what is new, then deep-sleeps until just before the next wall-clock
 * minute. On external power it never sleeps.
 *
 * Each wake is a boot. What it needs from the last one is in a
 * zephyr,retention area (cycle_retention): the newest frame id, the
 * screensaver's state and view, and whether this wake skips the network
 * (a clock-only wake: the saver redraws its clock with the radio off; the
 * network comes back every CONFIG_POWER_CYCLE_NET_EVERY wakes).
 */
#ifndef POWER_CYCLE_H_
#define POWER_CYCLE_H_

#include <stdbool.h>
#include <stdint.h>

#include "device_ui.h"
#include "power_monitor.h"

/* This boot is a battery-cycle timer wake with the last cycle's record. */
bool power_cycle_resumed(void);

/* This wake skips the network (WiFi is not started). */
bool power_cycle_clock_only(void);

/* The power monitor's state from before the sleep, and how long the sleep
 * was (ms); NULL when this boot isn't a battery-cycle wake. */
const struct power_keep *power_cycle_power_keep(uint32_t *slept_ms);

/* This wake ends a critical-battery sleep (also clock-only: radio off; the
 * "charge me" screen is still on the glass). */
bool power_cycle_critical_wake(void);

/* The newest frame id the last wake knew of ("" when none). */
const char *power_cycle_frame_id(void);

/* The screensaver's state from the last wake, and how long the device
 * slept (ms); NULL when this boot isn't a battery-cycle wake. */
const struct saver_resume *power_cycle_saver(uint32_t *slept_ms);

/* `power stay on` is set: the battery cycle neither sleeps nor skips the
 * network (critical battery still sleeps). Persists in settings. */
bool power_cycle_stay(void);
int power_cycle_stay_set(bool on);

/* The device should sleep now: battery, no button within the active window,
 * not critical, a clock, no `power stay on`. */
bool power_cycle_due(void);

/*
 * A network battery wake is ready for its first poll: the first call of the
 * boot records the wake-to-ready time (for the next wake's lead) and returns
 * how long to hold the poll, until CONFIG_POWER_CYCLE_POLL_DELAY_MS past the
 * minute this wake aimed at. 0 on any other call or boot.
 */
uint32_t power_cycle_poll_hold_ms(void);

/*
 * Poll again instead of sleeping: the last wake brought a new frame, this
 * one has not yet (`frame_id`, the newest known, is still the last wake's),
 * and CONFIG_POWER_CYCLE_FRAME_WAIT_MS after the first poll has not run out.
 */
bool power_cycle_frame_late(const char *frame_id);

/*
 * Battery critical, no USB: once the panel is idle (the "charge me" screen
 * on the glass), deep sleep for CONFIG_POWER_CRITICAL_SLEEP_MIN; that wake
 * only reads the PMIC. Returns only if the sleep failed (negative errno).
 */
int power_cycle_sleep_critical(void);

/*
 * Wait (bounded) for the panel and the device UI to finish, keep what the
 * next wake needs (`frame_id`: the newest frame known), and deep sleep until
 * just before the next minute: CONFIG_POWER_CYCLE_WAKE_LEAD_MS for a
 * clock-only wake, the measured wake-to-ready time (plus margin) for a
 * network wake. Returns only if the sleep failed (negative errno).
 */
int power_cycle_sleep(const char *frame_id);

#endif /* POWER_CYCLE_H_ */
