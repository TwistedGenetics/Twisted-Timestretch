#!/usr/bin/env python3
"""Packages a built plugin for MPC SXL on the Akai MPC Sample, in the same layout as Crafty Synth's MPC Sample zip
(which runs in SXL on the real thing).

    python3 mpc-sample/tools/sxl_package.py mpc-sample/<Name> --sdk <Akai SDK> -o <zip>

The project is built first with the SDK's build.py. Its pages.json names the pages: every three parameters, in order,
are one page, K1 K2 K3. The 32 drawn steps come after them: they are the picture on the DRAW pages. The zip holds one folder:
  plugin.json, <slug>-arm64.so, version.xml, LICENSE, INSTALL.txt
  SXL Skin/      the drawn screen: three big controls a page, dark text on a light background. SXL shrinks a
                 full-size MPC screen (1280 wide) to the MPC Sample's 320, so 124 px here is 31 px there.
  data/          the user's saved shapes; README.txt is how the plugin finds it on the card
  Plugin Skins/  SXL's plain knob pages (CHOP + B1)
  sample-pages.json   the same pages for the Melodee firmware
Needs Pillow. Copyright (c) 2026 TwistedGenetics. BSD-3-Clause."""
import argparse
import io
import json
import math
import re
import sys
import zipfile
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

W, H = 1280, 628
BG, INK, SOFT, TRACK, ACCENT = "#f6f5f0", "#101010", "#3c3c3c", "#cfcdc4", "#0a4fa3"
FRAMES, KNOB = 33, 196
COL_W = 400
COL_X = [24, 440, 856]
ROW_Y, ROW_H, ROW_X = 110, 172, 480  # pages of three lines: where the values start
STEPS, BAR_W, BAR_H, BAR_X, BAR_Y = 32, 38, 196, 32, 134  # the drawing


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
        part("Knob", "Knob", {"version": 5, "knobType": "FilmStrip", "filmStrip": "big_knob.png", "numFrames": FRAMES,
                              "invert": False, "dragOrientation": "Vertical", "handleName": "Data"},
             f"{(COL_W - KNOB) // 2} 142 {KNOB} {KNOB}"),
        part("Value", "Label", label("Value", value, ACCENT), f"0 350 {COL_W} 150"),
    ], actions=[act("Mouse Down", "Q-Link", "Data", ""), act("Double Click", "Show Overlay", "", "knob overlay"),
                act("Enter Pressed", "Show Overlay", "", "knob overlay")])


def slim_component(value=124):
    """A control without its knob, for under the drawing."""
    kids = knob_component(value)["componentsData"]
    kids[0]["bounds"]["bounds"] = f"0 0 {COL_W} 260"
    kids[2]["bounds"]["bounds"] = f"0 112 {COL_W} 144"
    c = knob_component()
    c["componentsData"] = [kids[0], kids[2]]
    return c


def row_component():
    """A line of a page: only the value, big, with room for a long name."""
    w = W - ROW_X - 16
    c = knob_component(104)
    kids = c["componentsData"]
    kids[0]["bounds"]["bounds"] = f"0 0 {w} {ROW_H - 10}"
    kids[2]["bounds"]["bounds"] = f"8 10 {w - 16} {ROW_H - 26}"
    kids[2]["componentData"]["data"]["textStyle"]["justification"] = "left verticallyCentred"
    c["componentsData"] = [kids[0], kids[2]]
    return c


def strip(name, image, frames, box, param):
    """A picture that follows a parameter."""
    return part(name, "Knob", {"version": 5, "knobType": "FilmStrip", "filmStrip": image, "numFrames": frames, "invert": False,
                               "dragOrientation": "Vertical", "handleName": "Data"}, box,
                remap=[{"key": "Data", "value": f"Parameter {param}"}])


