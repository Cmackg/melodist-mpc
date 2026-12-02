#!/usr/bin/env python3
"""The PLAY page as it looks in use, for the README: the built skin's base page with the engine's live values drawn
on it (the roll from its filmstrips, the playhead, lit tiles, MPC's live text at its size). Offline approximation:
MPC draws its own text and tile highlight; this stands in for them.

    python3 tools/preview_demo.py <mpc-vst-plugins checkout> <demo_dump binary> docs/melodist.png [tab] [state]

tab: PLAY (default) or PROG; state: the engine state to start from (default "seed_a=12;").
"""
import os
import re
import subprocess
import sys
import tempfile

MV, DUMP, OUT = sys.argv[1], sys.argv[2], sys.argv[3]
TAB = sys.argv[4] if len(sys.argv) > 4 else "PLAY"
STATE = sys.argv[5] if len(sys.argv) > 5 else "seed_a=12;"
sys.path.insert(0, os.path.join(MV, "tools"))
from PIL import Image, ImageDraw, ImageFont   # noqa: E402
import studio                                   # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
VST = os.path.join(HERE, "..", "vst")
FONT = os.path.join(MV, "tools", "html_art", "fonts", "TitilliumWeb-SemiBold.ttf")
DY = 86                      # layout y = skin y + 86
AMBER, CORAL, INK, TILE_ON = (0xff, 0xb8, 0x3d), (0xff, 0x5f, 0x6d), (0xf4, 0xf1, 0xea), (0x6b, 0x4a, 0x16)

vals = dict(l.split("=", 1) for l in subprocess.run([DUMP, STATE, os.environ.get("DEMO_BLOCKS", "700")], capture_output=True, text=True,
                                                     check=True).stdout.splitlines())
tmp = tempfile.mkdtemp()
studio.preview(os.path.join(VST, "build", "skin", "Cmackg - VST - Melodist", "Plugin Skins"), os.path.join(tmp, "p_%d.png"))
TABS = re.findall(r"^\[tab (\w+)\]", open(os.path.join(VST, "layout.conf")).read(), re.M)
img = Image.open(os.path.join(tmp, "p_%d.png" % TABS.index(TAB))).convert("RGBA")
d = ImageDraw.Draw(img)
f_tile, f_read = ImageFont.truetype(FONT, 30), ImageFont.truetype(FONT, 24)
layout = open(os.path.join(VST, "layout.conf")).read().split("[tab %s]" % TAB)[1].split("[tab ")[0]


def kv(line):
    return dict(re.findall(r'(\w+)=("[^"]*"|\S+)', line))


def lists():
    for line in layout.splitlines():
        if line.startswith("list "):
            a = {k: v.strip('"') for k, v in kv(line).items()}
            x, y, w, cols, rows, th, gap = (int(a[k]) for k in ("x", "y", "w", "cols", "rows", "th", "gap"))
            cw = (w - (cols - 1) * gap) / cols
            for r in range(rows):
                for c in range(cols):
                    n = (rows - 1 - r) * cols + c + 1 if a.get("order") == "pads" else r * cols + c + 1
                    yield a["key"], n, (x + c * (cw + gap) + 12, y + r * (th + gap) - DY, x + c * (cw + gap) + cw - 13, y + r * (th + gap) + th - DY)


for key, n, (x0, y0, x1, y1) in lists():
    if vals.get("%s_%d_on" % (key, n)) == "1":
        d.rectangle([x0, y0, x1, y1], fill=TILE_ON + (255,), outline=AMBER + (255,), width=3)
    d.text((x0 + 22, (y0 + y1) / 2), vals.get("%s_%d" % (key, n), ""), font=f_tile, fill=INK, anchor="lm")

strips = {}
for line in layout.splitlines():
    if line.startswith("meter "):
        a = {k: v.strip('"') for k, v in kv(line).items()}
        cx, cy, w, h, frames = (int(a[k]) for k in ("cx", "cy", "w", "h", "frames"))
        s = strips.setdefault(a["strip"], Image.open(os.path.join(VST, a["strip"])).convert("RGBA"))
        f = max(0, min(frames - 1, int(vals.get(a["key"], "0"))))
        img.alpha_composite(s.crop((0, f * h, w, f * h + h)), (cx - w // 2, cy - h // 2 - DY))
    if line.startswith("stepper ") and "get=" in line:
        a = {k: v.strip('"') for k, v in kv(line).items()}
        d.text((int(a["cx"]), int(a["cy"]) - DY), vals.get(a["get"], ""), font=f_read, fill=INK, anchor="mm")
    if line.startswith("enum_h ") and "key=hold" in line:   # CHORD HOLD's lit option (LOOP)
        a = {k: v.strip('"') for k, v in kv(line).items()}
        sw, cx, cy = int(a["sw"]), int(a["cx"]), int(a["cy"]) - DY
        x0 = cx - sw * 3 // 2 + sw * 2
        d.rectangle([x0 + 1, cy - 16, x0 + sw - 2, cy + 16], fill=AMBER + (255,))
        d.text((x0 + sw // 2, cy), "LOOP", font=ImageFont.truetype(FONT, 19), fill=(0x0e, 0x16, 0x22), anchor="mm")
    if line.startswith("readout "):
        a = {k: v.strip('"') for k, v in kv(line).items()}
        cx, cy = int(a["cx"]), int(a["cy"]) - DY
        d.text((cx, cy), vals.get(a["key"], ""), font=f_read, fill=AMBER, anchor="mm")
img.convert("RGB").save(OUT)
print(OUT)
