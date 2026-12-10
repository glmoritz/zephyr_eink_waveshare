#!/usr/bin/env python3
"""Field-like deep-sleep cycles under FastLog (runs on pcut, next to ngmcap.py).

  cycles.py TAG CYCLES SLEEP_S [RATE]

FastLog (default 50 kS/s) runs in a thread into ~/ngm/TAG.bin/.json while a
telnet client stands in for the missing firmware step "sleep again after the
frame": after each timer wake it waits (up to 15 s) for "Displaying frame",
then sends `power sleep SLEEP_S`. Driver events go to ~/ngm/TAG.events.

Set the range first (SENS:CURR:RANG 1: the 1 A range covers the ~650 mA WiFi
peaks and the 2.4 mA sleep, 2 uA resolution). A deep-sleeping kit drops the
TCP session without closing it, so the driver cannot see the sleep; check it
on the trace (plot_cycles.py). Known issue: about half the commands sent
right after a frame are lost in the telnet shell (POWER.md).
"""
import os, socket, sys, threading, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import ngmcap

tag, cycles, slp = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
rate = sys.argv[4] if len(sys.argv) > 4 else "S050k"
secs = cycles * (slp + 35) + 20
log = open(os.path.join(ngmcap.OUT, tag + ".events"), "w", buffering=1)


def ev(s):
    log.write(f"{time.time():.3f} {s}\n")
    print(f"{time.strftime('%T')} {s}", flush=True)


def connect(deadline):
    while time.time() < deadline:
        try:
            s = socket.create_connection(ngmcap.KIT, timeout=1)
            s.settimeout(0.5)
            return s
        except OSError:
            time.sleep(0.3)
    return None


th = threading.Thread(target=ngmcap.flog, args=(tag, secs, rate), daemon=True)
th.start()
time.sleep(4)
s = connect(time.time() + 10)
ev("telnet up (awake)")
for c in range(cycles):
    s.sendall(f"power sleep {slp}\r\n".encode())
    ev(f"cycle {c}: sleep {slp} sent")
    try:
        s.close()
    except OSError:
        pass
    time.sleep(slp - 5)
    s = connect(time.time() + 40)
    if not s:
        ev("no telnet after wake")
        break
    ev("telnet up after wake")
    buf, t_end, seen = b"", time.time() + 15, False
    while time.time() < t_end and not seen:
        try:
            d = s.recv(4096)
        except socket.timeout:
            continue
        if not d:
            break
        buf += d
        seen = b"Displaying frame" in buf
    ev("frame shown" if seen else "no frame within 15 s")
    time.sleep(0.5)
ev("done; kit left awake")
th.join()
