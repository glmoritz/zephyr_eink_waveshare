# Battery operation: design and plan

Status (2026-12-08): **phases 1–3 implemented and verified on the main
board** with faked battery readings: power monitor and flags, the warnings
and the "charge me" screen, and awake-on-battery modes. First goal: about
32 h on battery without deep sleep. Phases 4–5 are the plan, and phases 1–3
are built so phase 4 slots in (see "Modes" below).

**Measured 2026-12-09** (R&S NGM201, 500 kS/s): battery-idle 44.2 mA,
battery-active 53.6 mA. 91 % of idle is the SoC awake at 240 MHz between
events, so about 18 h on 800 mAh. Cold boot 46–58 s, 25 s of it a
wifi_prov wait after a rejected first association (fixed the same day:
25.6 s). Thresholds and charging verified. Details:
[power/2026-12-09-bench](power/2026-12-09-bench/README.md).
**Where the work stopped: see "Where we stopped (2026-12-11)" near the end.**

Battery: **1S Li-ion/LiPo, 800 mAh.** Target: **3 days** on battery
(a default, to be tuned once the board is measured).

The end state (phase 4): on battery and left alone, the device wakes every
N minutes, updates the screen, and goes back to deep sleep. A button press
wakes it and keeps it awake and interactive until it is idle again.

## Hardware (Waveshare ESP32-S3-ePaper-3.97)

