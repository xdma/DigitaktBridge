#!/usr/bin/env python3
"""test_make_views.py - the picture strips match views.h and stay within what the MPC renders.

Run: python3 tools/test_make_views.py  (prints "all passed" or the failures; exit code 1 on failure)
"""
import importlib.util
import os
import struct
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("make_views", os.path.join(HERE, "make_views.py"))
mv = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mv)

failures = []


def check(ok, what):
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok:
        failures.append(what)


def png_size(path):
    with open(path, "rb") as f:
        head = f.read(24)
    return struct.unpack(">II", head[16:24])


K = mv.read_constants()
expected_frames = {
    "view_src_window.png": K["kSrcStartSteps"] * K["kSrcLengthSteps"],
    "view_fltr_curve.png": K["kFltrFreqSteps"] * K["kFltrResoSteps"],
    "view_fltr_env.png": K["kFenvDepthLevels"] * K["kFenvDecaySteps"],
    "view_lfo.png": K["kLfoWaves"] * K["kLfoDepthLevels"] * K["kLfoSpeedSteps"],
}

with tempfile.TemporaryDirectory() as out:
    mv.generate(out)
    for name, (w, fh, n) in mv.STRIPS.items():
        path = os.path.join(out, name)
        check(os.path.isfile(path) and png_size(path) == (w, fh * n), "%s is %d x %d" % (name, w, fh * n))
        check(fh * n <= mv.MAX_STRIP_PX, "%s within %d px" % (name, mv.MAX_STRIP_PX))
    for name, n in expected_frames.items():
        check(mv.STRIPS[name][2] == n, "%s has the %d frames views.h computes" % (name, n))
    # Memory: the MPC decodes every strip once for all instances, ~3 bytes a pixel in shared memory
    # (211 MB measured for 211 MB computed, feasibility step 10); Dima's budget is about 120 MB.
    decoded = sum(w * fh * n * 3 for w, fh, n in mv.STRIPS.values())
    check(decoded <= mv.MEMORY_BUDGET_BYTES, "all strips decode to %.0f MB (budget %.0f MB)" % (
        decoded / 1e6, getattr(mv, "MEMORY_BUDGET_BYTES", 0) / 1e6))
    first = open(os.path.join(out, "view_fx_drive.png"), "rb").read()
    mv.generate(out, ["view_fx_drive.png"])
    check(open(os.path.join(out, "view_fx_drive.png"), "rb").read() == first, "two runs give identical bytes")

print("%d FAILED" % len(failures) if failures else "all passed")
sys.exit(1 if failures else 0)
