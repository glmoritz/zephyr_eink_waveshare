#ifndef NTP_SYNC_H_
#define NTP_SYNC_H_

#include <stdbool.h>
#include <stdint.h>

/*
 * The NTP subsystem is a self-contained state-machine thread that owns
 * SYS_FLAG_TIME_VALID (see system_flags.h).  It auto-starts via
 * K_THREAD_DEFINE; consumers of the time wait on the flag.
 *
 * Battery cycle: every wake is a cold boot, and the PCF85063 only keeps
 * whole seconds. The time of the last good sync is kept in its own
 * retention area (ntp_retention); a network wake asks NTP only once that is
 * CONFIG_POWER_CYCLE_NTP_MAX_AGE_S old, and then doesn't sleep before the
 * sync (power_cycle.c, CONFIG_POWER_CYCLE_NTP_WAIT_MS at most).
 */

/* Unix seconds of the last good sync, this boot or a kept one; 0 = none. */
uint32_t ntp_sync_last_s(void);

/* The clock is due for a sync: never synced, or synced longer ago than
 * the battery cycle allows. */
bool ntp_sync_due(void);

#endif /* NTP_SYNC_H_ */
