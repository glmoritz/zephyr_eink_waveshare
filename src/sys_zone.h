/*
 * The system zone: the top-left block of the top strip that the device owns
 * on every screen (eink_lichess_hlss docs/INTERFACE_DESIGN.md, button
 * contract). Top slots 0 and 1 (btn9 has no key, btn10 opens the device
 * menu), CONFIG_LLSS_SYSTEM_ZONE_WIDTH x CONFIG_LLSS_TOP_STRIP_HEIGHT px. It
 * shows the battery (charge, on USB, charging) over slot 0 and the menu
 * chevron over slot 1. Applications must leave it free: the device draws it
 * over whatever the server frame has there.
 *
 * It lives on LVGL's top layer, so it is drawn over every screen. What it
 * shows is a function of struct sys_zone_state alone, so a wake can draw the
 * zone the glass shows again (the partial's previous image).
 */
#ifndef SYS_ZONE_H_
#define SYS_ZONE_H_

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/sys/util.h>

#include "power_monitor.h"

#define SYS_ZONE_W CONFIG_LLSS_SYSTEM_ZONE_WIDTH
#define SYS_ZONE_H CONFIG_LLSS_TOP_STRIP_HEIGHT

#define SYS_ZONE_EXT_POWER BIT(0) /* on USB */
#define SYS_ZONE_CHARGING  BIT(1) /* charging the cell */

struct sys_zone_state {
	int8_t pct;    /* charge 0..100, or -1 when unknown */
	uint8_t flags; /* SYS_ZONE_* */
};

/* What the zone shows for a power monitor status. Pure. */
struct sys_zone_state sys_zone_state_of(const struct power_status *st);

/* Build the zone on the top layer. Under lvgl_mutex. */
void sys_zone_init_locked(void);

/* Show `st`. True when the power source changed (USB in or out, charging
 * started or stopped): that is worth a refresh of its own. A new charge level
 * alone updates the widgets but returns false: it is drawn with the next
 * screen update. Under lvgl_mutex. */
bool sys_zone_set_locked(const struct sys_zone_state *st);

/* The state the zone draws now. Under lvgl_mutex. */
struct sys_zone_state sys_zone_shown_locked(void);

/* The device-menu chevron: down while the app owns the top strip, up while
 * the device menu does. Under lvgl_mutex. True if it changed. */
bool sys_zone_set_chevron_locked(bool up);

#endif /* SYS_ZONE_H_ */