def bar_strip():
    """One step, -100 to +100 %, drawn from the middle."""
    n = FRAMES
    out = Image.new("RGBA", (BAR_W, BAR_H * n), (0, 0, 0, 0))
    d = ImageDraw.Draw(out)
    for f in range(n):
        top, mid = f * BAR_H, f * BAR_H + BAR_H // 2
        y = mid - round((2 * f / (n - 1) - 1) * (BAR_H // 2 - 4))
        d.rectangle((3, min(y, mid) - 3, BAR_W - 4, max(y, mid) + 3), fill=ACCENT)
    return png(out)


def cursor_strip():
    """Which step Step is on: a marker above the bars."""
    out = Image.new("RGBA", (BAR_W * STEPS, 22 * STEPS), (0, 0, 0, 0))
    d = ImageDraw.Draw(out)
    for f in range(STEPS):
        x = f * BAR_W
        d.polygon([(x, f * 22 + 1), (x + BAR_W - 1, f * 22 + 1), (x + BAR_W // 2, f * 22 + 20)], fill=INK)
    return png(out)


def length_strip():
    """How many steps play: a line below the bars."""
    n = STEPS - 1
    out = Image.new("RGBA", (BAR_W * STEPS, 14 * n), (0, 0, 0, 0))
    d = ImageDraw.Draw(out)
    for f in range(n):
        d.rectangle((0, f * 14 + 2, (f + 2) * BAR_W - 1, f * 14 + 11), fill=INK)
    return png(out)


# SXL has no Titillium: it shows labels in an Arial-like font, wider than ours, and breaks or cuts what doesn't fit
# (seen on a real MPC Sample). So the names are part of the picture, and each value gets the biggest size its longest
# text fits at. Widths in 1/1000 em; the em is 0.87 of a label's height.
ARIAL = {**dict.fromkeys("abdeghnopquL0123456789?_", 556), **dict.fromkeys("cksvxyzJ", 500), **dict.fromkeys("ijl", 222),
         **dict.fromkeys(" ./,:!ftI", 278), **dict.fromkeys("-r()", 333), **dict.fromkeys("ABEKPSVXY", 667),
         **dict.fromkeys("CDHNRUw", 722), **dict.fromkeys("GOQ", 778), **dict.fromkeys("FTZ", 611), "m": 833, "M": 833,
         "W": 944, "%": 889, "+": 584}


def value_height(texts, most=124):
    em = max(sum(ARIAL.get(c, 600) for c in t) for t in texts) / 1000
    return min(most, int((COL_W - 14) / em / 0.87))


def texts_of(p, params):
    """The widest things a control can say."""
    t = list(p["choices"])
    if re.match(r"(L\d|D) (Shape|Run)|Template|Source|Dest|F Trig", p["name"]):  # as SxlSynth::title() shows them
        t = [" ".join(w if w == "LFO" or re.search(r"[0-9+]", w) else w.capitalize() for w in c.split(" ")) for c in t]
    t = t or ["0.02 Hz", "8 BARS", "-100%"]
    recordable = [q["name"][:6] for q in params if not q["choices"]]
    mine = [f"U16 {c}"[:11] for q in params if q["name"] in ("Name", "Preset") for c in (x[:8] for x in q["choices"])]
    t += {"Place": ["Tune_[Pr..a]"], "Folder": ["BREAKS KIT1"], "Sample": ["BREAKS KIT1"]}.get(p["name"], [])
    if p["name"] == "My Preset" and not any(q["name"] == "Preset" for q in params):
        t += ["32 BREAK KIT"]
    return t + {"Rec": ["6 KNOBS"], "Slot": [f"8 {n}" for n in recordable], "Store": ["LOADED"], "Load/Save": ["LOADED"], "Undo": ["DONE"],
                "Clear": ["DONE"], "Preset": mine, "My Preset": mine}.get(p["name"], [])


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


def background(title, n, total, fonts, names, drawing=False, lines=False):
    im = Image.new("RGB", (W, H), BG)
    d = ImageDraw.Draw(im)
    f = ImageFont.truetype(str(fonts / "TitilliumWeb-Bold.ttf"), 84)
    d.rectangle((0, 0, W, 104), fill="#e2dfd4")
    d.text((36, 50), title, font=f, fill=INK, anchor="lm")
    d.text((W - 36, 50), f"{n}/{total}", font=f, fill=SOFT, anchor="rm")
    if lines:
        big = ImageFont.truetype(str(fonts / "TitilliumWeb-Bold.ttf"), 92)
        for i, name in enumerate(names):
            y = ROW_Y + i * ROW_H
            if i:
                d.line((24, y - 4, W - 24, y - 4), fill=TRACK, width=4)
            d.text((36, y + ROW_H / 2 - 4), name, font=big, fill=INK, anchor="lm")
        return png(im)
    if drawing:
        for i in range(0, STEPS + 1, 4):
            d.line((BAR_X + i * BAR_W, BAR_Y, BAR_X + i * BAR_W, BAR_Y + BAR_H), fill=TRACK, width=8 if i % 16 == 0 else 4)
        d.line((BAR_X, BAR_Y + BAR_H // 2, BAR_X + STEPS * BAR_W, BAR_Y + BAR_H // 2), fill=TRACK, width=4)
    for x, name in zip(COL_X, names):
        size = 104
        while d.textlength(name, font=ImageFont.truetype(str(fonts / "TitilliumWeb-Bold.ttf"), size)) > COL_W - 12:
            size -= 2
        d.text((x + COL_W / 2, (360 if drawing else 116) + 60), name, font=ImageFont.truetype(str(fonts / "TitilliumWeb-Bold.ttf"), size),
               fill=INK, anchor="mm")
    for x in (432, 848):
        d.line((x, 364 if drawing else 120, x, H - 20), fill=TRACK, width=4)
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
    # a page marked + has parameters added later, from the end of the list; the drawn steps before them have no page
    # (in page order; or +TITLE:Name starts at the parameter of that name)
    names = [p["name"] for p in params]
    at = {t[1:].split(":")[0]: names.index(t.split(":")[1]) for t in pages if ":" in t}
    motion = [t[1:].split(":")[0] for t in pages if t[0] == "+"]
    pages = [t.lstrip("+").split(":")[0] for t in pages]
    rows = {t[1:] for t in pages if t[0] == "="}  # =TITLE: three lines instead of three columns, for long names
    pages = [t.lstrip("=") for t in pages]
    steps = STEPS if "S1" in names else 0
    first = (len(pages) - len(motion)) * 3
    order = iter(range(first))
    late = iter([i for i in range(first + steps, len(params)) if not any(a <= i < a + 3 for a in at.values())])
    shown = [[*range(at[t], at[t] + 3)] if t in at else [next(late if t in motion else order, None) for _ in range(3)] for t in pages]
    if [p["name"] for p in params[first:first + steps]] != [f"S{i + 1}" for i in range(steps)] or \
            sorted(i for s in shown for i in s if i is not None) != [*range(first), *range(first + steps, len(params))]:
        sys.exit(f"{len(pages)} pages for {len(params)} parameters")
    if len(pages) > 32:
        sys.exit("more than 32 pages")
    where = {p["name"]: i for i, p in enumerate(params)}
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

    defs, made = [], set()
    tabs, plain, sample, files = [], [], [], {}
    fonts = Path(a.sdk) / "tools/fonts"
    for n, title in enumerate(pages):
        key = f"{title}|{title}"
        bg = f"bg_{n + 1}.png"
        drawing = title.startswith("DRAW")
        files[bg] = background(title, n + 1, len(pages), fonts, [params[i]["name"] for i in shown[n]], drawing, title in rows)
        kids = [part("Background", "Image", {"version": 2, "imageType": "Regular", "colour": "0", "image": bg}, f"0 0 {W} {H}")]
        if drawing:
            kids += [strip(f"Bar {i + 1}", "bar.png", FRAMES, f"{BAR_X + i * BAR_W} {BAR_Y} {BAR_W} {BAR_H}", first + i)
                     for i in range(STEPS)]
            kids.append(strip("Cursor", "cursor.png", STEPS, f"{BAR_X} {BAR_Y - 24} {BAR_W * STEPS} 22", where["Step"]))
            kids.append(strip("Length", "length.png", STEPS - 1, f"{BAR_X} {BAR_Y + BAR_H + 4} {BAR_W * STEPS} 14", where["Steps"]))
        for i in range(3):
            p = params[shown[n][i]]
            if title in rows:
                if "row" not in made:
                    made.add("row")
                    defs.insert(0, {"key": "row", "value": row_component()})
                kids.append(part(p["name"], "row", {"version": 1, "handleName": "Data"},
                                 f"{ROW_X} {ROW_Y + i * ROW_H} {W - ROW_X - 16} {ROW_H - 10}",
                                 remap=[{"key": "Data", "value": f"Parameter {shown[n][i]}"}], hw="Yes", invalid="Hide"))
                continue
            size = value_height(texts_of(p, params))
            kind = f"{'slim' if drawing else 'big'}Knob{size}"
            if kind not in made:
                made.add(kind)
                defs.insert(0, {"key": kind, "value": (slim_component if drawing else knob_component)(size)})
            kids.append(part(p["name"], kind, {"version": 1, "handleName": "Data"},
                             f"{COL_X[i]} 360 {COL_W} 260" if drawing else f"{COL_X[i]} 116 {COL_W} 508",
                             remap=[{"key": "Data", "value": f"Parameter {shown[n][i]}"}], hw="Yes", invalid="Hide"))
        defs.append({"key": key, "value": component(kids, "ff" + BG.lstrip("#"))})
        tabs.append({"version": 3, "tabName": title, "fnKeyIndex": n, "fnKeySubIndex": 0, "qlinkBoundsData": ["0 0 0 0"],
                     "componentName": key, "initialSize": f"0 0 {W} {H}", "scale": 1.0})
        plain.append({"tabName": title, "controls": [{"value": f"Parameter {shown[n][i]}"} for i in range(3)]})
        sample.append({"name": title, "params": [{"name": params[shown[n][i]]["name"], "label": params[shown[n][i]]["name"].upper()[:9]}
                                                 for i in range(3)]})
    # SXL puts whatever is on no page on pages of its own, so the steps get a named one
    files["big_knob.png"] = knob_strip()
    if steps:
        plain.append({"tabName": "STEPS", "controls": [{"value": f"Parameter {first + i}"} for i in range(STEPS)]})
        files.update({"bar.png": bar_strip(), "cursor.png": cursor_strip(), "length.png": length_strip()})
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
