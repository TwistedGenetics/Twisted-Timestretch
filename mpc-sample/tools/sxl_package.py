#!/usr/bin/env python3
"""Packages a built plugin for MPC SXL on the Akai MPC Sample, in the same layout as Crafty Synth's MPC Sample zip
(which runs in SXL on the real thing).

    python3 mpc-sample/tools/sxl_package.py mpc-sample/<Name> --sdk <Akai SDK> -o <zip>

The project is built first with the SDK's build.py. Its pages.json names the pages: every three parameters, in order,
are one page, K1 K2 K3. The zip holds one folder:
  plugin.json, <slug>-arm64.so, version.xml, LICENSE, INSTALL.txt
  SXL Skin/      the drawn screen: three big controls a page, dark text on a light background. SXL shrinks a
                 full-size MPC screen (1280 wide) to the MPC Sample's 320, so 124 px here is 31 px there.
  Plugin Skins/  SXL's plain knob pages (CHOP + B1)
  sample-pages.json   the same pages for the Melodee firmware
Needs Pillow. Copyright (c) 2026 TwistedGenetics. BSD-3-Clause."""
import argparse
import io
import json
import math
import sys
import zipfile
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

W, H = 1280, 628
BG, INK, SOFT, TRACK, ACCENT = "#f6f5f0", "#101010", "#3c3c3c", "#cfcdc4", "#0a4fa3"
FRAMES, KNOB = 33, 196
COL_W = 400
COL_X = [24, 440, 856]


def bounds(b, hw="No", invalid="Show", when="Always"):
    return {"version": 2, "acceptsHWFocus": hw, "showWhenDataModelInvalid": invalid, "whenVisible": when,
            "boundsType": "Absolute", "bounds": b, "additionalInvalidatingHandles": []}


def part(name, typ, data, b, remap=(), **k):
    return {"version": 2, "componentData": {"version": 1, "name": name, "type": typ, "data": data},
            "handle remapping": {"version": 1, "map": list(remap)}, "bounds": bounds(b, **k)}


def component(children, colour="0", actions=()):
    side = {"version": 1, "colour": colour, "image": ""}
    return {"version": 4, "actions": list(actions),
            "backgroundData": {"version": 1, "focussed": side, "unfocussed": side},
            "ignoreMousePresses": False, "disableCoarseDataWheel": False, "repeats": 1, "hideQLinkBounds": True,
            "componentsData": children}


def label(kind, height, colour):
    return {"version": 1, "textStyle": {"version": 1, "font": {"version": 1, "name": "Titillium Web", "style": "Bold",
            "height": float(height)}, "colour": "ff" + colour.lstrip("#"),
            "justification": "horizontallyCentred verticallyCentred", "case": "Original"}, "type": kind, "handleName": "Data"}


def knob_component(value=124):
    act = lambda on, handler, handle, extra: {"version": 2, "onAction": on, "handler": handler, "handleName": handle,
                                              "additionalData": extra, "handle remapping": {"version": 1, "map": []}}
    return component([
        part("Focus", "Focus", {"version": 1, "backgroundColour": "00000000", "outlineColour": "00000000",
                                "backgroundInset": 2.0, "outlineThickness": 0.0}, f"0 0 {COL_W} 508", when="WhenFocussed"),
        part("Name", "Label", label("Name", 104, INK), f"0 0 {COL_W} 124"),
        part("Knob", "Knob", {"version": 5, "knobType": "FilmStrip", "filmStrip": "big_knob.png", "numFrames": FRAMES,
                              "invert": False, "dragOrientation": "Vertical", "handleName": "Data"},
             f"{(COL_W - KNOB) // 2} 142 {KNOB} {KNOB}"),
        part("Value", "Label", label("Value", value, ACCENT), f"0 350 {COL_W} 150"),
    ], actions=[act("Mouse Down", "Q-Link", "Data", ""), act("Double Click", "Show Overlay", "", "knob overlay"),
                act("Enter Pressed", "Show Overlay", "", "knob overlay")])


