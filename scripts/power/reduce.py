#!/usr/bin/env python3
"""Reduce a long FastLog capture on pcut (numpy only, memmap).

  reduce.py TAG [bin_ms]
Writes TAG.red.npz:
  bins: 1 ms (default) mean/min/max of I and V
  meta: fs, n, host time of sample 0 estimate (block-based)
  events: poll clusters (start,end s) and wake bursts found on the 1 ms bins
  beacon ensemble: full-rate mean/p10/p50/p90 of the wake bursts aligned on the rising edge
And TAG.win_<name>.npz full-rate windows for: boot (first 70 s after the
power-on step), and each poll cluster (-1 s .. +14 s).
"""
import json, sys
import numpy as np

tag = sys.argv[1]
bin_ms = float(sys.argv[2]) if len(sys.argv) > 2 else 1.0
meta = json.load(open(tag + ".json"))
FS = {"S500k": 500e3, "S250k": 250e3, "S050k": 50e3, "S010k": 10e3}[meta["rate"]]
raw = np.memmap(tag + ".bin", dtype="<f4", mode="r")
n = len(raw) // 2
v_all = raw[0:2 * n:2]
i_all = raw[1:2 * n:2]

# host time of sample 0: each block arrives after its last sample was taken.
# Use the earliest (least delayed) estimate across blocks.
cum = 0
est = []
for t_arr, cnt in meta["blocks"]:
    cum += cnt
    est.append(t_arr - cum / FS)
t_sample0 = float(min(est))

k = int(round(FS * bin_ms / 1000))
m = n // k
chunk = 2_000_000 // k * k
I_mean = np.empty(m, np.float32); I_min = np.empty(m, np.float32); I_max = np.empty(m, np.float32)
V_mean = np.empty(m, np.float32); V_min = np.empty(m, np.float32)
for a in range(0, m * k, chunk):
    b = min(a + chunk, m * k)
    ii = np.asarray(i_all[a:b], np.float64).reshape(-1, k)
    vv = np.asarray(v_all[a:b], np.float64).reshape(-1, k)
    s = a // k
    I_mean[s:s + len(ii)] = ii.mean(1); I_min[s:s + len(ii)] = ii.min(1); I_max[s:s + len(ii)] = ii.max(1)
    V_mean[s:s + len(vv)] = vv.mean(1); V_min[s:s + len(vv)] = vv.min(1)
bt = np.arange(m) * bin_ms / 1000.0

# power-off/on steps from the bins
off = I_mean < 0.002
on_idx = None
if off.any():
    last_off = np.flatnonzero(off)[-1]
    on_idx = last_off + 1
t_on = bt[on_idx] if on_idx is not None else None

# poll clusters: 100 ms-smoothed current above 70 mA, merged across 3 s gaps
w = int(100 / bin_ms)
sm = np.convolve(I_mean, np.ones(w) / w, mode="same")
hot = sm > 0.070
edges = np.flatnonzero(np.diff(hot.astype(np.int8))) + 1
if hot[0]:
    edges = np.r_[0, edges]
if hot[-1]:
    edges = np.r_[edges, m]
segs = list(zip(edges[0::2], edges[1::2]))
clusters = []
for a, b in segs:
    if clusters and a - clusters[-1][1] < 3000 / bin_ms:
        clusters[-1][1] = b
    else:
        clusters.append([a, b])
clusters = [(bt[a], bt[min(b, m - 1)]) for a, b in clusters]

# beacon wakes: 1 ms bins > 80 mA, short (<120 ms), outside clusters and boot
above = I_mean > 0.080
e = np.flatnonzero(np.diff(above.astype(np.int8))) + 1
starts = e[0::2] if not above[0] else e[1::2]
wake_t = []
for s in starts:
    t = bt[s]
    if t_on is not None and t < t_on + 120:
        continue
    if any(a - 1 < t < b + 2 for a, b in clusters):
        continue
    wake_t.append(t)
wake_t = np.array(wake_t)

# ensemble of wakes at full rate, aligned on the first raw sample > 80 mA
pre, post = int(0.010 * FS), int(0.120 * FS)
ens = []
for t in wake_t[:: max(1, len(wake_t) // 400)]:
    a = int((t - 0.003) * FS)
    seg = np.asarray(i_all[a:a + int(0.01 * FS)])
    j = np.flatnonzero(seg > 0.080)
    if not len(j):
        continue
    c = a + j[0]
    if c - pre < 0 or c + post > n:
        continue
    ens.append(np.asarray(i_all[c - pre:c + post], np.float32))
ens = np.array(ens)
q_wake = []
for t in wake_t:
    a, b = int((t - 0.005) * FS), int((t + 0.080) * FS)
    q_wake.append(float(np.asarray(i_all[a:b], np.float64).sum() / FS))

np.savez_compressed(tag + ".red.npz", bin_ms=bin_ms, fs=FS, n=n, t_sample0=t_sample0,
                    I_mean=I_mean, I_min=I_min, I_max=I_max, V_mean=V_mean, V_min=V_min,
                    t_on=np.nan if t_on is None else t_on,
                    clusters=np.array(clusters), wake_t=wake_t, q_wake=np.array(q_wake),
                    ens_mean=ens.mean(0) if len(ens) else [], ens_p10=np.percentile(ens, 10, 0) if len(ens) else [],
                    ens_p50=np.percentile(ens, 50, 0) if len(ens) else [], ens_p90=np.percentile(ens, 90, 0) if len(ens) else [],
                    ens_pre=pre, ens_count=len(ens))


def window(name, t0, t1):
    a, b = max(0, int(t0 * FS)), min(n, int(t1 * FS))
    np.savez_compressed(f"{tag}.win_{name}.npz", t0=a / FS, fs=FS,
                        v=np.asarray(v_all[a:b], np.float32), i=np.asarray(i_all[a:b], np.float32))


if t_on is not None:
    window("boot", t_on - 1, t_on + 70)
for j, (a, b) in enumerate(clusters):
    if t_on is not None and a < t_on + 70:
        continue
    window(f"poll{j:02d}", a - 1, min(b + 2, a + 15))

print(f"n={n} fs={FS} dur={n / FS:.1f}s t_sample0={t_sample0:.3f} t_on={t_on}")
print(f"I mean {I_mean.mean() * 1e3:.2f} mA, clusters {len(clusters)}, wakes {len(wake_t)}, ens {len(ens)}")
for a, b in clusters:
    sel = (bt >= a) & (bt < b)
    print(f"  cluster {a:9.2f}-{b:9.2f}s dur {b - a:6.2f}s Q {I_mean[sel].sum() * bin_ms:8.1f} mC")
