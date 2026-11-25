#!/usr/bin/env python3
"""test_skin.py - DT Track's committed skin (plugins/DTTrack/skins) against what the MPC needs and what the
design says: eight tabs, every binding on the intended parameter, the source pads on MAIN, no fixed-text
labels (the MPC does not draw them), no label over a button (it swallows the touch), images at the size the
MPC draws them (it does not scale), one Q-Link bank per tab, and a small memory budget.

Run after a build (it reads plugins/DTTrack/build/params.json): python3 tools/test_skin.py
"""
import json
import os
import re
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SKINS = os.path.join(ROOT, "plugins", "DTTrack", "skins")
MEMORY_BUDGET = 45_000_000   # decoded RGBA bytes of every image (spec: under 45 MB)
TABS = ["MAIN", "SRC", "FLTR", "AMP", "FX", "LFO1", "LFO2", "LFO3"]
KNOBS = {
    "MAIN": ["Volume", "Extra", "Transpose", "MIDI"],
    "SRC": ["Tune", "Start", "Length", "Level"],
    "FLTR": ["Freq", "Reso", "Env Depth", "F.Decay"],
    "AMP": ["Attack", "Decay", "Pan", "Amp Vol"],
    "FX": ["Delay", "Reverb", "Chorus", "Drive"],
    "LFO1": ["LFO1 Spd", "LFO1 Dep", "LFO1 Dst", "LFO1 Wav"],
    "LFO2": ["LFO2 Spd", "LFO2 Dep", "LFO2 Dst", "LFO2 Wav"],
    "LFO3": ["LFO3 Spd", "LFO3 Dep", "LFO3 Dst", "LFO3 Wav"],
}
failures = []


def check(ok, what):
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok:
        failures.append(what)


def png_size(path):
    with open(path, "rb") as f:
        head = f.read(24)
    return struct.unpack(">II", head[16:24])


def rect(bounds):
    x, y, w, h = (float(v) for v in re.split(r"[ ,;\t\n]+", bounds.strip()))
    return x, y, w, h


def overlap(a, b):
    return a[0] < b[0] + b[2] and b[0] < a[0] + a[2] and a[1] < b[1] + b[3] and b[1] < a[1] + a[3]


def walk(node, fn):
    if isinstance(node, dict):
        fn(node)
        for v in node.values():
            walk(v, fn)
    elif isinstance(node, list):
        for v in node:
            walk(v, fn)


params = json.load(open(os.path.join(ROOT, "plugins", "DTTrack", "build", "params.json")))
plist = params["params"] if isinstance(params, dict) and "params" in params else params
names = [p["name"] for p in plist]
index = {n: i for i, n in enumerate(names)}
check(len(index) == len(names), "parameter names are unique")
tui_text = open(os.path.join(SKINS, "TUI.json")).read()
tui = json.loads(tui_text)
ql = json.load(open(os.path.join(SKINS, "Q-Links.json")))
page = tui["pageData"]
tabs = page["tabs"]
defs = {d["key"]: d["value"] for d in page["componentDefinitions"]["localComponentDefinitions"]}

check([t["tabName"] for t in tabs] == TABS, "tabs: " + ", ".join(TABS))

# every component entry is version 2 (version 1 gave a grey screen on the device)
entries = []
walk(tui, lambda n: entries.append(n) if "componentData" in n and "bounds" in n else None)
check(entries and all(e.get("version") == 2 for e in entries), "every component entry is version 2 (%d)" % len(entries))

# bindings in range
refs = [int(m) for m in re.findall(r'"Parameter (\d+)"', tui_text)]
check(refs and max(refs) < len(names), "every Parameter N is a real parameter")
check('"type": "Text"' not in tui_text and '"type":"Text"' not in tui_text, "no fixed-text Label (the MPC does not draw them)")


def bound_param(entry):
    m = entry["handle remapping"]["map"]
    return int(m[0]["value"].split()[1]) if m else None


for tab in tabs:
    name = tab["tabName"]
    comps = tab["componentDefinition"]["componentsData"]
    first = comps[0]["componentData"]
    bg = first["data"].get("image", "") if first["type"] == "Image" else ""
    ok = bool(bg) and os.path.isfile(os.path.join(SKINS, bg)) and png_size(os.path.join(SKINS, bg)) == (1280, 628)
    check(ok and comps[0]["bounds"]["bounds"] == "0 0 1280 628", "%s: a 1280 x 628 background first" % name)
    knobs = [bound_param(e) for e in comps if e["componentData"]["type"] in defs and
             any(c["componentData"]["type"] == "Knob" for c in defs[e["componentData"]["type"]]["componentsData"])]
    want = [index.get(n, -1) for n in KNOBS[name]]
    check(knobs == want, "%s: knobs %s" % (name, ", ".join(KNOBS[name])))
    buttons = [e for e in comps if e["componentData"]["type"] == "Button"]
    labels = [e for e in comps if e["componentData"]["type"] == "Label"]
    over = [l["componentData"]["name"] for l in labels for b in buttons
            if overlap(rect(l["bounds"]["bounds"]), rect(b["bounds"]["bounds"]))]
    check(not over, "%s: no label over a button %s" % (name, over or ""))
    if name == "MAIN":
        bound = sorted(bound_param(b) for b in buttons)
        want = sorted(list(range(index["Src Main"], index["Src Input"] + 1)) + [index["Mute"], index["Read"]])
        check(bound == want, "MAIN: 21 source pads, Mute and Read as buttons")
        lines = sorted(bound_param(l) for l in labels)
        check(lines == sorted([index["Status"], index["Sample"]]), "MAIN: the status and sample lines")
    else:
        check(not buttons, "%s: no buttons" % name)

# images: all present, memory budget
images = set(re.findall(r'"(?:image|filmStrip|onImage|offImage|foregroundImage|backgroundImage)": "([^"]+)"', tui_text))
missing = [i for i in images if not os.path.isfile(os.path.join(SKINS, i))]
check(not missing, "every referenced image exists %s" % (missing or ""))
memory = 0
for f in os.listdir(SKINS):
    if f.endswith(".png"):
        w, h = png_size(os.path.join(SKINS, f))
        memory += w * h * 4
check(memory < MEMORY_BUDGET, "decoded images %.1f MB < %.0f MB" % (memory / 1e6, MEMORY_BUDGET / 1e6))
unused = [f for f in os.listdir(SKINS) if f.endswith(".png") and f not in images]
check(not unused, "no unused images %s" % (unused or ""))

# Q-Links: one bank of four per tab, the bottom row's knobs
banks = {m["Tab"]: m for m in ql["Screen Mode Q-Links"]["map"]}
for n, name in enumerate(TABS, 1):
    m = banks.get(n)
    got = [m["Q-Links"]["Q-Link %d" % i] for i in range(1, 17)] if m else []
    check(got == [index[k] for k in KNOBS[name]] + [-1] * 12, "%s: Q-Links 1-4 turn its knobs" % name)
check(ql["Program Mode Q-Links"]["Q-Link 2"] == index["MIDI"], "Program mode: Q-Link 2 is MIDI (not the legacy Source)")

# replacement strings for the choice parameters (the data wheel steps through the names)
repl = {r["key"] for r in page.get("replacementStrings", [])}
choices = ["Source", "MIDI"] + ["LFO%d %s" % (n, k) for n in (1, 2, 3) for k in ("Dst", "Wav")]
check(all("Parameter %d" % index[c] in repl for c in choices), "replacementStrings for " + ", ".join(choices))

print("%d FAILED" % len(failures) if failures else "all passed")
sys.exit(1 if failures else 0)
