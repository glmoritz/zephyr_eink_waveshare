#!/usr/bin/env python3
"""Report figures for the B1 (boot + 1 h idle) and B2 (active cadence) captures."""
import re, sys
import numpy as np
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

D = sys.argv[1]      # data dir
OUT = sys.argv[2]    # figure dir
BLUE, LIGHT, RED, GREY = "#08519c", "#c6dbef", "#cb181d", "#636363"
plt.rcParams.update({"font.size": 9, "axes.grid": True, "grid.alpha": 0.3})


def logev(path, ton):
    ev = []
    for l in open(path):
        m = re.search(r"\[(\d+):(\d+):(\d+\.\d+),\d+\] <\w+> (\w+): (.*)", l)
        if m:
            u = int(m.group(1)) * 3600 + int(m.group(2)) * 60 + float(m.group(3))
            ev.append((ton + u, m.group(4), m.group(5)))
    return ev


r = np.load(f"{D}/B1_boot_idle500k.red.npz")
I, Imax = r["I_mean"].astype(float), r["I_max"].astype(float)
ton = float(r["t_on"])
ev = logev(f"{D}/B1_boot_idle500k.telnet.log", ton)
frames = [t for t, m, x in ev if x.startswith("Displaying frame") and t > ton + 130]

# 1. the hour
k = 1000
n = len(I) // k
mean_s = I[: n * k].reshape(n, k).mean(1) * 1e3
t = np.arange(n) / 60
fig, ax = plt.subplots(figsize=(12, 3.8))
ax.plot(t, mean_s, color=BLUE, lw=0.7, label="mean of each second")
ax.axhline(40.3, color=GREY, lw=0.8, ls="--")
ax.text(n / 60 - 0.5, 36, "floor 40.3 mA", ha="right", fontsize=8, color=GREY)
ax.axvspan(9.95 / 60, ton / 60, color=GREY, alpha=0.3, lw=0)
ax.annotate("power cut, then 46 s boot at ~100 mA", (0.6, 100), (5, 130), fontsize=8,
            arrowprops=dict(arrowstyle="->", lw=0.6))
for f in frames:
    ax.axvline(f / 60, color=RED, lw=0.5, ls=":")
ax.text(frames[0] / 60 + 0.3, 112, "dotted: idle polls every 301.5 s (frame + partial refresh)", color=RED, fontsize=8)
ax.set_xlabel("minutes")
ax.set_ylabel("mA at 4.0 V")
ax.set_ylim(0, 150)
ax.set_xlim(0, n / 60)
ax.legend(loc="upper right")
ax.set_title("One hour on the bench supply at 4.0 V: power-on, boot, then battery-idle (mean 44.2 mA)")
fig.tight_layout()
fig.savefig(f"{OUT}/fig1_idle_hour.png", dpi=130)
plt.close(fig)