| Part | What it gives us | Zephyr |
|---|---|---|
| AXP2101 PMIC @ I2C 0x34 | Li-ion charger; fuel gauge (voltage, state of charge, battery present); VBUS present | `charger_axp2101` (`CHARGER_PROP_ONLINE`, `_STATUS`), `fuel_gauge_axp2101` (`FUEL_GAUGE_VOLTAGE`, `_RELATIVE_STATE_OF_CHARGE`, `_PRESENT_STATE`). Already enabled in the board DT. |
| PCF85063 RTC + coin cell | Wall-clock time through deep sleep (crystal, unlike the ESP32's RC slow clock) | `ntp_sync.c` already restores time from it at boot and writes NTP time back |
| MCP23017 INT (all 15 keys since case-v2) | GPIO 1, an RTC GPIO | Can wake from deep sleep (ext1) |
| MCP23017 (8 BTN_*) | INT on GPIO 4, an RTC GPIO | Can wake from deep sleep if interrupt-on-change is armed before sleeping |
| PCF85063 INT1 | GPIO 45, **not** an RTC GPIO | Cannot wake from deep sleep. Not needed: the ESP32 timer handles timed wakes. |
| AXP2101 IRQ | Not in the board DT (wiring unknown) | Without it, plugging in the charger is noticed at the next timed wake |

The DT sets the charge current to **400 mA** (0.5C for the 800 mAh cell;
it was 200 mA) and the charge voltage to 4.2 V. A full charge takes about
2.5 h.

**Check on the first plug-in:** the Zephyr AXP2101 drivers don't configure
the TS (thermistor) pin. If the cell has no NTC and the PMIC's TS
measurement is on, the AXP2101 can refuse to charge. Read
`CHARGER_PROP_STATUS` (the `power` shell command) with the battery
connected and USB plugged in: it must say *charging*.

## Flags (system_flags.h)

The power monitor is the only producer. Every bit describes what is true
*now*. Consumers wait on the bits they need, exactly as with the WiFi and
time flags; nothing that exists changes.

| Bit | Name | True while |
|---|---|---|
| 5 | `SYS_FLAG_EXT_POWER` | External power (USB VBUS) is present. Also set when the PMIC can't be read: a board without a working gauge is assumed to be on USB. |
| 6 | `SYS_FLAG_BATTERY_LOW` | On battery and the charge is at or below the low threshold (with hysteresis) |
| 7 | `SYS_FLAG_BATTERY_CRITICAL` | On battery and at or below the critical threshold (charge or voltage). Implies LOW. |
| 8 | `SYS_FLAG_CHARGING` | The charger is charging the battery |

LOW and CRITICAL are never set on external power: plugging in clears the
warnings at once, even though the cell is still low. The snapshot
(`power_monitor_get()`) carries the numbers: percent, mV, battery present.

## Phases

### 1. Power monitor (done)

- `src/power_policy.c`: pure function, ztest suite in
  `tests/power_policy/` (11 cases, including a full discharge and a
  one-sample voltage sag). It takes a sample (VBUS, charging, battery
  present, mV, %) and the previous state, and returns the next state.
  LOW and CRITICAL need `CONFIG_POWER_CONFIRM_SAMPLES` (2) consecutive
  samples to rise and clear only above threshold + hysteresis.
- `src/power_monitor.c`: thread released by a `k_timer` every
  `CONFIG_POWER_MON_PERIOD_S` (30 s). It reads the AXP2101, runs the policy,
  and publishes flags (on change only) plus a snapshot
  (`power_monitor_get()`). It logs edges, and on battery one line per
  percent: a discharge curve in the log.
- `llss_ota_power_ok()` is real: an OTA download starts, and an install
  reboots, only with `SYS_FLAG_EXT_POWER`. A download already running when
  the cable is pulled continues.
- Thresholds in Kconfig (menu "Power (battery)"): LOW 20 % or 3550 mV,
  CRITICAL 5 % or 3400 mV, hysteresis 3 % / 50 mV.
- Shell:
  - `power`: source, USB, charging, battery %, mV, flags;
  - `power fake <usb 0|1> <pct> <mv>`: replace the PMIC reading, to drive
    the warnings without draining a cell (also works on native_sim);
  - `power fake off`.

Verified on the main board (USB, no battery):
- reads "AXP2101, usb: yes, battery absent", `EXT_POWER=1`, and OTA started
  its download on USB as before;
- `power fake` went through on battery → LOW (after 2 samples) → CRITICAL
  (LOW kept) → USB (both cleared at once, charging reported) → off;
- thread stack peak 688 B (stack 1280 B).

**To check with the real battery on the pcut kit:** `power` with USB
plugged must show `battery: present` and `charging: yes` (if not, see the
TS-pin note above). Unplugged: `usb: no`, a believable % and mV. Then leave
it on battery and read the discharge curve from the log.

### Modes (`src/power_plan.c`, pure, tested)

| Mode | When | Polls | WiFi power save | Phase 4 |
|---|---|---|---|---|
| mains | USB present | server cadence | ESP-IDF default (min modem) | unchanged |
| battery-active | a button in the last `CONFIG_POWER_ACTIVE_WINDOW_S` (2 min); boot counts | server cadence | default | unchanged |
| battery-idle | no button for 2 min | every `CONFIG_POWER_IDLE_POLL_S` (5 min) | max modem | **this wait becomes deep sleep** |
| battery-critical | CRITICAL flag | none | max modem | deep sleep with a long timer |

LLSS asks `power_poll_interval_ms()` right before each wait
(`idle_wait()` in `llss_thread.c`), so a press takes effect at once. Before
a stretched wait it closes the server session: the next poll reconnects
with TLS session resume instead of failing on a connection the server
dropped. That is also what a deep-sleep wake will do. The power monitor
thread does the rest (lock, notice, WiFi power save) after each sample.

### 2. Warnings and the charge-me screen (done)

- **Low**: a toast, "Bateria fraca (NN%). Conecte o carregador.", when LOW
  rises and every `CONFIG_POWER_LOW_NOTICE_REPEAT_MIN` (30) while low. The
  toast only shows on the main screen (not over the screensaver or menu).
  Phase 4: on every wake.
- **Critical**: `ui_power_lock()` in `display_thread.c`. A full-screen
  status, "Bateria esgotada" / "Conecte o carregador para continuar.",
  drawn with a full refresh. Nothing covers it: status requests and server
  frames land underneath (and come back on unlock), device screens and the
  screensaver give way, toasts and press feedback are suppressed, and
  buttons are swallowed before they reach the device menu or LLSS. LLSS
  stops polling (`critical_hold()`) and the device deep-sleeps, checking
  for USB every `CONFIG_POWER_CRITICAL_SLEEP_MIN` (2026-12-11); the e-paper
  keeps the message unpowered.
- Plugging in: CRITICAL clears, the lock is released (full refresh), LLSS
  resumes and the frame returns.
- Known gap: if CRITICAL rises during a 5-minute idle wait, LLSS notices
  when the wait ends. The screen and buttons are locked at once.
- To do: battery % and charge status on the device network screen.
- To do: an empty-battery icon. The 120 px status font
  (`material_design_120.c`) has only `ICON_BATTERY_3`, so the lock uses
  `ICON_WARNING`. Regenerating it needs `lv_font_conv` (node), which isn't
  installed. Add 57760 (`ICON_BATTERY_0`) to its `--range`.

### 3. Awake on battery: active vs. idle (done)

See "Modes" above. Notes:
- Zephyr's `NET_REQUEST_WIFI_PS` can't be used: "disabled" means
  `WIFI_PS_NONE`, worse than ESP-IDF's default (min modem, verified with
  `power` on the board). The monitor calls `esp_wifi_set_ps()` directly,
  only on battery, and restores the previous mode on USB or activity.
