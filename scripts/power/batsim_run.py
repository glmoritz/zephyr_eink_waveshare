#!/usr/bin/env python3
"""Long battery-simulator run of the deep-sleep cycle (runs on the bench host).

  batsim_run.py TAG SLEEP_S END_ISO     e.g.  batsim_run.py wk1 290 2026-12-14T09:00
  batsim_run.py TAG 0 END_ISO           the firmware's own battery cycle: watch only

Output, next to the script in ./batsim/: TAG.csv (NGM201 every 10 s: the
gapless statistics of the window: avg/min/max current, avg power, energy;
plus SoC, Voc, capacity left, status) and TAG.events (one line per driver step).

SLEEP_S 0: the firmware sleeps on its own (CONFIG_POWER_CYCLE, minute-aligned
wakes); the driver only watches: after each wake it waits for "Displaying
frame" (20 s at most), then for the current to drop below 15 mA (40 s at
most), and logs both.

SLEEP_S > 0, for firmware without the cycle: after each timer wake it waits for "Displaying frame" over
telnet (20 s at most), sends `power sleep SLEEP_S`, and checks on the NGM201
current that the kit really went to sleep (< 15 mA within 8 s). A command
lost in the telnet shell (POWER.md, "Open") is sent again on a new session.
The run ends at END_ISO, or when the simulated cell is empty and the kit has
been silent for 30 min. Start it with nohup; it survives the SSH session.

The battery simulator must already run (BATT:SIM 1, capacity, SoC) and USB
must be unplugged: with USB in, the kit charges the simulated cell. The
driver waits until the kit reports usb: no, then sets SoC 100 %.
"""
import csv, datetime, os, socket, sys, threading, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ngmcap

tag, slp, end_iso = sys.argv[1], int(sys.argv[2]), sys.argv[3]
t_end = datetime.datetime.fromisoformat(end_iso).timestamp()
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "batsim")
os.makedirs(out, exist_ok=True)
evf = open(os.path.join(out, tag + ".events"), "a", buffering=1)
lock = threading.Lock()
ngm = None


def ev(s):
    evf.write(f"{datetime.datetime.now().isoformat(timespec='seconds')} {s}\n")


def q(c):
    """One NGM201 query; reconnects after an error (the instrument may drop us)."""
    global ngm
    with lock:
        for _ in range(3):
            try:
                if ngm is None:
                    ngm = ngmcap.Ngm()
                return ngm.q(c)
            except Exception as e:
                ev(f"ngm error {type(e).__name__}: {e}")
                ngm = None
                time.sleep(2)
    return "nan"


def logger():
    """Every 10 s: the instrument's statistics over the window just ended
    (avg/min/max current, avg power, count of readings at ~10/s, each the
    average of 50 000 samples, so gapless), then reset them for the next
    window. e_wh is the energy counter since the start of the run (64 ms
    integration; MEAS:STAT:RES does not clear it on fw 04.009, despite the
    manual). Plus the simulator's state."""
    new = not os.path.exists(os.path.join(out, tag + ".csv"))
    f = open(os.path.join(out, tag + ".csv"), "a", buffering=1)
    w = csv.writer(f)
    if new:
        w.writerow(["t", "v", "i_avg", "i_min", "i_max", "p_avg", "n", "e_wh_total",
                    "soc", "voc", "cap_ah", "status"])
    q("MEAS:ENER:STAT 1;*OPC?")
    q("MEAS:ENER:RES;*OPC?")
    q("MEAS:STAT:RES;*OPC?")
    while time.time() < t_end:
        time.sleep(10)
        stat = q("MEAS:CURR:STAT?").split(",")
        row = [f"{time.time():.1f}", q("MEAS:VOLT?")]
        row += (stat + ["nan"] * 3)[:3]
        row += [q("MEAS:POW:AVG?"), q("MEAS:STAT:COUN?"), q("MEAS:ENER?")]
        q("MEAS:STAT:RES;*OPC?")
        row += [q("BATT:SIM:SOC?"), q("BATT:SIM:VOC?"), q("BATT:SIM:CAP?"),
                q("BATT:STAT?")]
        w.writerow(row)


def current():
    try:
        return float(q("MEAS:CURR?"))
    except ValueError:
        return float("nan")


