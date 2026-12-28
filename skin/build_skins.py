#!/usr/bin/env python3
"""build_skins.py - Wave Lanes' MPC touch UI, synthwave edition (1.2) -> ../skins/

  F1  LANES      the wave sequence, Wavestate-style: five lanes of step cells you can drag (Time, Wave,
                 Pitch, Shape, Mod), each with a live playhead and its length; a big neon scope showing the
                 wave that is playing, four layer scopes (A-D) with mix meters, 7-segment BPM, main knobs
  F1 > PERFORM   Wavestation bank / patch / sequence screen, switches, readouts and the A-B-C-D joystick
  F2  WS BANK / MAIN     F3 VECTOR / TIME+WAVE     F4 PITCH+SHAPE / MOD+LENGTH     F5 SLOTS / LFO+ENV   (generated)
  F4 > RANDOM       lane randomness (generated)
  F5  MATRIX        the mod matrix as patch cables          F6  PADS  the MPCe pad corners   (mpce_pages.py, 1.4)

All artwork is drawn here in code, except the WAVE LANES logo, which is cut from ECHOSCAPE's own
synthwave asset sheet (skin/art/asset_sheet.jpg). The live parts are film strips bound to display-only
parameters the plugin updates while it plays (SDK 1.2 "pictures that change with a setting").

Usage (after a native build so build/params.json exists):
    python3 skin/build_skins.py --sdk /path/to/mpc-plugin-builder-sdk [--preview out_dir]
"""
import argparse
import json
import math
import os
import random
import shutil
import subprocess
import sys
import tempfile

import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
PROJECT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import mpce_pages  # noqa: E402
from skinlib import O, bounds, dump_pairs, entry, get, load_pairs, setk, tab  # noqa: E402

W, H = 1280, 628
FONTS = os.path.join(HERE, "fonts")
ART = os.path.join(HERE, "art")
SS = 3

BG = (14, 12, 22)
PANEL = (24, 22, 34)
INK = (246, 240, 255)
MUTED = (176, 166, 200)
PINK = (255, 64, 200)
CYAN = (40, 230, 255)
VIOLET = (150, 90, 255)
ORANGE = (255, 150, 60)
RED = (255, 52, 60)
LANES = ["Time", "Wave", "Pitch", "Shape", "Mod"]
LANE_COL = {"Time": CYAN, "Wave": PINK, "Pitch": (255, 200, 60), "Shape": (120, 255, 150), "Mod": VIOLET}
TIMING = ["1/32", "1/16T", "1/16", "1/16.", "1/8T", "1/8", "1/8.", "1/4", "1/2", "1 BAR"]
TIMING_BEATS = [0.125, 1 / 6, 0.25, 0.375, 1 / 3, 0.5, 0.75, 1.0, 2.0, 4.0]
NUM_WAVES = 48
STEPS = 8

# LANES geometry
ROW_Y0, ROW_H = 96, 102
TAG_X, TAG_W = 12, 104
CELL_X0, CELL_W, CELL_H = 120, 72, 86
CTRL_X = CELL_X0 + STEPS * CELL_W + 6           # length / random knobs
SCOPE = (812, 96, 456, 228)
LAYER_Y, LAYER_W, LAYER_H = 336, 108, 112
KNOB_ROW_Y = 470


# ------------------------------------------------------------------------------------------ drawing helpers
def font(size, weight="Bold"):
    p = os.path.join(FONTS, "TitilliumWeb-%s.ttf" % weight)
    return ImageFont.truetype(p if os.path.exists(p) else os.path.join(FONTS, "TitilliumWeb-Bold.ttf"), size)


def hexa(c, a=255):
    return "%02x%02x%02x%02x" % (a, c[0], c[1], c[2])


def mix(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3))


def S(v):
    return int(round(v * SS))


def ss(w, h):
    return Image.new("RGBA", (w * SS, h * SS), (0, 0, 0, 0))


def down(im, w, h):
    return im.resize((w, h), Image.LANCZOS)


def glow(im, blur, strength=1.0):
    out = Image.new("RGBA", im.size, (0, 0, 0, 0))
    for r, a in ((blur * 2.2, 0.55), (blur, 0.9)):
        g = im.filter(ImageFilter.GaussianBlur(r))
        g.putalpha(g.getchannel("A").point(lambda v, k=a * strength: min(255, int(v * k))))
        out.alpha_composite(g)
    out.alpha_composite(im)
    return out


def text_img(w, h, text, size, col, xy, anchor="mm", weight="Bold", blur=0):
    im = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    ImageDraw.Draw(im).text(xy, text, font=font(size, weight), fill=col + (255,), anchor=anchor)
    return glow(im, blur, 0.8) if blur else im


def panel_texture(w, h, seed=1):
    """Dark charcoal panel with fine grain and a soft vignette (like the asset sheet's backdrop)."""
    rnd = np.random.default_rng(seed)
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    v = 1.0 - 0.35 * (((x - w / 2) / (w * 0.7)) ** 2 + ((y - h / 2) / (h * 0.8)) ** 2)
    grain = rnd.normal(0, 3.0, (h, w)).astype(np.float32)
    base = np.zeros((h, w, 4), np.uint8)
    for i, c in enumerate(PANEL):
        base[..., i] = np.clip(c * v + grain, 0, 255)
    base[..., 3] = 255
    return Image.fromarray(base, "RGBA")


