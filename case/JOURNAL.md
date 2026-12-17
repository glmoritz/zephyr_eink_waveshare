# Case build log

What we built, what went wrong, and what fixed it. Start with **Status**; the
log below it is newest first. How to print: [PRINTING.md](PRINTING.md).

To add an entry: date, what happened, cause (say so if it is only suspected),
fix, commit. Then update Status.

## Status (2026-12-15)

| Item | State |
|---|---|
| Printer | Clog cleared, 20 mm test cube perfect |
| Shell | Printed before the clog |
| Support, back lid, top switch bar | **Next:** plate `rest-elegoo-plaplus`, 1h40m, 39 g |
| Key plates | PLA+ set on the same plate, for fit only. Final set in PETG: plate `keyplates-petg` |
| Wiring and assembly | Not started, see [the guide](assembly/ASSEMBLY.md) |
| Firmware key map | Done (2026-12-17), `boards/eink_llss_esp32_procpu.overlay` |

Firmware key map: MCP23017 INT on GPIO1; front keys on port A (GPA5..GPA0 for
keys 1-6, GPA6, GPA7), top keys on port B as wired (GPB7, GPB6, GPB5, GPB4,
GPB2, GPB1, GPB3 for btn10..btn16; GPB0 free). Keys are named by position on
every layer: `BTN_1..BTN_16`, no `ENTER/ESC/HL_*`.

## Decisions that still hold

- **Keys are flexure plates, not loose caps.** Printed springs and tight fits
  failed twice. No functional fit under 0.3 mm per side, one part locates each
  key, flexures lie flat in the print plane.
- **Flexing parts are PETG**, rigid parts are PLA. PLA+ key plates may crack.
- **All 15 keys go through the MCP23017**, powered from 3V3 (never 5V), with
  INT on GP1. Not GP0, which is the boot strap.
- **Generated parts are changed in `tools/keyplates.py` and `tools/wiring.py`**,
  never by hand in FreeCAD.
- **Front screw bosses:** the key plate frames clear the standoffs by as little
  as 0.25 mm. We chose to sand if it binds, not to cut more clearance.

## Log

### 2026-12-15: chessboard shell, designed and sliced

The shell as a chessboard folded over the case, tilted by a knight's move (README, "The
chessboard shell"). Same geometry, two colours. Checked in the G-code: one filament change
per layer, pinholes in the front's first layer 0.12 mm² at most (0.33 on the white shell).
Not printed yet.

The firmware's screensaver continues the board on the glass (`CONFIG_LLSS_SAVER_BOARD`,
README). Checked in the simulator and built for the board, not yet seen on the panel. To
check there: the squares line up with the plastic (`TRIM_PX`), and a full refresh keeps the
thinnest hatching lines, about 1.5 px.

### 2026-12-15: clogged hotend, cleared

- **Symptom:** no extrusion after the toolhead had been taken apart. The gear
  turned, the filament stood still and its end was chewed.
- **Fix:** pushed the filament by hand while extruding until it flowed again.
- **Check:** 20 mm cube with the Elegoo profile. One attempt was spaghetti, a
  later one was perfect.
- **Likely cause of the spaghetti:** a big plastic blob on the hotend during the
  first calibration, left from clearing the clog, which threw off the leveling.
- **Kept:** the cube is now `print/test/cube20_ElegooPLAplus_white.3mf`.

### 2026-12-14: first Elegoo PLA+ print bad, profile reworked

- **Symptom:** spaghetti, stringing, rough walls, missing corners.
- **Causes:** purge was dragged onto the bed. Also suspected: 0.4 mm retraction
  inherited from the Dynalabs preset, and possibly the clog found the next day.
- **Fix:** profile rebased on Bambu's Generic PLA (retraction 0.8 mm), 225 °C,
  230 °C first layer, outer walls 120 mm/s. Case split into a shell plate and a
  "rest" plate (56da5e1).
- **Also fixed:** re-slicing in the Bambu Studio GUI silently dropped the brim
  and the counterbore bridging (56da5e1). See PRINTING.md.

### 2026-12-13: wider lead slots

Soldered wire joints did not fit the switch lead slots. Front slots went from
1.5 to 2.1 mm, top slots from 1.75 to 2.3 mm (989f73a). Support and top switch
bar changed; older prints of those two are obsolete.

### 2026-12-12: wrong start G-code found

- **Symptom:** case plates kept warping and turning into spaghetti.
- **Cause:** the profiles built for the command line carried generic Marlin
  start code: no textured-plate Z offset, no purge or wipe, fixed 205 °C.
- **Fix:** Bambu's real X1C start code, bed 55 °C, 5 mm outer brim (bfb2b81).
- The MCP23017 pocket also got wider pin slots, because a soldered module is
  not flat on its back (87df1eb).

### 2026-12-11: key plates replace the caps

The spring caps were fragile, gave no force, and the top caps bound in their
slots. Replaced by PETG flexure plates, with a new switch bar, module pocket,
battery tray and wiring plan (2336a9c).

### 2026-12-09: reprint came loose

Shell and button bar warped: the automatic brim had made none. A 60 °C bed with
the fan off for 3 layers made it worse, probably heat creep with the door
closed. Both were reverted. The main cause was found on 12-12.

### 2026-12-07: print test 1 feedback

Front cap 2 caught on the joystick, the side screw seats were wrong for
round-head screws, the USB slot needed 13 × 7 mm, and the caps rattled. All
fixed (6be5b5e); the spring caps were dropped on 12-11.

### 2026-12-04: print test 1

ABS warped and came loose near the door, so we switched to PLA. The printed
model is tagged `case-print-1` (2c6d7dd).