- The awake budget is probably dominated by the CPU idling at 240 MHz
  rather than by the radio. Measure it with the pcut kit's discharge log
  (one line per percent) before tuning anything else.

Verified on the main board (`power fake`, see phase 1): active → idle at
2 min (polls every 300 s, max modem) → a button → active (default power
save restored at once) → low toast → critical lock (full refresh), button
10 swallowed, LLSS paused → USB: unlock, LLSS resumes, frame back.

### 4. Deep-sleep cycle (the end state)

```
idle on battery ──> [deep sleep: N min timer | any button | (VBUS if IRQ wired)]
   wake = reboot (MCUboot → app)
   time from PCF85063 (TIME_VALID at once, no NTP unless last sync > 6 h)
   WiFi fast connect (stored BSSID + channel) → TLS session resume → stored token
   poll; fetch + draw the frame if it changed; redraw the clock / stale marker
   button wake → stay awake, interactive, until idle again
   otherwise → arm wake sources → deep sleep
```

**Step 0, done 2026-12-09:**
`src/deep_sleep.c` and `power sleep <s>`. It disconnects WiFi, arms the
timer wake, then `sys_poweroff()`. Only `CONFIG_POWEROFF`, no `CONFIG_PM`.
Verified on Kit2 (on USB):
- Deep sleep and timer wake work under MCUboot. The wake logs
  `Wake cause: timer`.
- **With the disconnect before sleep, the first association on wake
  succeeds.** The rejected first attempt on every cold boot (reason 202)
  was the AP holding the session of a station that reset without
  deauthenticating.
- Wake to first frame took 31.9 s:

  | Phase | Time |
  |---|---|
  | Reset to WiFi start | 4.0 s |
  | Association | 1.2 s |
  | DHCP (random 0–10 s initial delay) | 7.0 s |
  | First DNS query timing out | 5.0 s |
  | DNS retry, TLS, token refresh | 11.4 s |
  | Poll to frame on screen | 3.3 s |

  At about 0.5–0.9 mAh per wake, a wake every 5 min alone would use
  150–250 mAh/day, against a total budget of 265. Wake time is item 1
  together with the display.
- The boot does a full panel refresh at 3.9 s (the boot screen): every
  wake flashes the panel. Item 1 below.

Work items, roughly in risk order:

1. **Display across a reboot without a flash.** (Done 2026-12-10: panel suspend + retention, see "Where we stopped".) At boot the SSD1677 driver
   initialises the panel. A wake must not clear the screen, and a partial
   refresh needs the previous image in the controller's RAM. Either keep
   the controller in deep-sleep mode 1 (RAM retained) and skip the clear,
   or redraw from a stored copy. This is the biggest item.
2. **RTC-RAM resume state**: last frame id, strip ids, saver state,
   attempt counters. `llss_storage.c` already reserves a resume slot.
3. **Wake sources**:
   - ext1 on GPIO 1 (the MCP23017 INT: all keys, with the interrupt armed);
   - timer N min.
4. **Fast WiFi**: store BSSID and channel, skip the scan. The TLS session
   cache already survives deep sleep (TLS 1.2 tickets).
5. **Boot time**: check whether MCUboot re-validates the slot-0 signature
   on every boot. That would cost about 1 s per wake. Measured 2026-12-09
   (docs/power/2026-12-09-bench §4): the 25 s wait after a rejected first
   association is fixed, and the first frame now appears at 25.6 s. Still
   open on the wake path: the AP rejects the first authentication (reason
   202, +2 s), the DHCP start delay (0–10 s random), the first DNS query
   timing out (+5 s), and 4 s from reset until WiFi starts.
