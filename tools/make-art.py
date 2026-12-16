#!/usr/bin/env python3
"""Generate the home-menu icon and banner for Muse for 3DS.

The icon shows Jolly, Muse's default mascot: a cream, furry yeti-like creature
whose domed hood frames a smooth rounded face with glossy bead eyes, rosy
cheeks and a tiny smile, with fur arms hanging down the sides of its flared
skirt to the base.  It is drawn on the same dark tile the app uses.
Colours follow the official Jolly renders and source/ui.c (COL_JOLLY_*):
    fur        #F3E8D6   fur shadow #DFCCAF   deep shade #D2BE9F
    face       #F9EBDB   face light #FEF6ED   face shade #F3DFC9
    hood rim   #E7D6BC   cheeks     #F1A59F   eyes       #1B1512

The banner keeps the Meta Muse dark theme used by source/ui.c (muse.ai CSS):
    background  #181819 -> #111112   ai-gray-1075 -> ai-gray-1100
    accent      #4B93FF              hatch accent (dark)
    accent deep #0064D4              blue-650
    accent lt   #7CC9FF              hatch accent gradient start
    accent 2    #82B4FF              hatch accent hover
    text        #FFFFFF

Outputs (consumed by `make` and `make cia`):
    resources/icon.png    48x48   (drawn at 384 and downsampled with Lanczos)
    resources/banner.png  256x128 the strip the 3DS home menu shows
    resources/banner.wav  silent loop track (bannertool requires -a)

Run:  python tools/make-art.py
"""

import math
import os
from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
OUT = os.path.join(ROOT, "resources")
os.makedirs(OUT, exist_ok=True)

BG_TOP = (0x18, 0x18, 0x19)
BG_BOT = (0x11, 0x11, 0x12)
ACCENT = (0x4B, 0x93, 0xFF)
ACCENT_DEEP = (0x00, 0x64, 0xD4)
ACCENT_LIGHT = (0x7C, 0xC9, 0xFF)
ACCENT2 = (0x82, 0xB4, 0xFF)
TEXT = (0xFF, 0xFF, 0xFF)

# Jolly, Muse's mascot: colours sampled from Meta's official renders and
# mirrored in source/ui.c (COL_JOLLY_*).
JOLLY_FUR = (0xF3, 0xE8, 0xD6)
JOLLY_FUR_HI = (0xFB, 0xF5, 0xEA)
JOLLY_FUR_SH = (0xDF, 0xCC, 0xAF)
JOLLY_FUR_DEEP = (0xD2, 0xBE, 0x9F)
JOLLY_FACE = (0xF9, 0xEB, 0xDB)
JOLLY_FACE_HI = (0xFE, 0xF6, 0xED)
JOLLY_FACE_SH = (0xF3, 0xDF, 0xC9)
JOLLY_RIM = (0xE7, 0xD6, 0xBC)
JOLLY_CHEEK = (0xF1, 0xA5, 0x9F)
JOLLY_EYE = (0x1B, 0x15, 0x12)


def font(name, size, bold=False):
    """First Windows/DejaVu font that exists, else Pillow's default."""
    candidates = [
        r"C:\Windows\Fonts\%s%s.ttf" % (name, "b" if bold else ""),
        "/usr/share/fonts/truetype/dejavu/%s%s.ttf" % (name, "b" if bold else ""),
    ]
    for path in candidates:
        if os.path.exists(path):
            return ImageFont.truetype(path, size)
    return ImageFont.load_default()


def lerp(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3))


def vgrad(size, top, bot):
    w, h = size
    img = Image.new("RGBA", size)
    d = ImageDraw.Draw(img)
    for y in range(h):
        t = y / max(1, h - 1)
        d.line([(0, y), (w, y)], fill=lerp(top, bot, t) + (255,))
    return img


def add_glow(img, cx, cy, radius, color, strength=90, steps=40):
    """Soft additive-looking glow made of stacked translucent discs."""
    layer = Image.new("RGBA", img.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    for i in range(steps, 0, -1):
        t = i / steps
        r = radius * t
        a = int(strength * (1 - t) ** 2)
        d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=color + (a,))
    return Image.alpha_composite(img, layer)


