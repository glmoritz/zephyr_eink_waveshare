/*
 * The system zone (sys_zone.h): battery over top slot 0, the device-menu
 * chevron over slot 1, framed like the HLSS top bars (a 2 px Mac box, no
 * shadow, rows 4..48, edges on the 8-cell grid the apps use: 6 px gaps,
 * cell 0 starts at x 6, cell 1 ends at x 198).
 */
#include "sys_zone.h"

#include <stdio.h>

#include <lvgl.h>

LV_FONT_DECLARE(geneva_14);

/* Box, on the apps' cell grid (eink_lichess_hlss _btn_cell, hass cell()). */
#define BOX_X   6
#define BOX_Y   4
#define BOX_W   (SYS_ZONE_W - 8)  /* to x 198 for the 200 px zone */
#define BOX_H   45                /* rows 4..48, as the apps' TOP_Y */
#define MID_Y   (BOX_Y + (BOX_H / 2))
#define SLOT_W  (SYS_ZONE_W / 2)  /* slot 0 battery, slot 1 chevron */

/* Battery glyph: a 24 x 16 body with a 2 px outline, a 3 x 8 nub, and a
 * fill 1 px inside the outline that grows with the charge. The USB / bolt
 * mark sits left of it (x 10..26); "100%" needs the 40 px of slot 0 after. */
#define MARK_X    10
#define MARK_W    17
#define BAT_X     28
#define BAT_W     24
#define BAT_H     16
#define BAT_Y     (MID_Y - (BAT_H / 2))
#define FILL_MAX  (BAT_W - 6)
#define FILL_H    (BAT_H - 6)

static lv_obj_t *zone;     /* the whole zone, opaque white */
static lv_obj_t *mark;     /* charging bolt / USB plug, left of the battery */
static lv_obj_t *fill;     /* battery fill */
static lv_obj_t *pct_lbl;  /* "87%" */
static lv_obj_t *chevron;  /* down: the app's top strip; up: the device menu's */
static bool chevron_up;

/* What is drawn; pct -2 = nothing yet, so the first set always draws. */
static struct sys_zone_state shown = { .pct = -2, .flags = 0U };

struct sys_zone_state sys_zone_state_of(const struct power_status *st)
{
	struct sys_zone_state z = { .pct = -1, .flags = 0U };

	if (!st->valid) {
		return z;
	}
	if (st->state.ext_power) {
		z.flags |= SYS_ZONE_EXT_POWER;
	}
	if (st->state.charging) {
		z.flags |= SYS_ZONE_CHARGING;
	}
	if (st->sample.read_ok && (st->sample.battery_pct >= 0)) {
		z.pct = (int8_t)MIN(st->sample.battery_pct, 100);
	}
	return z;
}

/* A plain rectangle: no theme style, not scrollable, not clickable. */
static lv_obj_t *rect(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h,
		      bool black)
{
	lv_obj_t *o = lv_obj_create(parent);

	lv_obj_remove_style_all(o);
	lv_obj_set_scrollable(o, false);
	lv_obj_set_clickable(o, false);
	lv_obj_set_pos(o, x, y);
	lv_obj_set_size(o, w, h);
	lv_obj_set_style_bg_color(o, black ? lv_color_black() : lv_color_white(), 0);
	lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
	return o;
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, int32_t x,
		       int32_t w, const char *text)
{
	lv_obj_t *l = lv_label_create(parent);

	lv_obj_set_style_text_font(l, font, 0);
	lv_obj_set_style_text_color(l, lv_color_black(), 0);
	lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_width(l, w);
	lv_obj_set_pos(l, x, MID_Y - (lv_font_get_line_height(font) / 2));
	lv_label_set_text(l, text);
	return l;
}

void sys_zone_init_locked(void)
{
	zone = rect(lv_layer_top(), 0, 0, SYS_ZONE_W, SYS_ZONE_H, false);

	lv_obj_t *box = rect(zone, BOX_X, BOX_Y, BOX_W, BOX_H, false);

	lv_obj_set_style_border_width(box, 2, 0);
	lv_obj_set_style_border_color(box, lv_color_black(), 0);
	lv_obj_set_style_border_opa(box, LV_OPA_COVER, 0);

	/* Separator on the gap between slot 0 and slot 1. */
	(void)rect(zone, SLOT_W + 2, BOX_Y + 6, 1, BOX_H - 12, true);

	lv_obj_t *bat = rect(zone, BAT_X, BAT_Y, BAT_W, BAT_H, false);

	lv_obj_set_style_border_width(bat, 2, 0);
	lv_obj_set_style_border_color(bat, lv_color_black(), 0);
	lv_obj_set_style_border_opa(bat, LV_OPA_COVER, 0);
	(void)rect(zone, BAT_X + BAT_W, MID_Y - 4, 3, 8, true);
	fill = rect(zone, BAT_X + 3, BAT_Y + 3, FILL_MAX, FILL_H, true);

	mark = label(zone, &lv_font_montserrat_14, MARK_X, MARK_W, "");
	pct_lbl = label(zone, &geneva_14, BAT_X + BAT_W + 5,
			SLOT_W - (BAT_X + BAT_W + 5), "");
	lv_label_set_long_mode(pct_lbl, LV_LABEL_LONG_MODE_CLIP);
	chevron = label(zone, &lv_font_montserrat_14, SLOT_W + 3, SLOT_W - 6,
			LV_SYMBOL_DOWN);

	struct sys_zone_state none = { .pct = -1, .flags = 0U };

	(void)sys_zone_set_locked(&none);
}

bool sys_zone_set_locked(const struct sys_zone_state *st)
{
	char text[8];
	int32_t w = 0;
	bool source_changed;

	if ((zone == NULL) ||
	    ((st->pct == shown.pct) && (st->flags == shown.flags))) {
		return false;
	}
	source_changed = (st->flags != shown.flags);
	shown = *st;

	if ((st->flags & SYS_ZONE_CHARGING) != 0U) {
		lv_label_set_text(mark, LV_SYMBOL_CHARGE);
	} else if ((st->flags & SYS_ZONE_EXT_POWER) != 0U) {
		lv_label_set_text(mark, LV_SYMBOL_USB);
	} else {
		lv_label_set_text(mark, "");
	}

	if (st->pct >= 0) {
		(void)snprintf(text, sizeof(text), "%d%%", (int)st->pct);
		w = ((FILL_MAX * (int32_t)st->pct) + 50) / 100;
	} else {
		(void)snprintf(text, sizeof(text), "--");
	}
	lv_label_set_text(pct_lbl, text);
	if (w > 0) {
		lv_obj_set_width(fill, w);
	}
	lv_obj_set_hidden(fill, w <= 0);
	return source_changed;
}

bool sys_zone_set_chevron_locked(bool up)
{
	if ((chevron == NULL) || (up == chevron_up)) {
		return false;
	}
	chevron_up = up;
	lv_label_set_text(chevron, up ? LV_SYMBOL_UP : LV_SYMBOL_DOWN);
	return true;
}

struct sys_zone_state sys_zone_shown_locked(void)
{
	return shown;
}
