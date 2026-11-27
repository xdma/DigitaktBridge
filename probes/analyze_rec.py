"""Analyze a dtrec capture: per-track levels, distinctness, dropouts; split into stereo WAVs.

Usage: python analyze_rec.py rec.wav [outdir]
"""
import os
import struct
import sys
import wave

import numpy as np

path = sys.argv[1]
outdir = sys.argv[2] if len(sys.argv) > 2 else os.path.dirname(path)
raw = open(path, 'rb').read()
ch = struct.unpack('<H', raw[22:24])[0]
sr = struct.unpack('<I', raw[24:28])[0]
data = np.frombuffer(raw[44:], dtype='<f4').reshape(-1, ch)
print(f"{data.shape[0]} frames, {ch} ch, {sr} Hz, {data.shape[0] / sr:.2f} s")

if ch == 12:
    # A Digitakt (1): Main L/R, Track 1-8 mono, Input L/R. Mono tracks are shown as pairs (L = R).
    names = ["Main"] + [f"Track{t:02d}" for t in range(1, 9)] + ["Input"]
    cols = [(0, 1)] + [(2 + t, 2 + t) for t in range(8)] + [(10, 11)]
else:
    names = ["Main"] + [f"Track{t:02d}" for t in range(1, 17)] + ["Delay", "Reverb", "Chorus", "Input"]
    cols = [(2 * i, 2 * i + 1) for i in range(len(names))]
pairs = {n: data[:, list(c)] for n, c in zip(names, cols)}


def dbfs(x):
    return 20 * np.log10(max(float(x), 1e-12))


# Levels: what DT Track plays at Volume 0 dB before any make-up gain.
print("levels (dBFS):      peak     rms")
for n, x in pairs.items():
    if np.abs(x).max() > 1e-4:
        print(f"  {n:8s}        {dbfs(np.abs(x).max()):7.1f} {dbfs(np.sqrt((x ** 2).mean())):7.1f}")
_tr = [pairs[n] for n in names if n.startswith("Track") and np.abs(pairs[n]).max() > 1e-4]
if _tr:
    _sum = sum(_tr)
    print(f"  sum of tracks   {dbfs(np.abs(_sum).max()):7.1f} {dbfs(np.sqrt((_sum ** 2).mean())):7.1f}")

active = [n for n, x in pairs.items() if np.abs(x).max() > 1e-4]
print("active:", active)

# Distinctness: correlation of mono sums between active tracks.
tracks = [n for n in active if n.startswith("Track")]
mono = {n: pairs[n].mean(axis=1) for n in tracks}
worst = (0.0, None)
for a in range(len(tracks)):
    for b in range(a + 1, len(tracks)):
        c = abs(np.corrcoef(mono[tracks[a]], mono[tracks[b]])[0, 1])
        if c > worst[0]:
            worst = (c, (tracks[a], tracks[b]))
print(f"max |correlation| between active tracks: {worst[0]:.3f} {worst[1]}")

# Does Main equal the sum of tracks + FX returns?
s = sum(pairs[n] for n in active if n != "Main")
resid = pairs["Main"] - s
print(f"Main rms {np.sqrt((pairs['Main'] ** 2).mean()):.4f}, "
      f"residual (Main - sum of the rest) rms {np.sqrt((resid ** 2).mean()):.4f}")

# Dropout / glitch check: runs of exact zeros inside Main, and big sample jumps.
m = pairs["Main"][:, 0]
zero = np.concatenate(([0], (m == 0).astype(np.int8), [0]))
edges = np.flatnonzero(np.diff(zero))
runs = edges[1::2] - edges[0::2]
print("longest exact-zero run in Main L:", int(runs.max()) if len(runs) else 0, "frames")
d = np.abs(np.diff(m))
print(f"max |step| in Main L: {d.max():.3f} (p99.99 {np.quantile(d, 0.9999):.3f})")

os.makedirs(outdir, exist_ok=True)
for n in active:
    x = np.clip(pairs[n], -1, 1)
    pcm = (x * 32767).astype('<i2')
    with wave.open(os.path.join(outdir, f"{n}.wav"), 'wb') as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(sr)
        w.writeframes(pcm.tobytes())
print("wrote", len(active), "stereo files to", outdir)
