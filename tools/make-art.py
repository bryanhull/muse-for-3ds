#!/usr/bin/env python3
"""Generate the home-menu icon and banner for Muse for 3DS.

The palette is the Meta Muse dark theme used by source/ui.c (muse.ai CSS):
    background  #181819 -> #111112   ai-gray-1075 -> ai-gray-1100
    accent      #4B93FF              hatch accent (dark)
    accent deep #0064D4              blue-650
    accent lt   #7CC9FF              hatch accent gradient start
    accent 2    #82B4FF              hatch accent hover
    text        #FFFFFF

Outputs (consumed by `make` and `make cia`):
    resources/icon.png    48x48   (drawn at 192 and downsampled with Lanczos)
    resources/banner.png  256x128 the strip the 3DS home menu shows
    resources/banner.wav  silent loop track (bannertool requires -a)

Run:  python tools/make-art.py
"""

import os
from PIL import Image, ImageDraw, ImageFont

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


def make_icon():
    # Drawn at 192 and downsampled to 48: bannertool rejects anything that is
    # not exactly 48x48, and supersampling keeps the orb edges clean.
    S = 192
    OUT_S = 48

    img = vgrad((S, S), BG_TOP, BG_BOT)
    # decorative corner glows, same as the top screen
    img = add_glow(img, S * 0.88, S * 0.10, S * 0.55, ACCENT, 34)
    img = add_glow(img, S * 0.10, S * 0.95, S * 0.50, ACCENT, 26)
    img = draw_orb(img, S * 0.50, S * 0.48, S * 0.29, rings=False)

    # rounded silhouette so the icon sits nicely in the home menu's slot
    img.putalpha(rounded_mask((S, S), int(S * 0.22)))
    img = img.resize((OUT_S, OUT_S), Image.LANCZOS)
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