6. **Quiescent current**: measure the board in deep sleep (AXP2101 + LDOs +
   PSRAM + MCP23017 + sensors). It sets the battery life more than anything
   in firmware.
7. **Staleness on screen** (below).
8. **OTA**: on external power only, as now. A device that only ever runs on
   battery is never updated. Since 0.3.2, slot1 is marked for the test boot
   only at the install reboot (docs/OTA.md), so no other reboot, such as a
   deep-sleep wake, can start an install.

**Budget for 3 days on 800 mAh:** 800 / 72 h ≈ **11 mA average**, about
265 mAh/day. Rough costs (to be measured):

| Item | Assumed | mAh/day |
|---|---|---|
| Board in deep sleep | 0.5–2 mA (unknown) | 12–48 |
| Clock wakes (option D), 1/min, ~1 s at 40 mA | | ~15 |
| Network wakes, ~4 s at 100 mA ≈ 0.11 mAh each | every 5 min | ~32 |
| Active use, awake at ~80 mA | 30 min/day | ~40 |

So 3 days leaves room for a network wake every few minutes. Staying awake
instead (WiFi modem power save, ~25 mA) would last about 32 h: deep sleep
is needed, but N can be short.

**N adapts to the target.** The gauge gives the drain rate. Once an hour on
battery, project the remaining life from the last hours' drain. If it falls
short of `target − time already on battery`, lengthen N; if it is well
ahead, shorten it. Proposed limits: N between 2 and 30 min, starting at 5.
Heavy use then costs update frequency, not lifetime. Network wakes ride on
every k-th clock wake (N = k minutes).

### 5. Reporting

Send `battery_pct`, `battery_mv` and `ext_power` with each poll. LLSS
ignores unknown query parameters, so firmware can send them before the
server stores them. LLSS stores the last values on the device (admin view:
which units are dying) and passes them to HLSS, so the app can draw a
battery indicator in its own chrome. That is server/HLSS work, so it stays
on that side of the boundary.

## The stale clock (decided: D + A)

