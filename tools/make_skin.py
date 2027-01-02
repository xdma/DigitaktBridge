#!/usr/bin/env python3
"""make_skin.py - writes DT Track's Plugin Skins (TUI.json, Q-Links.json and the pictures) into
plugins/DTTrack/skins/, which build.py copies as is.

The skin is written directly (no gen_ui): eight tabs, each a 1280 x 628 background with the title baked in
(tools/dt_art.py), the bottom row of four knob slots (the Q-Link bank), and on MAIN the 21 source pads plus
READ, GLOBAL, the RECORD section (REC, ALL, the drive switch, POOL, the REC line), BUILD, DEVICE and the status lines. BUILD turns
build mode on (mpc_link.h): the pads become the picks (in teal) and READ's place shows CREATE. What the Live III does and does not do, measured on 2026-11-25
(docs/feasibility.md step 11): images are drawn at their native size; Labels of type "Text" are not drawn
(every fixed text is baked into the pictures); a Label over a Button swallows the touch (pads are plain
Buttons with their caption in the picture); a RotatingImage knob over a ring film strip bound to the same
parameter works (the knob: dt_art's cap turning inside the page's ring of dots).

Usage (from the repository root, after one build so build/params.json exists; macOS, for the text):
    python3 tools/make_skin.py
Re-run it whenever the parameters or the art change, then build again.

For the null-test build (build.py --define DTTRACK_TEST_INVERT=1), which has an extra Invert parameter,
add an INVERT pad on MAIN straight into that build's output, leaving skins/ alone:
    python3 tools/make_skin.py --into-build

The three overlay definitions (knob overlay, knob overlay bipolar, menu overlay) are copied as text from
tools/skin_overlays.json.txt: they carry duplicate "version" keys that Python's json module would drop.
"""
import json
import os
import shutil
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import dt_art  # noqa: E402
from raster import Canvas, text_masks, write_png, write_strip  # noqa: E402

PLUGIN = os.path.join(ROOT, "plugins", "DTTrack")
OVERLAYS = os.path.join(ROOT, "tools", "skin_overlays.json.txt")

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
BIPOLAR = {"Transpose", "Tune", "Env Depth", "Pan"} | {"LFO%d %s" % (n, k) for n in (1, 2, 3) for k in ("Spd", "Dep")}

SLOT_W, SLOT_H, SLOT_Y = 278, 158, 462
KNOB_X_MAIN = [1, 281, 561, 841]          # left of MAIN's decoration column
KNOB_X_PAGE = [23, 343, 663, 983]
QLINK_BOUNDS = ["8 30 1264 137", "8 181 1264 137", "8 331 1264 137", "8 458 1264 166"]
PAD_X, PAD_Y, PAD_W, PAD_H, GAP = 44, 136, 112, 60, 12
BUS_Y, BUS_W = 288, 186
SWITCH_X, SWITCH_W = 1048, 120
DEVICE_Y = PAD_Y - PAD_H - GAP   # DEVICE, over READ
RYTM_PADS = ["BD", "SD", "RS/CP", "BT", "LT", "MT/HT", "CH/OH", "CY/CB"]   # an Analog Rytm's 8 outputs, on pads 1-8
BUSES = [("MAIN", 0), ("DELAY", 17), ("REVERB", 18), ("CHORUS", 19), ("INPUT", 20)]
# A Tonverk: its buses under pads 1-8, its sends where a Digitakt II has the returns.
TONVERK_BUS_W = 2 * PAD_W + GAP
TONVERK_ROW = [("MAIN", 0), ("SEND 1", 17), ("SEND 2", 18), ("SEND 3", 19), ("INPUT", 20)]
SWITCH_GREY = "#9a9a9c"
REC_X, DRIVE_W = 160, 170   # the RECORD section: REC after the title, the drive switch wider for its word


def argb(hexcol, alpha="ff"):
    return alpha + hexcol.lstrip("#").lower()


