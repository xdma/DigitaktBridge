#!/usr/bin/env python3
"""make_skin.py - DT Track's Plugin Skins: the SDK's gen_ui.py output from ui.json, plus two
plain text lines on the MAIN page (connection status and the track's sample name), the pictures above
each section page's knobs (film strips from tools/make_views.py, the native AD envelope on AMP), which
the simple ui.json layout cannot express, and Q-Link banks along the rows instead of the columns. Writes plugins/DTTrack/skins/, which build.py then copies
as is (it skips gen_ui.py when skins/ exists).

Usage (from the repository root, after one build so build/params.json exists):
    python3 tools/make_skin.py

Re-run it whenever ui.json or the parameter list changes, then build again.

For the null-test build (build.py --define DTTRACK_TEST_INVERT=1), which has an extra Invert
parameter, put an Invert switch on MAIN straight into that build's output, leaving skins/ alone:
    python3 tools/make_skin.py --into-build

TUI.json is patched as text: it carries duplicate "version" keys that Python's json module
would drop on a round trip.
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PLUGIN = os.path.join(ROOT, "plugins", "DTTrack")
GEN_UI = os.path.join(ROOT, "deps", "mpc-plugin-sdk", "tools", "gen_ui.py")
sys.path.insert(0, os.path.join(ROOT, "tools"))
import make_views  # noqa: E402  (the picture strips; their sizes place the Image components)

# Q-Link banks run along the rows (gen_ui always makes columns): on a section page the knobs are the
# bottom row, and the MPC opens the bank that has controls (feasibility.md step 9); on MAIN the rows are
# Source..Transpose and Mute/Read. The focus rectangles follow: one per row of the 4 x 4 grid.
BANK_DIRECTION = "RowTopDown"
ROW_BOUNDS = ["8 30 1264 137", "8 181 1264 137", "8 331 1264 137", "8 482 1264 137"]
COLUMN_BOUNDS = ["38 0 248 624", "358 0 248 624", "678 0 248 624", "998 0 248 624"]

# The display parameters' names (DTTrack.cpp) and where their lines go on MAIN (x y w h).
LINES = [
    ("Status", "23 360 1238 60", "ffffffff", 30.0),
    ("Sample", "23 430 1238 60", "ff9a9a9c", 28.0),
]


def label(index, name, bounds, colour, height):
    style = {
        "version": 1,
        "font": {"version": 1, "name": "Titillium Web", "style": "Regular", "height": height},
        "colour": colour,
        "justification": "left verticallyCentred",
        "case": "Original",
    }
    entry = {
        "version": 2,   # a component entry is version 2 (with 1 the MPC shows an empty grey screen)
        "componentData": {
            "version": 1,
            "name": name,
            "type": "Label",
            "data": {"version": 1, "textStyle": style, "type": "Value", "handleName": "Data"},
        },
        "handle remapping": {"version": 1, "map": [{"key": "Data", "value": "Parameter %d" % index}]},
        "bounds": {
            "version": 1,
            "acceptsHWFocus": "No",
            "showWhenDataModelInvalid": "Hide",
            "whenVisible": "Always",
            "boundsType": "Absolute",
            "bounds": bounds,
        },
    }
    return json.dumps(entry)


def entry(name, ctype, data, mapping, bounds, focus="No"):
    return json.dumps({
        "version": 2,
        "componentData": {"version": 1, "name": name, "type": ctype, "data": data},
        "handle remapping": {"version": 1, "map": mapping},
        "bounds": {"version": 1, "acceptsHWFocus": focus, "showWhenDataModelInvalid": "Show",
                   "whenVisible": "Always", "boundsType": "Absolute", "bounds": bounds},
    })


def text_label(name, text, bounds, height=24.0, colour="ff9a9a9c"):
    style = {"version": 1, "font": {"version": 1, "name": "Titillium Web", "style": "Regular", "height": height},
             "colour": colour, "justification": "left verticallyCentred", "case": "Upper Case"}
    return entry(name, "Label", {"version": 1, "textStyle": style, "type": "Text", "handleName": "Data", "text": text},
                 [], bounds)


def value_label(name, param, bounds, height=30.0):
    style = {"version": 1, "font": {"version": 1, "name": "Titillium Web", "style": "Regular", "height": height},
             "colour": "ffffffff", "justification": "left verticallyCentred", "case": "Original"}
    return entry(name, "Label", {"version": 1, "textStyle": style, "type": "Value", "handleName": "Data"},
                 [{"key": "Data", "value": "Parameter %d" % param}], bounds)


def strip(name, image, param, x, y):
    """A film strip (tools/make_views.py) at its native size, its frame picked by parameter `param`."""
    w, fh, n = make_views.STRIPS[image]
    data = {"version": 2, "imageType": "FilmStrip", "colour": "0", "image": image, "numFrames": n, "handleName": "Data"}
    return entry(name, "Image", data, [{"key": "Data", "value": "Parameter %d" % param}], "%d %d %d %d" % (x, y, w, fh))


def amp_envelope(index, bounds):
    env = {
        "version": 1, "envelopeType": "AD", "envelopeStyle": "WithHeader", "envelopeName": "AMP",
        "backgroundColour": "ff141415", "scaleColour": "ff2c2c2e", "lineColour": "ffd31145",
        "fillColour": "38d31145", "highlightColour": "ffffffff", "lineWidth": 3, "handleWidth": 15,
        "handleHeight": 10, "handleShape": "Circle", "handleLineWidth": 2, "handleLineColour": "ffffffff",
        "handleFillColour": "ff1e1d1e", "handleTextColour": "ffffffff", "handleLineWidthOnPressed": 2,
        "handleLineColourOnPressed": "ffffffff", "handleFillColourOnPressed": "ffd31145",
        "handleTextColourOnPressed": "ffffffff", "handleArrowLineColourOnPressed": "ffffffff",
        "handleArrowFillColourOnPressed": "ffd31145",
        "attackHandle": "Parameter %d" % index["Attack"], "decayHandle": "Parameter %d" % index["Decay"],
        "decayFromEndHandle": "Invalid", "attackShapeHandle": "Invalid", "decayShapeHandle": "Invalid",
        "forceHideShapeHandles": True, "forceCurveShape": 0.5, "curveType": "Exponential",
    }
    return entry("AmpEnvelope", "Envelope", env, [], bounds)


def views(index):
    """The pictures above each section page's knobs (the view area is x 23-1261, y 20-480)."""
    i = index
    v = {
        "SRC": [
            text_label("SrcTitle", "Sample", "40 20 400 40"),
            strip("SrcWave", "view_src_wave.png", i["Level"], 40, 70),
            strip("SrcWindow", "view_src_window.png", i["SrcView"], 40, 330),
            text_label("TuneTitle", "Tune", "40 400 120 50"),
            value_label("TuneValue", i["Tune"], "160 400 300 50"),
        ],
        "FLTR": [
            text_label("FltTitle", "Filter", "80 110 400 40"),
            strip("FltCurve", "view_fltr_curve.png", i["FltView"], 80, 160),
            text_label("FEnvTitle", "Filter env", "800 110 400 40"),
            strip("FltEnv", "view_fltr_env.png", i["FEnvView"], 800, 165),
        ],
        "AMP": [
            amp_envelope(i, "40 40 760 420"),
            text_label("PanTitle", "Pan", "840 100 400 40"),
            strip("AmpPan", "view_amp_pan.png", i["Pan"], 840, 150),
            text_label("VolTitle", "Volume", "840 260 400 40"),
            strip("AmpVol", "view_amp_vol.png", i["Amp Vol"], 840, 310),
        ],
        "FX": [
            strip("FxDelay", "view_fx_bar.png", i["Delay"], 60, 80),
            strip("FxReverb", "view_fx_bar.png", i["Reverb"], 230, 80),
            strip("FxChorus", "view_fx_bar.png", i["Chorus"], 400, 80),
            text_label("DlyTitle", "Delay", "60 350 150 40"),
            text_label("RevTitle", "Reverb", "230 350 150 40"),
            text_label("ChoTitle", "Chorus", "400 350 150 40"),
            text_label("DrvTitle", "Drive", "820 30 400 40"),
            strip("FxDrive", "view_fx_drive.png", i["Drive"], 820, 80),
        ],
    }
    for n in (1, 2, 3):
        v["LFO%d" % n] = [
            text_label("Lfo%dTitle" % n, "LFO %d" % n, "190 120 400 50"),
            strip("Lfo%dWave" % n, "view_lfo.png", i["Lfo%dView" % n], 190, 190),
        ]
    return v


