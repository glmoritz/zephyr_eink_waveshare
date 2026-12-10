# Deep-sleep cycle on the bench, 2026-12-10

Kit2 (`dev_b3fa62b2e213`), firmware 0.3.2 (Debug + `debug.conf`), built on
Zephyr 4.6.0-dev `41dcb539e` (image `glmoritz/zephyr-dev:4.6.0-dev-41dcb539-r2`).
Powered at the battery connector by the R&S **NGM201** in plain
constant-voltage mode at 4.07 V, current limit 1 A, with **USB unplugged**.

## Summary

| | |
|---|---|
| **Deep-sleep current** | **2.40 mA** (FastLog, 1 A range) / **2.43 mA** (10 mA range, ±15 µA spec, σ 11 µA) |
| Shape of the sleep current | pulses at **7.25 kHz**, 0.6 → 8.3 mA (fig. 1B), most likely a DC-DC converter in burst mode |
| **Charge per wake, timer wake to the frame on the glass** | **0.212 mAh** (5 wakes: 0.207–0.223; 7 wakes over two captures: up to 0.249) |
| Wake to frame | 8–9 s; server reached 3.6–4.8 s after the wake |
| Peak current | 643 mA (WiFi TX), so the 1 A range covers the whole cycle |
| **Battery life, 800 mAh** | wake every 5 min: **6.7 days**; 15 min: 10.3 d; 30 min: 11.8 d; sleep alone 13.9 d |

On 2026-12-09 the awake design measured 44 mA, about 18 h on 800 mAh. A wake
then took 31.9 s and an estimated 0.5–0.9 mAh. The deep-sleep cycle meets the
3-day target at any wake interval of 2 min or more (fig. 2).

