#!/usr/bin/env python3
"""make_skin.py - DT Track's Plugin Skins: the SDK's gen_ui.py output from ui.json, plus two
plain text lines on the MAIN page (connection status and the track's sample name), which the
simple ui.json layout cannot express. Writes plugins/DTTrack/skins/, which build.py then copies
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
    at = text.find('"tabName": "MAIN"')
    if at < 0:
        sys.exit("no MAIN tab in the generated TUI.json")
    key = '"componentsData": ['
    at = text.find(key, at)
    if at < 0:
        sys.exit("no componentsData on MAIN")
    at += len(key)
    insert = "".join(label(index[n], n, b, c, h) + "," for n, b, c, h in LINES)
    text = text[:at] + insert + text[at:]
    open(tui_path, "w").write(text)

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