def neon_box(im, box, col, r=12, width=2, fill=(10, 8, 18, 230), blur=4, strength=0.8):
    lay = Image.new("RGBA", im.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(lay)
    d.rounded_rectangle(box, r, fill=fill)
    line = Image.new("RGBA", im.size, (0, 0, 0, 0))
    ImageDraw.Draw(line).rounded_rectangle(box, r, outline=col + (255,), width=width)
    im.alpha_composite(lay)
    im.alpha_composite(glow(line, blur, strength))


def sunset_screen(w, h, seed=2):
    """Retro sunset over a neon grid road: the backdrop of the big scope (drawn, not copied)."""
    im = Image.new("RGBA", (w, h), (0, 0, 0, 255))
    d = ImageDraw.Draw(im)
    hz = int(h * 0.56)
    for y in range(hz):                                   # sky gradient
        t = y / hz
        d.line((0, y, w, y), fill=mix((18, 8, 46), (120, 30, 110), t ** 1.6) + (255,))
    for y in range(hz, h):
        d.line((0, y, w, y), fill=mix((40, 10, 60), (8, 4, 20), (y - hz) / (h - hz)) + (255,))
    sun = Image.new("RGBA", (w, h), (0, 0, 0, 0))         # striped sun
    sd = ImageDraw.Draw(sun)
    cx, cy, r = w // 2, hz - 4, int(h * 0.30)
    for y in range(cy - r, cy + 1):
        t = (y - (cy - r)) / r
        half = math.sqrt(max(0, r * r - (cy - y) ** 2))
        band = (cy - y) < r * 0.55 and int((cy - y) / max(2, r * 0.07)) % 2 == 1
        if not band:
            sd.line((cx - half, y, cx + half, y), fill=mix((255, 220, 90), (255, 60, 150), t) + (255,))
    im.alpha_composite(glow(sun, 8, 0.7))
    grid = Image.new("RGBA", (w, h), (0, 0, 0, 0))        # perspective grid
    gd = ImageDraw.Draw(grid)
    for k in range(-14, 15):
        gd.line((cx + k * 10, hz, cx + k * 70, h + 10), fill=(255, 60, 220, 120), width=1)
    y, step = hz + 2, 3.0
    while y < h:
        gd.line((0, y, w, y), fill=(255, 60, 220, int(60 + 120 * (y - hz) / (h - hz))), width=1)
        y += step; step *= 1.28
    im.alpha_composite(glow(grid, 2, 0.6))
    d = ImageDraw.Draw(im)
    for yy in range(0, h, 3):                             # scan lines
        d.line((0, yy, w, yy), fill=(0, 0, 0, 40))
    return im


def wave_path(cyc, w, h, cycles=2, pad=8, amp=0.42):
    n = len(cyc)
    pts = []
    for i in range(w * SS):
        p = (i / (w * SS)) * cycles * n
        v = cyc[int(p) % n]
        pts.append((i, (h * SS) / 2 - v * (h * SS) * amp))
    return pts


def scope_strip(waves, w, h, col, line=2.4, cycles=2, label=True):
    """50 frames: the 48 waves, a 'WS wave' frame and an idle flat line, transparent backgrounds."""
    strip = Image.new("RGBA", (w, h * 50), (0, 0, 0, 0))
    for f in range(50):
        im = ss(w, h)
        d = ImageDraw.Draw(im)
        if f < NUM_WAVES:
            cyc = waves[f] / max(1e-6, np.max(np.abs(waves[f])))
            d.line(wave_path(cyc, w, h, cycles), fill=col + (255,), width=S(line), joint="curve")
        elif f == NUM_WAVES:                               # a Wavestation (or user) wave: a shimmering composite
            t = np.linspace(0, 1, 1024, endpoint=False)
            cyc = 0.6 * np.sin(2 * np.pi * t) + 0.3 * np.sin(6 * np.pi * t + 1) + 0.15 * np.sin(14 * np.pi * t)
            d.line(wave_path(cyc / np.max(np.abs(cyc)), w, h, cycles), fill=col + (255,), width=S(line), joint="curve")
        else:
            d.line((S(6), S(h / 2), S(w - 6), S(h / 2)), fill=col + (110,), width=S(line * 0.7))
        fr = glow(down(im, w, h), max(1.5, w / 120), 1.0)
        strip.alpha_composite(fr, (0, f * h))
    return strip


def knob_strip(size, col, frames=64, chrome=True, bipolar=False):
    """Chrome-capped knob with a neon value ring (the asset sheet's knobs, redrawn)."""
    Z = size * SS
    c = Z / 2
    base = Image.new("RGBA", (Z, Z), (0, 0, 0, 0))
    bd = ImageDraw.Draw(base)
    ring = (Z * 0.06, Z * 0.06, Z * 0.94, Z * 0.94)
    bd.arc(ring, 135, 405, fill=(60, 50, 80, 255), width=int(Z * 0.055))
    R = Z * 0.33
    # chrome cap: conic shading
    cap = np.zeros((Z, Z, 4), np.uint8)
    yy, xx = np.mgrid[0:Z, 0:Z].astype(np.float32)
    ang = np.arctan2(yy - c, xx - c)
    rad = np.hypot(xx - c, yy - c)
    shade = 0.55 + 0.45 * np.cos(ang * 2 + 0.6) ** 2
    tint = np.array([215, 200, 255], np.float32) if chrome else np.array([90, 80, 110], np.float32)
    for i in range(3):
        cap[..., i] = np.clip(tint[i] * shade + 30 * np.cos(ang * 6) * 0.3, 0, 255)
    cap[..., 3] = np.where(rad <= R, 255, 0)
    capim = Image.fromarray(cap, "RGBA")
    edge = Image.new("RGBA", (Z, Z), (0, 0, 0, 0))
    ImageDraw.Draw(edge).ellipse((c - R, c - R, c + R, c + R), outline=(40, 30, 60, 255), width=max(2, int(Z * 0.02)))
    base.alpha_composite(capim)
    base.alpha_composite(edge)
    base = base.resize((size, size), Image.LANCZOS)
    strip = Image.new("RGBA", (size, size * frames), (0, 0, 0, 0))
    for f in range(frames):
        v = f / (frames - 1)
        lay = Image.new("RGBA", (Z, Z), (0, 0, 0, 0))
        ld = ImageDraw.Draw(lay)
        end = 135 + 270 * v
        if bipolar:                                       # ring grows both ways from the top (centre = 0)
            if abs(v - 0.5) > 0.004:
                ld.arc(ring, min(270, end), max(270, end), fill=col + (255,), width=int(Z * 0.06))
            ld.line((c, Z * 0.02, c, Z * 0.1), fill=(200, 190, 230, 255), width=max(2, int(Z * 0.02)))
        elif v > 0.004:
            ld.arc(ring, 135, end, fill=col + (255,), width=int(Z * 0.06))
        a = math.radians(end)
        ld.line((c + R * 0.25 * math.cos(a), c + R * 0.25 * math.sin(a), c + R * 0.9 * math.cos(a), c + R * 0.9 * math.sin(a)),
                fill=(30, 20, 50, 255), width=int(Z * 0.05))
        lay = lay.resize((size, size), Image.LANCZOS)
        fr = base.copy()
        fr.alpha_composite(glow(lay, max(1.5, size / 26), 1.0))
        strip.alpha_composite(fr, (0, f * size))
    return strip


SEG = {"0": "abcdef", "1": "bc", "2": "abged", "3": "abgcd", "4": "fgbc", "5": "afgcd", "6": "afgedc", "7": "abc", "8": "abcdefg",
       "9": "abcdfg", " ": ""}


def seven_seg(w, h, ch, col=RED, dim=(60, 14, 18)):
    """A seven-segment digit (lit segments glow, unlit ones faintly visible)."""
    im = ss(w, h)
    d = ImageDraw.Draw(im)
    t = S(w * 0.16)
    x0, x1, y0, ym, y1 = S(w * 0.18), S(w * 0.82), S(h * 0.08), S(h * 0.5), S(h * 0.92)
    sk = S(w * 0.06)

    def seg(name, on):
        cc = (col if on else dim) + (255,)
        if name == "a": pts = [(x0 + t // 2 + sk, y0), (x1 - t // 2 + sk, y0), (x1 - t + sk, y0 + t), (x0 + t + sk, y0 + t)]
        elif name == "g": pts = [(x0 + t // 2, ym - t // 2), (x1 - t // 2, ym - t // 2), (x1 - t // 2 - t // 2, ym + t // 2), (x0 + t, ym + t // 2)]
        elif name == "d": pts = [(x0 + t - sk, y1 - t), (x1 - t - sk, y1 - t), (x1 - t // 2 - sk, y1), (x0 + t // 2 - sk, y1)]
        elif name == "f": pts = [(x0 + sk, y0 + t // 2), (x0 + t + sk, y0 + t), (x0 + t, ym - t // 2), (x0, ym)]
        elif name == "b": pts = [(x1 + sk, y0 + t // 2), (x1, ym), (x1 - t, ym - t // 2), (x1 - t + sk, y0 + t)]
        elif name == "e": pts = [(x0, ym), (x0 + t, ym + t // 2), (x0 + t - sk, y1 - t), (x0 - sk, y1 - t // 2)]
        else: pts = [(x1, ym), (x1 - sk, y1 - t // 2), (x1 - t - sk, y1 - t), (x1 - t, ym + t // 2)]
        d.polygon(pts, fill=cc)

    lit = SEG.get(ch, "")
    for s in "abcdefg":
        if s not in lit:
            seg(s, False)
    off = down(im, w, h)
    im = ss(w, h)
    d = ImageDraw.Draw(im)
    for s in lit:
        seg(s, True)
    on = glow(down(im, w, h), 3, 1.1)
    off.alpha_composite(on)
    return off


def digit_strip(w, h, col=RED):
    strip = Image.new("RGBA", (w, h * 11), (0, 0, 0, 0))
    for f in range(11):
        strip.alpha_composite(seven_seg(w, h, " " if f == 10 else str(f), col), (0, f * h))
    return strip


def pill(w, h, text, col, on, size=20):
    im = ss(w, h)
    d = ImageDraw.Draw(im)
    if on:
        d.rounded_rectangle((S(3), S(3), S(w - 3), S(h - 3)), S(8), fill=mix(col, (0, 0, 0), 0.35) + (255,), outline=mix(col, (255, 255, 255), 0.4) + (255,), width=S(2))
    else:
        d.rounded_rectangle((S(3), S(3), S(w - 3), S(h - 3)), S(8), fill=(26, 22, 36, 255), outline=mix(col, (0, 0, 0), 0.5) + (255,), width=S(1.6))
    im = down(im, w, h)
    if on:
        im = glow(im, 5, 0.9)
    im.alpha_composite(text_img(w, h, text, size, (255, 255, 255) if on else mix(col, (180, 180, 190), 0.5), (w // 2, h // 2 + 1), blur=3 if on else 0))
    return im


# ------------------------------------------------------------------------------------------ cell film strips
def cell_time(f):
    im = ss(CELL_W, CELL_H)
    d = ImageDraw.Draw(im)
    col = LANE_COL["Time"]
    frac = min(1.0, math.log2(TIMING_BEATS[f] / 0.125 + 1) / math.log2(4 / 0.125 + 1))
    bw = (CELL_W - 16) * (0.15 + 0.85 * frac)
    d.rounded_rectangle((S(8), S(CELL_H - 26), S(8 + bw), S(CELL_H - 14)), S(4), fill=col + (230,))
    out = glow(down(im, CELL_W, CELL_H), 2.5, 0.9)
    out.alpha_composite(text_img(CELL_W, CELL_H, TIMING[f], 22 if len(TIMING[f]) < 5 else 19, INK, (CELL_W // 2, 30)))
    return out


def cell_wave(waves, f):
    im = ss(CELL_W, CELL_H)
    d = ImageDraw.Draw(im)
    cyc = waves[f] / max(1e-6, np.max(np.abs(waves[f])))
    pts = [(x + S(6), y) for x, y in wave_path(cyc, CELL_W - 12, CELL_H, cycles=1, amp=0.34)]
    d.line(pts, fill=LANE_COL["Wave"] + (255,), width=S(2.2), joint="curve")
    out = glow(down(im, CELL_W, CELL_H), 2.2, 1.0)
    return out


def cell_pitch(v):
    im = ss(CELL_W, CELL_H)
    d = ImageDraw.Draw(im)
    col = LANE_COL["Pitch"]
    mid = CELL_H / 2 + 8
    hgt = (CELL_H / 2 - 16) * (v / 24.0)
    if v != 0:
        d.rectangle((S(CELL_W / 2 - 9), S(min(mid, mid - hgt)), S(CELL_W / 2 + 9), S(max(mid, mid - hgt))), fill=col + (230,))
    d.line((S(10), S(mid), S(CELL_W - 10), S(mid)), fill=col + (110,), width=S(1))
    out = glow(down(im, CELL_W, CELL_H), 2.5, 0.9)
    out.alpha_composite(text_img(CELL_W, CELL_H, ("+%d" % v) if v > 0 else str(v), 20, INK, (CELL_W // 2, 13)))
    return out


def cell_shape(v):
    im = ss(CELL_W, CELL_H)
    d = ImageDraw.Draw(im)
    col = LANE_COL["Shape"]
    x0, x1, top, bot = 8, CELL_W - 8, 26, CELL_H - 10
    k = (v / 100.0) ** 1.3 * 9.0
    pts = []
    for i in range(41):
        t = i / 40
        a = math.exp(-k * t) if v > 0 else 1.0
        pts.append((S(x0 + (x1 - x0) * t), S(bot - (bot - top) * a)))
    poly = [(S(x0), S(bot))] + pts + [(S(x1), S(bot))]
    d.polygon(poly, fill=col + (60,))
    d.line(pts, fill=col + (255,), width=S(2.2))
    out = glow(down(im, CELL_W, CELL_H), 2.2, 0.9)
    out.alpha_composite(text_img(CELL_W, CELL_H, str(v), 20, INK, (CELL_W // 2, 13)))
    return out


def cell_mod(v):
    im = ss(CELL_W, CELL_H)
    d = ImageDraw.Draw(im)
    col = LANE_COL["Mod"]
    top, bot = 28, CELL_H - 10
    y = bot - (bot - top) * v / 100.0
    if v > 0:
        d.rounded_rectangle((S(14), S(y), S(CELL_W - 14), S(bot)), S(3), fill=col + (200,))
    out = glow(down(im, CELL_W, CELL_H), 2.5, 0.9)
    out.alpha_composite(text_img(CELL_W, CELL_H, str(v), 20, INK, (CELL_W // 2, 13)))
    return out


def lane_cells(lane):
    """8 frames, one per lane length: the cell glass, hatched past the lane's length.
    Bound straight to the lane's Length parameter."""
    col = LANE_COL[lane]
    w = STEPS * CELL_W
    strip = Image.new("RGBA", (w, CELL_H * STEPS), (0, 0, 0, 0))
    for f in range(STEPS):
        ln = f + 1
        im = Image.new("RGBA", (w, CELL_H), (0, 0, 0, 0))
        dd = ImageDraw.Draw(im)
        for k in range(STEPS):
            box = (k * CELL_W + 3, 3, (k + 1) * CELL_W - 4, CELL_H - 4)
            if k >= ln:
                dd.rounded_rectangle(box, 8, fill=(8, 7, 12, 235), outline=(44, 40, 56, 255), width=1)
                for q in range(box[0] - CELL_H, box[2], 9):
                    dd.line((max(box[0] + 4, q), box[3] - 4 - max(0, box[0] + 4 - q), min(box[2] - 4, q + CELL_H),
                             box[1] + 4 + max(0, q + CELL_H - box[2] + 4)), fill=(36, 32, 48, 255), width=1)
            else:
                dd.rounded_rectangle(box, 8, fill=(30, 24, 46, 235), outline=mix(col, (0, 0, 0), 0.45) + (255,), width=2)
        strip.alpha_composite(im, (0, f * CELL_H))
    return strip


def lane_head(lane):
    """9 frames: no playhead, then the lit cell for steps 1-8 (transparent elsewhere)."""
    col = LANE_COL[lane]
    w = STEPS * CELL_W
    strip = Image.new("RGBA", (w, CELL_H * (STEPS + 1)), (0, 0, 0, 0))
    for f in range(1, STEPS + 1):
        k = f - 1
        box = (k * CELL_W + 3, 3, (k + 1) * CELL_W - 4, CELL_H - 4)
        lay = Image.new("RGBA", (w, CELL_H), (0, 0, 0, 0))
        ImageDraw.Draw(lay).rounded_rectangle(box, 8, fill=mix(col, (0, 0, 0), 0.55) + (255,), outline=mix(col, (255, 255, 255), 0.5) + (255,), width=2)
        strip.alpha_composite(glow(lay, 4, 0.9), (0, f * CELL_H))
    return strip


def len_strip(col):
    """Lane length 1-8 as a small neon number in a ring (knob film strip, 8 frames)."""
    size = 52
    strip = Image.new("RGBA", (size, size * 8), (0, 0, 0, 0))
    for f in range(8):
        im = ss(size, size)
        d = ImageDraw.Draw(im)
        d.ellipse((S(4), S(4), S(size - 4), S(size - 4)), fill=(20, 16, 30, 255), outline=col + (255,), width=S(2))
        for k in range(8):
            a = math.radians(-90 + k * 45)
            r = size / 2 - 8
            cx, cy = size / 2 + r * math.cos(a), size / 2 + r * math.sin(a)
            d.ellipse((S(cx - 2.2), S(cy - 2.2), S(cx + 2.2), S(cy + 2.2)), fill=(col if k <= f else (70, 60, 90)) + (255,))
        fr = glow(down(im, size, size), 2.5, 0.8)
        fr.alpha_composite(text_img(size, size, str(f + 1), 22, INK, (size // 2, size // 2 + 1)))
        strip.alpha_composite(fr, (0, f * size))
    return strip


def meter_strip(w, h, col):
    strip = Image.new("RGBA", (w, h * 21), (0, 0, 0, 0))
    for f in range(21):
        im = Image.new("RGBA", (w, h), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        seg = 10
        sh = (h - 4) / seg
        for k in range(seg):
            y1 = h - 2 - k * sh
            lit = k < round(f / 20 * seg)
            c = mix(col, (255, 255, 255), 0.2) if lit else (44, 36, 60)
            d.rectangle((2, y1 - sh + 2, w - 3, y1 - 1), fill=c + (255,))
        strip.alpha_composite(glow(im, 2, 0.6) if f else im, (0, f * h))
    return strip


# ------------------------------------------------------------------------------------------ TUI entries
def label_text(name, text, x, y, w, h, size=20, colour="ffb0a6c8", just="left verticallyCentred", case="Upper Case"):
    """Fixed text. SDK 1.2: a Label draws nothing while its handle is invalid, so it is bound to Data,
    remapped to Parameter 0 (a parameter that always exists)."""
    ts = O(("version", 1), ("font", O(("version", 1), ("name", "Titillium Web"), ("style", "SemiBold"), ("height", float(size)))),
           ("colour", colour), ("justification", just), ("case", case))
    return entry(name, "Label", O(("version", 1), ("textStyle", ts), ("type", "Text"), ("handleName", "Data"), ("text", text)),
                 bounds(x, y, w, h), remap=[("Data", "Parameter 0")])


def label_value(name, handle, x, y, w, h, size=22, colour="fff6eeff", just="horizontallyCentred verticallyCentred"):
    ts = O(("version", 1), ("font", O(("version", 1), ("name", "Titillium Web"), ("style", "SemiBold"), ("height", float(size)))),
           ("colour", colour), ("justification", just), ("case", "Original"))
    return entry(name, "Label", O(("version", 1), ("textStyle", ts), ("type", "Value"), ("handleName", handle)), bounds(x, y, w, h, hide=True))


def image(name, path, x, y, w, h):
    return entry(name, "Image", O(("version", 2), ("imageType", "Regular"), ("colour", "0"), ("image", path)), bounds(x, y, w, h))


def strip_image(name, path, frames, handle, x, y, w, h):
    return entry(name, "Image", O(("version", 2), ("imageType", "FilmStrip"), ("colour", "0"), ("image", path),
                                  ("numFrames", frames), ("handleName", handle)), bounds(x, y, w, h))


def knob(name, handle, strip, frames, x, y, w, h):
    data = O(("version", 3), ("knobType", "FilmStrip"), ("filmStrip", strip), ("numFrames", frames), ("invert", False),
             ("dragOrientation", "Vertical"), ("handleName", handle))
    return entry(name, "Knob", data, bounds(x, y, w, h, focus="Yes"))


def toggle(name, handle, on_img, off_img, x, y, w, h):
    data = O(("version", 2), ("onImage", on_img), ("offImage", off_img), ("buttonId", 1), ("numButtonsInGroup", 1),
             ("handleName", handle), ("gestureBehaviour", "Instant"))
    return entry(name, "Button", data, bounds(x, y, w, h))


def xypad(name, xh, yh, img, x, y, w, h):
    return entry(name, "XYPad", O(("version", 1), ("xPositionHandle", xh), ("yPositionHandle", yh), ("image", img)), bounds(x, y, w, h))


# ------------------------------------------------------------------------------------------ pages
MAIN_KNOBS = [("Cutoff", "CUTOFF", PINK), ("Resonance", "RESO", PINK), ("Mod Amount", "MOD AMT", VIOLET), ("Xfade", "XFADE", CYAN),
              ("Swing", "SWING", CYAN)]


def lanes_page(P):
    c = [image("bg", "lanes_bg.png", 0, 0, W, H)]
    for d in range(3):
        c.append(strip_image("bpm %d" % d, "digit_red.png", 11, P("BPM Digit %d" % (d + 1)), 342 + d * 34, 18, 32, 52))
    c.append(label_text("bpm cap", "BPM", 446, 30, 60, 28, 22, hexa(RED)))
    c.append(toggle("song sync", P("Lane Sync"), "key_song_on.png", "key_song_off.png", 520, 18, 150, 52))
    c.append(toggle("vec env", P("Vec Env"), "key_vecenv_on.png", "key_vecenv_off.png", 680, 18, 120, 52))
    c.append(toggle("pads", P("MPCe Pads"), "key_pad_small_on.png", "key_pad_small_off.png", 810, 18, 120, 52))
    for i, lane in enumerate(LANES):
        y = ROW_Y0 + i * ROW_H
        c.append(label_text("tag %s" % lane, lane.upper(), TAG_X + 10, y + 10, TAG_W - 12, 30, 24, hexa(LANE_COL[lane])))
        c.append(label_value("pos %s" % lane, P("%s Lane View" % lane), TAG_X + 10, y + 44, TAG_W - 12, 26, 22, hexa(MUTED), "left verticallyCentred"))
        c.append(strip_image("lane %s" % lane, "lane_%s.png" % lane.lower(), STEPS, P("%s Length" % lane), CELL_X0, y + 8, STEPS * CELL_W, CELL_H))
        c.append(strip_image("head %s" % lane, "head_%s.png" % lane.lower(), STEPS + 1, P("%s Lane View" % lane), CELL_X0, y + 8, STEPS * CELL_W, CELL_H))
        cells = {"Time": ("cells_time.png", 10), "Wave": ("cells_wave.png", NUM_WAVES), "Pitch": ("cells_pitch.png", 49),
                 "Shape": ("cells_shape.png", 101), "Mod": ("cells_mod.png", 101)}[lane]
        for k in range(STEPS):
            c.append(knob("%s %d" % (lane, k + 1), P("%s %d" % (lane, k + 1)), cells[0], cells[1], CELL_X0 + k * CELL_W, y + 8, CELL_W, CELL_H))
        c.append(knob("%s len" % lane, P("%s Length" % lane), "len_%s.png" % lane.lower(), 8, CTRL_X, y + 10, 52, 52))
        c.append(label_text("%s len cap" % lane, "LEN", CTRL_X, y + 64, 52, 26, 22, hexa(MUTED), "horizontallyCentred verticallyCentred"))
        c.append(knob("%s rnd" % lane, P("%s Random" % lane), "knob_rnd.png", 64, CTRL_X + 58, y + 12, 50, 50))
        c.append(label_text("%s rnd cap" % lane, "RND", CTRL_X + 56, y + 64, 54, 26, 22, hexa(MUTED), "horizontallyCentred verticallyCentred"))
    x, y, w, h = SCOPE
    c.append(strip_image("scope", "scope_big.png", 50, P("Wave Scope"), x, y, w, h))
    c.append(label_value("scope name", P("Wave Scope"), x + 14, y + 8, 300, 32, 24, hexa(INK), "left verticallyCentred"))
    for l, letter in enumerate("ABCD"):
        lx = x + l * (LAYER_W + 8)
        c.append(strip_image("scope %s" % letter, "scope_small.png", 50, P("%s Scope" % letter), lx + 4, LAYER_Y + 30, LAYER_W - 30, 64))
        c.append(strip_image("mix %s" % letter, "meter.png", 21, P("%s Mix View" % letter), lx + LAYER_W - 24, LAYER_Y + 10, 18, 92))
        c.append(label_text("layer %s" % letter, letter, lx + 8, LAYER_Y + 4, 30, 26, 22, hexa(CYAN)))
    for k, (pname, cap, col) in enumerate(MAIN_KNOBS):
        kx = 812 + k * 92
        c.append(knob("main %s" % pname, P(pname), "knob_main_%d.png" % k, 64, kx + 14, KNOB_ROW_Y + 4, 64, 64))
        c.append(label_text("main cap %d" % k, cap, kx, KNOB_ROW_Y + 70, 92, 26, 22, hexa(MUTED), "horizontallyCentred verticallyCentred"))
        c.append(label_value("main val %d" % k, P(pname), kx, KNOB_ROW_Y + 96, 92, 28, 22, hexa(INK)))
    return tab("LANES", c, hexa(BG))


SWITCHES = [("Vec Env", "VEC ENV", PINK), ("Patch Env", "KNOB ENV", CYAN), ("Lane Sync", "SONG SYNC", CYAN), ("Syx Clock", "FIT 1/16", ORANGE)]
READOUTS = [("Xfade", "XFADE"), ("Syx Speed", "SPEED"), ("Cutoff", "CUTOFF"), ("Vector LFO", "VECTOR LFO")]


def perform_page(P):
    ink = hexa(INK)
    c = [image("bg", "perform_bg.png", 0, 0, W, H),
         label_value("bank", P("WS Bank"), 104, 98, 610, 40, 24, hexa(CYAN), "left verticallyCentred"),
         label_value("patch", P("WS Patch"), 104, 146, 610, 70, 40, ink, "left verticallyCentred"),
         label_value("seq", P("Syx Seq"), 104, 230, 610, 38, 24, hexa(PINK), "left verticallyCentred"),
         label_value("info", P("WS Info"), 104, 278, 610, 38, 22, hexa(MUTED), "left verticallyCentred")]
    for i, cap in enumerate(["BANK", "PATCH", "SEQ", "OSC"]):
        c.append(label_text("lcd cap %d" % i, cap, 32, [104, 166, 236, 284][i], 70, 26, 22, hexa(MUTED)))
    for i, (name, cap, col) in enumerate(SWITCHES):
        slug = cap.lower().replace(" ", "_").replace("/", "")
        c.append(toggle("key %d" % i, P(name), "pk_%s_on.png" % slug, "pk_%s_off.png" % slug, 16 + i * 180, 352, 170, 60))
    for i, (name, cap) in enumerate(READOUTS):
        x = 16 + i * 180
        c.append(label_text("r cap %d" % i, cap, x + 14, 436, 150, 26, 22, hexa(MUTED)))
        c.append(label_value("r val %d" % i, P(name), x + 14, 464, 150, 44, 26, ink, "left verticallyCentred"))
    c.append(label_text("hint", "Q-LINKS 1-3: BANK, PATCH, SEQUENCE   5-6: JOYSTICK", 24, 548, 700, 30, 22, hexa(MUTED)))
    c.append(image("joystick", "joystick.png", 756, 66, 500, 500))
    c.append(xypad("vector", P("Vector X"), P("Vector Y"), "joystick_knob.png", 756, 66, 500, 500))
    c.append(label_text("js cap", "VECTOR   A  B  C  D", 756, 574, 500, 30, 22, hexa(CYAN), "horizontallyCentred verticallyCentred"))
    return tab("PERFORM", c, hexa(BG))


# ------------------------------------------------------------------------------------------ images
def logo_from_sheet():
    """The WAVE LANES / Echoscape Records lettering, cut from ECHOSCAPE's own asset sheet."""
    src = Image.open(os.path.join(ART, "asset_sheet.jpg")).convert("RGB").crop((478, 596, 892, 700))
    arr = np.asarray(src).astype(np.float32)
    a = np.clip((arr.max(axis=2) - 34) * 2.2, 0, 255)          # key out the dark backdrop
    out = np.dstack([arr, a]).astype(np.uint8)
    return Image.fromarray(out, "RGBA").resize((312, 78), Image.LANCZOS)


def make_images(out, waves):
    # LANES background
    bg = panel_texture(W, H, 3)
    bar = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    ImageDraw.Draw(bar).rectangle((0, 0, W, 3), fill=PINK + (255,))
    bg.alpha_composite(glow(bar, 4, 0.8))
    bg.alpha_composite(logo_from_sheet(), (14, 6))
    neon_box(bg, (334, 10, 510, 78), RED, r=8, fill=(18, 6, 8, 240), blur=3, strength=0.5)
    for i, lane in enumerate(LANES):
        y = ROW_Y0 + i * ROW_H
        neon_box(bg, (8, y + 2, 806, y + ROW_H - 4), LANE_COL[lane], r=12, width=1, fill=(16, 14, 26, 200), blur=3, strength=0.35)
    neon_box(bg, (SCOPE[0] - 4, SCOPE[1] - 4, SCOPE[0] + SCOPE[2] + 4, SCOPE[1] + SCOPE[3] + 4), PINK, r=14, width=3, fill=(0, 0, 0, 255), blur=6, strength=0.9)
    bg.alpha_composite(sunset_screen(SCOPE[2], SCOPE[3]), (SCOPE[0], SCOPE[1]))
    for l in range(4):
        lx = SCOPE[0] + l * (LAYER_W + 8)
        neon_box(bg, (lx, LAYER_Y, lx + LAYER_W, LAYER_Y + LAYER_H), CYAN, r=10, width=2, fill=(8, 10, 24, 240), blur=3, strength=0.6)
    neon_box(bg, (SCOPE[0] - 4, KNOB_ROW_Y - 6, 1270, 620), VIOLET, r=12, width=1, fill=(16, 14, 26, 200), blur=3, strength=0.35)
    bg.save(os.path.join(out, "lanes_bg.png"))

    digit_strip(32, 52).save(os.path.join(out, "digit_red.png"))
    pill(150, 52, "SONG SYNC", CYAN, True).save(os.path.join(out, "key_song_on.png"))
    pill(150, 52, "SONG SYNC", CYAN, False).save(os.path.join(out, "key_song_off.png"))
    pill(120, 52, "VEC ENV", PINK, True).save(os.path.join(out, "key_vecenv_on.png"))
    pill(120, 52, "VEC ENV", PINK, False).save(os.path.join(out, "key_vecenv_off.png"))
    for lane in LANES:
        lane_cells(lane).save(os.path.join(out, "lane_%s.png" % lane.lower()))
        lane_head(lane).save(os.path.join(out, "head_%s.png" % lane.lower()))
        len_strip(LANE_COL[lane]).save(os.path.join(out, "len_%s.png" % lane.lower()))

    def cells(name, frames, fn):
        strip = Image.new("RGBA", (CELL_W, CELL_H * frames), (0, 0, 0, 0))
        for f in range(frames):
            strip.alpha_composite(fn(f), (0, f * CELL_H))
        strip.save(os.path.join(out, name))

    cells("cells_time.png", 10, cell_time)
    cells("cells_wave.png", NUM_WAVES, lambda f: cell_wave(waves, f))
    cells("cells_pitch.png", 49, lambda f: cell_pitch(f - 24))
    cells("cells_shape.png", 101, cell_shape)
    cells("cells_mod.png", 101, cell_mod)
    knob_strip(50, MUTED, chrome=False).save(os.path.join(out, "knob_rnd.png"))
    for k, (_, _, col) in enumerate(MAIN_KNOBS):
        knob_strip(64, col).save(os.path.join(out, "knob_main_%d.png" % k))
    scope_strip(waves, SCOPE[2] * 2 // 3, SCOPE[3] * 2 // 3, CYAN, line=2.4, cycles=2).save(os.path.join(out, "scope_big.png"))   # stretched x1.5 on screen
    scope_strip(waves, LAYER_W - 30, 64, PINK, line=2.0, cycles=1).save(os.path.join(out, "scope_small.png"))
    meter_strip(18, 92, CYAN).save(os.path.join(out, "meter.png"))

    # PERFORM background: neon LCD, readout plates, title
    pb = panel_texture(W, H, 5)
    bar = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    ImageDraw.Draw(bar).rectangle((0, 0, W, 3), fill=PINK + (255,))
    pb.alpha_composite(glow(bar, 4, 0.8))
    pb.alpha_composite(logo_from_sheet().resize((240, 60), Image.LANCZOS), (16, 6))
    pb.alpha_composite(text_img(W, H, "VECTOR  /  WAVE SEQUENCE  SYNTHESIZER", 20, MUTED, (276, 38), anchor="lm"), (0, 0))
    neon_box(pb, (16, 80, 732, 330), CYAN, r=14, width=3, fill=(6, 8, 20, 250), blur=6, strength=0.8)
    scr = Image.new("RGBA", (708, 242), (0, 0, 0, 0))
    sd = ImageDraw.Draw(scr)
    for yy in range(0, 242, 3):
        sd.line((0, yy, 708, yy), fill=(40, 230, 255, 10))
    sd.line((12, 142, 696, 142), fill=(40, 230, 255, 70), width=1)
    pb.alpha_composite(scr, (20, 84))
    for i in range(4):
        x = 16 + i * 180
        neon_box(pb, (x, 428, x + 170, 516), VIOLET, r=10, width=1, fill=(18, 14, 30, 230), blur=3, strength=0.4)
    pb.save(os.path.join(out, "perform_bg.png"))
    for _, cap, col in SWITCHES:
        slug = cap.lower().replace(" ", "_").replace("/", "")
        pill(170, 60, cap, col, True).save(os.path.join(out, "pk_%s_on.png" % slug))
        pill(170, 60, cap, col, False).save(os.path.join(out, "pk_%s_off.png" % slug))

    S_ = 500                                               # vector joystick: neon diamond over a dim sunset grid
    js = sunset_screen(S_, S_, 9)
    dark = Image.new("RGBA", (S_, S_), (0, 0, 0, 150))
    js.alpha_composite(dark)
    lay = Image.new("RGBA", (S_, S_), (0, 0, 0, 0))
    jd = ImageDraw.Draw(lay)
    jd.polygon([(30, S_ / 2), (S_ / 2, 30), (S_ - 30, S_ / 2), (S_ / 2, S_ - 30)], outline=PINK + (255,))
    for k in range(1, 4):
        q = 30 + k * (S_ / 2 - 30) / 4
        jd.polygon([(q, S_ / 2), (S_ / 2, S_ - q), (S_ - q, S_ / 2), (S_ / 2, q)], outline=(150, 90, 255, 140))
    jd.line((30, S_ / 2, S_ - 30, S_ / 2), fill=CYAN + (120,), width=1)
    jd.line((S_ / 2, 30, S_ / 2, S_ - 30), fill=CYAN + (120,), width=1)
    js.alpha_composite(glow(lay, 3, 0.9))
    for letter, (x, y, an) in {"A": (10, S_ / 2, "lm"), "B": (S_ / 2, 6, "mt"), "C": (S_ - 10, S_ / 2, "rm"), "D": (S_ / 2, S_ - 6, "mb")}.items():
        js.alpha_composite(text_img(S_, S_, letter, 32, INK, (x, y), anchor=an, blur=3))
    frame = Image.new("RGBA", (S_, S_), (0, 0, 0, 0))
    ImageDraw.Draw(frame).rounded_rectangle((2, 2, S_ - 3, S_ - 3), 20, outline=CYAN + (255,), width=4)
    js.alpha_composite(glow(frame, 4, 0.8))
    mask = Image.new("L", (S_, S_), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, S_ - 1, S_ - 1), 22, fill=255)
    js.putalpha(mask)
    js.save(os.path.join(out, "joystick.png"))
    kn = ss(64, 64)
    kd = ImageDraw.Draw(kn)
    kd.ellipse((S(14), S(14), S(50), S(50)), fill=(255, 90, 210, 255), outline=(255, 220, 250, 255), width=S(2))
    kd.ellipse((S(22), S(19), S(34), S(29)), fill=(255, 230, 250, 220))
    glow(down(kn, 64, 64), 5, 1.2).save(os.path.join(out, "joystick_knob.png"))



def make_browser_images(dest, waves):
    """Sounds-mode tile (270 x 110, name inside) and Track Edit icon (64 x 64 circle with an arrow)."""
    os.makedirs(dest, exist_ok=True)
    tw, th = 270, 110
    tile = sunset_screen(tw, th, 4)
    lay = Image.new("RGBA", (tw, th), (0, 0, 0, 0))
    cyc = waves[37] / np.max(np.abs(waves[37]))
    im = ss(tw, th)
    ImageDraw.Draw(im).line(wave_path(cyc, tw, th, cycles=3, amp=0.30), fill=CYAN + (200,), width=S(2), joint="curve")
    tile.alpha_composite(glow(down(im, tw, th), 2, 0.8))
    logo = logo_from_sheet()
    lw = 228
    logo = logo.resize((lw, int(logo.size[1] * lw / logo.size[0])), Image.LANCZOS)
    halo = Image.new("RGBA", (tw, th), (0, 0, 0, 0))
    sil = Image.new("RGBA", logo.size, (0, 0, 0, 255))
    sil.putalpha(logo.getchannel("A"))
    halo.alpha_composite(sil, ((tw - lw) // 2, (th - logo.size[1]) // 2))
    halo = halo.filter(ImageFilter.GaussianBlur(4))
    halo.putalpha(halo.getchannel("A").point(lambda v: v * 7 // 10))
    tile.alpha_composite(halo)
    tile.alpha_composite(logo, ((tw - lw) // 2, (th - logo.size[1]) // 2))
    mask = Image.new("L", (tw, th), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, tw - 1, th - 1), 4, fill=255)
    tile.putalpha(mask)
    tile.save(os.path.join(dest, "soundsmode.png"))
    Z = 256
    pic = sunset_screen(Z, Z, 6)
    im = ss(Z, Z)
    ImageDraw.Draw(im).line(wave_path(cyc, Z, Z, cycles=1.5, amp=0.25), fill=CYAN + (255,), width=S(5), joint="curve")
    pic.alpha_composite(glow(down(im, Z, Z), 4, 1.0))
    arrow = Image.new("RGBA", (Z, Z), (0, 0, 0, 0))
    ad = ImageDraw.Draw(arrow)
    ad.line((Z * 0.34, Z * 0.5, Z * 0.64, Z * 0.5), fill=(255, 255, 255, 255), width=20)
    ad.line((Z * 0.52, Z * 0.36, Z * 0.66, Z * 0.5, Z * 0.52, Z * 0.64), fill=(255, 255, 255, 255), width=20, joint="curve")
    sh = Image.new("RGBA", (Z, Z), (0, 0, 0, 0))
    shs = Image.new("RGBA", (Z, Z), (0, 0, 0, 255))
    shs.putalpha(arrow.getchannel("A").filter(ImageFilter.MaxFilter(9)))
    sh.alpha_composite(shs.filter(ImageFilter.GaussianBlur(6)))
    pic.alpha_composite(sh)
    pic.alpha_composite(arrow)
    rim = Image.new("RGBA", (Z, Z), (0, 0, 0, 0))                # bright neon rim so it stands out on the grey panel
    ImageDraw.Draw(rim).ellipse((6, 6, Z - 7, Z - 7), outline=PINK + (255,), width=18)
    pic.alpha_composite(glow(rim, 6, 0.9))
    mask = Image.new("L", (Z, Z), 0)
    ImageDraw.Draw(mask).ellipse((2, 2, Z - 3, Z - 3), fill=255)
    pic.putalpha(mask)
    pic.resize((64, 64), Image.LANCZOS).save(os.path.join(dest, "trackedit.png"))


# ------------------------------------------------------------------------------------------ preview
def preview(skins, params, out_dir, values=None):
    norm = {p["index"]: p["default"] for p in params}
    text = {p["index"]: p["display"] for p in params}
    for i, (n, t) in (values or {}).items():
        norm[i], text[i] = n, t
    tui = load_pairs(os.path.join(skins, "TUI.json"))
    cache = {}

    def img(nm):
        if nm not in cache:
            cache[nm] = Image.open(os.path.join(skins, nm)).convert("RGBA")
        return cache[nm]

    def pidx(h):
        return int(h.split("Parameter ")[-1])

    fonts = {}

    def fnt(hgt):
        if hgt not in fonts:
            p = os.path.join(FONTS, "TitilliumWeb-SemiBold.ttf")
            pr = ImageFont.truetype(p, 100); a, dsc = pr.getmetrics()
            fonts[hgt] = ImageFont.truetype(p, max(6, int(round(100.0 * hgt / (a + dsc)))))
        return fonts[hgt]

    for t in get(get(tui, "pageData"), "tabs"):
        name = get(t, "tabName")
        if name not in ("LANES", "PERFORM"):
            continue
        im = Image.new("RGBA", (W, H), BG + (255,))
        d = ImageDraw.Draw(im)
        for e in get(get(t, "componentDefinition"), "componentsData"):
            cd = get(e, "componentData"); typ = get(cd, "type"); data = get(cd, "data"); b = get(e, "bounds")
            x, y, w, h = [int(v) for v in get(b, "bounds").split()]
            if typ == "Image":
                st = img(get(data, "image"))
                try:
                    n = get(data, "numFrames")
                    fh = st.size[1] // n
                    f = int(round(norm[pidx(get(data, "handleName"))] * (n - 1)))
                    im.alpha_composite(st.crop((0, f * fh, st.size[0], f * fh + fh)).resize((w, h)), (x, y))
                except KeyError:
                    im.alpha_composite(st.crop((0, 0, w, h)), (x, y))
            elif typ == "Knob":
                st = img(get(data, "filmStrip")); n = get(data, "numFrames"); fh = st.size[1] // n
                f = int(round(norm[pidx(get(data, "handleName"))] * (n - 1)))
                im.alpha_composite(st.crop((0, f * fh, st.size[0], f * fh + fh)).resize((w, h)), (x, y))
            elif typ == "Button":
                ix = pidx(get(data, "handleName"))
                on = norm[ix] > 0.5
                im.alpha_composite(img(get(data, "onImage" if on else "offImage")).resize((w, h)), (x, y))
            elif typ == "XYPad":
                k = img(get(data, "image"))
                kx = x + norm[pidx(get(data, "xPositionHandle"))] * w - k.size[0] / 2
                ky = y + (1 - norm[pidx(get(data, "yPositionHandle"))]) * h - k.size[1] / 2
                im.alpha_composite(k, (int(kx), int(ky)))
            elif typ == "Label":
                ts = get(data, "textStyle"); f = get(ts, "font")
                s = text[pidx(get(data, "handleName"))] if get(data, "type") == "Value" else get(data, "text")
                if get(ts, "case") == "Upper Case":
                    s = s.upper()
                c = get(ts, "colour"); col = tuple(int(c[i:i + 2], 16) for i in (2, 4, 6))
                ft = fnt(int(get(f, "height")))
                while ft.getlength(s) > w and len(s) > 1:
                    s = s[:-2] + "\u2026"
                just = get(ts, "justification")
                cen = "horizontallyCentred" in just
                d.text((x + w / 2 if cen else x, y + h / 2), s, font=ft, fill=col + (255,), anchor="mm" if cen else "lm")
        im.convert("RGB").save(os.path.join(out_dir, "WaveLanes_%s_preview.png" % name))


# ------------------------------------------------------------------------------------------ build
PAGES = [
    ("WS BANK", ["WS Bank", "WS Patch", "Syx Seq", "Syx Speed", "Syx Clock", "Vec Env", "Patch Env", "Xfade",
                 "Vector X", "Vector Y", "Cutoff", "Resonance", "Attack", "Release", "Reverb Mix", "Output"]),
    ("MAIN", ["Cutoff", "Resonance", "Mod Amount", "Output", "Attack", "Release", "Glide", "Drive", "Xfade", "Swing",
              "Lane Sync", "Syx Seq", "Delay Mix", "Delay Time", "Reverb Mix", "Syx Speed"]),
    ("VECTOR", ["Vector X", "Vector Y", "Vector LFO", "Vec Depth", "A Wave", "B Wave", "C Wave", "D Wave",
                "A Octave", "B Octave", "C Octave", "D Octave", "A Level", "B Level", "C Level", "D Level"]),
    ("TIME/WV", ["Time %d" % i for i in range(1, 9)] + ["Wave %d" % i for i in range(1, 9)]),
    ("PITCH/SH", ["Pitch %d" % i for i in range(1, 9)] + ["Shape %d" % i for i in range(1, 9)]),
    ("MOD/LEN", ["Mod %d" % i for i in range(1, 9)] + ["Time Length", "Wave Length", "Pitch Length", "Shape Length", "Mod Length", "Detune"]),
    ("RANDOM", ["Time Random", "Wave Random", "Pitch Random", "Shape Random", "Mod Random"]),
    # 1.3 mod matrix: one slot per row (source, destination, amount), the LFOs down the right
    ("SLOTS", ["Slot 1 Source", "Slot 1 Dest", "Slot 1 Amount", "LFO 1 Shape",
                "Slot 2 Source", "Slot 2 Dest", "Slot 2 Amount", "LFO 1 Rate",
                "Slot 3 Source", "Slot 3 Dest", "Slot 3 Amount", "LFO 2 Shape",
                "Slot 4 Source", "Slot 4 Dest", "Slot 4 Amount", "LFO 2 Rate"]),
    ("LFO/ENV", ["Slot 5 Source", "Slot 5 Dest", "Slot 5 Amount", "LFO 1 Sync",
                 "Slot 6 Source", "Slot 6 Dest", "Slot 6 Amount", "LFO 2 Sync",
                 "Mod Env Attack", "Mod Env Decay", "Mod Env Sustain", None]),
]
# 1.3: synthwave art on every generated page. Colours per row of 4 controls, and a subtitle for the header.
PAGE_ART = {
    "WS BANK":  ([CYAN, CYAN, PINK, PINK], "WAVESTATION BANK  /  PATCH  /  SEQUENCE"),
    "MAIN":     ([PINK, PINK, VIOLET, CYAN], "FILTER  /  ENVELOPE  /  SYNC  /  FX"),
    "VECTOR":   ([VIOLET, CYAN, ORANGE, PINK], "VECTOR JOYSTICK  /  LAYERS A - D"),
    "TIME/WV":  ([CYAN, CYAN, PINK, PINK], "TIME LANE  /  WAVE LANE"),
    "PITCH/SH": ([LANE_COL["Pitch"], LANE_COL["Pitch"], LANE_COL["Shape"], LANE_COL["Shape"]], "PITCH LANE  /  SHAPE LANE"),
    "MOD/LEN":  ([VIOLET, VIOLET, CYAN, CYAN], "MOD LANE  /  LANE LENGTHS"),
    "RANDOM":   ([PINK, PINK, PINK, PINK], "LANE RANDOMNESS"),
    "SLOTS":    ([PINK, CYAN, VIOLET, ORANGE], "MOD SLOTS 1 - 4 AS KNOBS  ·  SOURCE  ›  DEST  ›  AMOUNT"),
    "LFO/ENV":  ([PINK, CYAN, VIOLET, VIOLET], "MOD SLOTS 5 - 6  /  LFO SYNC  /  MOD ENVELOPE"),
}
SLOT_X = [23, 343, 663, 983]
SLOT_Y = [45, 196, 346, 497]
SLOT_W, SLOT_H = 278, 107


def page_slug(name):
    return "bg_" + name.lower().replace("/", "_").replace(" ", "_") + ".png"


def page_background(name, controls):
    """A generated page's backdrop: header with the logo, a neon card under every control, and a sunset
    screen filling any rows the page doesn't use."""
    cols, sub = PAGE_ART[name]
    im = panel_texture(W, H, 11 + len(name))
    bar = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    ImageDraw.Draw(bar).rectangle((0, 0, W, 3), fill=PINK + (255,))
    im.alpha_composite(glow(bar, 4, 0.8))
    im.alpha_composite(logo_from_sheet().resize((150, 38), Image.LANCZOS), (W - 162, 4))
    im.alpha_composite(text_img(W, H, name, 22, cols[0], (SLOT_X[0] + 4, 24), anchor="lm", blur=3), (0, 0))
    im.alpha_composite(text_img(W, H, sub, 18, MUTED, (SLOT_X[0] + 24 + 14 * len(name), 25), anchor="lm"), (0, 0))
    used_rows = set()
    for i, c in enumerate(controls):
        r, k = divmod(i, 4)
        if r > 3 or c is None:
            continue
        used_rows.add(r)
        x, y = SLOT_X[k], SLOT_Y[r]
        neon_box(im, (x - 6, y - 4, x + SLOT_W + 6, y + SLOT_H + 4), cols[r], r=14, width=2,
                 fill=(14, 12, 26, 235), blur=4, strength=0.55)
    free = [r for r in range(4) if r not in used_rows and r > max(used_rows)]
    if free:
        y0 = SLOT_Y[free[0]] - 4
        h = H - 10 - y0
        neon_box(im, (SLOT_X[0] - 6, y0 - 2, SLOT_X[3] + SLOT_W + 6, y0 + h + 2), PINK, r=16, width=3, fill=(0, 0, 0, 255), blur=6, strength=0.8)
        scr = sunset_screen(SLOT_X[3] + SLOT_W - SLOT_X[0] + 8, h - 2, 13 + len(name))
        m = Image.new("L", scr.size, 0)
        ImageDraw.Draw(m).rounded_rectangle((0, 0, scr.size[0] - 1, scr.size[1] - 1), 14, fill=255)
        scr.putalpha(m)
        im.alpha_composite(scr, (SLOT_X[0] - 4, y0))
    return im


FN = {"LANES": (0, 0), "PERFORM": (0, 1), "WS BANK": (1, 0), "MAIN": (1, 1), "VECTOR": (2, 0), "TIME/WV": (2, 1),
      "PITCH/SH": (3, 0), "MOD/LEN": (3, 1), "RANDOM": (3, 2),
      "MATRIX": (4, 0), "SLOTS": (4, 1), "LFO/ENV": (4, 2), "PADS": (5, 0)}
DYNAMIC = {"WS Bank", "WS Patch", "Syx Seq", "WS Info"}
BIPOLAR = ("Vector X", "Vector Y", "Mod Amount") + tuple("Slot %d Amount" % i for i in range(1, 7)) + tuple("Pitch %d" % i for i in range(1, 9)) + tuple("%s Octave" % c for c in "ABCD")
QLINKS = {
    "LANES": ["Cutoff", "Resonance", "Mod Amount", "Xfade", "Swing", "Glide", "Vector X", "Vector Y",
              "Time Length", "Wave Length", "Pitch Length", "Shape Length", "Mod Length", "Wave Random", "Pitch Random", "Output"],
    "PERFORM": ["WS Bank", "WS Patch", "Syx Seq", "Xfade", "Vector X", "Vector Y", "Vector LFO", "Vec Depth",
                "Cutoff", "Resonance", "Attack", "Release", "Syx Speed", "Reverb Mix", "Delay Mix", "Output"],
    "MATRIX": mpce_pages.CABLE_QLINKS, "PADS": mpce_pages.PADS_QLINKS,
}
THEME = {"kit": "violet", "accent": "ffff40c8", "background": "ff0e0c16", "text": "fff6f0ff", "muted": "ffb0a6c8"}


def control(p):
    if p is None:
        return "empty"
    if p["kind"] == "bool":
        return {"param": p["name"], "widget": "switch"}
    c = {"param": p["name"], "widget": "knob"}
    if p["kind"] == "choice":
        c["overlay"] = "menu"
    else:
        c["polarity"] = "bipolar" if p["name"] in BIPOLAR else "unipolar"
    return c


def build(sdk, out=None, prev=None):
    params_path = os.path.join(PROJECT, "build", "params.json")
    if not os.path.exists(params_path):
        sys.exit("build/params.json not found: run  python tools/build.py <project> --target native  first")
    data = json.load(open(params_path))
    for p in data["params"]:
        if p["name"] in DYNAMIC:
            p["kind"], p["choices"] = "int", []
    params = data["params"]
    by = {p["name"]: p for p in params}
    index = {p["name"]: p["index"] for p in params}
    P = lambda n: "Parameter %d" % index[n]
    ui = {"kit": {"theme": THEME["kit"], "accent": THEME["accent"]}, "qlinkGroups": "rows", "mpe": False,
          "knobImage": "knob_synth.png", "knobFrames": 64,
          "pages": [{"name": n, "background": page_slug(n), "controls": [control(by[c] if c else None) for c in cs]} for n, cs in PAGES],
          "style": {"background": THEME["background"], "text": THEME["text"], "muted": THEME["muted"]}}
    tmp = tempfile.mkdtemp()
    patched = os.path.join(tmp, "params.json"); json.dump(data, open(patched, "w"))
    ui_path = os.path.join(tmp, "ui.json"); json.dump(ui, open(ui_path, "w"), indent=1)
    shutil.copy(ui_path, os.path.join(PROJECT, "ui.json"))
    gen = os.path.join(tmp, "skins")
    os.makedirs(gen)
    waves = np.fromfile(os.path.join(ART, "waves.f32"), dtype=np.float32).reshape(NUM_WAVES, -1)
    make_images(gen, waves)                                # page backgrounds must exist before gen_ui looks for them
    mpce_pages.draw(sys.modules[__name__], gen, waves)
    for n, cs in PAGES:
        page_background(n, cs).convert("RGB").save(os.path.join(gen, page_slug(n)))
    knob_strip(90, PINK).save(os.path.join(gen, "knob_synth.png"))
    knob_strip(90, CYAN, bipolar=True).save(os.path.join(gen, "knob_synth_bi.png"))
    subprocess.check_call([sys.executable, os.path.join(sdk, "tools", "gen_ui.py"), "--params", patched, "--ui", ui_path,
                           "--out", gen, "--assets-dir", gen, "--kit-cache", os.path.join(tmp, "kit"), "--quiet"])
    tui_path, ql_path = os.path.join(gen, "TUI.json"), os.path.join(gen, "Q-Links.json")
    # bipolar knobs get the centre-out strip (ui.json has one knobImage for both kinds)
    txt = open(tui_path).read()
    for key in ('"key": "knobBi"', '"key": "knobBiMenu"'):
        i = txt.find(key)
        if i >= 0:
            j = txt.find('"knob_synth.png"', i)
            txt = txt[:j] + '"knob_synth_bi.png"' + txt[j + len('"knob_synth.png"'):]
    open(tui_path, "w").write(txt)
    tui = load_pairs(tui_path)
    tabs = get(get(tui, "pageData"), "tabs")
    names = [get(t, "tabName") for t in tabs]
    me = sys.modules[__name__]
    mpce_pages.add_controls(me, get(get(get(tui, "pageData"), "componentDefinitions"), "localComponentDefinitions"))
    tabs.insert(names.index("SLOTS"), mpce_pages.cables_page(me, P))
    tabs.append(mpce_pages.pads_page(me, P))
    tabs.insert(0, perform_page(P))
    tabs.insert(0, lanes_page(P))
    for t in tabs:
        k, sub = FN[get(t, "tabName")]
        setk(t, "fnKeyIndex", k)
        setk(t, "fnKeySubIndex", sub)
    open(tui_path, "w").write(dump_pairs(tui) + "\n")
    ql = load_pairs(ql_path)
    mapping = get(get(ql, "Screen Mode Q-Links"), "map")
    for m in mapping:
        k, sub = FN[names[get(m, "Tab") - 1]]
        setk(m, "Tab", k + 1)
        setk(m, "SubTab", sub + 1)
    for tname in ("PADS", "MATRIX", "PERFORM", "LANES"):
        k, sub = FN[tname]
        q = O(*[("Q-Link %d" % (i + 1), index[QLINKS[tname][i]]) for i in range(16)])
        mapping.insert(0, O(("Tab", k + 1), ("SubTab", sub + 1), ("Bank Direction", "RowTopDown"), ("Q-Links", q)))
    open(ql_path, "w").write(dump_pairs(ql) + "\n")
    dest = os.path.abspath(out or os.path.join(PROJECT, "skins"))
    if os.path.exists(dest):
        shutil.rmtree(dest)
    shutil.copytree(gen, dest)
    shutil.rmtree(tmp)
    make_browser_images(os.path.join(PROJECT, "browser_images"), waves)
    if prev:
        os.makedirs(prev, exist_ok=True)
        preview(dest, params, prev)
    print("skins written to", dest)


if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("--sdk", required=True)
    ap.add_argument("--out", default=None)
    ap.add_argument("--preview", default=None)
    a = ap.parse_args()
    build(a.sdk, a.out, a.preview)
