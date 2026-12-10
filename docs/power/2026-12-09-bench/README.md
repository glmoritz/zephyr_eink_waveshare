# Battery bench measurements, 2026-12-09

Kit2 (`dev_b3fa62b2e213`), firmware **0.3.2**, powered at the battery
connector by an R&S **NGM201**: plain constant-voltage supply, and battery
simulator (option K106). Current was logged with FastLog at **500 kS/s**,
streamed over LAN with no gaps. The kit's log was captured over the telnet
shell, which also places device events on the current trace. USB was
unplugged except where noted (the charging test).

## Summary

| | |
|---|---|
| **battery-idle** (300 s polls, max modem PS) | **44.2 mA** at 4.0 V → 800 mAh lasts **≈18 h** |
| **battery-active** (5 s server cadence, default PS) | **53.6 mA** → ≈15 h |
| Share of idle current that is the floor (SoC awake between events) | **91 %** (40.3 mA) |
| WiFi beacon wakes / long RX events / polls | 2.8 / 0.5 / 0.5 mA |
| Cold boot to first frame | **46–58 s**, of which **25 s** was a firmware wait after a rejected first association. **Fixed the same evening: 25.6 s** (§4.1) |
| LOW / CRITICAL thresholds and hysteresis | work as designed (mV); gauge % is unusable as a threshold |
| Charging into a simulated cell | works: CC ≈350 mA, see §6 |

The target of 32 h needs about 25 mA average, so the current awake design
falls short. The polls, the radio and the e-paper are not where the current
goes: the floor is. **The CPU is idle more than 99 % of the time**
(`kernel thread list`: every thread 0 %). The 40 mA is the SoC sitting at
240 MHz with no power management. Polling less saves almost nothing.
Lowering the clock or sleeping between events saves a lot (§7).

## 1. Method

- Supply at the battery connector, 4.000 V, current limit 1 A, 1 A
  measurement range. FastLog to SCPI at 500 kS/s (`FLOG:DATA?` blocks of
  125 000 V/I pairs). The rate between the first and last block was
  500 017 S/s, so nothing was dropped.
- Device time to host time: `kernel uptime` over telnet, keeping the
  smallest round trip (±30 ms, no drift over 1 h). Host time to trace: the
  `OUTP 0/1` steps. Log lines are placed on the trace to within about
  ±0.3 s.
- Tools: `scripts/power/` (`ngmcap.py` capture/sweep/simulator,
  `reduce.py` reducer on the capture host, `bootlog.py` serial boot log,
  `figs_b.py` figures). Raw captures (14 GB for the hour) stay on pcut:
  `~/ngm/`.

## 2. Idle: one hour, after a power cut

![one hour](fig1_idle_hour.png)

![budget](fig5_budget.png)

Steady state (3455 s, from 2 min after boot):

| Component | Charge | Share | Average |
|---|---|---|---|
| Floor between events | 139.2 C | 91.3 % | 40.3 mA |
| WiFi beacon wakes (10 461, median 19 ms, 1.16 mC each above the floor) | 9.7 C | 6.4 % | 2.8 mA |
| Long RX events (281, median 109 ms, 6.4 mC; broadcast traffic, every ~12 s) | 1.8 C | 1.2 % | 0.5 mA |
| Polls (11, every 301.5 s, 0.17 C each above the floor) | 1.8 C | 1.2 % | 0.5 mA |
| **Total** | 152.6 C | | **44.2 mA** |

The floor is not flat at 500 kS/s: it swings between 20 and 75 mA around
40 mA. That is the CPU waking from `waiti` for ticks and interrupts, plus
regulator ripple.

### Beacon wake

![beacon](fig3_beacon.png)

The device wakes every 307 ms (DTIM 3 × 102.4 ms) at about 100 mA. A wake
lasts either about 7 ms or about 20 ms: the long ones stay up for buffered
broadcast or multicast. Transmit spikes reach about 260 mA. An earlier
analysis at 10 kS/s made these look like 50–60 ms; that was the
burst-merging window, not the device.

### One poll

![poll](fig4_poll.png)

About 2.5 s of activity in all: a short transmit about 5 s before the
frame (unexplained, probably DNS or TCP setup), then about 1.5 s of TLS
resume, HTTP and the 48 kB frame (bursts to about 420 mA), the partial
refresh (about 60–70 mA for 0.4 s), and some closing traffic. 0.17 C above
the floor.

## 3. Active cadence

`power fake 1 100 4200` makes the firmware believe it is on USB (mains
mode: server cadence, default WiFi power save) while the supply still
feeds it, which is what `battery-active` costs. Ten minutes: **53.6 mA**
mean, 40.5 mA median, 21 % of the time above 80 mA, 10 frames. That is
**+9 mA** over idle. A 2 min active window after each button press costs
almost nothing.

