#!/usr/bin/env python3
"""make_skin.py - DT Track's Plugin Skins: the SDK's gen_ui.py output from ui.json, plus two
plain text lines on the MAIN page (connection status and the track's sample name), which the
simple ui.json layout cannot express, and Q-Link banks along the rows instead of the columns. Writes plugins/DTTrack/skins/, which build.py then copies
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

# Q-Link banks run along the rows (gen_ui always makes columns): each row of a page is one Digitakt
# section (SOUND: filter, amp, source, FX; LFO: LFO 1, LFO 2), so on a Live III's four knobs a bank is
# one section. The focus rectangles follow: one per row of the 4 x 4 grid, top row first.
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


def view_entries(index):
    """The DTTRACK_TEST_VIEW spike: the filter film strip and a native AD envelope, under the knobs."""
    strip = {"version": 2, "imageType": "FilmStrip", "colour": "0", "image": "view_filter.png",
             "numFrames": 128, "handleName": "Data"}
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
    view = [{"key": "Data", "value": "Parameter %d" % index["View"]}]
    tall = {"version": 2, "imageType": "FilmStrip", "colour": "0", "image": "view_tall.png",
            "numFrames": 128, "handleName": "Data"}
    overlay = {"version": 2, "imageType": "Regular", "colour": "0", "image": "view_overlay.png"}
    return [
        entry("FilterView", "Image", strip, view, "23 40 400 120"),
        entry("Overlay", "Image", overlay, [], "23 40 400 120"),
        entry("TallView", "Image", tall, view, "463 40 400 160"),
        entry("AmpEnvelope", "Envelope", env, [], "903 40 360 200"),
    ]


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
    if "View" in index:   # the view spike: a VIEW page with the pictures' knobs
        if not into_build:
            sys.exit("params.json is from the DTTRACK_TEST_VIEW build: use --into-build")
        ui["pages"].append({"name": "VIEW", "controls": ["empty"] * 12 + [
            {"param": n, "widget": "knob"} for n in ("Freq", "Reso", "Attack", "Decay")]})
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
    if "View" in index:
        text = insert_into_tab(text, "VIEW", view_entries(index))
        subprocess.check_call([sys.executable, os.path.join(ROOT, "tools", "make_views.py"), tui_path_dir])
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
