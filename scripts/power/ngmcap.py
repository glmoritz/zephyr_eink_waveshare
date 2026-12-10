#!/usr/bin/env python3
"""NGM201 control + FastLog capture + kit telnet logging (stdlib only; runs on pcut).

  ngmcap.py q  "SCPI;..." ...       run commands; queries print their reply
  ngmcap.py flog TAG SECS [RATE] [--telnet] [--cmd T:CMD ...]
        FastLog to SCPI for SECS seconds into ~/ngm/TAG.bin (float32 V,I pairs)
        + TAG.json (rate, host start time, block arrival times). With --telnet a
        thread keeps a telnet session on the kit and timestamps every line into
        TAG.telnet.log; --cmd 12:"power" sends a shell line at t=12 s.
  ngmcap.py simlog TAG SECS [--cmd T:CMD ...]  battery-simulator run: V, I, SoC,
        Voc, status at ~1 Hz into TAG.sim.csv + `power` every 30 s
  ngmcap.py sweep TAG V1,V2,... HOLD   CV steps; at each: hold HOLD s, log NGM V/I
        at ~4 Hz + `power` via telnet into TAG.sweep.csv / TAG.telnet.log
"""
import json, os, re, socket, struct, sys, threading, time

NGM = (os.environ.get("NGM_HOST", "103.0.2.7"), 5025)   # R&S NGM201, SCPI raw socket
KIT = (os.environ.get("KIT_HOST", "103.0.2.5"), 23)     # kit telnet shell
OUT = os.path.expanduser("~/ngm")
ANSI = re.compile(r"\x1b\[[0-9;]*[A-Za-z]")


class Ngm:
    def __init__(self):
        self.s = socket.create_connection(NGM, timeout=10)
        self.lock = threading.Lock()

    def w(self, c):
        self.s.sendall((c + "\n").encode())

    def _line(self):
        b = b""
        while not b.endswith(b"\n"):
            d = self.s.recv(1)
            if not d:
                raise IOError("closed")
            b += d
        return b.decode().strip()

    def q(self, c):
        with self.lock:
            self.w(c)
            return self._line()

    def block(self, c):
        with self.lock:
            self.w(c)
            hdr = self._recvn(2)
            assert hdr[:1] == b"#", hdr
            n = int(self._recvn(int(hdr[1:2])))
            data = self._recvn(n)
            self._recvn(1)  # trailing NL
            return data

    def _recvn(self, n):
        b = bytearray()
        while len(b) < n:
            d = self.s.recv(min(65536, n - len(b)))
            if not d:
                raise IOError("closed")
            b += d
        return bytes(b)

    def cmd(self, c):
        """Send a setting, then check the error queue."""
        with self.lock:
            self.w(c)
            self.w("SYST:ERR?")
            e = self._line()
        if not e.startswith("0,"):
            raise RuntimeError(f"{c}: {e}")


class Telnet(threading.Thread):
    def __init__(self, path):
        super().__init__(daemon=True)
        self.f = open(path, "a", buffering=1)
        self.stop = False
        self.sock = None

    def run(self):
        while not self.stop:
            try:
                self.sock = socket.create_connection(KIT, timeout=10)
                self.sock.settimeout(1)
                self.log("# telnet connected")
                buf = b""
                while not self.stop:
                    try:
                        d = self.sock.recv(4096)
                    except socket.timeout:
                        continue
                    if not d:
                        break
                    buf += d
                    while b"\n" in buf:
                        ln, buf = buf.split(b"\n", 1)
                        t = ANSI.sub("", ln.decode("utf-8", "replace")).replace("\r", "").strip()
                        t = t.replace("~$ ", "").strip()
                        if t:
                            self.log(t)
            except Exception as e:
                self.log(f"# telnet error {type(e).__name__}: {e}")
            if not self.stop:
                time.sleep(5)

    def log(self, t):
        self.f.write(f"{time.time():.3f} {t}\n")

    def send(self, line):
        try:
            self.sock.sendall((line + "\r\n").encode())
            self.log(f"> {line}")
        except Exception as e:
            self.log(f"# send failed {e}")