Between wakes the screen is frozen. The time itself stays correct (PCF85063).
What goes stale is the picture: the clock face, and any server frame
(opponent's move, sensor values).

Options for showing it (decision needed):

- **A.** A small stamp on every frame drawn in the sleep cycle:
  "Atualizado 14:32". The device draws it in a corner band, the way it
  draws press feedback. It's honest and works for any screen.
- **B.** The clock face shows the time it was drawn plus the next update:
  "14:30 · próxima 14:40".
- **C.** Quantise: in the sleep cycle the clock face shows only what is
  true for the whole period: "14:30–14:40", or the hour when N ≥ 60.

- **D.** Keep the clock live with radio-off wakes: wake every minute, read
  the PCF85063, partially refresh the digits, and sleep again, with no WiFi.
  Rough cost: about 1 s at ~40 mA per wake, ~15 mAh/day. The network wake
  stays at N min. The clock is then never stale; only server frames are.
  It depends on the same item as the rest of phase 4: drawing across a
  reboot without a flash.

**Decision: D + A.** The clock is kept live by radio-off wakes every
minute. Server frames shown during the sleep cycle carry an
"Atualizado HH:MM" stamp. The device draws both, because only the device
knows when it will next wake.

## Open decisions

Decided: battery 1S 800 mAh (charge current 400 mA); target 3 days;
stale clock D + A; thresholds as proposed (Kconfig defaults above).

Still open:
1. The active window after a button press. Proposed: 2 min.
2. N limits for the adaptive period. Proposed: 2–30 min, start at 5.
3. ~~On critical: deep sleep until USB appears, checked every 30 min?~~
   Done 2026-12-11.

## Where we stopped (2026-12-11): system zone and the battery cycle

Not committed yet. Built in `build-46`, tested on the pccasav4 kit only
(USB, with `power fake`); Kit2 is untouched (wk3 runs until 2026-12-14).

- **System zone, owned by the device, on every screen.** Top slots 0–1
  (x 0–199, `CONFIG_LLSS_SYSTEM_ZONE_WIDTH`, height
  `CONFIG_LLSS_TOP_STRIP_HEIGHT`): battery glyph and percent, a bolt while
  charging, a USB mark on external power that is not charging, and the menu
  chevron. It is an LVGL widget on `lv_layer_top()` (`src/sys_zone.c`), so
  it covers server frames, the device UI and the saver alike. **Only the
  power source redraws it by itself:** while awake the monitor checks USB
  and charging every second (`CONFIG_POWER_VBUS_POLL_MS`, two charger
  reads) and a change takes a full sample and refreshes the zone at once.
  The charge level comes with the full sample (`CONFIG_POWER_MON_PERIOD_S`,
  30 s) and is drawn with the next screen update. The PMIC's IRQ
  (`PWR_IRQ`, GPIO38 on the schematic) can't wake the chip from deep sleep
  (not an RTC GPIO) and the stock MFD driver only uses it for the power
  key, so it is not used; asleep, USB is seen at the next timed wake.
  Server frames must leave the zone blank: the HLSS apps now start their
  top bar at cell 2 (`SYSTEM_CELLS = 2`; INTERFACE_DESIGN.md "The system
  zone"). The glass check ignores the zone's rows and columns
  (`custom_ssd16xx_glass_is`), and the glass record keeps the zone state
  next to the frame id.
- **Baseline by redraw.** `ui_redraw_as_glass_locked()` renders the old
  screen through LVGL in mono without refreshing, then
  `custom_ssd16xx_adopt_glass()` makes it the partial's previous image. It
  replaces `custom_ssd16xx_set_baseline()`. Used for a server frame (old
  frame + old zone) and for the saver (old view, retained).
- **The firmware owns the battery cycle** (`CONFIG_POWER_CYCLE`,
  `src/power_cycle.c`). In battery-idle mode (battery, no key for 120 s,
  clock valid) it sleeps after the poll, once the display and the device UI
  are idle. **The wake is aligned to the minute** (`power_plan_cycle_sleep_ms`,
  ztest; at least `CONFIG_POWER_CYCLE_MIN_SLEEP_MS` away, 60 s while there
  is no clock):
  - each network wake measures its time to the first poll (WiFi, DHCP,
    TLS; 11–14 s on the pccasav4 kit) and keeps a running average in the
    cycle record (`power_plan_ready_avg`);
  - the next network wake starts that long plus
    `CONFIG_POWER_CYCLE_READY_MARGIN_MS` (0.5 s) before the minute
    (`power_plan_cycle_lead_ms`, at most `CONFIG_POWER_CYCLE_MAX_LEAD_MS`;
    a clock-only wake keeps `CONFIG_POWER_CYCLE_WAKE_LEAD_MS`, 1.5 s);
  - the first poll waits until `CONFIG_POWER_CYCLE_POLL_DELAY_MS` (1.5 s)
    past the minute: the HASS app renders its new minute at +0.2 s;
  - when the last wake brought a new frame (an app with a clock) and this
    poll did not, it polls again every `CONFIG_POWER_CYCLE_REPOLL_MS` for up
    to `CONFIG_POWER_CYCLE_FRAME_WAIT_MS` (4 s). Apps without a clock pay
    nothing.
  - measured on the pccasav4 kit (USB, `power fake 0 63 3850`, 8 wakes): a
    wake every minute at :48 s; ready 10.8–12.8 s after it; first poll at
    +0.5 to +1.5 s past the minute; **the new minute on the glass about 3 s
    after the minute** (14 s with a fixed 1.5 s lead);
  - **wifi_prov goes with the first address family that comes up** (it
    waited up to 5 s for the other one). The LLSS client skips a resolved
    address whose family has no usable source address yet
    (`net_if_ipv6/ipv4_select_src_addr`), so a tentative IPv6 address no
    longer costs a failed connect. Ready time on the pccasav4 kit: 4.8–7.8 s
    (was 10.8–12.8 s).
  A timer wake skips main's 1.5 s
  USB-JTAG wait and does not count as activity, so the device stays idle.
  `bench: power fake` persists across the sleep, so a USB kit can run it.
- **On USB the device never sleeps** and polls every 1 s
  (`CONFIG_POWER_MAINS_POLL_MS`), whatever period the server asks for.
- **Screensaver on battery:** a new frame id is announced on the saver
  (count of pending frames), not fetched. The saver draws in mono, so the
  next wake can redraw its view exactly as the baseline. A wake may be
  clock-only, radio off, every N−1 of N wakes
  (`CONFIG_POWER_CYCLE_NET_EVERY`; **N = 1 for now**: every wake uses the
  network). Leaving the saver with no frame behind it asks the server for
  one (`llss_request_frame()`).
- **USB plugged or unplugged during a sleep, frame unchanged:** the wake
  fetches the glass frame once as the baseline and shows it again, so only
  the zone changes (a partial, no flash). A new charge level alone waits
  for the next frame.
- **The power policy's state survives the sleep** (`struct power_keep` in
  the cycle record): with one sample per wake the LOW / CRITICAL votes
  would never add up, and the low notice would come back on every wake.
- **Critical battery powers the board off** (`power_cycle_sleep_critical()`,
  `CONFIG_POWER_CRITICAL_PMIC_OFF`): the "charge me" screen goes on the
  glass, then the AXP2101 is switched off (soft power off, register 0x10
  bit 0, as XPowersLib's `shutdown()`; no stock Zephyr driver has it).
  Plugging USB in powers it on at once (a cold boot); nothing drains the
  cell meanwhile. A deep sleep could only notice USB at a timed check: the
  PMIC's IRQ (GPIO38) can't wake the ESP32-S3. Seen on the pccasav4 kit:
  switched off **with USB already in, the PMIC stays off** (it starts on a
  VBUS *insert*), so the cut is refused while USB is in (checked again
  right before the I2C write) and the device reboots instead. A cell that
  recovers without USB stays off until USB or the power key.
  **To confirm on the bench:** that a USB insert starts it (bench:
  `power off now` on battery, then plug USB in).
  Fallback, also for `power fake` with USB really in: deep sleep for
  `CONFIG_POWER_CRITICAL_SLEEP_MIN` (30); each wake has the radio off,
  reads the PMIC and sleeps again unless USB is in or the cell recovered
  past the hysteresis; the glass is not touched. The LLSS thread checks for it while
  it waits for WiFi, so a wake that turns critical doesn't connect first.
  Bench (pccasav4 kit, 1-minute check build): CRITICAL on the first sample
  of the wake after the 3 % sample (1.7 s), the "charge me" screen and
  asleep at 6.1 s; each check wake asleep again 1.1 s after waking; with
  USB back the frame returns (a full refresh).
- **Full refresh: the panel's stock OTP waveform again** (0x22=0xF7,
  `CONFIG_LLSS_DISPLAY_USE_CUSTOM_FULL_LUT=n`); the custom one fades at
  summer temperatures (docs/epd/WAVEFORMS.md §7).
- **Retained RAM** is 512 B at 0x50001e00 (`rtc_slow_ram` shrinks to
  0x1e00): lease 0x40, epd 0x10, glass 0x50 ("FZ"), cycle 0x80 ("CY"),
  power fake 0x20 ("PF").
- **Bench:** `scripts/power/batsim_run.py TAG 0 END` only watches (the
  firmware sleeps itself); a non-zero SLEEP_S still sends `power sleep` and
  is for firmware built without the cycle.

Known gaps: on mains a saver with pending frames stays until a key; the protocol
registration does not tell the server the zone width (the apps hard-code
two cells).

## Where we stopped (2026-12-10)

**Done** (bench report: [power/2026-12-10-deep-sleep](power/2026-12-10-deep-sleep/README.md)):
- **Zephyr 4.6.0-dev `41dcb539e`** (image `4.6.0-dev-41dcb539-r2`). It
  carries the upstream ARP fix (baca7b1) behind the "first DNS query always
  times out" seen on 2026-12-09. Board port: `SOC_ESP32S3`, the GPIO46 reset
  pin as `gpio1` pin 14, the display API's `pixel_format_t`,
  `SPI_OP_MODE_CONTROLLER`, the new SPIRAM and mbedTLS symbols.
- **No flash on wake** (work item 1):
  - `deep_sleep_enter()` suspends the panel with device PM;
  - the SSD1677 driver keeps its refresh state in a `zephyr,retention`
    area;
  - the wake logs "EPD resumed: N partials since full, glass kept" and
    skips the boot splash, so the first frame is a partial;
  - **the partial gets its "previous" image from the server, not the
    controller RAM.** On the first battery run, partials that trusted the
    RAM after a wake drew the changed digits overlapped or partly erased.
    Now the frame id on the glass is kept in a `zephyr,retention` area, and
    only when the driver's copy equals the server bitmap byte for byte. The
    wake fetches that frame again and loads it with
    `custom_ssd16xx_set_baseline()`. Without one, the driver refreshes in
    full. Cost: one more 48 KB fetch, about 0.6–0.8 s per wake that changes
    the frame. Checked on the glass (3 wakes).
- **DHCP lease kept across deep sleep** (`modules/wifi_prov/lease_cache.c`,
  `lease_plan.c`, ztest `tests/lease_plan`):
  - the lease sits in a `zephyr,retention` area;
  - its bind time is stored as raw ESP RTC counter ticks, because the RC
    slow clock's calibration moves about 0.8 % per boot;
  - on wake, `net_dhcpv4_set_reboot_hint()` asks for the same address
    (INIT-REBOOT, no start delay);
  - IPv4 is up about 3.0 s after the wake.
- **wifi_prov waits for DAD.** CONNECTED is held while the only global IPv6
  address is still tentative. Before, the fast IPv4 made the client connect
  during DAD. Zephyr's TCP then took `::` as the source, answered every
  SYN-ACK with a RST and timed out after 10 s (4 of 5 wakes). Found with
  gdb. Backstop in the image:
  `zephyr-patches/zephyr_tcp_connect_no_src_addr.patch`.
- **Wake timeline now:**
  - server reached 3.6–4.8 s after the wake;
  - frame on the glass at 8–9 s;
  - **0.212 mAh per wake** (was 31.9 s and an estimated 0.5–0.9 mAh).
- **Sleep current: 2.40 mA**, set by the board, not the ESP32. On 800 mAh:
  - a wake every 5 min: **6.7 days**;
  - every 15 min: 10.3 days.
- **Sleep current 2.40 → 1.43 mA** (10 mA range, n = 180, sd 0.011 mA) by
  switching off what the board powers but we don't use. From the Waveshare
  ESP32-S3-ePaper-3.97 schematic:
  - every PMIC rail but DCDC1 (VCC3V3) is `regulator-boot-off`: ALDO1 and
    ALDO2 feed only audio (ES8311 AVDD, MEMS mic), the others nothing;
  - ALDO3 switches the panel supply (Q3/Q2; its base drive alone is about
    0.33 mA). The panel driver owns it as `vci-supply`: on before the panel
    init, off after the suspend. The panel RAM is lost then; the wake
    restores the previous frame from the server anyway. The reset pad is no
    longer held high in sleep (it would feed the unpowered panel);
  - the NS4150B amplifier's CTRL (GPIO39, R74 pull-up not fitted) is a
    `gpio-hog` driven low, held low through deep sleep (`deep_sleep.c`);
  - the PMIC inits at priority 82, before the display (85).
  Left: R24 10 kΩ pulls PWR_OUT up against T1, which conducts whenever the
  power key is not pressed (about 0.33 mA, hardware), the ES8311 digital
  supply, the AXP2101 itself and the ESP32-S3 module.

**Kit2 state:**
- **Location and firmware:** on labsc21, running this commit (Debug +
  `debug.conf`).
- **Power:** the NGM201 (103.0.2.7) in **CV mode at 4.07 V, 1 A range**.
  The battery simulator is off. It was simulating a 60 mAh cell at 86 %.
- **USB:** plugged in. With USB in, the kit charges into the NGM201 (about
  −290 mA), so current measurements need USB unplugged.
- **Flashing:** see the 2026-12-09 command below.

**Next, in this order:**
1. **The sleep decision in firmware** (battery-idle mode): after the frame,
   go back to sleep. Today the bench harness (`scripts/power/cycles.py`)
   sends `power sleep` over telnet instead.
2. **Retain more across sleep**, with `zephyr,retention` like the lease:
   - the TLS session and `llss_storage`'s server address cache (the wake
     still resolves DNS and runs a full TLS handshake);
   - the 30-minute floor for full refreshes.
