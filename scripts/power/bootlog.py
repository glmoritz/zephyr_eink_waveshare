#!/usr/bin/env python3
"""Reset the ESP32-S3 over USB-Serial-JTAG (RTS pulse, as esptool's hard reset) and
log the console with host timestamps.  usage: bootlog.py OUT SECS [--noreset]"""
import sys, time, serial

out, secs = sys.argv[1], float(sys.argv[2])
import os
s = serial.Serial(os.environ.get("PORT", "/dev/ttyACM0"), 115200, timeout=0.2)
if "--noreset" not in sys.argv:
    s.dtr = False
    s.rts = True
    time.sleep(0.1)
    s.rts = False
t0 = time.time()
buf = b""
with open(out, "w", buffering=1) as f:
    f.write(f"# t0 {t0:.3f}\n")
    while time.time() - t0 < secs:
        buf += s.read(4096)
        while b"\n" in buf:
            ln, buf = buf.split(b"\n", 1)
            f.write(f"{time.time() - t0:8.3f} {ln.decode('utf-8', 'replace').rstrip()}\n")
