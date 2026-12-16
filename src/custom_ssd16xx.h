#ifndef CUSTOM_SSD16XX_H
#define CUSTOM_SSD16XX_H

#include <zephyr/device.h>

/*
 * Color mode of the data currently in the framebuffer. Gray2 (2bpp) and
 * the fast 1bpp partial refresh are mutually exclusive on this panel, so the
 * mode selects which refresh waveform is valid. The app declares the mode of
 * the frame it just wrote; the driver picks the refresh accordingly.
 */
enum custom_ssd16xx_color_mode {
	CUSTOM_SSD16XX_MONO = 0, /* 1bpp, partial-refresh capable */
	CUSTOM_SSD16XX_GRAY2,    /* 2bpp 4-gray, full refresh only */
	/* Render-only overlay mode for the incremental-gray pass: L8 mid-tones
	 * become gray codes (light/dark), extremes become 00 (untouched). Does
	 * not disturb the prev-frame shadow — pair with refresh_gray(). */
	CUSTOM_SSD16XX_GRAY_MARK,
};

/* Deep sleep: suspend the panel with Zephyr device PM before the SoC powers
 * off (pm_device_action_run(dev, PM_DEVICE_ACTION_SUSPEND)). The controller
 * keeps its RAM (deep sleep mode 1), and the driver keeps its refresh state
 * in the node's `retention` area, so the next boot goes on with partials.
 *
 * True after such a wake while the glass still shows what it showed before
 * the suspend and nothing has been written since: the app can leave the
 * screen alone (no boot splash) and the first change is a partial. */
bool custom_ssd16xx_glass_kept(const struct device *dev);

/* The image on the glass, when the app knows it (after a wake the MCU copy
 * is gone): the app renders that image again (display write()s, no refresh)
 * and calls this. The plane just written becomes the "previous" frame, which
 * the next partial writes to the controller's RED RAM instead of trusting
 * what the RAM kept. Mono only (-EBUSY in gray). Call under the lock that
 * serialises refreshes. */
int custom_ssd16xx_adopt_glass(const struct device *dev);

/* True when the last completed mono refresh put exactly img on the glass,
 * except the top-left block of skip_rows rows by skip_cols bytes (8 pixels
 * each): a region the device draws over the image, such as the system zone. */
bool custom_ssd16xx_glass_is(const struct device *dev, const uint8_t *img, size_t len,
			     uint16_t skip_rows, uint16_t skip_cols);

/* Full GC refresh (~2s). Renders both mono and 2-gray content correctly and
 * resets the panel's internal "previous frame" to the current framebuffer.
 */
int custom_ssd16xx_refresh_full(const struct device *dev);

/* Fast-full refresh: factory OTP waveform from a hotter temperature bank
 * (0x1A=CONFIG_LLSS_EPD_FAST_FULL_TEMP + 0x22=0xD7). Fully driven and
 * ghost-clearing like a full, somewhat quicker; for user-visible content
 * changes (move confirmed, view toggle) where a GC full feels too slow.
 */
int custom_ssd16xx_refresh_fast(const struct device *dev);

/*
 * Fast 1bpp partial refresh (~600ms). Falls back to a full refresh when:
 *   - color mode is not MONO (gray cannot partial),
 *   - no valid previous frame exists yet (first frame after boot/mode change),
 *   - the periodic full-refresh interval has been reached (ghosting floor).
 */
int custom_ssd16xx_refresh_partial(const struct device *dev);

/*
 * Retention-grade partial (~0.9s): drives only changed pixels, but to full
 * bistable saturation (short opposite kick + 20-frame set), so the image
 * survives power-off — unlike the fast partial's shallow OTP DU drive.
 * Unchanged pixels are untouched: no full-screen flash, changed-area flicker
 * only. For updates that precede deep sleep (e.g. the sleeping clock).
 * Same preconditions/fallbacks and ghost-floor accounting as refresh_partial.
 */
int custom_ssd16xx_refresh_partial_deep(const struct device *dev);

/*
 * Incremental grayscale pass over an already-displayed BW page (mode-2
 * custom LUT). The framebuffer must hold 2bpp codes (see GRAY_MARK): 00/11
 * untouched, 01 -> light gray, 10 -> dark gray (both driven from white, so
 * the BW baseline must have rendered those pixels white — threshold 64).
 *
 * enhance (revert=false): requires a valid prev shadow (the BW baseline);
 * marks the panel as gray-enhanced. While enhanced, a partial self-promotes
 * to full and a full clears the state (its waveform is blind to history).
 *
 * revert=true: drives coded pixels back to white and RESTORES the planes
 * from the prev shadow, leaving planes == glass == baseline, partial-ready.
 * No-op when not enhanced.
 */
