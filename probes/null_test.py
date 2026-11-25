"""Null test for a dthost recording: are instances on the same Source sample-aligned?

Run dthost with two or more instances on the same Source, e.g.
    ./dthost dt-track-arm64.so 10 1,1 128 null.wav
then on the Mac:
    python3 probes/null_test.py null.wav [skip_seconds]

Compares every instance's left channel with the first instance's, after skip_seconds
(default 1 s of start-up). Prints the largest difference and, if they differ, the lag
(in host samples) that lines them up best. Standard library only.
"""
import array
import struct
import sys


def read_float_wav(path):
    raw = open(path, 'rb').read()
    ch = struct.unpack('<H', raw[22:24])[0]
    sr = struct.unpack('<I', raw[24:28])[0]
    data_at = raw.find(b'data')
    size = struct.unpack('<I', raw[data_at + 4:data_at + 8])[0]
    samples = array.array('f')
    samples.frombytes(raw[data_at + 8:data_at + 8 + size])
    return ch, sr, samples


def best_lag(a, b, max_lag=512):
    """Lag of b against a (b[i + lag] ~ a[i]) with the smallest squared error."""
    n = len(a) - 2 * max_lag
    best = (float('inf'), 0)
    for lag in range(-max_lag, max_lag + 1):
        err = 0.0
        for i in range(max_lag, max_lag + n, 7):
            d = a[i] - b[i + lag]
            err += d * d
        if err < best[0]:
            best = (err, lag)
    return best[1]


def main():
    path = sys.argv[1]
    skip = float(sys.argv[2]) if len(sys.argv) > 2 else 1.0
    ch, sr, s = read_float_wav(path)
    frames = len(s) // ch
    start = int(skip * sr)
    print(f"{frames} frames, {ch} channels, {sr} Hz; comparing from {skip:.2f} s")
    ref = [s[i * ch] for i in range(start, frames)]
    peak = max(abs(x) for x in ref) if ref else 0.0
    print(f"instance 1 peak {peak:.4f}" + ("  (SILENT: is the Digitakt playing that track?)" if peak < 1e-4 else ""))
    ok = True
    for inst in range(1, ch // 2):
        other = [s[i * ch + 2 * inst] for i in range(start, frames)]
        diff = max(abs(x - y) for x, y in zip(ref, other))
        if diff == 0.0:
            print(f"instance {inst + 1}: identical to instance 1 (null)")
            continue
        ok = False
        window = min(len(ref), int(sr))   # one second is plenty for the lag
        lag = best_lag(ref[:window], other[:window])
        print(f"instance {inst + 1}: max difference {diff:.6f}, best lag {lag} host samples")
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