def bounds(b, focus="No", show="Show", when="Always", invalid=None):
    """invalid: handles that hide the entry while any is invalid (version 2; ui-reference 7.4)."""
    d = {"version": 2 if invalid else 1, "acceptsHWFocus": focus, "showWhenDataModelInvalid": show, "whenVisible": when,
         "boundsType": "Absolute", "bounds": b}
    if invalid:
        d["additionalInvalidatingHandles"] = invalid
    return d


def entry(name, ctype, data, mapping, b, focus="No", show="Show", when="Always", invalid=None):
    return {"version": 2, "componentData": {"version": 1, "name": name, "type": ctype, "data": data},
            "handle remapping": {"version": 1, "map": mapping}, "bounds": bounds(b, focus, show, when, invalid)}


def pmap(i):
    return [{"key": "Data", "value": "Parameter %d" % i}]


def style(height, colour, weight="Regular", just="left verticallyCentred", case="Original"):
    return {"version": 1, "font": {"version": 1, "name": "Titillium Web", "style": weight, "height": height},
            "colour": colour, "justification": just, "case": case}


def value_label(name, param, b, height, colour, just="left verticallyCentred", invalid=None):
    return entry(name, "Label", {"version": 1, "textStyle": style(height, colour, just=just), "type": "Value",
                                 "handleName": "Data"}, pmap(param), b, show="Hide", invalid=invalid)


def image(name, img, b):
    return entry(name, "Image", {"version": 2, "imageType": "Regular", "colour": "0", "image": img}, [], b)


def button(name, param, on, off, b, invalid=None):
    return entry(name, "Button", {"version": 2, "onImage": on, "offImage": off, "buttonId": 1, "numButtonsInGroup": 1,
                                  "handleName": "Data", "gestureBehaviour": "Instant"}, pmap(param), b, show="Hide",
                 invalid=invalid)


def knob_def(key, ring, frames, accent, overlay):
    """A knob slot (SLOT_W x SLOT_H): the ring strip with the turning cap over it, name and value under it."""
    kx = (SLOT_W - dt_art.KNOB) // 2
    kb = "%d 4 %d %d" % (kx, dt_art.KNOB, dt_art.KNOB)
    comps = [
        entry("focus", "Focus", {"version": 1, "backgroundColour": "19ffffff", "outlineColour": argb(accent),
                                 "backgroundInset": 4.0, "outlineThickness": 1.0}, [], "0 0 %d %d" % (SLOT_W, SLOT_H),
              when="WhenFocussed"),
        entry("ring", "Image", {"version": 2, "imageType": "FilmStrip", "colour": "0", "image": ring,
                                "numFrames": frames, "handleName": "Data"}, [], kb),
        entry("knob", "Knob", {"version": 4, "knobType": "RotatingImage", "foregroundImage": "cap.png",
                               "backgroundImage": "cap_bg.png", "imageScale": 1.0, "dragOrientation": "Vertical",
                               "handleName": "Data"}, [], kb),
        entry("name", "Label", {"version": 1, "textStyle": style(20.0, "ff9a9a9c", "SemiBold",
                                                                 "horizontallyCentred verticallyCentred", "Upper Case"),
                                "type": "Name", "handleName": "Data"}, [], "0 102 %d 24" % SLOT_W),
        entry("value", "Label", {"version": 1, "textStyle": style(25.0, "ffffffff", "Regular",
                                                                  "horizontallyCentred verticallyCentred"),
                                 "type": "Value", "handleName": "Data"}, [], "0 126 %d 30" % SLOT_W),
    ]
    actions = [{"version": 1, "onAction": "Mouse Down", "handler": "Q-Link", "handleName": "Data", "additionalData": ""},
               {"version": 1, "onAction": "Double Click", "handler": "Show Overlay", "handleName": "Data", "additionalData": overlay},
               {"version": 1, "onAction": "Enter Pressed", "handler": "Show Overlay", "handleName": "Data", "additionalData": overlay}]
    clear = {"version": 1, "colour": "00000000", "image": ""}
    return {"key": key, "value": {"version": 2, "actions": actions,
                                  "backgroundData": {"version": 1, "focussed": clear, "unfocussed": clear},
                                  "ignoreMousePresses": False, "disableCoarseDataWheel": False, "componentsData": comps}}