def flog(tag, secs, rate="S010k", telnet=False, cmds=()):
    n = Ngm()
    n.cmd("FLOG 0")
    n.q("STAT:OPER:INST:ISUM1:EVEN?")
    n.cmd("FLOG:TARG SCPI")
    n.cmd(f"FLOG:SRAT {rate}")
    tn = None
    if telnet:
        tn = Telnet(os.path.join(OUT, tag + ".telnet.log"))
        tn.start()
        time.sleep(3)
    meta = {"rate": rate, "blocks": []}
    pending = sorted(cmds)
    with open(os.path.join(OUT, tag + ".bin"), "wb") as fb:
        n.q("*OPC?")
        n.cmd("FLOG 1")
        t0 = time.time()
        meta["t_start"] = t0
        total = 0
        while time.time() - t0 < secs:
            while pending and time.time() - t0 >= pending[0][0]:
                c = pending.pop(0)[1]
                meta.setdefault("events", []).append([round(time.time(), 3), c])
                if c.startswith("SCPI "):
                    n.cmd(c[5:])
                    if tn:
                        tn.log(f"# NGM {c[5:]}")
                elif tn:
                    tn.send(c)
            ev = int(float(n.q("STAT:OPER:INST:ISUM1:EVEN?")))
            if ev & 4096:
                d = n.block("FLOG:DATA?")
                fb.write(d)
                total += len(d) // 8
                meta["blocks"].append([round(time.time(), 3), len(d) // 8])
            else:
                time.sleep(0.01)
        n.cmd("FLOG 0")
    meta["samples"] = total
    meta["t_stop"] = time.time()
    json.dump(meta, open(os.path.join(OUT, tag + ".json"), "w"))
    if tn:
        tn.stop = True
    print(f"{tag}: {total} samples in {meta['t_stop'] - t0:.1f} s, {len(meta['blocks'])} blocks")


def sweep(tag, volts, hold):
    n = Ngm()
    tn = Telnet(os.path.join(OUT, tag + ".telnet.log"))
    tn.start()
    time.sleep(3)
    with open(os.path.join(OUT, tag + ".sweep.csv"), "a", buffering=1) as f:
        f.write("t,vset,vmeas,imeas\n")
        for v in volts:
            n.cmd(f"VOLT {v}")
            tn.log(f"# VSET {v}")
            t_end = time.time() + hold
            next_pw = time.time() + 5
            while time.time() < t_end:
                try:
                    vm = n.q("MEAS:VOLT?"); im = n.q("MEAS:CURR?")
                    f.write(f"{time.time():.3f},{v},{vm},{im}\n")
                except Exception as e:
                    tn.log(f"# ngm error {e}")
                if time.time() >= next_pw:
                    tn.send("power")
                    next_pw = time.time() + 30
                time.sleep(0.2)
    tn.stop = True


def simlog(tag, secs, cmds=()):
    """Battery-simulator run: log V, I, SoC, Voc, status at ~1 Hz + `power` every 30 s.
    cmds: (t, "SCPI ...") or (t, "shell line") scheduled like flog."""
    n = Ngm()
    tn = Telnet(os.path.join(OUT, tag + ".telnet.log"))
    tn.start()
    time.sleep(3)
    pending = sorted(cmds)
    t0 = time.time()
    next_pw = t0
    with open(os.path.join(OUT, tag + ".sim.csv"), "a", buffering=1) as f:
        f.write("t,v,i,soc,voc,status\n")
        while time.time() - t0 < secs:
            while pending and time.time() - t0 >= pending[0][0]:
                c = pending.pop(0)[1]
                if c.startswith("SCPI "):
                    try:
                        n.cmd(c[5:])
                        tn.log(f"# NGM {c[5:]}")
                    except Exception as e:
                        tn.log(f"# NGM {c[5:]} FAILED {e}")
                else:
                    tn.send(c)
            try:
                row = [n.q(c) for c in ("MEAS:VOLT?", "MEAS:CURR?", "BATT:SIM:SOC?",
                                        "BATT:SIM:VOC?", "BATT:STAT?")]
                f.write(f"{time.time():.3f}," + ",".join(row) + "\n")
            except Exception as e:
                tn.log(f"# ngm error {e}")
                n = Ngm()
            if time.time() >= next_pw:
                tn.send("power")
                next_pw = time.time() + 30
            time.sleep(1)
    tn.stop = True


def main():
    a = sys.argv[1:]
    os.makedirs(OUT, exist_ok=True)
    if a[0] == "q":
        n = Ngm()
        for c in a[1:]:
            for part in c.split(";"):
                part = part.strip()
                if part.endswith("?") or "?" in part.split()[0]:
                    print(part, "->", n.q(part))
                else:
                    n.cmd(part); print(part, "ok")
    elif a[0] == "flog":
        tag, secs = a[1], float(a[2])
        rate = a[3] if len(a) > 3 and not a[3].startswith("--") else "S010k"
        cmds = []
        if "--cmd" in a:
            for c in a[a.index("--cmd") + 1:]:
                t, s = c.split(":", 1); cmds.append((float(t), s))
        flog(tag, secs, rate, "--telnet" in a, cmds)
    elif a[0] == "simlog":
        cmds = []
        if "--cmd" in a:
            for c in a[a.index("--cmd") + 1:]:
                t, s = c.split(":", 1); cmds.append((float(t), s))
        simlog(a[1], float(a[2]), cmds)
    elif a[0] == "sweep":
        sweep(a[1], [float(x) for x in a[2].split(",")], float(a[3]))


if __name__ == "__main__":
    main()