3. **Wake sources:** ext1 on GPIO 1 (MCP23017 INT, all keys), with the interrupt armed.
   Kit2 has no button board yet: "mcp23017@20 device not ready" at every
   boot.
4. **The 2.4 mA sleep floor** (board): find which part draws it.
5. **A watchdog for MCUboot** in field builds.
6. **Delayed bench tests:** cutoff, ESR brownout, simulated discharge, real
   cell.

**Open:**
- The DAD hold has a hole: on 1 of 3 wakes the LLSS client got "WiFi
  connected" before the IPv6 address appeared (3.066 s vs 3.086 s),
  connected to the AAAA address and failed at once with `EADDRNOTAVAIL`
  (the TCP patch working); the retry back-off cost about 5 s.
- Why the SSD1677 RAM no longer matches the glass after a wake (the
  overlap-and-erase mix says it held a real but older image, not a blank).
  Moot for the firmware, which now rewrites it; it matters only if we want
  to drop the extra fetch.
- `power sleep` sent over telnet right after a frame is sometimes lost
  before it reaches the shell (bench report, "Open").
- From 2026-12-09:
  - the AP rejects the first authentication after a reset without a deauth;
  - the SNTP "Failed to create UDP socket 2" loop, seen once;
  - one frame fetch timed out (-116) once;
  - the gauge % uses the wrong capacity;
  - `charge-term-current-microamp` is not set in the DT.