def knob_strip():
    k = 4
    out = Image.new("RGBA", (KNOB, KNOB * FRAMES), (0, 0, 0, 0))
    for f in range(FRAMES):
        im = Image.new("RGBA", (KNOB * k, KNOB * k), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        s, c, a0 = KNOB * k, KNOB * k / 2, 135
        a = a0 + 270 * f / (FRAMES - 1)
        box = (8 * k, 8 * k, s - 8 * k, s - 8 * k)
        d.arc(box, a0, a0 + 270, fill=TRACK, width=26 * k)
        if f:
            d.arc(box, a0, a, fill=ACCENT, width=26 * k)
        d.ellipse((48 * k, 48 * k, s - 48 * k, s - 48 * k), fill="#ffffff", outline=INK, width=7 * k)
        r = math.radians(a)
        d.line((c + 14 * k * math.cos(r), c + 14 * k * math.sin(r), c + 46 * k * math.cos(r), c + 46 * k * math.sin(r)),
               fill=INK, width=16 * k)
        out.paste(im.resize((KNOB, KNOB), Image.LANCZOS), (0, f * KNOB))
    return png(out)


def png(im):
    b = io.BytesIO()
    im.save(b, "PNG", optimize=True)
    return b.getvalue()


def background(title, n, total, fonts):
    im = Image.new("RGB", (W, H), BG)
    d = ImageDraw.Draw(im)
    f = ImageFont.truetype(str(fonts / "TitilliumWeb-Bold.ttf"), 84)
    d.rectangle((0, 0, W, 104), fill="#e2dfd4")
    d.text((36, 50), title, font=f, fill=INK, anchor="lm")
    d.text((W - 36, 50), f"{n}/{total}", font=f, fill=SOFT, anchor="rm")
    for x in (432, 848):
        d.line((x, 120, x, H - 20), fill=TRACK, width=4)
    return png(im)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("project")
    ap.add_argument("--sdk", required=True)
    ap.add_argument("-o", "--out", required=True)
    a = ap.parse_args()
    proj = Path(a.project)
    man = json.loads((proj / "plugin.json").read_text())
    params = json.loads((proj / "build/params.json").read_text())["params"]
    pages = json.loads((proj / "pages.json").read_text())
    folder = f"{man['manufacturer']} - VST - {man['name']}"
    built = proj / "build" / folder
    if len(pages) * 3 != len(params):
        sys.exit(f"{len(pages)} pages for {len(params)} parameters")
    if len({p["name"] for p in params}) != len(params):
        sys.exit("two parameters share a name")
    lib = (built / man["file64"]).read_bytes()
    if lib[:5] != b"\x7fELF\x02" or int.from_bytes(lib[18:20], "little") != 183:
        sys.exit("not a 64-bit ARM library")
    so = Path(man["file64"]).name

    # SXL is strict about plugin.json: only what it knows, and no 32-bit library
    out_man = {k: man[k] for k in ("name", "manufacturer", "version", "format", "kind", "uid", "category", "numInputs",
                                   "numOutputs", "description", "license") if k in man}
    out_man["file64"] = so
    if man["format"] != "vst2" or man["kind"] != "instrument" or len(man["uid"]) != 4:
        sys.exit("SXL needs a vst2 instrument with a four-letter uid")

    defs = [{"key": "bigKnob", "value": knob_component()}]
    if "LFO 1" in pages:  # its longest texts ("SYNC TRG") need a smaller size to fit
        defs.append({"key": "bigKnobLfo", "value": knob_component(72)})
    if "MY PRESETS" in pages:  # file names
        defs.append({"key": "bigKnobSaved", "value": knob_component(60)})
    tabs, plain, sample, files = [], [], [], {}
    fonts = Path(a.sdk) / "tools/fonts"
    for n, title in enumerate(pages):
        key = f"{title}|{title}"
        bg = f"bg_{n + 1}.png"
        files[bg] = background(title, n + 1, len(pages), fonts)
        kids = [part("Background", "Image", {"version": 2, "imageType": "Regular", "colour": "0", "image": bg}, f"0 0 {W} {H}")]
        for i in range(3):
            p = params[n * 3 + i]
            kids.append(part(p["name"], "bigKnobLfo" if title in ("LFO 1", "LFO 2", "RESAMPLE") else "bigKnobSaved" if title in ("MY PRESETS", "SAMPLE") else "bigKnob", {"version": 1, "handleName": "Data"}, f"{COL_X[i]} 116 {COL_W} 508",
                             remap=[{"key": "Data", "value": f"Parameter {n * 3 + i}"}], hw="Yes", invalid="Hide"))
        defs.append({"key": key, "value": component(kids, "ff" + BG.lstrip("#"))})
        tabs.append({"version": 3, "tabName": title, "fnKeyIndex": n, "fnKeySubIndex": 0, "qlinkBoundsData": ["0 0 0 0"],
                     "componentName": key, "initialSize": f"0 0 {W} {H}", "scale": 1.0})
        plain.append({"tabName": title, "controls": [{"value": f"Parameter {n * 3 + i}"} for i in range(3)]})
        sample.append({"name": title, "params": [{"name": params[n * 3 + i]["name"], "label": params[n * 3 + i]["name"].upper()[:9]}
                                                 for i in range(3)]})
    files["big_knob.png"] = knob_strip()
    skin = {"pageData": {"version": 1, "componentDefinitions": {"version": 2, "importFiles": [
        "/usr/share/Akai/Content/Synths/Generic/Generic Knob Overlay.json",
        "/usr/share/Akai/Content/Synths/Generic/Generic Menu Overlay.json"], "localComponentDefinitions": defs},
        "info": {"version": 1, "type": "CompleteDescription"}, "tabs": tabs}}

    out = Path(a.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    repo = Path(__file__).resolve().parents[2]
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        # everything inside the one folder: macOS unzips two or more items into a folder of the zip's name, and SXL looks
        # for plugin.json one level down only
        put = lambda n, d: z.writestr(f"{folder}/{n}", d)
        put("INSTALL.txt", (proj / "INSTALL.txt").read_text())
        put("plugin.json", json.dumps(out_man, indent=2) + "\n")
        put(so, lib)
        put("version.xml", (built / "version.xml").read_bytes())
        if (repo / "LICENSE").exists():
            put("LICENSE", (repo / "LICENSE").read_bytes())
        # a project's own files (sample folders and the like). SXL makes every folder anew in RAM and links each file, so
        # the plugin finds the real folder on the card through a file's link: keep the README.txt files.
        extra = proj / "card"
        for f in sorted(extra.rglob("*")) if extra.is_dir() else []:
            if f.is_file():
                put(f.relative_to(extra).as_posix(), f.read_bytes())
        put("SXL Skin/TUI.json", json.dumps(skin, separators=(",", ":")))
        for n, d in files.items():
            put(f"SXL Skin/{n}", d)
        put("Plugin Skins/TUI.json", json.dumps({"pageData": {"tabs": plain}}, indent=1) + "\n")
        put("sample-pages.json", json.dumps({"sample-pages": 1, "plugin": {"vst2": man["uid"], "name": man["name"],
                                             "vendor": man["manufacturer"]}, "pages": sample}, indent=1) + "\n")
    print(f"{out}: {out.stat().st_size} bytes, {len(pages)} pages")


if __name__ == "__main__":
    main()