def slot_entry(name, ctype, param, x, invalid=None):
    return {"version": 2, "componentData": {"version": 1, "name": name, "type": ctype, "data": {"version": 1, "handleName": "Data"}},
            "handle remapping": {"version": 1, "map": pmap(param)},
            "bounds": bounds("%d %d %d %d" % (x, SLOT_Y, SLOT_W, SLOT_H), "Yes", "Hide", invalid=invalid)}


def tab(name, n, comps):
    solid = {"version": 1, "colour": argb(dt_art.BG), "image": ""}
    return {"version": 1, "tabName": name, "fnKeyIndex": n, "fnKeySubIndex": 0,
            "componentDefinition": {"version": 2, "actions": [],
                                    "backgroundData": {"version": 1, "focussed": solid, "unfocussed": solid},
                                    "ignoreMousePresses": False, "disableCoarseDataWheel": False, "componentsData": comps},
            "qlinkBoundsData": QLINK_BOUNDS}


def colour_name(hexcol):
    return hexcol.lstrip("#").lower()


def main():
    into_build = "--into-build" in sys.argv[1:]
    params_json = os.path.join(PLUGIN, "build", "params.json")
    if not os.path.isfile(params_json):
        sys.exit("build/params.json missing: build the plugin once first")
    params = json.load(open(params_json))
    plist = params["params"] if isinstance(params, dict) and "params" in params else params
    names = [p["name"] for p in plist]
    index = {n: i for i, n in enumerate(names)}
    if len(index) != len(names):
        sys.exit("parameter names are not unique")
    needed = [n for page in KNOBS.values() for n in page] + ["Status", "Sample", "Read", "Model", "Src Main", "Src Input", "MIDI", "Global", "Rec", "Rec All", "Rec Int", "Rec Line", "Audio Only",
                                                            "Build", "Create", "Pick Main", "Pick Input", "Rec Pool", "Rytm", "Device", "Devices", "Digitone", "Tonverk", "Digitone II"]
    missing = [n for n in needed if n not in index]
    if missing:
        sys.exit("no parameter named %s in params.json" % missing)
    if "Invert" in index and not into_build:
        sys.exit("params.json is from the DTTRACK_TEST_INVERT build: use --into-build (skins/ is for the normal build)")
    choice = {i for i, p in enumerate(plist) if p.get("kind") == "choice"}
    # Model (1 with a first Digitakt, a Rytm, a first Digitone or a Tonverk): what they lack is shown only at 0, the LFO3 note only at 1.
    dt2_only = ["IndexedEnabling/0/2/Parameter %d" % index["Model"]]
    dt1_only = ["IndexedEnabling/1/2/Parameter %d" % index["Model"]]
    # Rytm (1 with an Analog Rytm, where Model is 1 too): pads 1-8 carry its outputs' names; Transpose, READ, LFO1's
    # destination and LFO2 are hidden (device.h, cc_params.h say why).
    not_rytm = ["IndexedEnabling/0/2/Parameter %d" % index["Rytm"]]
    rytm_only = ["IndexedEnabling/1/2/Parameter %d" % index["Rytm"]]
    NOT_ON_RYTM = {"Transpose", "LFO1 Dst"} | set(KNOBS["LFO2"])
    # Digitone (1 with a first Digitone, where Model is 1 too): pads 5-8, READ, SRC's knobs and the LFOs' destinations
    # are hidden; Chorus, which a first Digitakt lacks, is there.
    not_dn1 = ["IndexedEnabling/0/2/Parameter %d" % index["Digitone"]]
    dn1_only = ["IndexedEnabling/1/2/Parameter %d" % index["Digitone"]]
    NOT_ON_DN1 = {"LFO1 Dst", "LFO2 Dst"} | set(KNOBS["SRC"])
    # Tonverk (1 with a Tonverk, where Model is 1 too): buses and sends on MAIN, three sends on FX; READ and the
    # controls it has no CCs for are hidden.
    not_tv = ["IndexedEnabling/0/2/Parameter %d" % index["Tonverk"]]
    tv_only = ["IndexedEnabling/1/2/Parameter %d" % index["Tonverk"]]
    NOT_ON_TV = {"Start", "Length", "LFO1 Dst", "LFO1 Wav", "LFO2 Dst", "LFO2 Wav"}
    # Digitone II (1 with one; Model is 0, it has the Digitakt II's pads): READ and the controls it lacks are hidden.
    not_dn2 = ["IndexedEnabling/0/2/Parameter %d" % index["Digitone II"]]
    dn2_only = ["IndexedEnabling/1/2/Parameter %d" % index["Digitone II"]]
    NOT_ON_DN2 = {"LFO1 Dst", "LFO2 Dst"} | set(KNOBS["SRC"]) | set(KNOBS["LFO3"])
    # Audio Only (1 with a Tonverk that has no MIDI port, device.h): what sends MIDI is hidden (the knobs, Transpose,
    # MIDI, READ) and each knob page says why instead.
    with_midi = ["IndexedEnabling/0/2/Parameter %d" % index["Audio Only"]]
    audio_only = ["IndexedEnabling/1/2/Parameter %d" % index["Audio Only"]]
    MAIN_AUDIO = {"Volume", "Extra"}   # MAIN's knobs that work without MIDI
    # Build (1 in build mode): the source pads and READ show at 0, the picks and CREATE at 1.
    normal = ["IndexedEnabling/0/2/Parameter %d" % index["Build"]]
    building = ["IndexedEnabling/1/2/Parameter %d" % index["Build"]]
    # Devices (1 when there is another device to switch to, units.h): DEVICE shows only then.
    several = ["IndexedEnabling/1/2/Parameter %d" % index["Devices"]]

    out = tempfile.mkdtemp(prefix="dttrack-skin-")
    specs = dt_art.text_specs() + ([dt_art.caption_spec("INVERT")] if into_build else [])
    masks = text_masks(specs)

    def png(name, canvas, alpha=True):
        write_png(os.path.join(out, name), canvas.w, canvas.h, canvas.rgba_bytes(), alpha)

    png("cap.png", dt_art.cap_image(dt_art.KNOB))
    png("cap_bg.png", Canvas(dt_art.KNOB, dt_art.KNOB))

    defs = {}

    def knob_type(accent, param):
        pname = names[param]
        bi = pname in BIPOLAR
        menu = param in choice
        kind = "bi" if bi else "uni"
        ring = "ring_%s_%s.png" % (colour_name(accent), kind)
        frames = 15 if bi else 16
        if not os.path.exists(os.path.join(out, ring)):
            write_strip(os.path.join(out, ring), dt_art.ring_frames(dt_art.KNOB, frames, bi, accent))
        key = "knob_%s_%s" % (colour_name(accent), "menu" if menu else kind)
        if key not in defs:
            overlay = "menu overlay" if menu else "knob overlay bipolar" if bi else "knob overlay"
            defs[key] = knob_def(key, ring, frames, accent, overlay)
        return key

    def captioned(file_stem, w, h, caption, accent):
        for state, on in (("on", True), ("off", False)):
            png("%s_%s.png" % (file_stem, state), dt_art.pad(w, h, on, accent, masks[dt_art.caption_spec(caption)]))
        return file_stem + "_on.png", file_stem + "_off.png"

    tabs = []
    for n, (name, family, accent) in enumerate(dt_art.PAGES):
        bg = "bg_%s.png" % name.lower()
        png(bg, dt_art.background(name, masks), alpha=False)
        comps = [image("Background", bg, "0 0 1280 628")]
        xs = KNOB_X_MAIN if name == "MAIN" else KNOB_X_PAGE
        if name == "MAIN":
            comps += [value_label("Status", index["Status"], "340 14 696 40", 26.0, "ffffffff"),
                      value_label("Sample", index["Sample"], "340 56 696 34", 22.0, "ff9a9a9c")]
            # The pads twice: the source set (normal) and BUILD's picks (build mode, teal), same places.
            for first, prefix, accent_now, mode in ((index["Src Main"], "", accent, normal),
                                                    (index["Pick Main"], "pick_", dt_art.TEAL_LIGHT, building)):
                label = "Pick " if prefix else ""
                for r in range(2):
                    for c in range(8):
                        t = r * 8 + c + 1
                        on, off = captioned("%spad_%d" % (prefix, t), PAD_W, PAD_H, str(t), accent_now)
                        comps.append(button("%sPad %d" % (label, t), first + t, on, off, "%d %d %d %d" %
                                            (PAD_X + c * (PAD_W + GAP), PAD_Y + r * (PAD_H + GAP), PAD_W, PAD_H),
                                            (dt2_only if t > 8 else not_rytm + (not_dn1 if t > 4 else [])) + mode))
                for i, caption in enumerate(RYTM_PADS):
                    on, off = captioned("%srytm_%d" % (prefix, i + 1), PAD_W, PAD_H, caption, accent_now)
                    comps.append(button("%sPad %s" % (label, caption), first + i + 1, on, off, "%d %d %d %d" %
                                        (PAD_X + i * (PAD_W + GAP), PAD_Y, PAD_W, PAD_H), rytm_only + mode))
                for i, (caption, s) in enumerate(BUSES):
                    on, off = captioned("%sbus_%s" % (prefix, caption.lower()), BUS_W, PAD_H, caption, accent_now)
                    comps.append(button("%sBus %s" % (label, caption), first + s, on, off, "%d %d %d %d" %
                                        (PAD_X + i * (BUS_W + GAP), BUS_Y, BUS_W, PAD_H), dt2_only + mode))
                    if s in (0, 20):
                        # A first Digitakt has no pads 9-16 and no returns: MAIN and INPUT move up into
                        # pads 9-16's row, side by side (a second button on the same parameter each).
                        comps.append(button("%sBus %s DT1" % (label, caption), first + s, on, off, "%d %d %d %d" %
                                            (PAD_X + (1 if s else 0) * (BUS_W + GAP), PAD_Y + PAD_H + GAP, BUS_W, PAD_H),
                                            dt1_only + not_tv + mode))
                row = [("BUS %d" % n, 8 + n, PAD_X + (n - 1) * (TONVERK_BUS_W + GAP), PAD_Y + PAD_H + GAP, TONVERK_BUS_W) for n in range(1, 5)]
                row += [(caption, s, PAD_X + i * (BUS_W + GAP), BUS_Y, BUS_W) for i, (caption, s) in enumerate(TONVERK_ROW)]
                for caption, s, x, y, w in row:
                    on, off = captioned("%sbus_%s" % (prefix, caption.lower().replace(" ", "")), w, PAD_H, caption, accent_now)
                    comps.append(button("%s%s TV" % (label, caption), first + s, on, off, "%d %d %d %d" % (x, y, w, PAD_H), tv_only + mode))
            for i, (caption, pname) in enumerate((("READ", "Read"), ("GLOBAL", "Global"))):
                on, off = captioned("sw_" + caption.lower(), SWITCH_W, PAD_H, caption, SWITCH_GREY)
                comps.append(button("Switch " + caption, index[pname], on, off, "%d %d %d %d" %
                                    (SWITCH_X, PAD_Y + i * (PAD_H + GAP), SWITCH_W, PAD_H),
                                    with_midi + not_rytm + not_dn1 + not_tv + not_dn2 + normal if pname == "Read" else None))
            # DEVICE: every tap plays the next device. A press, not a state, so it looks the same on and off.
            png("sw_device.png", dt_art.pad(SWITCH_W, PAD_H, False, SWITCH_GREY, masks[dt_art.caption_spec("DEVICE")]))
            comps.append(button("Switch DEVICE", index["Device"], "sw_device.png", "sw_device.png",
                                "%d %d %d %d" % (SWITCH_X, DEVICE_Y, SWITCH_W, PAD_H), several + normal))
            # BUILD (under GLOBAL) and, in build mode, CREATE in READ's place (every tap makes the picks).
            on, off = captioned("sw_create", SWITCH_W, PAD_H, "CREATE", dt_art.YELLOW)
            comps.append(button("Switch CREATE", index["Create"], on, off, "%d %d %d %d" % (SWITCH_X, PAD_Y, SWITCH_W, PAD_H),
                                building))
            if not into_build:
                on, off = captioned("sw_build", SWITCH_W, PAD_H, "BUILD", dt_art.TEAL_LIGHT)
                comps.append(button("Switch BUILD", index["Build"], on, off, "%d %d %d %d" % (SWITCH_X, BUS_Y, SWITCH_W, PAD_H)))
            # RECORD section (recorder.h), framed in the background: REC, ALL, the drive switch (its caption
            # says which drive: DRIVE EXT off, DRIVE INT on), then the REC line. In the null-test build INVERT
            # takes REC's old place in the switch column.
            px, py, pw, ph = dt_art.REC_PANEL
            by = py + (ph - PAD_H) // 2
            on, off = captioned("sw_rec", SWITCH_W, PAD_H, "REC", dt_art.RED)
            comps.append(button("Switch REC", index["Rec"], on, off, "%d %d %d %d" % (REC_X, by, SWITCH_W, PAD_H)))
            on, off = captioned("sw_all", SWITCH_W, PAD_H, "ALL", dt_art.RED)
            comps.append(button("Switch ALL", index["Rec All"], on, off,
                                "%d %d %d %d" % (REC_X + SWITCH_W + GAP, by, SWITCH_W, PAD_H)))
            drive_x = REC_X + 2 * (SWITCH_W + GAP)
            png("sw_drive_int.png", dt_art.pad(DRIVE_W, PAD_H, False, SWITCH_GREY, masks[dt_art.caption_spec("DRIVE INT")]))
            png("sw_drive_ext.png", dt_art.pad(DRIVE_W, PAD_H, False, SWITCH_GREY, masks[dt_art.caption_spec("DRIVE EXT")]))
            comps.append(button("Switch DRIVE", index["Rec Int"], "sw_drive_int.png", "sw_drive_ext.png",
                                "%d %d %d %d" % (drive_x, by, DRIVE_W, PAD_H)))
            pool_x = drive_x + DRIVE_W + GAP
            on, off = captioned("sw_pool", SWITCH_W, PAD_H, "POOL", dt_art.RED)
            comps.append(button("Switch POOL", index["Rec Pool"], on, off, "%d %d %d %d" % (pool_x, by, SWITCH_W, PAD_H)))
            line_x = pool_x + SWITCH_W + 20
            comps.append(value_label("Rec Line", index["Rec Line"], "%d %d %d 40" % (line_x, py + (ph - 40) // 2,
                                                                                   px + pw - 16 - line_x), 24.0, "ffffffff"))
            if into_build:
                on, off = captioned("sw_invert", SWITCH_W, PAD_H, "INVERT", SWITCH_GREY)
                comps.append(button("Switch INVERT", index["Invert"], on, off, "%d %d %d %d" % (SWITCH_X, BUS_Y, SWITCH_W, PAD_H)))
        for x, pname in zip(xs, KNOBS[name]):
            p = index[pname]
            lacking = name == "LFO3" or pname == "Chorus"
            invalid = ((dt2_only if lacking else []) + (not_rytm if pname in NOT_ON_RYTM else []) +
                       (not_dn1 if pname in NOT_ON_DN1 else []) +
                       (not_tv if pname in NOT_ON_TV else []) + (not_dn2 if pname in NOT_ON_DN2 else []) +
                       ([] if pname in MAIN_AUDIO else with_midi))
            comps.append(slot_entry(pname, knob_type(accent, p), p, x, invalid or None))
            if pname == "Chorus":
                comps.append(slot_entry(pname + " DN1", knob_type(accent, p), p, x, dn1_only + with_midi))
                comps.append(slot_entry(pname + " TV", knob_type(accent, p), p, x, tv_only + with_midi))
        if name != "MAIN":
            comps.append(value_label("Audio Note", index["Audio Only"], "23 %d 1238 60" % (SLOT_Y + 40), 34.0, "ffffffff",
                                     "horizontallyCentred verticallyCentred", audio_only))
        if name == "SRC":
            comps.append(value_label("Digitone Note", index["Digitone"], "23 %d 1238 60" % (SLOT_Y + 40), 34.0, "ffffffff",
                                     "horizontallyCentred verticallyCentred", dn1_only))
        if name in ("SRC", "LFO3"):
            comps.append(value_label("Digitone II Note", index["Digitone II"], "23 %d 1238 60" % (SLOT_Y + 40), 34.0, "ffffffff",
                                     "horizontallyCentred verticallyCentred", dn2_only))
        if name == "LFO2":
            comps.append(value_label("Rytm Note", index["Rytm"], "23 %d 1238 60" % (SLOT_Y + 40), 34.0, "ffffffff",
                                     "horizontallyCentred verticallyCentred", rytm_only))
        if name == "LFO3":
            comps.append(value_label("Note", index["Model"], "23 %d 1238 60" % (SLOT_Y + 40), 34.0, "ffffffff",
                                     "horizontallyCentred verticallyCentred", dt1_only + with_midi))
        tabs.append(tab(name, n, comps))

    repl = [{"key": "Parameter %d" % i, "value": plist[i]["choices"]} for i in sorted(choice) if plist[i].get("choices")]
    overlays = open(OVERLAYS).read().strip()
    text = ('{"pageData": {"version": 1, "componentDefinitions": {"version": 2, "importFiles": [], '
            '"localComponentDefinitions": [%s, %s]}, "replacementStrings": %s, '
            '"info": {"version": 1, "type": "CompleteDescription"}, "tabs": %s}}') % (
        ", ".join(json.dumps(d) for d in defs.values()), overlays, json.dumps(repl), json.dumps(tabs))
    json.loads(text)   # (well-formed; the duplicate keys of the overlays survive only in `text`)
    open(os.path.join(out, "TUI.json"), "w").write(text)

    def bank(n, ps):
        q = {"Q-Link %d" % i: -1 for i in range(1, 17)}
        for i, p in enumerate(ps):
            q["Q-Link %d" % (i + 1)] = p
        return {"Tab": n, "SubTab": 1, "Bank Direction": "RowTopDown", "Q-Links": q}
    program = {"Q-Link %d" % i: i - 1 for i in range(1, 17)}
    program["Q-Link 2"] = index["MIDI"]   # was the legacy Source: turning it would collapse the source set
    ql = {"version": 4, "info": {"version": 1, "type": "CompleteDescription"},
          "Screen Mode Q-Links": {"version": 4, "map": [bank(n + 1, [index[k] for k in KNOBS[name]])
                                                       for n, (name, _, _) in enumerate(dt_art.PAGES)]},
          "Program Mode Q-Links": program}
    json.dump(ql, open(os.path.join(out, "Q-Links.json"), "w"), indent=4)

    if into_build:
        dest = os.path.join(PLUGIN, "build", "Shostak - VST - DT Track", "Plugin Skins")
    else:
        dest = os.path.join(PLUGIN, "skins")
    if os.path.isdir(dest):
        shutil.rmtree(dest)
    shutil.copytree(out, dest)
    shutil.rmtree(out)
    print("wrote", os.path.relpath(dest, ROOT))


if __name__ == "__main__":
    main()