**The ESP32 is not what costs the most in sleep.** A deep-sleeping ESP32-S3
draws microamps. The 2.4 mA floor is the rest of the board (DC-DC converter,
AXP2101, the panel's supply, MCP23017, LEDs). Beyond about 15 min between
wakes, the sleep current costs more than the wakes. The next saving is on the
board side, not in firmware.

## Figures

- `fig1_cycles.png`: five cycles of 60 s sleep, FastLog 50 kS/s on the 1 A
  range, 24.7 M samples.
  - A: the whole capture on a log scale.
  - B: 2 ms of sleep, one dot per sample.
  - C: the five wakes on top of each other.
  - D: cumulative charge per wake above the sleep level.
- `fig2_battery_life.png`: battery life against wake interval, from the
  sleep current and the charge per wake. The band is 90–100 % of the
  capacity being usable.
- `fig3_one_cycle_10A.png`: an earlier single cycle on the 10 A range, at
  three zoom levels. The FastLog offset on that range is ±2.5 mA (data
  sheet), so it cannot resolve the sleep current. Use 1 A.

## Method

- **Wake charge:** `scripts/power/cycles.py cyc1a 5 60`.
  - FastLog runs in a thread.
  - A telnet client stands in for the firmware step that is still missing:
    after each wake, it sends `power sleep` as soon as the frame is shown.
  - `plot_cycles.py` finds the sleep and wake edges on 10 ms means, takes
    the sleep level from the sleep segments, and integrates each wake above
    that level. The range offset cancels.
- **Sleep current on the 10 mA range:** `scripts/power/sleepcur.py 120`.
- The raw captures stay on pcut, in `~/ngm/` (`cyc1a`, `cyc1b`, `cyc60`,
  `wake1`).

## NGM201 notes (learned the hard way)

- **Battery simulation locks the measurement range.** With `BATT:SIM 1`,
  every `SENS:CURR:RANG` command is refused with -221 "Settings conflict",
  and the range stays at 10 A. Measure in plain CV mode.
- **Auto-ranging can switch the output off.** In CV mode,
  `SENS:CURR:RANG:AUTO 1` dropped to the 10 mA range while the kit drew
  44 mA. The output went off (`OUTP 0`, no protection flag set) and the kit
  lost power. The manual (v10, p. 55) recommends a manual range when the
  current changes often. The auto-range tuning (upshift approach and
  thresholds, smallest range) exists only on the front panel; the manual
  lists no SCPI command for it.
- **Range changes are not instant.** One takes effect about 0.2 s after the
  command. Wait for `SENS:CURR:RANG?` to confirm it.
- **Accuracy per range** (data sheet v04.00):

  | Range | `MEAS:CURR?` offset | FastLog offset | FastLog resolution |
  |---|---|---|---|
  | 10 A | ±250 µA | ±2.5 mA | 20 µA |
  | 1 A | ±1 mA | ±1 mA | 2 µA |
  | 100 mA | ±100 µA | | |
  | 10 mA | ±15 µA | | |

  The statistics (min/avg/max) run on every 2 µs sample, and energy
  (`MEAS:ENER?`) integrates every 64 ms, both in the instrument.

## Harness artifacts, not firmware bugs

- **OpenOCD attaching during a wake.** `Image in the primary slot is not
  valid` showed up in 3 of about 9 wakes, all in runs where OpenOCD attached
  (`-c init`) while MCUboot was still hashing slot 0. It never happened in
  20 wakes without it. Field builds will enable a watchdog, so a hung
  bootloader resets.
- **Breakpoints left behind by a killed session.** gdb or OpenOCD killed
  without `monitor rbp all` leaves the hardware breakpoints armed. The CPU
  later halts on them with nothing attached, which looks like a kit that
  hangs after a sleep. End every session with `monitor rbp all`,
  `monitor resume`, `detach`.

## Open

- **`power sleep` over telnet is sometimes lost.** About half the commands
  sent right after a frame never reach the shell:
  - the serial console shows nothing (no WiFi disconnect, no "Deep sleep
    for"), and the kit stays awake;
  - a later probe, `kernel uptime` three times, was answered 3 of 3.
  - Lost in the telnet shell backend's input path, between the socket and
    the shell. `deep_sleep_enter()` never started: it disconnects WiFi
    first, and no disconnect was logged.
  - It affects only the bench harness. The field firmware will call the
    sleep itself.

## Weekend run (started 2026-12-10)

**Run `wk1` was stopped after 18 cycles.** All 18 sleeps worked on the first
try, but the partial refreshes drew the changed digits wrong: sometimes
overlapped with the old digits, sometimes partly erased. A blank RAM can't
do that (all 0x00 only erases, all 0xFF only overlaps), so the controller's
RED RAM held a real image, older than the glass. The firmware now fetches
the frame on the glass again after a wake and writes RED itself (POWER.md,
"No flash on wake"). Run `wk2` restarted at 17:18 from 100 % with that
firmware; each wake now carries one more 48 KB fetch. Run `wk2` (38 cycles) gave
2.35 mA in the fully asleep 10 s windows and 16.9 mA on average; it was
stopped for the firmware that switches the unused rails off (sleep floor
2.40 → 1.43 mA on the 10 mA range, POWER.md). Run `wk3` started at 18:06
with it. The description below applies to all runs.

An 800 mAh battery-simulator discharge of the 1-minute cycle.
- **Setup:** `scripts/power/batsim_run.py wk2 50 2026-12-14T09:00` on
  labsc21 (`~/claude_pwr`), with the NGM201 at `BATT:SIM 1`,
  `CAP:LIM 0.8`, SoC 100 % and the Li-ion model (4.2 V full, 3.3 V empty,
  0.15 Ω).
- **Driver:** it starts when the kit reports `usb: no`. It sends the kit back
  to sleep after each frame and checks every sleep on the measured current.
- **Logs:** `batsim/wkN.csv` and `batsim/wkN.events`. The CSV has one row per
  10 s window with the NGM201's gapless statistics for that window
  (average, min and max current, average power), the running energy total,
  and the simulated SoC, Voc and capacity. The `.events` file has the
  driver's steps.
- **Estimate to check:**
  - 2.40 + 0.212 × 60 = 15.1 mA on average;
  - about 53 h to empty, so on Saturday evening;
  - plus the awake time the driver adds (telnet, at most 20 s per wake when
    the frame line is missed).
- **Gotcha:** turning the simulator on (`BATT:SIM 1`) switched the output off
  and reloaded the model's capacity and SoC. Set `CAP:LIM` and `SOC` after
  enabling it, then `OUTP 1`.
