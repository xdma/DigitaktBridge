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
TONVERK_PAIRS = [0, 9, 10, 11, 12, 17, 18, 19, 20]   # Main, Bus 1-4, Send 1-3, Input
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
    # (FX has Chorus three times: for the Digitakt II's layout, a first Digitone, a Tonverk)
    want = [index.get(n, -1) for n in KNOBS[name] for _ in range(3 if n == "Chorus" else 1)]
    check(knobs == want, "%s: knobs %s" % (name, ", ".join(KNOBS[name])))
    buttons = [e for e in comps if e["componentData"]["type"] == "Button"]
    labels = [e for e in comps if e["componentData"]["type"] == "Label"]
    over = [l["componentData"]["name"] for l in labels for b in buttons
            if overlap(rect(l["bounds"]["bounds"]), rect(b["bounds"]["bounds"]))]
    check(not over, "%s: no label over a button %s" % (name, over or ""))
    if name == "MAIN":
        bound = sorted(bound_param(b) for b in buttons)
        want = sorted(list(range(index["Src Main"], index["Src Input"] + 1)) +
                      [index["Src Main"], index["Src Input"]] +
                      list(range(index["Src Main"] + 1, index["Src Main"] + 9)) +
                      list(range(index["Pick Main"] + 1, index["Pick Main"] + 9)) +
                      list(range(index["Pick Main"], index["Pick Input"] + 1)) +
                      [index[first] + s for first in ("Src Main", "Pick Main") for s in TONVERK_PAIRS] +
                      [index["Pick Main"], index["Pick Input"], index["Read"], index["Global"],
                       index["Rec"], index["Rec All"], index["Rec Int"], index["Rec Pool"], index["Build"], index["Create"], index["Device"]])
        check(bound == want, "MAIN: 21 source pads and 21 picks (and again what a small model, a Rytm or a Tonverk has elsewhere), Read, "
                             "Global, Rec, Rec All, Rec Int, Rec Pool, Build, Create, Device as buttons")
        lines = sorted(bound_param(l) for l in labels)
        check(lines == sorted([index["Status"], index["Sample"], index["Rec Line"]]), "MAIN: the status, sample and REC lines")
        at = {bound_param(b): rect(b["bounds"]["bounds"]) for b in buttons}
        panel = (36, 354, 1124, 92)
        inside = lambda r: panel[0] < r[0] and r[0] + r[2] < panel[0] + panel[2] and panel[1] < r[1] and r[1] + r[3] < panel[1] + panel[3]
        rl = [rect(l["bounds"]["bounds"]) for l in labels if bound_param(l) == index["Rec Line"]]
        group = [at.get(index["Rec"]), at.get(index["Rec All"]), at.get(index["Rec Int"])] + rl
        check(all(r and inside(r) for r in group) and len(rl) == 1,
              "MAIN: REC, ALL, the drive switch and the REC line inside the RECORD frame")
        check(group[0][0] < group[1][0] < group[2][0] < rl[0][0] if all(group) and rl else False,
              "MAIN: in order REC, ALL, drive, REC line")
        drive = [b for b in buttons if bound_param(b) == index["Rec Int"]]
        check(len(drive) == 1 and drive[0]["componentData"]["data"]["onImage"] == "sw_drive_int.png" and
              drive[0]["componentData"]["data"]["offImage"] == "sw_drive_ext.png", "MAIN: the drive switch shows DRIVE INT / DRIVE EXT")
        rec_params = {index["Rec"], index["Rec All"], index["Rec Int"], index["Rec Pool"], index["Rec Line"]}
        mine = [e for e in comps[1:] if bound_param(e) in rec_params]
        rest = [e for e in comps[1:] if e not in mine]
        clash = [(m["componentData"]["name"], o["componentData"]["name"]) for m in mine for o in rest + mine
                 if o is not m and overlap(rect(m["bounds"]["bounds"]), rect(o["bounds"]["bounds"]))]
        check(not clash, "MAIN: REC, ALL, INT and the REC line overlap nothing %s" % (clash or ""))
    else:
        check(not buttons, "%s: no buttons" % name)

