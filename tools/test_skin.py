#!/usr/bin/env python3
"""test_skin.py - DT Track's committed skin (plugins/DTTrack/skins) has the section pages, their pictures
and their Q-Link banks, and every binding points at a real parameter.

Run after a build (it reads plugins/DTTrack/build/params.json): python3 tools/test_skin.py
"""
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SKINS = os.path.join(ROOT, "plugins", "DTTrack", "skins")
failures = []


def check(ok, what):
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok:
        failures.append(what)


params = json.load(open(os.path.join(ROOT, "plugins", "DTTrack", "build", "params.json")))
plist = params["params"] if isinstance(params, dict) and "params" in params else params
index = {p["name"]: i for i, p in enumerate(plist)}
tui_text = open(os.path.join(SKINS, "TUI.json")).read()
tui = json.loads(tui_text)
ql = json.load(open(os.path.join(SKINS, "Q-Links.json")))
tabs = tui["pageData"]["tabs"]

PAGES = {
    "SRC": (["Tune", "Start", "Length", "Level"], {"view_src_wave.png", "view_src_window.png"}),
    "FLTR": (["Freq", "Reso", "Env Depth", "F.Decay"], {"view_fltr_curve.png", "view_fltr_env.png"}),
    "AMP": (["Attack", "Decay", "Pan", "Amp Vol"], {"view_amp_pan.png", "view_amp_vol.png"}),
    "FX": (["Delay", "Reverb", "Chorus", "Drive"], {"view_fx_bar.png", "view_fx_drive.png"}),
    "LFO1": (["LFO1 Spd", "LFO1 Dep", "LFO1 Dst", "LFO1 Wav"], {"view_lfo.png"}),
    "LFO2": (["LFO2 Spd", "LFO2 Dep", "LFO2 Dst", "LFO2 Wav"], {"view_lfo.png"}),
    "LFO3": (["LFO3 Spd", "LFO3 Dep", "LFO3 Dst", "LFO3 Wav"], {"view_lfo.png"}),
}

names = [t["tabName"] for t in tabs]
check(names == ["MAIN", "SRC", "FLTR", "AMP", "FX", "LFO1", "LFO2", "LFO3"], "tabs: %s" % names)

for ti, tab in enumerate(tabs):
    name = tab["tabName"]
    if name not in PAGES:
        continue
    knobs, images = PAGES[name]
    comps = tab["componentDefinition"]["componentsData"]
    used = set()
    for c in comps:
        used.update(re.findall(r'"image": "([^"]+\.png)"', json.dumps(c)))
    check(images <= used, "%s shows %s" % (name, sorted(images)))
    entry = ql["Screen Mode Q-Links"]["map"][ti]
    bank = [entry["Q-Links"]["Q-Link %d" % q] for q in (1, 2, 3, 4)]
    check(bank == [index.get(k, -2) for k in knobs], "%s: Q-Links 1-4 are %s" % (name, knobs))
    check(entry["Bank Direction"] == "RowTopDown", "%s: banks RowTopDown" % name)

amp = json.dumps([t for t in tabs if t["tabName"] == "AMP"])
check('"type": "Envelope"' in amp, "AMP has the native Envelope")

bound = [int(n) for n in re.findall(r'"Parameter (\d+)"', tui_text)]
check(bound and max(bound) < len(plist), "every binding is a real parameter (max %d of %d)" % (max(bound), len(plist)))
for img in set(re.findall(r'"image": "([^"]+)"', tui_text)):
    check(os.path.isfile(os.path.join(SKINS, img)), "image %s exists" % img)
check(re.search(r'"version": 1,\s*"componentData"', tui_text) is None, "every component entry is version 2")

print("%d FAILED" % len(failures) if failures else "all passed")
sys.exit(1 if failures else 0)