def connect(deadline):
    while time.time() < deadline:
        try:
            s = socket.create_connection(ngmcap.KIT, timeout=2)
            s.settimeout(0.5)
            return s
        except OSError:
            time.sleep(1)
    return None


def wait_frame(s, secs):
    buf, t = b"", time.time() + secs
    while time.time() < t:
        try:
            d = s.recv(4096)
        except socket.timeout:
            continue
        except OSError:
            return False
        if not d:
            return False
        buf += d
        if b"Displaying frame" in buf:
            return True
    return False


def send_sleep(s):
    """Send `power sleep` until the current shows the kit asleep."""
    for attempt in range(6):
        if s is None:
            s = connect(time.time() + 20)
            if s is None:
                return "no telnet"
        try:
            s.sendall(f"power sleep {slp}\r\n".encode())
        except OSError:
            pass
        t = time.time() + 8
        while time.time() < t:
            if current() < 0.015:
                try:
                    s.close()
                except OSError:
                    pass
                return f"asleep (try {attempt})"
            time.sleep(0.5)
        ev(f"  sleep command lost (try {attempt}); new session")
        try:
            s.close()
        except OSError:
            pass
        s = None
    return "did not sleep after 6 tries"


# USB must be out: with it in, the kit runs from VBUS and charges the
# simulated cell. Charging current is not a reliable sign (a full cell draws
# none), so ask the kit: `power` prints "usb: yes|no". Start after two "no".


def kit_usb():
    k = connect(time.time() + 20)
    if k is None:
        return None
    try:
        k.sendall(b"power\r\n")
        buf, t = b"", time.time() + 4
        while time.time() < t:
            try:
                buf += k.recv(4096)
            except socket.timeout:
                pass
    except OSError:
        return None
    finally:
        k.close()
    txt = buf.decode(errors="replace")
    return None if "usb:" not in txt else ("usb:      no" not in txt)


ev("waiting for USB to be unplugged (kit's `power` must say usb: no twice)")
nos = 0
while time.time() < t_end and nos < 2:
    u = kit_usb()
    nos = nos + 1 if u is False else 0
    time.sleep(10)
ev(f"USB out; BATT:SIM:SOC 100 -> {q('BATT:SIM:SOC 100;*OPC?')}")
threading.Thread(target=logger, daemon=True).start()
ev(f"start: tag {tag}, sleep {slp} s, end {end_iso}; SoC {q('BATT:SIM:SOC?')} "
   f"cap {q('BATT:SIM:CAP:LIM?')} Ah, sim {q('BATT:SIM?')}")
cycle, silent_since = 0, None
s = connect(time.time() + 60)
while time.time() < t_end:
    if s is None:
        silent_since = silent_since or time.time()
        soc = q("BATT:SIM:SOC?")
        ev(f"cycle {cycle}: kit not reachable (SoC {soc})")
        try:
            empty = float(soc) <= 0.5
        except ValueError:
            empty = False
        if empty and time.time() - silent_since > 1800:
            ev("cell empty and kit silent for 30 min: stop")
            break
        s = connect(time.time() + 60)
        continue
    silent_since = None
    seen = wait_frame(s, 20)
    if slp == 0:
        t_wait, r = time.time() + 40, "still awake after 40 s"
        while time.time() < t_wait:
            if current() < 0.015:
                r = "asleep (firmware)"
                break
            time.sleep(0.5)
        try:
            s.close()
        except OSError:
            pass
        ev(f"cycle {cycle}: frame {'seen' if seen else 'not seen in 20 s'}, {r}, "
           f"SoC {q('BATT:SIM:SOC?')} %, Voc {q('BATT:SIM:VOC?')} V")
        cycle += 1
        # The next wake is at most a minute away; reconnect just before.
        time.sleep(40 if r.startswith("asleep") else 1)
        s = connect(time.time() + 90)
        continue
    r = send_sleep(s)
    ev(f"cycle {cycle}: frame {'seen' if seen else 'not seen in 20 s'}, {r}, "
       f"SoC {q('BATT:SIM:SOC?')} %, Voc {q('BATT:SIM:VOC?')} V")
    cycle += 1
    if not r.startswith("asleep"):
        s = connect(time.time() + 60)
        continue
    time.sleep(max(1, slp - 5))
    s = connect(time.time() + 90)
ev("end")