# a first Digitakt: hidden by Model (DT2-only entries) or shown only with it (the LFO3 note)
model = index.get("Model", -1)
DT2_ONLY = "IndexedEnabling/0/2/Parameter %d" % model
DT1_ONLY = "IndexedEnabling/1/2/Parameter %d" % model
check(model >= 0, "Model parameter exists")
# a Tonverk without a MIDI port: what sends MIDI hidden by Audio Only, each knob page's note shown with it
audio = index.get("Audio Only", -1)
WITH_MIDI = "IndexedEnabling/0/2/Parameter %d" % audio
AUDIO_ONLY = "IndexedEnabling/1/2/Parameter %d" % audio
check(audio >= 0, "Audio Only parameter exists")
# an Analog Rytm (Rytm 1, Model 1 too): pads 1-8 named after its outputs, what only it lacks hidden
rytm = index.get("Rytm", -1)
NOT_RYTM = "IndexedEnabling/0/2/Parameter %d" % rytm
RYTM_ONLY = "IndexedEnabling/1/2/Parameter %d" % rytm
check(rytm >= 0, "Rytm parameter exists")
# a first Digitone (Digitone 1, Model 1 too): 4 tracks, a chorus send, no SRC controls, no READ
dn1 = index.get("Digitone", -1)
NOT_DN1 = "IndexedEnabling/0/2/Parameter %d" % dn1
DN1_ONLY = "IndexedEnabling/1/2/Parameter %d" % dn1
check(dn1 >= 0, "Digitone parameter exists")
# a Tonverk (Tonverk 1, Model 1 too): 8 tracks, 4 buses, 3 sends; a Digitone II (Digitone II 1, Model 0): the Digitakt II's pads
tv = index.get("Tonverk", -1)
NOT_TV = "IndexedEnabling/0/2/Parameter %d" % tv
TV_ONLY = "IndexedEnabling/1/2/Parameter %d" % tv
dn2 = index.get("Digitone II", -1)
NOT_DN2 = "IndexedEnabling/0/2/Parameter %d" % dn2
DN2_ONLY = "IndexedEnabling/1/2/Parameter %d" % dn2
check(tv >= 0 and dn2 >= 0, "Tonverk and Digitone II parameters exist")
# build mode (mpc_link.h): the source pads and READ shown at Build 0, the picks and CREATE at Build 1
build = index.get("Build", -1)
NORMAL = "IndexedEnabling/0/2/Parameter %d" % build
BUILDING = "IndexedEnabling/1/2/Parameter %d" % build
check(build >= 0, "Build parameter exists")
# several devices (units.h): DEVICE shown at Devices 1 only
devices = index.get("Devices", -1)
SEVERAL = "IndexedEnabling/1/2/Parameter %d" % devices
check(devices >= 0, "Devices parameter exists")


def handles(entry):
    return entry["bounds"].get("additionalInvalidatingHandles", [])


