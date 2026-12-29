"""mpce_pages.py - the two pages added in 1.4: PADS (MPCe pad corners) and MATRIX (the mod matrix as patch cables).

build_skins.py calls draw() for the pictures, then pads_page() / cables_page() for the layouts. Both use the drawing
helpers and neon colours of build_skins.py, passed in as `B`, so the pages match the rest of the skin."""
import copy
import math
import os

from PIL import Image, ImageDraw

from skinlib import O, bounds, entry, get, setk, tab

CORNERS = ["Top Left", "Top Right", "Low Left", "Low Right"]
SRC = ["Off", "LFO 1", "LFO 2", "Mod Env", "Velocity", "Mod Wheel", "Aftertouch", "Mod Lane", "Note Random", "Key Track"]
DST = ["Off", "Pitch", "Vibrato", "Cutoff", "Resonance", "Vector X", "Vector Y", "Level", "Pan", "Detune", "LFO 1 Depth", "LFO 2 Depth"]

# PADS geometry
PAD = (16, 80, 640, 472)
GAP, EDGE = 8, 10
QW, QH = (PAD[2] - 2 * EDGE - GAP) // 2, (PAD[3] - 2 * EDGE - GAP) // 2
LETTER, PSCOPE = 100, (150, 100)
RX, RW = 676, 588                                        # right-hand column
LCOL = RW // 4

# MATRIX geometry: two columns of three cables, the LFOs along the bottom
ROW_X, ROW_Y = [13, 649], [46, 194, 342]
ROW_W, ROW_H, ICON = 618, 138, 84
CABLE, NCABLE = (360, 60), 41