# 2. boot
a, b = int((ton - 1) * 1000), int((ton + 70) * 1000)
k = 10
seg = I[a:b][: (b - a) // k * k].reshape(-1, k).mean(1) * 1e3
segx = Imax[a:b][: (b - a) // k * k].reshape(-1, k).max(1) * 1e3
tt = np.arange(len(seg)) * k / 1000 - 1
fig, ax = plt.subplots(figsize=(12, 4.2))
ax.fill_between(tt, 0, segx, color=LIGHT, lw=0, label="peak per 10 ms")
ax.plot(tt, seg, color=BLUE, lw=0.6, label="mean per 10 ms")
ax.axvspan(5.1, 32.1, color="#fee0d2", alpha=0.6, lw=0)
ax.text(18.5, 300, "27 s at ~100 mA:\nradio receiving,\nno transmission", ha="center", fontsize=9, color=RED)
labels = {"NTP synced": "NTP synced", "Token refreshed": "token refreshed (TLS)",
          "Displaying frame": "frame"}
seen = set()
for te, mod, txt in ev:
    if te - ton > 70:
        break
    for key, lab in labels.items():
        if txt.startswith(key):
            x = te - ton
            ax.axvline(x, color=RED, lw=0.6, ls="--")
            ax.text(x + 0.2, 760, lab, rotation=90, va="top", fontsize=7, color=RED)
ax.set_xlim(-1, 70)
ax.set_ylim(0, 800)
ax.set_xlabel("s after the supply output turned on (log lines at device uptime, ±0.3 s)")
ax.set_ylabel("mA at 4.0 V")
ax.legend(loc="upper left")
ax.set_title("Cold boot: 46 s from power-on to the first frame")
fig.tight_layout()
fig.savefig(f"{OUT}/fig2_boot.png", dpi=130)
plt.close(fig)

# 3. beacon wake ensemble
fs = float(r["fs"])
pre = int(r["ens_pre"])
te = (np.arange(len(r["ens_mean"])) - pre) / fs * 1e3
fig, ax = plt.subplots(figsize=(9, 3.6))
ax.fill_between(te, r["ens_p10"] * 1e3, r["ens_p90"] * 1e3, color=LIGHT, lw=0, label="p10–p90")
ax.plot(te, r["ens_p50"] * 1e3, color=BLUE, lw=0.5, label="median")
ax.set_xlabel("ms from the rising edge")
ax.set_ylabel("mA at 4.0 V")
ax.set_xlim(-10, 60)
ax.legend()
ax.set_title(f"WiFi beacon wake (max modem, every 307 ms): {int(r['ens_count'])} wakes overlaid at 500 kS/s")
fig.tight_layout()
fig.savefig(f"{OUT}/fig3_beacon.png", dpi=130)
plt.close(fig)

# 4. one poll at full rate
w = np.load(f"{D}/B1_pollwin2.npz")
i = w["i"].astype(float)
fs = float(w["fs"])
k = 50
m = len(i) // k
ii = i[: m * k].reshape(m, k)
tt = np.arange(m) * k / fs - 12
fig, ax = plt.subplots(figsize=(12, 3.8))
ax.fill_between(tt, ii.min(1) * 1e3, ii.max(1) * 1e3, color=LIGHT, lw=0, label="min–max per 0.1 ms")
ax.plot(tt, ii.mean(1) * 1e3, color=BLUE, lw=0.4, label="mean per 0.1 ms")
ax.axvline(0, color=RED, lw=0.7, ls="--")
ax.text(0.05, 700, "'Displaying frame'", color=RED, fontsize=8, va="top")
ax.set_xlim(-7, 3)
ax.set_xlabel("s relative to the frame log line")
ax.set_ylabel("mA at 4.0 V")
ax.legend(loc="upper left")
ax.set_title("One idle poll: TLS resume + HTTP + 48 kB frame + partial refresh (0.17 C above the floor)")
fig.tight_layout()
fig.savefig(f"{OUT}/fig4_poll.png", dpi=130)
plt.close(fig)

# 5. budget
parts = [("floor: SoC awake\nbetween events", 40.31), ("beacon wakes", 2.81),
         ("long RX events", 0.52), ("polls", 0.53)]
fig, ax = plt.subplots(figsize=(9, 2.8))
left = 0
cols = [BLUE, "#6baed6", "#9ecae1", "#fd8d3c"]
for (name, v), c in zip(parts, cols):
    ax.barh(0, v, left=left, color=c, edgecolor="white")
    if v > 3:
        ax.text(left + v / 2, 0, f"{name}\n{v:.1f} mA", ha="center", va="center", color="white", fontsize=9)
    left += v
ax.text(left + 0.5, 0.25, "beacons 2.8 mA\nRX events 0.5 mA\npolls 0.5 mA", va="center", fontsize=8)
ax.barh(1, 53.58, color="#a1d99b")
ax.text(53.58 / 2, 1, "active cadence (5 s polls, default PS): 53.6 mA", ha="center", va="center", fontsize=9)
ax.set_yticks([0, 1], ["battery-idle\n44.2 mA", "battery-active\n53.6 mA"])
ax.set_xlabel("mean current at 4.0 V (mA)")
ax.set_xlim(0, 62)
ax.grid(axis="y", alpha=0)
ax.set_title("Where the current goes")
fig.tight_layout()
fig.savefig(f"{OUT}/fig5_budget.png", dpi=130)
plt.close(fig)
print("ok")