by_tab = {t["tabName"]: t["componentDefinition"]["componentsData"] for t in tabs}
main_btns = [e for e in by_tab["MAIN"] if e["componentData"]["type"] == "Button"]
twice = (index["Src Main"], index["Src Input"])
twice = twice + (index["Pick Main"], index["Pick Input"])
main_btn = {bound_param(e): e for e in main_btns if bound_param(e) not in twice and RYTM_ONLY not in handles(e) and TV_ONLY not in handles(e)}
for first, mode, what in ((index["Src Main"], NORMAL, "source pads"), (index["Pick Main"], BUILDING, "picks")):
    hidden = [first + t for t in range(9, 17)] + [first + 17, first + 18, first + 19]
    check(all(handles(main_btn[p]) == [DT2_ONLY, mode] for p in hidden),
          "MAIN %s: 9-16, DELAY, REVERB, CHORUS hidden on a DT1" % what)
    check(all(handles(main_btn[first + t]) == [NOT_RYTM] + ([NOT_DN1] if t > 4 else []) + [mode] for t in range(1, 9)),
          "MAIN %s: 1-8 shown on both Digitakts, 1-4 on a Digitone 1" % what)
    named = {bound_param(e): e for e in main_btns if handles(e) == [RYTM_ONLY, mode]}
    check(sorted(named) == [first + t for t in range(1, 9)] and
          all(rect(named[p]["bounds"]["bounds"]) == rect(main_btn[p]["bounds"]["bounds"]) for p in named) and
          all(named[first + t]["componentData"]["data"]["onImage"].endswith("rytm_%d_on.png" % t) for t in range(1, 9)),
          "MAIN %s: on a Rytm, its named pads in 1-8's places" % what)
    pad9 = rect(main_btn[first + 9]["bounds"]["bounds"])
    for pname in (first, first + 20):
        both = [e for e in main_btns if bound_param(e) == pname and TV_ONLY not in handles(e)]
        dt1 = [rect(e["bounds"]["bounds"]) for e in both if handles(e) == [DT1_ONLY, NOT_TV, mode]]
        dt2 = [rect(e["bounds"]["bounds"]) for e in both if handles(e) == [DT2_ONLY, mode]]
        check(len(both) == 2 and len(dt1) == 1 and len(dt2) == 1, "MAIN: %s once per model" % names[pname])
        if dt1 and dt2:
            check(dt1[0][1] == pad9[1] and dt1[0][1] < dt2[0][1], "MAIN: on a DT1, %s moves up to pads 9-16's row" % names[pname])
    dt1_row = sorted(rect(e["bounds"]["bounds"])[0] for e in main_btns if handles(e) == [DT1_ONLY, NOT_TV, mode])
    check(len(dt1_row) == 2 and dt1_row[0] == pad9[0], "MAIN %s: on a DT1, MAIN then INPUT side by side from the left" % what)
    same = [rect(main_btn[first + t]["bounds"]["bounds"]) for t in range(1, 17)]
    check(same == [rect(main_btn[index["Src Main"] + t]["bounds"]["bounds"]) for t in range(1, 17)],
          "MAIN %s: in the source pads' places" % what)
    tvb = {bound_param(e) - first: e for e in main_btns if handles(e) == [TV_ONLY, mode]}
    check(sorted(tvb) == TONVERK_PAIRS, "MAIN %s: a Tonverk's MAIN, buses, sends and INPUT" % what)
    stem = {0: "main", 9: "bus1", 10: "bus2", 11: "bus3", 12: "bus4", 17: "send1", 18: "send2", 19: "send3", 20: "input"}
    check(all(tvb[s]["componentData"]["data"]["onImage"].endswith("bus_%s_on.png" % stem[s]) for s in tvb), "MAIN %s: each with its own caption" % what)
    r_tv = {s: rect(e["bounds"]["bounds"]) for s, e in tvb.items()}
    check([r_tv[s][1] for s in (9, 10, 11, 12)] == [pad9[1]] * 4 and r_tv[9][0] == pad9[0] and
          r_tv[12][0] + r_tv[12][2] == same[7][0] + same[7][2], "MAIN %s: a Tonverk's buses fill the row under pads 1-8" % what)
kept = [index["Rec"], index["Rec All"], index["Rec Int"], index["Rec Pool"], index["Build"], index["Global"]]
check(all(handles(main_btn[p]) == [] for p in kept), "MAIN: REC, ALL, INT, POOL, BUILD, GLOBAL always shown")
check(handles(main_btn[index["Read"]]) == [WITH_MIDI, NOT_RYTM, NOT_DN1, NOT_TV, NOT_DN2, NORMAL], "MAIN: READ only where there are sample names, not in build mode")
check(handles(main_btn[index["Create"]]) == [BUILDING] and
      rect(main_btn[index["Create"]]["bounds"]["bounds"]) == rect(main_btn[index["Read"]]["bounds"]["bounds"]),
      "MAIN: CREATE in READ's place, only in build mode")
device_btn = main_btn[index["Device"]]
r, above = rect(device_btn["bounds"]["bounds"]), rect(main_btn[index["Read"]]["bounds"]["bounds"])
check(handles(device_btn) == [SEVERAL, NORMAL] and r[0] == above[0] and r[2:] == above[2:] and r[1] + r[3] + 12 == above[1],
      "MAIN: DEVICE over READ, only with another device to switch to and not in build mode")
clash = [e["componentData"]["name"] for e in by_tab["MAIN"][1:] if e is not device_btn and overlap(r, rect(e["bounds"]["bounds"]))]
check(not clash, "MAIN: DEVICE overlaps nothing %s" % (clash or ""))
check(devices not in [bound_param(e) for comps in by_tab.values() for e in comps], "Devices shown nowhere")


def slot(tab, pname):
    return next(e for e in by_tab[tab] if e["componentData"]["type"] in defs and bound_param(e) == index[pname])


chorus = [e for e in by_tab["FX"] if e["componentData"]["type"] in defs and bound_param(e) == index["Chorus"]]
check([handles(e) for e in chorus] == [[DT2_ONLY, WITH_MIDI], [DN1_ONLY, WITH_MIDI], [TV_ONLY, WITH_MIDI]] and
      len({e["bounds"]["bounds"] for e in chorus}) == 1, "FX: Chorus also on a Digitone 1 and a Tonverk (Send 3), in the same place")
check(handles(slot("FX", "Chorus")) == [DT2_ONLY, WITH_MIDI] and
      all(handles(slot("FX", n)) == [WITH_MIDI] for n in ("Delay", "Reverb", "Drive")),
      "FX: only Chorus hidden on a DT1, all hidden without a MIDI port")