def corner_xy(k):
    return PAD[0] + EDGE + (k % 2) * (QW + GAP), PAD[1] + EDGE + (k // 2) * (QH + GAP)


# ------------------------------------------------------------------------------------------ pictures
def corner_colours(B):
    return [B.CYAN, B.PINK, B.VIOLET, B.ORANGE]


def header(B, im, title, sub):
    bar = Image.new("RGBA", (B.W, B.H), (0, 0, 0, 0))
    ImageDraw.Draw(bar).rectangle((0, 0, B.W, 3), fill=B.PINK + (255,))
    im.alpha_composite(B.glow(bar, 4, 0.8))
    im.alpha_composite(B.logo_from_sheet().resize((150, 38), Image.LANCZOS), (B.W - 162, 4))
    im.alpha_composite(B.text_img(B.W, B.H, title, 22, B.PINK, (27, 24), anchor="lm", blur=3))
    im.alpha_composite(B.text_img(B.W, B.H, sub, 18, B.MUTED, (47 + 14 * len(title), 25), anchor="lm"))


def pad_frame(B, state):
    """state 0 off, 1 ready, 2-5 a corner is held"""
    w, h = PAD[2], PAD[3]
    im = Image.new("RGBA", (w, h), (12, 10, 20, 255))
    for k, col in enumerate(corner_colours(B)):
        x, y = corner_xy(k)
        x, y, lit = x - PAD[0], y - PAD[1], state == k + 2
        fill = B.mix((14, 12, 26), col, 0.42 if lit else 0.12 if state else 0.03) + (255,)
        edge = B.mix(col, (255, 255, 255), 0.35) if lit else B.mix(col, (0, 0, 0), 0.25 if state else 0.7)
        B.neon_box(im, (x, y, x + QW, y + QH), edge, r=22, width=5 if lit else 2, fill=fill, blur=9 if lit else 3, strength=1.0 if lit else 0.4)
        lay = B.ss(w, h)                                  # an arrow into the corner
        d = ImageDraw.Draw(lay)
        sx, sy = (-1 if k % 2 == 0 else 1), (-1 if k < 2 else 1)
        ax, ay = (x + 24 if sx < 0 else x + QW - 24), (y + 24 if sy < 0 else y + QH - 24)
        c = (B.mix(col, (255, 255, 255), 0.5) if lit else col if state else B.mix(col, (0, 0, 0), 0.6)) + (255,)
        d.line((B.S(ax - sx * 26), B.S(ay - sy * 26), B.S(ax), B.S(ay)), fill=c, width=B.S(4))
        d.line((B.S(ax - sx * 16), B.S(ay), B.S(ax), B.S(ay), B.S(ax), B.S(ay - sy * 16)), fill=c, width=B.S(4), joint="curve")
        im.alpha_composite(B.down(lay, w, h))
    return im.convert("RGB")


def film(frames):
    w, h = frames[0].size
    strip = Image.new(frames[0].mode, (w, h * len(frames)))
    for i, f in enumerate(frames):
        strip.paste(f, (0, i * h))
    return strip


def letter_frame(B, ch):
    im = B.ss(LETTER, LETTER)
    d = ImageDraw.Draw(im)
    d.ellipse((B.S(8), B.S(8), B.S(LETTER - 8), B.S(LETTER - 8)), fill=(16, 12, 28, 255), outline=B.INK + (255,), width=B.S(3))
    im = B.glow(B.down(im, LETTER, LETTER), 3, 0.7)
    im.alpha_composite(B.text_img(LETTER, LETTER, ch, 56, B.INK, (LETTER // 2, LETTER // 2 + 1)))
    return im


def switch(B, w, h, words, on_index, cols):
    """A two-way switch: both words are always readable, the active one is lit."""
    im = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    half = w // 2
    for i, word in enumerate(words):
        im.alpha_composite(B.pill(half, h, word, cols[i], i == on_index, 28), (i * half, 0))
    return im


def badge(B, col, paint, off=False):
    s = ICON
    im = B.ss(s, s)
    d = ImageDraw.Draw(im)
    d.rounded_rectangle((B.S(5), B.S(5), B.S(s - 5), B.S(s - 5)), B.S(18), fill=((22, 18, 34) if off else B.mix((16, 12, 28), col, 0.2)) + (255,),
                        outline=(B.mix(col, (0, 0, 0), 0.5) if off else col) + (255,), width=B.S(2.4))
    ink = (B.MUTED if off else B.INK) + (255,)
    im = B.down(im, s, s) if off else B.glow(B.down(im, s, s), 3, 0.7)
    pic = B.ss(s, s)
    paint(ImageDraw.Draw(pic), ink)
    im.alpha_composite(B.down(pic, s, s))
    return im


def src_icons(B):
    S, m = B.S, ICON / 2

    def ln(d, pts, c, w=4):
        d.line([(S(m + x), S(m + y)) for x, y in pts], fill=c, width=S(w), joint="curve")

    def curve(f):
        return lambda d, c: ln(d, [(-24 + 48 * i / 60, -15 * f(i / 60)) for i in range(61)], c)

    def plus(d, c): ln(d, [(-12, 0), (12, 0)], c); ln(d, [(0, -12), (0, 12)], c)
    def bars(d, c): [d.rectangle((S(m - 24 + i * 13), S(m + 16 - (i + 1) * 8), S(m - 16 + i * 13), S(m + 16)), fill=c) for i in range(4)]
    def wheel(d, c): d.rounded_rectangle((S(m - 11), S(m - 24), S(m + 11), S(m + 24)), S(10), outline=c, width=S(3.4)); ln(d, [(-7, -5), (7, -5)], c, 5)
    def press(d, c): d.rounded_rectangle((S(m - 24), S(m + 8), S(m + 24), S(m + 20)), S(4), outline=c, width=S(3)); ln(d, [(0, -22), (0, 2)], c); ln(d, [(-10, -8), (0, 2), (10, -8)], c)
    def lane(d, c):
        for i, v in enumerate((30, 12, 22, 38)):
            d.rounded_rectangle((S(m - 25 + i * 13), S(m + 20 - v), S(m - 15 + i * 13), S(m + 20)), S(2), outline=c, width=S(2.6))
    def dice(d, c):
        d.rounded_rectangle((S(m - 20), S(m - 20), S(m + 20), S(m + 20)), S(9), outline=c, width=S(3.4))
        for a, b in ((-1, -1), (1, 1), (0, 0), (1, -1), (-1, 1)):
            d.ellipse((S(m + a * 10 - 3.8), S(m + b * 10 - 3.8), S(m + a * 10 + 3.8), S(m + b * 10 + 3.8)), fill=c)
    def keys(d, c):
        d.rounded_rectangle((S(m - 25), S(m - 17), S(m + 25), S(m + 17)), S(4), outline=c, width=S(3))
        for i in range(3):
            ln(d, [(-12.5 + i * 12.5, -17), (-12.5 + i * 12.5, 17)], c, 2.5)
            d.rectangle((S(m - 16 + i * 12.5), S(m - 17), S(m - 9 + i * 12.5), S(m + 1)), fill=c)

    paints = [plus, curve(lambda t: math.sin(6.283 * 1.5 * t)), curve(lambda t: 4 * abs((t * 1.5 + 0.25) % 1 - 0.5) - 1),
              curve(lambda t: -1 + 2 * (t / 0.12 if t < 0.12 else math.exp(-(t - 0.12) * 4))), bars, wheel, press, lane, dice, keys]
    assert len(paints) == len(SRC)
    return film([badge(B, B.CYAN, p, i == 0) for i, p in enumerate(paints)])


def dst_icons(B):
    words = ["+", "PITCH", "VIBRATO", "CUTOFF", "RESO", ("VECTOR", "X"), ("VECTOR", "Y"), "LEVEL", "PAN", "DETUNE", ("LFO 1", "DEPTH"), ("LFO 2", "DEPTH")]
    assert len(words) == len(DST)
    frames = []
    for i, w in enumerate(words):
        im = badge(B, B.PINK, lambda d, c: None, i == 0)
        ink = B.MUTED if i == 0 else B.INK
        if isinstance(w, tuple):
            big = len(w[1]) == 1
            im.alpha_composite(B.text_img(ICON, ICON, w[0], 16 if big else 18, ink, (ICON // 2, 26 if big else 32)))
            im.alpha_composite(B.text_img(ICON, ICON, w[1], 32 if big else 17, B.mix(B.PINK, (255, 255, 255), 0.35), (ICON // 2, 53)))
        else:
            im.alpha_composite(B.text_img(ICON, ICON, w, 44 if i == 0 else 17, ink, (ICON // 2, ICON // 2 - (4 if i == 0 else 0))))
        frames.append(im)
    return film(frames)


def cables(B):
    """Thicker and brighter with more amount: pink pushes up, cyan pulls down, a thin grey wire does nothing."""
    w, h = CABLE
    frames = []
    for i in range(NCABLE):
        a = (i - (NCABLE - 1) / 2) / ((NCABLE - 1) / 2)
        m, up = abs(a), a >= 0
        col = (138, 130, 160) if m < 0.02 else B.PINK if up else B.CYAN
        pts = [(10 + (w - 20) * t / 60, h / 2 + (-5 if up else 5) * m * math.sin(math.pi * t / 60)) for t in range(61)]
        P = [(B.S(x), B.S(y)) for x, y in pts]
        im = B.ss(w, h)
        d = ImageDraw.Draw(im)
        d.line(P, fill=col + (255,), width=B.S(2.5 + 9 * m), joint="curve")
        for x, y in (P[0], P[-1]):
            d.ellipse((x - B.S(6), y - B.S(6), x + B.S(6), y + B.S(6)), fill=col + (255,))
        im = B.down(im, w, h)
        if m >= 0.02:
            im = B.glow(im, 2 + 2 * m, 0.8)
        top = B.ss(w, h)
        d = ImageDraw.Draw(top)
        d.line(P, fill=(255, 255, 255, 150), width=B.S(0.8 + 1.6 * m), joint="curve")
        if m >= 0.02:
            for t in (20, 40):                            # little arrows: which way it pushes
                x, y = pts[t]
                s, q = 5 + 4 * m, 1 if up else -1
                d.polygon([(B.S(x - s), B.S(y + s * q)), (B.S(x + s), B.S(y + s * q)), (B.S(x), B.S(y - s * 1.6 * q))], fill=B.INK + (255,))
        im.alpha_composite(B.down(top, w, h))
        frames.append(im)
    return film(frames)


def draw(B, out, waves):
    save = lambda im, name: im.save(os.path.join(out, name))
    # PADS
    bg = B.panel_texture(B.W, B.H, 21)
    header(B, bg, "PADS", "MPCe PAD CORNERS  /  ONE LAYER IN EACH CORNER")
    B.neon_box(bg, (PAD[0] - 4, PAD[1] - 26, PAD[0] + PAD[2] + 4, 618), B.VIOLET, r=16, width=1, fill=(12, 10, 20, 235), blur=3, strength=0.4)
    B.neon_box(bg, (RX, 166, RX + RW, 318), B.VIOLET, r=14, width=1, fill=(16, 14, 26, 210), blur=3, strength=0.35)
    for k, (word, t) in enumerate([("HIT", "the corner plays its layer"), ("SLIDE", "your finger blends them")]):
        bg.alpha_composite(B.text_img(B.W, B.H, word, 22, B.PINK, (RX + 200, 200 + k * 34), anchor="lm"))
        bg.alpha_composite(B.text_img(B.W, B.H, t, 22, B.INK, (RX + 276, 200 + k * 34), anchor="lm", weight="SemiBold"))
    bg.alpha_composite(B.text_img(B.W, B.H, "The track's MPE must be on too", 22, B.CYAN, (RX + 200, 282), anchor="lm", weight="SemiBold"))
    for l in range(4):
        x = RX + l * LCOL
        B.neon_box(bg, (x + 2, 330, x + LCOL - 4, 618), B.PINK, r=12, width=1, fill=(16, 14, 26, 210), blur=3, strength=0.35)
        bg.alpha_composite(B.text_img(B.W, B.H, "LAYER " + "ABCD"[l], 22, B.INK, (x + LCOL // 2, 350)))
        bg.alpha_composite(B.text_img(B.W, B.H, "OCTAVE", 18, B.MUTED, (x + LCOL // 2, 494)))
    save(bg, "pads_bg.png")
    save(film([pad_frame(B, s) for s in range(6)]), "pad_corners.png")
    save(film([letter_frame(B, c) for c in "ABCD"]), "pad_letters.png")
    save(B.scope_strip(waves, PSCOPE[0], PSCOPE[1], B.INK, line=2.6, cycles=1), "pad_scope.png")
    save(switch(B, 288, 76, ["OFF", "PADS ON"], 1, [B.MUTED, B.CYAN]), "key_pads_on.png")
    save(switch(B, 288, 76, ["OFF", "PADS ON"], 0, [B.MUTED, B.CYAN]), "key_pads_off.png")
    save(switch(B, 288, 76, ["HIT", "SLIDE"], 1, [B.PINK, B.PINK]), "key_slide.png")
    save(switch(B, 288, 76, ["HIT", "SLIDE"], 0, [B.PINK, B.PINK]), "key_hit.png")
    save(B.pill(120, 52, "PADS", B.CYAN, True), "key_pad_small_on.png")
    save(B.pill(120, 52, "PADS", B.CYAN, False), "key_pad_small_off.png")
    save(B.knob_strip(110, B.CYAN), "knob_pad_amt.png")
    save(B.knob_strip(72, B.PINK), "knob_pad_wave.png")
    save(B.knob_strip(56, B.VIOLET, bipolar=True), "knob_pad_oct.png")
    # MATRIX
    bg = B.panel_texture(B.W, B.H, 23)
    header(B, bg, "MATRIX", "PLUG A SOURCE INTO A TARGET, THEN DRAG THE CABLE")
    d = ImageDraw.Draw(bg)
    for x in ROW_X:
        for y in ROW_Y:
            B.neon_box(bg, (x, y, x + ROW_W, y + ROW_H), B.VIOLET, r=14, width=2, fill=(14, 12, 26, 235), blur=4, strength=0.5)
            cy, x1, x2 = y + 10 + ICON / 2, x + 12 + ICON + 14, x + ROW_W - 12 - ICON - 14
            for i in range(26):                           # a dotted line where no cable is plugged in
                q = x1 + (x2 - x1) * i / 25
                d.ellipse((q - 1.6, cy - 1.6, q + 1.6, cy + 1.6), fill=(110, 100, 140, 255))
    for k in range(4):
        x = B.SLOT_X[k]
        B.neon_box(bg, (x - 6, 494, x + B.SLOT_W + 6, 616), B.CYAN if k < 2 else B.PINK, r=14, width=2, fill=(14, 12, 26, 235), blur=4, strength=0.5)
    bg.convert("RGB").save(os.path.join(out, "cables_bg.png"))
    save(src_icons(B), "src_icons.png")
    save(dst_icons(B), "dst_icons.png")
    save(cables(B), "cable.png")


# ------------------------------------------------------------------------------------------ layouts
def pads_page(B, P):
    ink, muted = B.hexa(B.INK), B.hexa(B.MUTED)
    c = [B.image("bg", "pads_bg.png", 0, 0, B.W, B.H),
         B.strip_image("pad", "pad_corners.png", 6, P("Pad Corner"), *PAD)]
    for k, name in enumerate(CORNERS):
        x, y = corner_xy(k)
        ty = y + (QH - LETTER) // 2
        x0 = x + (QW - LETTER - 14 - PSCOPE[0]) // 2
        c.append(B.knob("corner %s" % name, P(name), "pad_letters.png", 4, x0, ty, LETTER, LETTER))
        c.append(B.strip_image("wave %s" % name, "pad_scope.png", 50, P(name + " Scope"), x0 + LETTER + 14, ty, *PSCOPE))
    for k, (cap, name) in enumerate([("LEFT-RIGHT", "Pad X"), ("UP-DOWN", "Pad Y"), ("PRESS", "Pad Press")]):
        x = PAD[0] + 16 + k * 212
        c.append(B.label_text("cap " + name, cap, x, 566, 124, 34, 22, muted))
        c.append(B.label_value("val " + name, P(name), x + 126, 566, 76, 34, 26, ink, "left verticallyCentred"))
    c.append(B.toggle("pads on", P("MPCe Pads"), "key_pads_on.png", "key_pads_off.png", RX, 78, 288, 76))
    c.append(B.toggle("pad style", P("Pad Style"), "key_slide.png", "key_hit.png", RX + 300, 78, 288, 76))
    c.append(B.knob("pad amount", P("Pad Amount"), "knob_pad_amt.png", 64, RX + 36, 174, 104, 104))
    c.append(B.label_value("pad amount value", P("Pad Amount"), RX + 88, 280, 90, 32, 24, ink))
    c.append(B.label_text("pad amount cap", "AMOUNT", RX + 8, 280, 86, 32, 22, muted, "horizontallyCentred verticallyCentred"))
    for l, a in enumerate("ABCD"):
        x = RX + l * LCOL
        c.append(B.knob("wave " + a, P(a + " Wave"), "knob_pad_wave.png", 64, x + (LCOL - 72) // 2, 368, 72, 72))
        c.append(B.label_value("wave name " + a, P(a + " Wave"), x + 6, 444, LCOL - 14, 32, 22, ink))
        c.append(B.knob("octave " + a, P(a + " Octave"), "knob_pad_oct.png", 64, x + (LCOL - 56) // 2, 508, 56, 56))
        c.append(B.label_value("octave value " + a, P(a + " Octave"), x + 6, 570, LCOL - 14, 34, 24, ink))
    return tab("PADS", c, B.hexa(B.BG))


PADS_QLINKS = ["MPCe Pads", "Pad Style", "Pad Amount", "Output"] + CORNERS + ["%s Wave" % a for a in "ABCD"] + ["%s Octave" % a for a in "ABCD"]


def add_controls(B, defs):
    """Film-strip controls for the cable page that open the same pop-ups as the kit's knobs."""
    def make(key, like, w, h, strip, frames, box, drag=None):
        d = copy.deepcopy(next(d for d in defs if get(d, "key") == like))
        setk(d, "key", key)
        value = get(d, "value")
        focus = next(c for c in get(value, "componentsData") if get(get(c, "componentData"), "type") == "Focus")
        setk(get(focus, "bounds"), "bounds", "0 0 %d %d" % (w, h))
        data = O(("version", 3), ("knobType", "FilmStrip"), ("filmStrip", strip), ("numFrames", frames), ("invert", False),
                 ("dragOrientation", drag or "Vertical"), ("handleName", "Data"))
        setk(value, "componentsData", [focus, entry("picture", "Knob", data, bounds(*box))])
        defs.insert(0, d)
    make("cableFrom", "knobUniMenu", ICON, ICON, "src_icons.png", len(SRC), (0, 0, ICON, ICON))
    make("cableTo", "knobUniMenu", ICON, ICON, "dst_icons.png", len(DST), (0, 0, ICON, ICON))
    make("cableAmount", "knobBi", CABLE[0], CABLE[1] + 20, "cable.png", NCABLE, (0, 10) + CABLE, "Horizontal")


def cables_page(B, P):
    ink = B.hexa(B.INK)

    def box(x, y, w, h, focus="Yes", need=()):
        b = O(("version", 2 if need else 1), ("acceptsHWFocus", focus), ("showWhenDataModelInvalid", "Hide"), ("whenVisible", "Always"),
              ("boundsType", "Absolute"), ("bounds", "%d %d %d %d" % (x, y, w, h)))
        if need:                                          # shown only while both ends are plugged in
            b.append(("additionalInvalidatingHandles", ["NonZero/" + P(n) for n in need]))
        return b

    def use(name, kind, param, b):
        return entry(name, kind, O(("version", 1), ("handleName", "Data")), b, remap=[("Data", P(param))])

    c = [B.image("bg", "cables_bg.png", 0, 0, B.W, B.H)]
    for r in range(6):
        x, y = ROW_X[r // 3], ROW_Y[r % 3]
        src, dst, amt = ("Slot %d %s" % (r + 1, q) for q in ("Source", "Dest", "Amount"))
        c.append(use(src, "cableFrom", src, box(x + 12, y + 10, ICON, ICON)))
        c.append(use(amt, "cableAmount", amt, box(x + (ROW_W - CABLE[0]) // 2, y + 12, CABLE[0], CABLE[1] + 20, need=(src, dst))))
        c.append(use(dst, "cableTo", dst, box(x + ROW_W - 12 - ICON, y + 10, ICON, ICON)))
        c.append(B.label_value(src + " text", P(src), x + 6, y + 97, 150, 34, 24, ink, "left verticallyCentred"))
        c.append(B.label_value(dst + " text", P(dst), x + ROW_W - 156, y + 97, 150, 34, 24, ink, "right verticallyCentred"))
        v = B.label_value(amt + " text", P(amt), 0, 0, 0, 0, 28, B.hexa(B.PINK))
        setk(v, "bounds", box(x + ROW_W // 2 - 70, y + 97, 140, 34, "No", (src, dst)))
        c.append(v)
    for k, name in enumerate(CABLE_LFOS):
        c.append(use(name, "knobUniMenu", name, box(B.SLOT_X[k], 501, B.SLOT_W, B.SLOT_H)))
    return tab("MATRIX", c, B.hexa(B.BG))


CABLE_LFOS = ["LFO 1 Shape", "LFO 1 Rate", "LFO 2 Shape", "LFO 2 Rate"]
CABLE_QLINKS = [n for r in range(1, 4) for n in ("Slot %d Source" % r, "Slot %d Amount" % r, "Slot %d Source" % (r + 3), "Slot %d Amount" % (r + 3))] + CABLE_LFOS
