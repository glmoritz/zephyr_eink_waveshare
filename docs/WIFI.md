# WiFi: connecting, retrying and setup mode

Code: `modules/wifi_prov/wifi_prov.c` (ESP32), `modules/wifi_prov_sim/` (the
native_sim stub). Screens: `llss_on_wifi()` in `src/llss_thread.c`.

## Behaviour

| Situation | What the device does |
|---|---|
| No saved WiFi (new unit, or after "forget WiFi") | Scans, then opens the setup AP immediately |
| Saved WiFi, boot | From `main()`: tries the network it joined last (no scan, the fast common case); if that fails, scans and tries the saved networks in sight, strongest first, then the other saved ones (hidden networks never show in a scan) |
| No saved network reachable (at boot or any time later) | Keeps retrying the same way in the background, 2 s doubling to 60 s between attempts. **Opens the setup AP only after `CONFIG_WIFI_PROV_AP_AFTER_S` (15 min) without WiFi.** |
| Setup AP up, saved networks known | Every `CONFIG_WIFI_PROV_AP_RETRY_S` (15 min), if nobody is connected to the AP, closes the AP, scans, tries the saved networks once, and reopens the AP if none works |
| Network chosen in the portal, in sight | Tried (twice: the first attempt right after the AP closes can fail on a network in plain sight). Saved only if it connects. If it fails, nothing in the list changes and the AP reopens immediately with "Não foi possível conectar em X" on the page (the person is probably still there). Never delete or overwrite a saved network on a failed attempt: the first version did, and a mistyped (or flaky) retry of `tutu` wiped its working password on the bench. |
| Network chosen in the portal, not in sight | Tried once, then saved for later (e.g. the school's network typed in at home), and the device joins one of the other saved networks |
| "Iniciar AP" on the network screen | Opens the setup AP now. The same 15-minute checks then bring the device back to a saved network if nobody configures it. |
| "Sair e voltar às redes salvas" on the page | Closes the AP and joins a saved network now (after only forgetting one, say), instead of at the next 15-minute check |

## Saved networks

Up to `CONFIG_WIFI_PROV_SAVED_NETWORKS` (3), most recently used first, in the
settings blob `wifi/list`. Saving a 4th drops the oldest; saving a known name
updates its password. The network that connects moves to the front, so it
is the one tried first at the next boot (flash is written only when the
order changes, i.e. when the device has moved). "Esquecer WiFi" on the
network screen forgets all of them; the setup page forgets one at a time.

Firmware up to 0.5.0 kept one network under `wifi/ssid` + `wifi/pass`. Those
keys seed the list on the first boot after the update, and are rewritten
with entry 0 on every change, so an OTA revert or downgrade still connects.

## Driver auto-reconnect is off

`CONFIG_ESP32_WIFI_STA_RECONNECT=n` (board conf; the driver's default is y).
With it on, the driver retries a lost network forever by itself and answers
every other connect request with `-EALREADY`, so the device can never move
to another saved network. Caught on the bench 2026-12-20: banned from
`tutu_iotezia` at the router, the board kept failing with -120 while `tutu`
was in sight. With it off the supervisor owns reconnection, and the same
test moved to `tutu` 15 s after the ban.

## Setup page

`http://192.168.4.1` lists the `CONFIG_WIFI_PROV_SCAN_SHOW` (5) strongest
networks from the last scan (one line per SSID, at its best access point,
with signal bars and a lock for secured ones), a field for any other name,
the password, and the saved networks with a "Esquecer" button each.
Portuguese with accents: the phone renders it, not the panel. SSIDs are
HTML-escaped (any nearby AP can name itself `<script>`).

The driver puts the radio in STA mode to scan
(`CONFIG_ESP32_WIFI_AP_STA_MODE` is off), which would take the AP down, so
scans happen only while the AP is closed: right before it opens and during
each periodic check. The list is therefore as old as the AP session (at most
15 min). Results arrive as `NET_EVENT_WIFI_SCAN_RESULT` events; the scan
waits for `SCAN_DONE` up to `CONFIG_WIFI_PROV_SCAN_TIMEOUT_MS` and uses what
arrived otherwise. The scan and page buffers are in PSRAM (DRAM is at ~98.6%);
the saved list stays in DRAM because flash reads need an internal-DRAM
destination.

Why the 15-minute delay: after a power cut the device boots in seconds, while
a home router takes one to two minutes. Before this change, one failed
attempt at boot put the device in setup mode for good, and nothing retried
the saved network from there. Every unit at a site would have been stranded
after any outage.

"Without WiFi" means without an association plus an IP address. If the WiFi
is up but the internet or LLSS is down, a new WiFi configuration wouldn't
help, so the device stays connected and LLSS keeps retrying on its own.

The radio cannot run the AP and the station at once
(`CONFIG_ESP32_WIFI_AP_STA_MODE` is off). The AP is therefore down for the
length of each check: about 30 s, mostly `sta_connect()`'s 25 s wait for
an IP after a failed association. Checks are skipped while a phone is on the
AP, so nobody is dropped mid-setup.

## Screen in setup mode

The title is drawn in `chicago_18`, which has accents. The body is drawn in
`geneva_14`, which has no accented lowercase letters, so it is plain ASCII.

| Why | Title | Body |
|---|---|---|
| One saved network, unreachable | Impossível conectar em *SSID* | Acesse a rede Wi-Fi *LLSS-XXXXXX* e abra http://192.168.4.1 para configurar uma nova wifi (ou reconfigure sua antiga). |
| Several saved, none reachable | Nenhuma rede salva por perto | Acesse a rede Wi-Fi *LLSS-XXXXXX* e abra http://192.168.4.1 para escolher uma rede nova (o dispositivo lembra ate 3). |
| First setup / manual | Configurar Wi-Fi | Acesse a rede Wi-Fi *LLSS-XXXXXX* e abra http://192.168.4.1 para configurar a wifi do dispositivo. |

The AP is open (no password) and named `LLSS-` plus the last three bytes of
the MAC address. The portal is at `WIFI_PROV_AP_IP` (192.168.4.1).

## Design notes

- One owner: after `main()`'s first attempt, the **WiFi supervisor thread**
  makes every radio transition (retry, AP open/close, checks). Disconnect
  events and the "Iniciar AP" button only wake it. `wifi_prov_start_ap()`
  doesn't block; it used to block the input thread until someone configured
  WiFi.
- `ap_mode` is set for the whole setup session, including its checks.
  STA-side events then leave the state alone and don't kick a reconnect.
- The captive portal waits for connections with `zsock_poll()` (1 s), not a
  blocking `accept()`. `SO_RCVTIMEO` does not bound `zsock_accept()`, so the
  first version's portal thread never noticed the stop request and the
  device hung in setup mode after its first check (caught on the bench).

## Testing on the bench

Shorten the timings on the build command line:
`-DCONFIG_WIFI_PROV_AP_AFTER_S=60 -DCONFIG_WIFI_PROV_AP_RETRY_S=90`.

Make the network disappear by banning the board at the router (OpenWrt,
SSH key access). The board must be associated for the ban to take:

```
ubus call hostapd.phy0-ap0 del_client \
  '{"addr":"9c:13:9e:b1:3d:d8","deauth":true,"reason":5,"ban_time":240000}'
```

Reset the board right after the ban to test the boot path (a power cut with
the router slower than the device). Without a reset you test the disconnect
path.

## Verified on hardware (2026-12-08)

Main board, bench timings (AP after 60 s, checks every 90 s), router ban of
240 s:

| Path | Sequence observed |
|---|---|
| Boot during the outage (reset right after the ban) | Boot attempt fails → retries at 2/4/8 s → setup AP at 60 s, flagged "saved network unreachable" → check at +90 s fails (ban still on) → AP reopens → next check rejoins `tutu`, token refreshed, frames back |
| Link dropped while running (no reset) | `STA disconnected` → retries at 2/4/8 s → setup AP at 60 s → check fails → AP reopens → next check rejoins, frames back |

The first version hung at the first check: its portal thread was blocked in
`accept()`. That is fixed with the `zsock_poll()` loop described above.