def draw_orb(img, cx, cy, base, rings=False):
    """The Muse orb: blue glow, layered gradient core, specular highlight."""
    img = add_glow(img, cx, cy, base * 1.62, ACCENT, 26)
    img = add_glow(img, cx, cy, base * 1.30, ACCENT, 40)
    layer = Image.new("RGBA", img.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    if rings:
        for k in range(3):
            rr = base * (1.05 + 0.22 * k)
            d.ellipse([cx - rr, cy - rr, cx + rr, cy + rr], outline=ACCENT2 + (60,),
                      width=max(1, int(base * 0.05)))
    steps = 16
    for i in range(steps):
        t = i / (steps - 1)
        r = base * (1.0 - 0.62 * t)
        c = lerp(ACCENT_DEEP, ACCENT_LIGHT, t)
        d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=c + (255,))
    img = Image.alpha_composite(img, layer)
    hl = Image.new("RGBA", img.size, (0, 0, 0, 0))
    dh = ImageDraw.Draw(hl)
    r = base * 0.22
    hx, hy = cx - base * 0.28, cy - base * 0.30
    dh.ellipse([hx - r, hy - r, hx + r, hy + r], fill=(255, 255, 255, 46))
    r = base * 0.09
    hx, hy = cx - base * 0.30, cy - base * 0.32
    dh.ellipse([hx - r, hy - r, hx + r, hy + r], fill=(255, 255, 255, 96))
    return Image.alpha_composite(img, hl)


def rounded_mask(size, radius):
    m = Image.new("L", size, 0)
    d = ImageDraw.Draw(m)
    d.rounded_rectangle([0, 0, size[0] - 1, size[1] - 1], radius=radius, fill=255)
    return m


def _disc(d, cx, cy, rx, ry, fill):
    d.ellipse([cx - rx, cy - ry, cx + rx, cy + ry], fill=fill)