def insert_into_tab(text, tab, entries):
    at = text.find('"tabName": "%s"' % tab)
    if at < 0:
        sys.exit("no %s tab in the generated TUI.json" % tab)
    key = '"componentsData": ['
    at = text.find(key, at)
    if at < 0:
        sys.exit("no componentsData on %s" % tab)
    at += len(key)
    return text[:at] + "".join(e + "," for e in entries) + text[at:]


def main():
    into_build = "--into-build" in sys.argv[1:]
    params_json = os.path.join(PLUGIN, "build", "params.json")
    if not os.path.isfile(params_json):
        sys.exit("build/params.json missing: build the plugin once first")
    params = json.load(open(params_json))
    plist = params["params"] if isinstance(params, dict) and "params" in params else params
    index = {p["name"]: i for i, p in enumerate(plist)}
    for name, *_ in LINES:
        if name not in index:
            sys.exit("no parameter named %r in params.json" % name)

    ui = json.load(open(os.path.join(PLUGIN, "ui.json")))
    if "Invert" in index:   # the test build: an Invert switch on MAIN
        if not into_build:
            sys.exit("params.json is from the DTTRACK_TEST_INVERT build: use --into-build (skins/ is for the normal build)")
        ui["pages"][0]["controls"].append({"param": "Invert", "widget": "switch"})
    out = tempfile.mkdtemp(prefix="dttrack-skin-")
    ui_path = os.path.join(out, "ui.json")
    json.dump(ui, open(ui_path, "w"))
    gen_out = os.path.join(out, "skins")
    subprocess.check_call([sys.executable, GEN_UI, "--params", params_json, "--ui", ui_path,
                           "--out", gen_out, "--kit-cache", os.path.join(PLUGIN, "build")])
    tui_path_dir = gen_out

    tui_path = os.path.join(tui_path_dir, "TUI.json")
    text = open(tui_path).read()
    text = insert_into_tab(text, "MAIN", [label(index[n], n, b, c, h) for n, b, c, h in LINES])
    for tab, entries in views(index).items():
        text = insert_into_tab(text, tab, entries)
    make_views.generate(tui_path_dir)
    cols = 0
    for c, r in zip(COLUMN_BOUNDS, ROW_BOUNDS):
        cols += text.count('"%s"' % c)
        text = text.replace('"%s"' % c, '"%s"' % r)
    if cols == 0:
        sys.exit("no Q-Link column bounds found in TUI.json")
    open(tui_path, "w").write(text)

    ql_path = os.path.join(tui_path_dir, "Q-Links.json")
    ql = open(ql_path).read()
    if '"Bank Direction": "Column"' not in ql:
        sys.exit("no column banks in Q-Links.json")
    open(ql_path, "w").write(ql.replace('"Bank Direction": "Column"', '"Bank Direction": "%s"' % BANK_DIRECTION))

    if into_build:
        dest = os.path.join(PLUGIN, "build", "Shostak - VST - DT Track", "Plugin Skins")
    else:
        dest = os.path.join(PLUGIN, "skins")
    if os.path.isdir(dest):
        shutil.rmtree(dest)
    shutil.copytree(gen_out, dest)
    shutil.rmtree(out)
    print("wrote", os.path.relpath(dest, ROOT))


if __name__ == "__main__":
    main()
