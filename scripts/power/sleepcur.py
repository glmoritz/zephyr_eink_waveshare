#!/usr/bin/env python3
"""Deep-sleep current on the NGM201's 10 mA range (runs on pcut).

  sleepcur.py [SLEEP_S]   (default 120)

Sends `power sleep SLEEP_S` over telnet, waits until the current falls below
20 mA, switches to the 10 mA range (+-15 uA), reads MEAS:CURR? every 0.5 s,
and puts the 10 A range back 25 s before the timer wake.

NGM201 facts behind this (manual v10, data sheet v04.00, measured):
- Battery simulation (BATT:SIM 1) locks the range: "Settings conflict".
  Run this in plain CV mode.
- A range change takes effect ~0.2 s after the command: wait for
  SENS:CURR:RANG? to confirm it.
- In CV mode, a load above the selected range turned the OUTPUT OFF (seen
  with SENS:CURR:RANG:AUTO 1 at ~44 mA). Never leave a low range in place
  across a wake; the manual also advises a manual range when the current
  changes often. Any reading above 8 mA or NaN restores 10 A at once.
"""
import math, os, socket, statistics, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ngmcap

secs = int(sys.argv[1]) if len(sys.argv) > 1 else 120
n = ngmcap.Ngm()


def set_range(r, want_low):
    n.w("SENS:CURR:RANG " + r)
    t = time.time()
    while time.time() - t < 5:
        if (float(n.q("SENS:CURR:RANG?")) < 1) == want_low:
            return True
        time.sleep(0.05)
    return False


k = socket.create_connection(ngmcap.KIT, timeout=10)
time.sleep(1)
k.sendall(f"power sleep {secs}\r\n".encode())
t0 = time.time()
while time.time() - t0 < 15 and float(n.q("MEAS:CURR?")) > 0.02:
    time.sleep(0.2)
time.sleep(3)
vals = []
try:
    if float(n.q("MEAS:CURR?")) < 0.008 and set_range("0.01", True):
        while time.time() - t0 < secs - 25:
            i = float(n.q("MEAS:CURR?"))
            if math.isnan(i) or i > 0.008:
                print("guard: I =", i)
                break
            vals.append(i * 1e3)
            time.sleep(0.5)
finally:
    ok = set_range("10", False)
    print("10 A range back:", ok, " OUTP", n.q("OUTP?"))
if len(vals) > 4:
    v = vals[2:]
    print(f"sleep current, 10 mA range: n={len(v)} mean {statistics.mean(v):.4f} mA "
          f"min {min(v):.4f} max {max(v):.4f} sd {statistics.pstdev(v):.4f}")