## 4. Cold boot

![boot](fig2_boot.png)

Serial log of the same boot (on USB, `boot_e_release.log` on labsc21):

```
 3.949  wifi_prov: Stored creds SSID=labsc, trying STA...
 5.091  <wrn> wifi_prov: WiFi connection failed: 1
 5.091  wifi_prov: Waiting for first IP (v4 or v6) up to 25 s...
30.091  <wrn> wifi_prov: No IP after 25 s — aborting
32.091  llss: WiFi connecting: labsc          (second attempt associates at once)
37.219  wifi_prov: Got IPv4: 103.0.2.5
42.223  <err> llss_client: DNS resolve eink.tutu.eng.br: no results
42.337  <wrn> ntp_sync: NTP DNS resolve 'pool.ntp.org' failed: -118
53.697  llss: Token refreshed — polling
54.458  display: Displaying frame (48000 bytes, partial)
58.709  <err> net_sntp: Failed to create UDP socket 2      (repeats every 5 s)
```

Three firmware problems, worth more than any tuning for the deep-sleep plan
(every wake is a boot):

1. **`sta_connect()` waits 25 s for an IP after a rejected association.**
   The `CONNECT_RESULT` handler gives the semaphore on success and on
   failure alike, so the failure goes unnoticed. This was identified on
   2026-07-28 and never fixed. It costs about 25 s × 100 mA = 0.7 mAh per
   boot. The first association failed on **every cold boot seen today**: 3 serial logs and the 27 s plateau in the current trace (4 of 4)
   (`logs/boot_*.log`), so it happens every time. Why the AP rejects the
   first attempt is a separate question.
2. **DNS fails right after the IP arrives** (on every boot today), and the
   first poll waits another 6–16 s. DHCP itself took 5–8 s.
3. **SNTP fails in a loop** (`Failed to create UDP socket 2`, every 5 s)
   after the reconnect path. On the earlier cold boot without USB, NTP
   synced at 39.5 s, so this depends on timing.

### 4.1 Follow-up the same evening (on USB, labsc21)

**Problem 1 is fixed.** `sta_connect()` now checks `sta_link_up` after
the association result and returns `-ECONNREFUSED` on a failure, instead of
waiting for an IP that cannot come. The ESP32 driver has
`ESP32_WIFI_STA_RECONNECT=n`, so it does not retry by itself, and the
supervisor retries 2 s later. Boot with the fix (`logs/boot_e4.log`):

```
 5.106  <wrn> wifi_prov: WiFi connection failed: 1
14.430  wifi_prov: Got IPv4: 103.0.2.5        (was 35–40 s)
19.433  <err> llss_client: DNS resolve eink.tutu.eng.br: no results
24.860  llss: Token refreshed — polling
25.579  display: Displaying frame              (was 46–58 s)
```

What the debug builds showed (WiFi driver and DNS resolver at DBG,
`logs/boot_e3*.log`), left open on purpose:

- **Why the first association fails: reason 202 (`AUTH_FAIL`).** The
  sequence is scan (1.1 s), home channel change, and the AP rejects the
  authentication 19 ms later. The retry 2 s later reuses the scan and
  associates in 50 ms. Same on every boot. `ESP32_WIFI_STA_SCAN_ALL=y`
  (best signal instead of first found) does not change it and makes the
  scan take 3 s instead of 1.1 s. The theory that the AP still holds the
  session from before the reset is untested: the Zephyr `wifi` shell
  rejects this driver's interface ("not a nm wifi iface"), so a clean
  disconnect before the reboot could not be issued from the shell.
- **DNS:** DHCP option 6 configures the resolver at the moment the address
  arrives. The A and AAAA queries go to server 0 (200.134.25.49) 10 ms
  later, and nothing comes back within the 5 s timeout. The resolver does
  not try server 1 within that window. The same queries 10 s later are
  answered. The guess is that the first packets are lost while ARP for the
  gateway is still resolving. Unproven.
- **DHCP** waits a random 0–10 s before it starts
  (`NET_DHCPV4_INITIAL_DELAY_MAX=10`). It took 3–9 s across these boots.
  The Kconfig allows 2.

## 5. Thresholds: voltage sweep

![sweep](fig6_sweep.png)

4.20 → 3.30 → 4.00 V, 90 s per step, firmware `power` read every 30 s:

| Event | Design | Measured |
|---|---|---|
| LOW set | ≤ 3550 mV, 2 samples | 3539 mV, at the 3.55 V step ✔ |
| CRITICAL set | ≤ 3400 mV | 3397 mV ✔ (lock screen, LLSS paused) |
| CRITICAL clears | ≥ 3450 mV | 3495 mV at 3.50 V; held at 3445 mV ✔ |
| LOW clears | ≥ 3600 mV | 3633 mV at 3.65 V; held at 3599 mV ✔ |
| 3.30 V | | still running, no brownout |

USB was plugged in at minute 32: `EXT_POWER` and charging set at once, and
the reading rose about 70 mV above the set point (charge current back into
the supply through the leads).

**Fuel gauge:** the AXP2101 % does not follow the voltage. It went from 85 %
to 35 % over the sweep, and at a constant 3998 mV it fell 5 % in 33 min
(≈24 mAh drawn, so a full scale of about 480 mAh, not 800). The gauge
counts charge against a capacity that is not this cell's. The 20 % LOW
threshold never fired. Until the gauge is configured (capacity and the
learned OCV curve), **only the mV thresholds protect the cell.**

## 6. Charging into a simulated cell

![charge](fig7_charge.png)

Simulator model: 1S LiPo OCV curve (3.30 V at 0 % to 4.20 V at 100 %), ESR
0.15–0.20 Ω, 60 mAh so a full cycle fits in 10 min, starting at 20 %. USB
plugged in on labsc21.

- **It charges.** The TS-pin worry from POWER.md does not apply with no
  thermistor fitted, the same as the real cell.
- Constant current **342 mA** (400 mA configured) up to 88 % SoC and
  4.13 V at the terminal. The gap is probably the USB input limit, since
  the board also runs from VBUS; not verified.
- Constant voltage, taper to **96 mA, then termination** at 96 % model
  SoC. The firmware logged `Charging stopped` 11 s later (30 s sample
  period) and cleared `CHARGING`.
- The gauge jumped from 42 % to 100 % at termination: the AXP2101 resets
  its count on end of charge.
- **Recommendation:** termination at ≈100 mA is 0.12C for the 800 mAh cell,
  so it stops a little short of full. The binding supports
  `charge-term-current-microamp`; 40000 (0.05C) is the usual value.

## 7. The floor: what can bring it down

The radio already sleeps between beacons (max modem). What stays awake is
the SoC, with all threads idle. Test images are built from HEAD
(`projects/pwr/hello_eink`, a git worktree; nothing in the main tree
changed):

| Build | Change | Result on USB (functional only) |
|---|---|---|
| E0 | none (reference rebuild of 0.3.2) | works; the kit is running it now |
| E1 | CPU 160 MHz (`&cpu0 clock-frequency`; Zephyr's ESP glue maps only 96/120/160/240, no 80) | **works**: WiFi, TLS, frames; power not measured yet |
| E2 | `CONFIG_PM` automatic light sleep, `&rtc_timer` wakeup source (`logs/lightsleep.*`) | **does not work**: silent after MCUboot hands over, no network, no reboot loop for 4 min |

E2 is the big one if WiFi survives. Zephyr's light sleep
(`soc/espressif/common/power.c`) sleeps whenever the kernel is idle longer
than 1 ms. But `esp_wifi_internal_light_sleep_configure()` and the related
WiFi hooks are **stubs** in Zephyr's HAL, so the WiFi library is never told,
and ESP-IDF's "modem sleep + auto light sleep" coordination is missing.
As built, E2 is unusable. Making light sleep coexist with WiFi means
porting that coordination (wake ahead of each DTIM, keep the modem
state), which is real work in the HAL, not a config switch. Power numbers
for E0/E1 need a session with USB unplugged.

If light sleep can't keep WiFi, the robust route is phase 4 (deep-sleep
cycle). Its cost per wake is a cold boot: today 46 s at about 100 mA
(≈1.3 mAh), and about 0.6 mAh once the 25 s wait is fixed.

## 8. Not done yet

- Cutoff: below 3.30 V to brownout or PMIC shutdown, then whether it
  recovers by itself (needs USB unplugged).
- Brownout with internal resistance (simulator ESR 0.3–0.5 Ω at low SoC;
  boot peaks reach about 700 mA).
- Fast discharge of a small simulated cell through LOW, CRITICAL and
  cutoff.
- E0 vs E1 power on the supply (USB unplugged).
- Real 800 mAh cell: capacity and gauge behaviour.

All of these need the USB unplugged. Switching the port off from Linux on
labsc21 (`usb1-port7/disable`) drops the data link but not VBUS: the NGM
current stayed at 0.1 mA and the kit kept reporting `EXT_POWER=1`. The ways
left are a hub with real per-port power switching (`uhubctl`), or a cable
with VBUS cut.