int custom_ssd16xx_refresh_gray(const struct device *dev, bool revert);

/* Mono write() threshold (default 128). The incremental-gray flow renders
 * its BW baseline with 64 so every mid-tone pixel starts white. */
int custom_ssd16xx_set_mono_threshold(const struct device *dev, uint8_t thr);


/* Default automatic full-refresh floor: number of consecutive partials after
 * which custom_ssd16xx_refresh_partial() forces a full refresh to clear
 * accumulated ghosting.
 */
#define CUSTOM_SSD16XX_DEFAULT_FULL_REFRESH_INTERVAL 20U

/*
 * Override the automatic full-refresh floor at runtime.
 *
 * `interval` == 0 DISABLES the auto-floor entirely: partial refreshes never
 * self-promote to full, leaving the application in complete control of when
 * fulls happen (via custom_ssd16xx_refresh_full() / UI_CTX_SWITCH). Used by
 * the screensaver, which schedules its own flashes (e.g. on the wall-clock
 * half-hour) and must not be interrupted by the floor. Any non-zero value sets
 * a new floor; CUSTOM_SSD16XX_DEFAULT_FULL_REFRESH_INTERVAL restores the
 * default. The change takes effect on the next refresh.
 */
int custom_ssd16xx_set_full_refresh_interval(const struct device *dev,
					     uint32_t interval);

/* Declare the color mode of the framebuffer. A change forces the next refresh
 * to be full (panel waveform state must be reset across a mode transition).
 */
int custom_ssd16xx_set_color_mode(const struct device *dev,
				  enum custom_ssd16xx_color_mode mode);

/*
 * Enable/disable ordered (Bayer 4x4) dithering in write().
 *
 * In MONO mode (the partial-capable default), dithering quantises arbitrary
 * grays DOWN to 1bpp black/white: the apparent shade comes from the dot
 * pattern, not a gray waveform, so dithered content stays partial-refresh
 * capable.
 *
 * OFF (default): hard threshold.  Correct for content already dithered to
 * pure B/W by the server (its 0/255 must be preserved, not re-dithered).
 *
 * ON: device-local UI screens, which use arbitrary grays (anti-aliased fonts,
 * gray fills) and want believable shades instead of hard banding.
 *
 * (In GRAY2 mode this flag instead dithers across the 4 gray levels; GRAY2 is
 * full-refresh only.)
 */
int custom_ssd16xx_set_dither(const struct device *dev, bool enable);

#ifdef CONFIG_LLSS_EPD_FAST_DRIVE
/*
 * Fast drive: per-pixel pulse engine (port of kuslota/inkboy, after
 * zephray/paperboy). A changed pixel gets a budget of short one-frame scans
 * toward its new color instead of one long canned waveform, so it is visibly
 * moving after the first scan (~one frame) and saturates over the rest.
 * Pixels that change again mid-budget just restart. Analog rails stay up
 * between scans unless keep_power is off.
 */
struct custom_ssd16xx_fast_cfg {
	uint8_t black_pulses; /* scans for pixels changing to black, 1..15 */
	uint8_t white_pulses; /* scans for pixels changing to white, 1..15 */
	uint8_t frames;       /* drive frames per scan (LUT TP A), 1..15 */
	uint8_t fr;           /* LUT frame-rate nibble, 0..15 (0x2 = GC rate) */
	bool vss_frame;       /* append one VSS frame to every scan */
	bool hold_ending;     /* one all-HOLD scan after the last drive */
	bool red_skip;        /* send only RED rows whose content changes (relies
				 * on RED RAM persisting across mode-2 scans,
				 * i.e. ping-pong off — session entry sets it) */
	bool keep_power;      /* leave the rails up when idle (else 0x03) */
	uint8_t sync_scans;   /* scans refresh_partial() runs before returning;
			       * the caller steps the rest (0 = whole budget) */
};