### Where we stopped (2026-12-09), kept for the record

**Done and committed:**
- Phases 1–3 (monitor, warnings, awake modes), measured on the NGM201:
  [power/2026-12-09-bench](power/2026-12-09-bench/README.md). Bench
  tools: `scripts/power/` (`ngmcap.py` FastLog / sweep / battery-sim log,
  `reduce.py`, `bootlog.py`, `figs_b.py`).
- wifi_prov: no 25 s wait after a rejected association. First frame after
  a cold boot: 25.6 s, was 46–58 s.
- Phase 4 step 0: `src/deep_sleep.c`, `power sleep <s>` (see "Step 0"
  above).

**Kit2 state:** on USB at labsc21 (103.0.2.11, `ssh labsc21` from pcut),
running this commit (Debug + `debug.conf`), powered by the NGM201
(103.0.2.7) in battery-simulator mode at 4.0 V. Flash on labsc21 with
`docker run --rm --device /dev/ttyACM0 -v $HOME/claude_pwr:/w --entrypoint
esptool zephyr-moritz:4.5.0 --chip esp32s3 -p /dev/ttyACM0 -b 921600
--after no-reset write-flash 0x20000 /w/<image>.signed.bin`. Software
cannot cut VBUS on labsc21 (`usb1-port7/disable` drops only the data
link), so every current measurement still needs the USB unplugged or a
VBUS-cut cable.

