#!/usr/bin/env python3
"""Draws Melodist's images (all committed, so a normal build does not run this):

  vst/images/roll.png   the phrase roll's column filmstrip, 49 frames of 42 x 200: frame 0 a rest (an empty lane),
                        1-24 a note starting at that height, 25-48 the same height held (dimmer, no head)
  vst/images/head.png   the playhead under each column: frame 0 off, 1 on
  vst/art/melodist_tile_270x110.png, _540x220.png   the plugin browser tile

    python3 tools/make_art.py        (Pillow; Titillium Web from mpc-vst-plugins, MV=<checkout>)
"""
import os
from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
VST = os.path.join(HERE, "..", "vst")
MV = os.environ.get("MV") or os.path.join(HERE, "..", "..", "mpc-vst-plugins")
FONT = os.path.join(MV, "tools", "html_art", "fonts", "TitilliumWeb-Bold.ttf")

# the theme (layout.conf has the same): night blue, amber notes, coral for what is playing
BG = (0x0e, 0x16, 0x22)
LANE = (0x16, 0x22, 0x33)
LINE = (0x2c, 0x40, 0x5a)
AMBER = (0xff, 0xb8, 0x3d)
AMBER_DIM = (0x8a, 0x63, 0x24)
CORAL = (0xff, 0x5f, 0x6d)
INK = (0xf4, 0xf1, 0xea)

W, H, FRAMES, TOP = 42, 152, 49, 24
NOTE_H = 12


def roll_frame(i):
    img = Image.new("RGBA", (W, H), LANE + (255,))
    d = ImageDraw.Draw(img)
    for y in (H // 4, H // 2, 3 * H // 4):   # faint guides: the range's quarters
        d.line([(0, y), (W, y)], fill=LINE + (255,), width=1)
    d.line([(W - 1, 0), (W - 1, H)], fill=BG + (255,), width=2)   # the gap between columns
    if i == 0:
        return img
    held = i > TOP
    h = i - TOP if held else i
    y = int(round((H - NOTE_H - 6) * (1 - (h - 1) / (TOP - 1)))) + 3   # height 1 at the bottom, 24 at the top
    if held:
        d.rounded_rectangle([0, y + 2, W - 3, y + NOTE_H - 2], radius=3, fill=AMBER_DIM + (255,))
    else:
        glow = Image.new("RGBA", (W, H), (0, 0, 0, 0))
        g = ImageDraw.Draw(glow)
        g.rounded_rectangle([3, y - 2, W - 5, y + NOTE_H + 2], radius=5, fill=AMBER + (110,))
        img.alpha_composite(glow.filter(ImageFilter.GaussianBlur(3)))
        d = ImageDraw.Draw(img)
        d.rounded_rectangle([4, y, W - 6, y + NOTE_H], radius=4, fill=AMBER + (255,))
        d.rounded_rectangle([4, y, 9, y + NOTE_H], radius=2, fill=(0xff, 0xe2, 0xa6, 255))   # the note's start
    return img


def strip(frames, path):
    w, h = frames[0].size
    out = Image.new("RGBA", (w, h * len(frames)))
    for k, f in enumerate(frames):
        out.paste(f, (0, h * k))
    out.save(path)


def head_frame(on):
    img = Image.new("RGBA", (W, 10), BG + (255,))
    d = ImageDraw.Draw(img)
    d.rounded_rectangle([4, 2, W - 6, 8], radius=3, fill=(CORAL if on else LANE) + (255,))
    return img


def tile(scale):
    S = 8
    w, h = 270 * S, 110 * S
    img = Image.new("RGB", (w, h), BG)
    d = ImageDraw.Draw(img)
    for y in range(h):   # a soft gradient
        t = y / h
        d.line([(0, y), (w, y)], fill=tuple(int(a + (b - a) * t) for a, b in zip((0x1a, 0x28, 0x3c), BG)))
    # a small roll: a rising and falling line of notes
    pts = [3, 5, 6, 8, 7, 5, 6, 9, 10, 8, 6, 7]
    x0, cw = 176 * S, 7 * S
    for k, p in enumerate(pts):
        y = int((92 - p * 6.5) * S)
        glow = Image.new("RGBA", (w, h), (0, 0, 0, 0))
        ImageDraw.Draw(glow).rounded_rectangle([x0 + k * cw, y - 2 * S, x0 + k * cw + cw - S, y + 6 * S], radius=2 * S,
                                               fill=(CORAL if k == 7 else AMBER) + (120,))
        img = Image.alpha_composite(img.convert("RGBA"), glow.filter(ImageFilter.GaussianBlur(3 * S))).convert("RGB")
        d = ImageDraw.Draw(img)
        d.rounded_rectangle([x0 + k * cw, y, x0 + k * cw + cw - 2 * S, y + 4 * S], radius=S, fill=CORAL if k == 7 else AMBER)
    f = ImageFont.truetype(FONT, 40 * S)
    d.text((14 * S, 22 * S), "Melodist", font=f, fill=INK)
    f2 = ImageFont.truetype(FONT, 11 * S)
    d.text((16 * S, 72 * S), "MELODIES FROM CHORDS", font=f2, fill=AMBER)
    return img.resize((270 * scale, 110 * scale), Image.LANCZOS)


def help_icon(on):
    """SETUP's routing help switch: a "?" in a circle, amber outline (off) or filled (on). 44 x 44, drawn at 8x."""
    S8, N = 8, 44
    img = Image.new("RGBA", (N * S8, N * S8), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    r = (N // 2 - 3) * S8
    c = N * S8 // 2
    if on:
        d.ellipse([c - r, c - r, c + r, c + r], fill=AMBER + (255,))
    else:
        d.ellipse([c - r, c - r, c + r, c + r], outline=AMBER + (255,), width=3 * S8)
    f = ImageFont.truetype(FONT, 30 * S8)
    d.text((c, c + S8), "?", font=f, fill=(BG if on else AMBER) + (255,), anchor="mm")
    return img.resize((N, N), Image.LANCZOS)


def main():
    os.makedirs(os.path.join(VST, "images"), exist_ok=True)
    os.makedirs(os.path.join(VST, "art"), exist_ok=True)
    strip([roll_frame(i) for i in range(FRAMES)], os.path.join(VST, "images", "roll.png"))
    strip([head_frame(0), head_frame(1)], os.path.join(VST, "images", "head.png"))
    help_icon(0).save(os.path.join(VST, "images", "help_off.png"))
    help_icon(1).save(os.path.join(VST, "images", "help_on.png"))
    for sc in (1, 2):
        tile(sc).save(os.path.join(VST, "art", "melodist_tile_%dx%d.png" % (270 * sc, 110 * sc)))
    print("images written")


if __name__ == "__main__":
    main()