check(all(handles(slot("LFO3", n)) == [DT2_ONLY, NOT_DN2, WITH_MIDI] for n in KNOBS["LFO3"]), "LFO3: its knobs hidden on a DT1 and a Digitone II")
check(all(handles(slot("MAIN", n)) == [] for n in ("Volume", "Extra")) and
      handles(slot("MAIN", "MIDI")) == [WITH_MIDI] and handles(slot("MAIN", "Transpose")) == [NOT_RYTM, WITH_MIDI],
      "MAIN: Volume and Extra always shown, Transpose and MIDI hidden without a MIDI port, Transpose on a Rytm")
knob_pages = [t for t in KNOBS if t not in ("MAIN", "LFO3", "FX")]
check(all(handles(slot(t, n)) == ([NOT_RYTM] if t == "LFO2" or n == "LFO1 Dst" else []) +
          ([NOT_DN1] if t == "SRC" or n in ("LFO1 Dst", "LFO2 Dst") else []) +
          ([NOT_TV] if n in ("Start", "Length", "LFO1 Dst", "LFO1 Wav", "LFO2 Dst", "LFO2 Wav") else []) +
          ([NOT_DN2] if t == "SRC" or n in ("LFO1 Dst", "LFO2 Dst") else []) + [WITH_MIDI]
          for t in knob_pages for n in KNOBS[t]),
      "SRC, FLTR, AMP, LFO1, LFO2: knobs hidden without a MIDI port and where the device lacks them")
dnotes = [(t, handles(e)) for t, comps in by_tab.items() for e in comps if bound_param(e) == dn1]
check(dnotes == [("SRC", [DN1_ONLY])], "SRC: the Digitone note, shown only on a Digitone 1; Digitone bound nowhere else")
d2notes = [(t, handles(e)) for t, comps in by_tab.items() for e in comps if bound_param(e) == dn2]
check(d2notes == [("SRC", [DN2_ONLY]), ("LFO3", [DN2_ONLY])], "SRC, LFO3: the Digitone II note, shown only on one; Digitone II bound nowhere else")
check(tv not in [bound_param(e) for comps in by_tab.values() for e in comps], "Tonverk shown nowhere")
rnotes = [(t, handles(e)) for t, comps in by_tab.items() for e in comps if bound_param(e) == rytm]
check(rnotes == [("LFO2", [RYTM_ONLY])], "LFO2: the Rytm note, shown only on a Rytm; Rytm bound nowhere else")
for t in KNOBS:
    anotes = [e for e in by_tab[t] if e["componentData"]["type"] == "Label" and bound_param(e) == audio]
    want = 0 if t == "MAIN" else 1
    check(len(anotes) == want and all(e["componentData"]["data"]["type"] == "Value" and handles(e) == [AUDIO_ONLY]
                                      for e in anotes), "%s: %s" % (t, "no Audio Only note" if t == "MAIN"
                                                                    else "the Audio Only note, shown only without a MIDI port"))
check(all(audio not in q.values() for q in [m["Q-Links"] for m in ql["Screen Mode Q-Links"]["map"]] + [ql["Program Mode Q-Links"]]),
      "no Q-Link on Audio Only")
notes = [e for e in by_tab["LFO3"] if e["componentData"]["type"] == "Label" and bound_param(e) == model]
check(len(notes) == 1 and notes[0]["componentData"]["data"]["type"] == "Value" and handles(notes[0]) == [DT1_ONLY, WITH_MIDI],
      "LFO3: the Model note, shown only on a small model, never over the Audio Only note")
others = [e for t, comps in by_tab.items() if t != "LFO3" for e in comps if bound_param(e) == model]
check(not others, "Model shown nowhere else")
V2_KEYS = ["version", "acceptsHWFocus", "showWhenDataModelInvalid", "whenVisible", "boundsType", "bounds",
           "additionalInvalidatingHandles"]
v2 = [e["bounds"] for e in entries if "additionalInvalidatingHandles" in e["bounds"]]
check(v2 and all(b["version"] == 2 and list(b.keys()) == V2_KEYS for b in v2), "conditional bounds: version 2, key order")
qmaps = [m["Q-Links"] for m in ql["Screen Mode Q-Links"]["map"]] + [ql["Program Mode Q-Links"]]
check(all(model not in q.values() and rytm not in q.values() and not {dn1, tv, dn2} & set(q.values()) for q in qmaps), "no Q-Link on the skin's flags")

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