**Next, in this order:**
1. **Wake time** (31.9 s now; see the table in "Step 0"):
   - `NET_DHCPV4_INITIAL_DELAY_MAX=2`, or reuse the lease across sleep;
   - keep the LLSS server address across sleep (RTC RAM) so the wake
     skips DNS, and separately find why the first DNS query after DHCP
     always times out (server 0 gets no answer in 5 s; ARP suspected);
   - find why every boot refreshes the token (11.4 s DNS retry + TLS +
     token);
   - the 4 s from reset to WiFi start (MCUboot signature check? PSRAM,
     display, settings).
2. **No flash on wake** (item 1 below): skip the boot screen's full
   refresh on a timer or button wake and keep the panel image.
3. Wake sources (ext1 on GPIO 1, the MCP23017 INT, with the interrupt armed),
   resume state in RTC RAM, then the sleep decision in battery-idle mode.
4. With USB unplugged: deep-sleep current of the board, charge per wake,
   then the delayed bench tests (cutoff, ESR brownout, simulated
   discharge, E0 vs 160 MHz, real cell).

**Open, not chased:** the AP rejects the first authentication after any
reset without a deauth (reason 202, costs one 2 s retry on a power cut);
the SNTP "Failed to create UDP socket 2" loop seen once; one first frame
fetch that timed out (-116) once; the gauge % uses the wrong capacity;
`charge-term-current-microamp` is not set in the DT (terminates at about
96 mA).