struct custom_ssd16xx_fast_stats {
	uint32_t scans;       /* activations, HOLD ending included */
	uint32_t first_us;    /* submit start -> first scan done (BUSY low) */
	uint32_t total_us;    /* submit start -> last scan done */
	uint32_t plan_us;     /* framebuffer diff + budget assignment */
	uint32_t sync_us;     /* session entry: 0x21/border/LUT (0 when warm) */
	uint32_t power_us;    /* analog power-up activation (0 when warm) */
	uint32_t calc_us;     /* sum: RED mask build + budget decrement */
	uint32_t spi_us;      /* sum: windowed RAM writes */
	uint32_t wave_us;     /* sum: activation -> BUSY low */
	uint32_t wave_max_us;
	uint32_t rows;        /* RAM rows written, both planes */
	uint32_t busy_miss;   /* scans whose BUSY never rose */
	uint16_t y0, y1;      /* framebuffer rows the submit changed */
};

/* Fallbacks like refresh_partial (non-MONO, no baseline, gray on glass ->
 * full); otherwise submit + scan until every budget is spent. */
int custom_ssd16xx_refresh_fast_drive(const struct device *dev);

/* Split form for callers that want to return between scans: submit plans
 * the framebuffer (new targets restart their budgets, in-flight pixels keep
 * going); each step runs one scan and returns 1 while work remains, 0 when
 * idle, <0 on error. */
int custom_ssd16xx_fast_submit(const struct device *dev);
int custom_ssd16xx_fast_step(const struct device *dev);
bool custom_ssd16xx_fast_pending(const struct device *dev);

/* Finish any owed HOLD scan, then drop the analog rails (0x22=0x03). */
int custom_ssd16xx_fast_power_off(const struct device *dev);

/* Route custom_ssd16xx_refresh_partial() through the engine (off at boot):
 * submit, run cfg.sync_scans scans, return. While custom_ssd16xx_fast_pending(), the
 * owner of the panel must keep calling custom_ssd16xx_fast_step(). */
int custom_ssd16xx_fast_enable(const struct device *dev, bool enable);
bool custom_ssd16xx_fast_enabled(const struct device *dev);

/* A config change takes effect at the next scan (LUT reload + RAM resync). */
int custom_ssd16xx_fast_set_cfg(const struct device *dev,
				const struct custom_ssd16xx_fast_cfg *cfg);
void custom_ssd16xx_fast_get_cfg(const struct device *dev,
				 struct custom_ssd16xx_fast_cfg *cfg);

/* Stats of the current (or last) submit. */
void custom_ssd16xx_fast_get_stats(const struct device *dev,
				   struct custom_ssd16xx_fast_stats *st);

/* Timing probe: one scan over the controller RAM as it stands (all HOLD
 * when the engine is idle — nothing moves), returns BUSY time in us. */
int custom_ssd16xx_fast_test_scan(const struct device *dev, uint32_t *wave_us);
#endif /* CONFIG_LLSS_EPD_FAST_DRIVE */

#ifdef CONFIG_LLSS_EPD_TEST_SHELL
/*
 * Waveform test harness (shell `epd` commands). Serialize with the display
 * pipeline: callers must hold lvgl_mutex (see display_thread.h).
 */

enum custom_ssd16xx_test_pattern {
	CUSTOM_SSD16XX_PAT_WHITE = 0,
	CUSTOM_SSD16XX_PAT_BLACK,
	CUSTOM_SSD16XX_PAT_CHECKER,  /* 64x64 px squares */
	CUSTOM_SSD16XX_PAT_DIGITS,   /* 4 big solid blocks (screensaver-stain scenario) */
	CUSTOM_SSD16XX_PAT_GRADIENT, /* 4 vertical bands at 2bpp levels 0..3 */
	CUSTOM_SSD16XX_PAT_DITHER1,  /* 1px checkerboard: worst-case drive load */
	CUSTOM_SSD16XX_PAT_DITHER2,  /* 2px checkerboard: server-dither-like load */
	CUSTOM_SSD16XX_PAT_HLINES,   /* 1px black rows every 8: fine VERTICAL detail */
	CUSTOM_SSD16XX_PAT_VLINES,   /* 1px black cols every 8: fine HORIZONTAL detail */
};

/* Which controller RAM planes custom_ssd16xx_test_sequence() rewrites before
 * triggering the update. NONE replays against whatever the controller holds.
 */
enum custom_ssd16xx_test_ram {
	CUSTOM_SSD16XX_RAM_BOTH = 0, /* BW=bw_plane, RED=red_plane (our full path) */
	CUSTOM_SSD16XX_RAM_BW,       /* BW only (vendor EPD_3IN97_Display path) */
	CUSTOM_SSD16XX_RAM_NONE,
};