def _tint(img, color, mask, opacity=255):
    """Composite a solid colour through an L mask (no RGBA blur fringes)."""
    layer = Image.new("RGBA", img.size, color + (0,))
    if opacity != 255:
        mask = mask.point(lambda v: v * opacity // 255)
    layer.putalpha(mask)
    return Image.alpha_composite(img, layer)


def _superellipse(cx, cy, a, b, n=2.7, steps=128):
    """Rounded-rectangle-ish oval (Jolly's face and hood window)."""
    pts = []
    for i in range(steps):
        t = 2 * math.pi * i / steps
        c, s = math.cos(t), math.sin(t)
        x = cx + a * (abs(c) ** (2.0 / n)) * (1 if c >= 0 else -1)
        y = cy + b * (abs(s) ** (2.0 / n)) * (1 if s >= 0 else -1)
        pts.append((x, y))
    return pts


def jolly_silhouette(cx, top, h, flare=0.87, round_bot=0.19, grow=0.0):
    """Jolly's bell-shaped furry cloak: domed hood, skirt flaring into arms
    that hang down the sides to the base."""
    R = 0.385 * h + grow
    dcy = top + R
    bottom = top + h + grow * 0.4
    half_bot = 0.5 * flare * h + grow
    cr = round_bot * h
    pts = []

    # dome arc, left-to-right across the top: theta from -90deg to the equator
    n_arc = 48
    for i in range(n_arc + 1):
        th = -math.pi / 2 + (math.pi / 2) * i / n_arc
        pts.append((cx + R * math.cos(th), dcy + R * math.sin(th)))

    def bezier(p0, p1, p2, p3, n):
        out = []
        for i in range(1, n + 1):
            t = i / n
            mt = 1 - t
            out.append((mt**3 * p0[0] + 3 * mt * mt * t * p1[0] + 3 * mt * t * t * p2[0] + t**3 * p3[0],
                        mt**3 * p0[1] + 3 * mt * mt * t * p1[1] + 3 * mt * t * t * p2[1] + t**3 * p3[1]))
        return out

    # right flare: dome equator -> bottom-right corner, vertical tangent at top
    p0 = pts[-1]
    p3 = (cx + half_bot, bottom - cr)
    L = p3[1] - p0[1]
    p1 = (p0[0], p0[1] + L * 0.52)
    p2 = (p3[0], p3[1] - L * 0.44)
    right = bezier(p0, p1, p2, p3, 48)

    # bottom-right corner arc (right half boundary continues down to the base)
    ccx, ccy = cx + half_bot - cr, bottom - cr
    for i in range(1, 21):
        th = (math.pi / 2) * i / 20
        right.append((ccx + cr * math.cos(th), ccy + cr * math.sin(th)))

    # arms: from the shoulders (~0.605h) the outer edge swells gently outward
    # and the arms hang down along the sides all the way to the base
    arm_start = top + 0.605 * h
    arm_ramp = 0.27 * h
    arm_bulge = 0.045 * h

    def arm_bump(y):
        u = (y - arm_start) / arm_ramp
        if u <= 0.0:
            return 0.0
        if u >= 1.0:
            return arm_bulge
        return arm_bulge * (u * u * (3.0 - 2.0 * u))

    right = [(x + arm_bump(y), y) for (x, y) in right]
    pts += right

    # left side: mirror of the right boundary (bottom edge -> corner -> flare -> equator)
    pts += [(2 * cx - x, y) for (x, y) in reversed(right)]

    # left dome arc back up to the top: theta from the equator to -90deg
    for i in range(1, n_arc):
        th = -(math.pi / 2) * i / n_arc
        pts.append((cx - R * math.cos(th), dcy + R * math.sin(th)))
    return pts


def draw_jolly(img, S):
    """Draw Jolly (hooded head + hanging arms) centred on the S x S tile."""
    cx = S * 0.50
    h = S * 0.775          # full figure height
    top = S * 0.115
    bottom = top + h
    flare = 0.87

    def blur(m, radius):
        return m.filter(ImageFilter.GaussianBlur(radius))

    # ---- soft contact shadow under the figure (grounds it on the tile) ----
    m = Image.new("L", (S, S), 0)
    _disc(ImageDraw.Draw(m), cx, bottom - 0.010 * h, 0.50 * h, 0.048 * h, 165)
    img = _tint(img, (0, 0, 0), blur(m, S * 0.018))

    # ---- silhouette: soft fur-shadow outline, then cream fur ----
    sil = jolly_silhouette(cx, top, h, flare)
    grow = S * 0.008
    outline = jolly_silhouette(cx, top, h, flare, grow=grow)
    d = ImageDraw.Draw(img)
    d.polygon(outline, fill=JOLLY_FUR_SH + (255,))
    d.polygon(sil, fill=JOLLY_FUR + (255,))

    mask = Image.new("L", (S, S), 0)
    ImageDraw.Draw(mask).polygon(sil, fill=255)

    def clipped(m):
        return Image.composite(m, Image.new("L", (S, S), 0), mask)

    # ---- hood fur volume shading (key light from upper-left) ----
    # soft top light on the dome
    m = Image.new("L", (S, S), 0)
    _disc(ImageDraw.Draw(m), cx - 0.07 * h, top + 0.19 * h, 0.26 * h, 0.15 * h, 225)
    img = _tint(img, JOLLY_FUR_HI, clipped(blur(m, S * 0.020)))

    # right-side core shadow on the hood, balancing the top-left light
    m = Image.new("L", (S, S), 0)
    _disc(ImageDraw.Draw(m), cx + 0.335 * h, top + 0.34 * h, 0.095 * h, 0.24 * h, 150)
    img = _tint(img, JOLLY_FUR_SH, clipped(blur(m, S * 0.030)), opacity=150)

    # vertical falloff toward the skirt bottom
    m = Image.new("L", (S, S), 0)
    dm = ImageDraw.Draw(m)
    y_start = top + h * 0.40
    for y in range(int(y_start), S):
        t = max(0.0, (y - y_start) / max(1.0, (bottom + grow - y_start)))
        dm.line([(0, y), (S, y)], fill=int(205 * (t ** 1.7)))
    img = _tint(img, JOLLY_FUR_DEEP, clipped(blur(m, S * 0.010)), opacity=235)

    # face geometry (rounded hood window)
    fcy = top + 0.322 * h
    fa, fb = 0.272 * h, 0.197 * h
    rim = 0.017 * h

    # ambient occlusion in the fur right around the recessed face window
    m = Image.new("L", (S, S), 0)
    dm = ImageDraw.Draw(m)
    dm.polygon(_superellipse(cx, fcy + rim * 0.30, fa + rim * 2.6, fb + rim * 2.6), fill=255)
    dm.polygon(_superellipse(cx, fcy + rim * 0.25, fa + rim, fb + rim), fill=0)
    img = _tint(img, JOLLY_FUR_DEEP, clipped(blur(m, S * 0.010)), opacity=135)

    # soft chin shadow cast on the fur under the face
    m = Image.new("L", (S, S), 0)
    ImageDraw.Draw(m).polygon(_superellipse(cx, fcy + 0.030 * h, fa + 0.018 * h, fb + 0.016 * h), fill=230)
    img = _tint(img, JOLLY_FUR_SH, clipped(blur(m, S * 0.015)), opacity=200)

    # ---- hanging arms: belly shadow, long crease from armpit to base, nub light ----
    arm_start = top + 0.605 * h
    for side in (-1, 1):
        # soft shadow on the belly just inside the crease (tall, follows the arm)
        m = Image.new("L", (S, S), 0)
        dm = ImageDraw.Draw(m)
        for k in range(12):
            t = k / 11.0
            px = cx + side * (0.262 + 0.050 * t) * h
            py = top + (0.645 + 0.285 * t) * h
            _disc(dm, px, py, (0.030 + 0.006 * t) * h, 0.042 * h, 115)
        img = _tint(img, JOLLY_FUR_SH, clipped(blur(m, S * 0.018)), opacity=165)

        # crease line: from the armpit down the side all the way to the base
        m = Image.new("L", (S, S), 0)
        dm = ImageDraw.Draw(m)
        prev = None
        for k in range(21):
            t = k / 20.0
            px = cx + side * (0.270 + 0.060 * (t ** 0.85)) * h
            py = top + (0.620 + 0.330 * t) * h
            if prev is not None:
                w = max(2.0, 0.024 * h * (1.0 - 0.50 * t))
                dm.line([prev, (px, py)], fill=185, width=int(round(w)))
            _disc(dm, px, py, 0.012 * h, 0.012 * h, 185)
            prev = (px, py)
        # armpit dimple where the arm meets the shoulder
        _disc(dm, cx + side * 0.266 * h, arm_start + 0.004 * h, 0.020 * h, 0.020 * h, 215)
        img = _tint(img, JOLLY_FUR_DEEP, clipped(blur(m, S * 0.007)), opacity=200)

        # soft vertical highlight down the middle of the hanging arm
        m = Image.new("L", (S, S), 0)
        dm = ImageDraw.Draw(m)
        for k in range(9):
            t = k / 8.0
            px = cx + side * (0.355 + 0.042 * t) * h
            py = top + (0.690 + 0.200 * t) * h
            _disc(dm, px, py, 0.027 * h, 0.040 * h, 150)
        img = _tint(img, JOLLY_FUR_HI, clipped(blur(m, S * 0.016)), opacity=175)

        # slightly darker outer edge of the arm (rounds the arm off)
        m = Image.new("L", (S, S), 0)
        dm = ImageDraw.Draw(m)
        for k in range(8):
            t = k / 7.0
            px = cx + side * (0.420 + 0.036 * t) * h
            py = top + (0.710 + 0.170 * t) * h
            _disc(dm, px, py, 0.024 * h, 0.040 * h, 130)
        img = _tint(img, JOLLY_FUR_SH, clipped(blur(m, S * 0.016)), opacity=150)

    # ---- face: hood rim shadow, then smooth warm face ----
    d = ImageDraw.Draw(img)
    d.polygon(_superellipse(cx, fcy + rim * 0.25, fa + rim, fb + rim), fill=JOLLY_RIM + (255,))
    d.polygon(_superellipse(cx, fcy, fa, fb), fill=JOLLY_FACE + (255,))

    fmask = Image.new("L", (S, S), 0)
    ImageDraw.Draw(fmask).polygon(_superellipse(cx, fcy, fa, fb), fill=255)

    def fclipped(m):
        return Image.composite(m, Image.new("L", (S, S), 0), fmask)

    # shadow cast by the hood rim along the top edge of the face
    m = Image.new("L", (S, S), 0)
    dm = ImageDraw.Draw(m)
    dm.polygon(_superellipse(cx, fcy - 0.045 * h, fa * 1.02, fb * 1.02), fill=225)
    dm.polygon(_superellipse(cx, fcy + 0.014 * h, fa * 0.97, fb * 0.97), fill=0)
    img = _tint(img, JOLLY_RIM, fclipped(blur(m, S * 0.012)), opacity=180)

    # soft light top-left, warm shade along the lower edge
    m = Image.new("L", (S, S), 0)
    _disc(ImageDraw.Draw(m), cx - 0.05 * h, fcy - fb * 0.36, fa * 0.78, fb * 0.50, 215)
    img = _tint(img, JOLLY_FACE_HI, fclipped(blur(m, S * 0.018)))

    m = Image.new("L", (S, S), 0)
    dm = ImageDraw.Draw(m)
    y0 = fcy + fb * 0.20
    for y in range(int(y0), int(fcy + fb) + 2):
        t = max(0.0, (y - y0) / max(1.0, fb * 0.80))
        dm.line([(0, y), (S, y)], fill=int(200 * t))
    img = _tint(img, JOLLY_FACE_SH, fclipped(blur(m, S * 0.008)), opacity=180)

    # rosy cheeks: soft pink blush discs
    for side in (-1, 1):
        chx = cx + side * 0.172 * h
        chy = fcy + 0.082 * h
        rr = 0.070 * h
        m = Image.new("L", (S, S), 0)
        dm = ImageDraw.Draw(m)
        for k in range(8, 0, -1):
            t = k / 8.0
            _disc(dm, chx, chy, rr * t, rr * t * 0.82, int(150 * (1 - t * 0.75) / 2.6))
        img = _tint(img, JOLLY_CHEEK, fclipped(blur(m, S * 0.010)))

    # ---- glossy black bead eyes + tiny curved smile ----
    d = ImageDraw.Draw(img)
    er = 0.039 * h
    for side in (-1, 1):
        ex = cx + side * 0.150 * h
        ey = fcy - 0.002 * h
        _disc(d, ex, ey, er, er, JOLLY_EYE + (255,))
        _disc(d, ex - er * 0.33, ey - er * 0.35, er * 0.33, er * 0.33, (255, 255, 255, 248))

    # smile: ends up at sy, middle dips to sy + depth
    sx, sy = cx, fcy + 0.070 * h
    hw, dep = 0.046 * h, 0.026 * h
    sr = max(0.0135 * h, 2.0)
    n = 32
    for i in range(n + 1):
        s = -1.0 + 2.0 * i / n
        _disc(d, sx + s * hw, sy + (1.0 - s * s) * dep, sr, sr, JOLLY_EYE + (255,))
    return img


def render_icon(S=384, out_size=48):
    """Render the Jolly icon on its dark rounded tile at S x S, then downsample."""
    img = vgrad((S, S), BG_TOP, BG_BOT)
    # decorative corner glows, same as the top screen
    img = add_glow(img, S * 0.88, S * 0.10, S * 0.55, ACCENT, 34)
    img = add_glow(img, S * 0.10, S * 0.95, S * 0.50, ACCENT, 26)
    # faint Muse-blue halo behind Jolly so the cream fur lifts off the tile
    img = add_glow(img, S * 0.50, S * 0.55, S * 0.45, ACCENT, 12)
    img = draw_jolly(img, S)

    # rounded silhouette so the icon sits nicely in the home menu's slot
    img.putalpha(rounded_mask((S, S), int(S * 0.22)))
    return img.resize((out_size, out_size), Image.LANCZOS)


def make_icon():
    # Drawn at 384 and downsampled to 48: bannertool rejects anything that is
    # not exactly 48x48, and supersampling keeps Jolly's edges clean.
    img = render_icon(384, 48)
    img.save(os.path.join(OUT, "icon.png"))
    print("wrote resources/icon.png  %dx%d" % img.size)


def make_banner():
    W, H = 256, 128
    img = vgrad((W, H), BG_TOP, BG_BOT)
    img = add_glow(img, W * 0.80, H * 0.22, W * 0.52, ACCENT, 34)
    img = add_glow(img, W * 0.06, H * 0.98, W * 0.40, ACCENT, 24)
    img = draw_orb(img, W * 0.775, H * 0.48, 30, rings=True)

    d = ImageDraw.Draw(img)

    # Wordmark, left column
    f_title = font("segoeui", 46, bold=True)
    f_sub = font("segoeui", 15)
    d.text((16, 14), "Muse", font=f_title, fill=TEXT + (255,))
    # small Muse blue accent bar between title and subtitle
    d.rounded_rectangle([19, 82, 19 + 34, 82 + 3], radius=2, fill=ACCENT + (255,))
    d.text((19, 92), "for Nintendo 3DS", font=f_sub, fill=ACCENT2 + (255,))

    img.convert("RGB").save(os.path.join(OUT, "banner.png"))
    print("wrote resources/banner.png  %dx%d" % (W, H))


def make_banner_tune():
    """
    bannertool's makebanner refuses to run without -a, so the banner needs an
    audio track even though the app has no jingle. 3 seconds of stereo
    silence at 22050 Hz matches what the home menu expects to loop.
    """
    import wave

    path = os.path.join(OUT, "banner.wav")
    frames = 22050 * 3
    with wave.open(path, "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(22050)
        w.writeframes(b"\x00\x00" * frames)
    print("wrote resources/banner.wav  silent, 3.0s")


if __name__ == "__main__":
    make_icon()
    make_banner()
    make_banner_tune()