struct custom_ssd16xx_status {
	uint32_t partial_count;
	uint32_t full_refresh_interval;
	bool prev_valid;
	uint8_t color_mode;
	uint32_t last_refresh_ms;
	uint8_t last_seq; /* last 0x22 value driven */
};

/* Fill the framebuffer planes with a test pattern (does not touch the panel;
 * follow with refresh_full/refresh_partial/test_sequence). */
int custom_ssd16xx_test_fill(const struct device *dev,
			     enum custom_ssd16xx_test_pattern pattern);

/*
 * Raw update-sequence experiment: optionally rewrite RAM planes, optionally
 * write the temperature register (0x1A, -1 skips) and border waveform (0x3C,
 * -1 skips), then run 0x22=<seq> + master activation and busy-wait. Marks the
 * frame synced so the normal pipeline stays consistent afterwards.
 */
int custom_ssd16xx_test_sequence(const struct device *dev, uint8_t seq,
				 int16_t border, int16_t temp,
				 enum custom_ssd16xx_test_ram ram);

int custom_ssd16xx_get_status(const struct device *dev,
			      struct custom_ssd16xx_status *status);

struct custom_ssd16xx_plane_cmp {
	uint32_t diff_bytes;   /* bytes where BW and RED planes differ */
	uint32_t first_diff;   /* offset of first differing byte (or UINT32_MAX) */
	uint32_t bw_ink_pct;   /* % of black pixels in the BW plane */
	uint32_t red_ink_pct;  /* % of black pixels in the RED plane */
	uint32_t prev_diff_bytes; /* bytes where BW differs from prev (shadow) */
};

/* Diff the framebuffer planes against each other and the prev shadow —
 * diagnoses "full mangled / partial fine" (a full displays RED, a partial
 * ignores it: divergence means someone wrote one plane and not the other). */
int custom_ssd16xx_test_compare(const struct device *dev,
				struct custom_ssd16xx_plane_cmp *out);

/* Raw register write (`epd reg`): send an arbitrary command + data bytes.
 * For experiments only — e.g. 0x21 (Display Update Control 1) RED-bypass. */
int custom_ssd16xx_test_reg(const struct device *dev, uint8_t cmd,
			    const uint8_t *data, size_t len);

/* Snapshot the BW plane into a spare buffer / restore it into both planes.
 * Lets a captured real-world frame be replayed through arbitrary sequences
 * after synthetic patterns overwrote the framebuffer. */
int custom_ssd16xx_test_snap(const struct device *dev);
int custom_ssd16xx_test_restore(const struct device *dev);

/* Copy one row (100 bytes) of the BW plane into out. */
int custom_ssd16xx_test_row(const struct device *dev, uint16_t row,
			    uint8_t out[100]);

/* Paint a rectangle into both planes: level 0 = black, 3 = white, any
 * other value inverts it (a press-feedback stand-in). Clipped to the panel. */
int custom_ssd16xx_test_box(const struct device *dev, uint16_t x, uint16_t y,
			    uint16_t w, uint16_t h, uint8_t level);

#if CONFIG_LLSS_DISPLAY_USE_CUSTOM_FULL_LUT
/* Live tuning of the full-refresh waveform (`epd gc`, WAVEFORMS.md §7).
 * Frame counts per phase; the RAM LUT is rebuilt and used by the next full.
 * Not persisted: a reboot restores the defaults. */
struct custom_ssd16xx_gc_cfg {
	uint8_t flash;  /* frames per inversion-flash phase (default 8) */
	uint8_t cycles; /* flash cycles, each W,B,W,B (default 2) */
	uint8_t kick;   /* opposite kick before the set (default 0) */
	uint8_t set;    /* target set frames (default 20) */
	uint8_t settle; /* VSS settle frames (default 2) */
	uint8_t fr;     /* frame-rate nibble (default 2) */
	uint8_t tail;   /* reverse pulse after the set (default 0) */
	uint8_t seq;    /* 0x22 sequence of the full (default 0xCF; 0xCC
			 * leaves the analog rails on afterwards) */
};

int custom_ssd16xx_test_gc_set(const struct device *dev,
			       const struct custom_ssd16xx_gc_cfg *cfg);
void custom_ssd16xx_test_gc_get(const struct device *dev,
				struct custom_ssd16xx_gc_cfg *cfg);
#endif
#endif /* CONFIG_LLSS_EPD_TEST_SHELL */

#endif /* CUSTOM_SSD16XX_H */
