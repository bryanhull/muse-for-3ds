#!/usr/bin/env python3
"""Compose the README screenshots in docs/screenshots/ from the host UI preview.

The frames come straight from tools/ui_preview/preview.exe, which renders
source/ui.c pixel-for-pixel on a software framebuffer (400x240 top screen,
320x240 bottom screen). This script only dresses them up:

  * docs/screenshots/hero.png       - README banner (logo, tagline, chat mockup)
  * docs/screenshots/signin.png     - sign-in menu screen
  * docs/screenshots/home.png       - idle home screen with Jolly
  * docs/screenshots/chat.png       - conversation with a streaming reply
  * docs/screenshots/recording.png  - push-to-talk recording (holding L/R)
  * docs/screenshots/sideways.png   - screens turned sideways while recording
  * docs/screenshots/autorotate.png - auto-rotate on (screens follow the console)

Requires pillow and a built tools/ui_preview/preview.exe (bash tools/ui_preview/build.sh).
The screens are doubled with nearest-neighbour scaling so glyphs stay crisp;
the console shell, shadows and text are drawn at 4x and downsampled.

    python tools/make-screenshots.py
"""
import importlib.util
import os
import subprocess
import sys
import tempfile

from PIL import Image, ImageDraw, ImageFilter, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
PREVIEW = os.path.join(HERE, "ui_preview", "preview.exe")
OUT_DIR = os.path.join(ROOT, "docs", "screenshots")

TOP_W, TOP_H = 400, 240
BOT_W, BOT_H = 320, 240
SCALE = 2  # screens are doubled: 800x480 and 640x480

# Muse palette (same tokens as source/ui.c)
BLUE = (75, 147, 255)      # --hatch-accent #4B93FF
BLUE_DEEP = (0, 100, 212)  # --blue-650 #0064D4
INK = (14, 15, 17)
BODY = (78, 84, 98)
CARD_TOP = (250, 251, 254)
CARD_BOT = (229, 237, 250)
DEV_TOP = (58, 64, 79)
DEV_BOT = (24, 26, 33)
SHADOW = (24, 34, 60)

FONT_DIR = r"C:\Windows\Fonts"
FONT_BOLD = ("segoeuib.ttf", "DejaVuSans-Bold.ttf")
FONT_SEMI = ("seguisb.ttf", "DejaVuSans-Bold.ttf")
FONT_REG = ("segoeui.ttf", "DejaVuSans.ttf")


# ---------------------------------------------------------------------------
# small helpers
# ---------------------------------------------------------------------------

def font(names, size):
    for name in names:
        path = os.path.join(FONT_DIR, name)
        if os.path.exists(path):
            return ImageFont.truetype(path, size)
    return ImageFont.load_default()


def load_logo():
    spec = importlib.util.spec_from_file_location(
        "make_logo", os.path.join(HERE, "make-logo.py"))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def vgrad(w, h, top, bot):
    col = Image.new("RGB", (1, h))
    col.putdata([tuple(int(top[c] + (bot[c] - top[c]) * y / max(1, h - 1))
                       for c in range(3)) for y in range(h)])
    return col.resize((w, h))


def rrect(size, box, radius, fill, ss=4):
    """Antialiased rounded rectangle as an RGBA layer."""
    w, h = size
    im = Image.new("RGBA", (w * ss, h * ss), (0, 0, 0, 0))
    ImageDraw.Draw(im).rounded_rectangle(
        [box[0] * ss, box[1] * ss, box[2] * ss, box[3] * ss],
        radius=radius * ss, fill=fill)
    return im.resize((w, h), Image.LANCZOS)


def radial_glow(size, center, radius, color, strength, steps=48):
    """Soft radial glow as an RGBA layer (computed tiny, upscaled smooth)."""
    w, h = size
    sw, sh = max(2, w // 8), max(2, h // 8)
    cx, cy, r = center[0] / 8.0, center[1] / 8.0, radius / 8.0
    px = []
    for y in range(sh):
        for x in range(sw):
            d = ((x - cx) ** 2 + (y - cy) ** 2) ** 0.5 / r
            a = 0.0 if d >= 1 else (1 - d) ** 2
            px.append(int(a * strength))
    a = Image.new("L", (sw, sh))
    a.putdata(px)
    a = a.resize((w, h), Image.BICUBIC)
    layer = Image.new("RGBA", (w, h), color + (0,))
    layer.putalpha(a)
    return layer


def add_shadow(canvas, alpha, pos, blur, dy, opacity=86):
    """Blurred silhouette shadow of an RGBA image placed at pos."""
    layer = Image.new("RGBA", canvas.size, (0, 0, 0, 0))
    masked = alpha.point(lambda v: v * opacity // 255)
    layer.paste(Image.new("RGBA", alpha.size, SHADOW + (255,)),
                (pos[0], pos[1] + dy), masked)
    canvas.alpha_composite(layer.filter(ImageFilter.GaussianBlur(blur)))


def card(size, radius=44, glow=True):
    """Light rounded backdrop with a soft Muse-blue glow."""
    w, h = size
    bg = vgrad(w, h, CARD_TOP, CARD_BOT).convert("RGBA")
    if glow:
        bg.alpha_composite(radial_glow((w, h), (w * 0.5, h * 0.42), max(w, h) * 0.62,
                                       BLUE, 34))
    mask = rrect((w, h), (0, 0, w - 1, h - 1), radius, (255, 255, 255, 255)).split()[3]
    out = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    out.paste(bg, (0, 0), mask)
    return out


# ---------------------------------------------------------------------------
# console mockups
# ---------------------------------------------------------------------------

def device_upright(top, bot):
    """Dual-screen 3DS shell (RGBA, 2x pixels) with the two screens inside."""
    pad_x, pad_t, hinge, pad_b = 16, 18, 14, 18
    w = TOP_W + 2 * pad_x                 # 432
    h = pad_t + TOP_H + hinge + BOT_H + pad_b  # 530
    s, k = SCALE, 4

    big = Image.new("RGBA", (w * k, h * k), (0, 0, 0, 0))
    body = vgrad(w * k, h * k, DEV_TOP, DEV_BOT).convert("RGBA")
    big.paste(body, (0, 0), rrect((w * k, h * k), (0, 0, w * k - 1, h * k - 1),
                                  24 * k, (255, 255, 255, 255)).split()[3])
    d = ImageDraw.Draw(big, "RGBA")
    d.rounded_rectangle([0, 0, w * k - 1, h * k - 1], radius=24 * k,
                        outline=(255, 255, 255, 34), width=k)
    # hinge band between the screens
    hy = (pad_t + TOP_H) * k
    d.rectangle([0, hy, w * k, hy + hinge * k], fill=(14, 15, 20, 255))
    d.line([0, hy, w * k, hy], fill=(255, 255, 255, 22), width=k)
    d.line([0, hy + hinge * k, w * k, hy + hinge * k], fill=(0, 0, 0, 110), width=k)
    # camera lens above the top screen
    cx, cy = w * k // 2, int(pad_t * 0.5 * k)
    d.ellipse([cx - 3 * k, cy - 3 * k, cx + 3 * k, cy + 3 * k], fill=(10, 11, 15, 255))
    d.ellipse([cx - 1 * k, cy - 1 * k, cx + 1 * k, cy + 1 * k], fill=(58, 86, 140, 255))
    dev = big.resize((w * s, h * s), Image.LANCZOS)

    def paste_screen(img, x, y):
        sw, sh = img.width * s, img.height * s
        mask = rrect((sw, sh), (0, 0, sw - 1, sh - 1), 4 * s,
                     (255, 255, 255, 255)).split()[3]
        dev.paste(img.resize((sw, sh), Image.NEAREST).convert("RGBA"), (x * s, y * s), mask)

    paste_screen(top, pad_x, pad_t)
    paste_screen(bot, pad_x + (TOP_W - BOT_W) // 2, pad_t + TOP_H + hinge)
    return dev


def device_sideways(top, bot, cw):
    """Console held sideways: the screens as the player sees them, side by side.

    Matches tools/ui_preview/to_png.py held_view(): each framebuffer is turned
    back upright and the two portrait panels sit next to each other, the top
    screen on the right when the console is turned clockwise.
    """
    if cw:
        t = top.transpose(Image.ROTATE_270)
        b = bot.transpose(Image.ROTATE_270)
    else:
        t = top.transpose(Image.ROTATE_90)
        b = bot.transpose(Image.ROTATE_90)
    # t: 240x400 (portrait top panel), b: 240x320 (portrait bottom panel)
    pad, gap = 16, 12
    w = pad + t.width + gap + b.width + pad     # 524
    h = 18 + t.height + 18                      # 436
    s, k = SCALE, 4

    big = Image.new("RGBA", (w * k, h * k), (0, 0, 0, 0))
    body = vgrad(w * k, h * k, DEV_TOP, DEV_BOT).convert("RGBA")
    big.paste(body, (0, 0), rrect((w * k, h * k), (0, 0, w * k - 1, h * k - 1),
                                  24 * k, (255, 255, 255, 255)).split()[3])
    d = ImageDraw.Draw(big, "RGBA")
    d.rounded_rectangle([0, 0, w * k - 1, h * k - 1], radius=24 * k,
                        outline=(255, 255, 255, 34), width=k)
    # hinge band between the portrait panels
    hx = (pad + t.width) * k
    d.rectangle([hx, 0, hx + gap * k, h * k], fill=(14, 15, 20, 255))
    d.line([hx, 0, hx, h * k], fill=(255, 255, 255, 22), width=k)
    d.line([hx + gap * k, 0, hx + gap * k, h * k], fill=(0, 0, 0, 110), width=k)
    # camera lens above the top panel
    tx = (pad + t.width + gap) if cw else pad
    cx, cy = (tx + t.width // 2) * k, int(9 * k)
    d.ellipse([cx - 3 * k, cy - 3 * k, cx + 3 * k, cy + 3 * k], fill=(10, 11, 15, 255))
    d.ellipse([cx - 1 * k, cy - 1 * k, cx + 1 * k, cy + 1 * k], fill=(58, 86, 140, 255))
    dev = big.resize((w * s, h * s), Image.LANCZOS)

    def paste_screen(img, x, y):
        sw, sh = img.width * s, img.height * s
        mask = rrect((sw, sh), (0, 0, sw - 1, sh - 1), 4 * s,
                     (255, 255, 255, 255)).split()[3]
        dev.paste(img.resize((sw, sh), Image.NEAREST).convert("RGBA"), (x * s, y * s), mask)

    if cw:
        bx, tx = pad, pad + t.width + gap
    else:
        tx, bx = pad, pad + t.width + gap
    paste_screen(t, tx, 18)
    paste_screen(b, bx, 18 + (t.height - b.height) // 2)
    return dev


# ---------------------------------------------------------------------------
# preview frames
# ---------------------------------------------------------------------------

def read_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    parts = data.split(b"\n", 3)
    if parts[0] != b"P6":
        raise SystemExit("unexpected PPM header in " + path)
    w, h = (int(v) for v in parts[1].split())
    if parts[2].strip() != b"255" or len(parts[3]) != w * h * 3:
        raise SystemExit("unexpected PPM body in " + path)
    return Image.frombytes("RGB", (w, h), parts[3])


def render_frames(names):
    if not os.path.exists(PREVIEW):
        raise SystemExit("preview.exe not found - run: bash tools/ui_preview/build.sh")
    frames = {}
    with tempfile.TemporaryDirectory() as tmp:
        os.makedirs(os.path.join(tmp, "out"))
        subprocess.run([PREVIEW], cwd=tmp, check=True, stdout=subprocess.DEVNULL)
        out = os.path.join(tmp, "out")
        for name in names:
            top = read_ppm(os.path.join(out, name + "_top.ppm"))
            bot = read_ppm(os.path.join(out, name + "_bot.ppm"))
            assert (top.size, bot.size) == ((TOP_W, TOP_H), (BOT_W, BOT_H))
            frames[name] = (top, bot)
    return frames


# ---------------------------------------------------------------------------
# compositions
# ---------------------------------------------------------------------------

def feature_card(dev, margin=46, radius=44):
    """Device mockup centred on a soft rounded card."""
    w, h = dev.width + 2 * margin, dev.height + 2 * margin
    canvas = card((w, h), radius=radius)
    add_shadow(canvas, dev.split()[3], (margin, margin), blur=30, dy=18)
    canvas.alpha_composite(dev, (margin, margin))
    return canvas


def squiggle(size):
    """Muse squiggle mark as RGBA, gradient #0082FB -> #0040DC."""
    logo = load_logo()
    pts = logo.flatten(logo.load_path(), steps=48)
    big = size * 4
    mask = Image.new("L", (big, big), 0)
    ImageDraw.Draw(mask).polygon([(x * big / 100.0, y * big / 100.0) for x, y in pts],
                                 fill=255)
    mask = mask.resize((size, size), Image.LANCZOS)
    grad = Image.new("RGB", (size, size))
    px = grad.load()
    c1, c2 = (0, 130, 251), (0, 64, 220)
    for y in range(size):
        for x in range(size):
            u = (x + y) / (2.0 * (size - 1))
            px[x, y] = tuple(int(c1[i] + (c2[i] - c1[i]) * u) for i in range(3))
    out = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    out.paste(grad, (0, 0), mask)
    return out


def logo_pill(diameter):
    """White circular logo pill with soft shadow, returned as RGBA."""
    pad = 18
    size = diameter + 2 * pad
    layer = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    circle = rrect((size, size), (pad, pad, size - pad - 1, size - pad - 1),
                   diameter // 2, (255, 255, 255, 255))
    add_shadow(layer, circle.split()[3], (0, 0), blur=10, dy=6, opacity=70)
    layer.alpha_composite(circle)
    # faint hairline so the white pill reads on the light hero background
    hi = Image.new("RGBA", (size * 4, size * 4), (0, 0, 0, 0))
    ImageDraw.Draw(hi).ellipse([pad * 4, pad * 4, (size - pad) * 4 - 1, (size - pad) * 4 - 1],
                               outline=(222, 230, 243, 255), width=4)
    layer.alpha_composite(hi.resize((size, size), Image.LANCZOS))
    mark = squiggle(int(diameter * 0.58))
    layer.alpha_composite(mark, ((size - mark.width) // 2, (size - mark.height) // 2))
    return layer, pad


def wrap_chips(draw, items, fnt, max_w, pad_x=22, pad_y=11, gap=12):
    """Lay pill chips out in rows; returns list of (x, y, w, h, text, text_w)."""
    rows, cur, cur_w = [], [], 0
    for text in items:
        tw = draw.textlength(text, font=fnt)
        cw = int(tw + 2 * pad_x)
        if cur and cur_w + gap + cw > max_w:
            rows.append(cur)
            cur, cur_w = [], 0
        cur.append((text, tw, cw))
        cur_w += (gap if cur_w else 0) + cw
    if cur:
        rows.append(cur)
    out, y = [], 0
    for row in rows:
        x = 0
        h = 0
        for text, tw, cw in row:
            h = int(fnt.size * 1.32) + 2 * pad_y
            out.append((x, y, cw, h, text, tw))
            x += cw + gap
        y += h + gap
    return out


def make_hero(frames, path):
    W, H = 1600, 880
    canvas = vgrad(W, H, (248, 250, 254), (226, 236, 251)).convert("RGBA")
    canvas.alpha_composite(radial_glow((W, H), (1170, 430), 600, BLUE, 56))
    canvas.alpha_composite(radial_glow((W, H), (140, 800), 380, (124, 201, 255), 44))

    # device mockup on the right
    top, bot = frames["chat"]
    dev = device_upright(top, bot)
    f = 0.74
    dev = dev.resize((int(dev.width * f), int(dev.height * f)), Image.LANCZOS)
    dx = 1178 - dev.width // 2
    dy = (H - dev.height) // 2
    add_shadow(canvas, dev.split()[3], (dx, dy), blur=30, dy=22, opacity=80)
    canvas.alpha_composite(dev, (dx, dy))

    d = ImageDraw.Draw(canvas)
    # logo pill + wordmark
    top = 208
    pill, ppad = logo_pill(92)
    canvas.alpha_composite(pill, (104 - ppad, top - ppad))
    d = ImageDraw.Draw(canvas)
    f_title = font(FONT_BOLD, 112)
    f_sub = font(FONT_SEMI, 46)
    f_tag = font(FONT_REG, 27)
    f_chip = font(FONT_SEMI, 21)
    f_foot = font(FONT_REG, 21)

    title_x = 104 + 92 + 24
    d.text((title_x, top + 46), "Muse", font=f_title, fill=INK, anchor="lm")
    d.text((title_x + 4, top + 46 + 80), "for Nintendo 3DS", font=f_sub,
           fill=BLUE_DEEP, anchor="lm")

    tag_y = top + 174
    for i, line in enumerate([
        "Meta Muse chat right on your Nintendo 3DS:",
        "streaming replies, push-to-talk voice notes,",
        "and screens that turn to match how you hold it.",
    ]):
        d.text((110, tag_y + i * 40), line, font=f_tag, fill=(74, 82, 97))

    chips = wrap_chips(d, ["Streaming chat", "Push-to-talk", "Sideways mode",
                           "Auto-rotate"], f_chip, max_w=740, pad_x=18, pad_y=11, gap=10)
    chip_y = tag_y + 3 * 40 + 26
    for (x, y, cw, ch, text, tw) in chips:
        box = (110 + x, chip_y + y, 110 + x + cw - 1, chip_y + y + ch - 1)
        layer = rrect(canvas.size, box, ch // 2, (255, 255, 255, 255))
        add_shadow(canvas, layer.split()[3], (0, 0), blur=8, dy=4, opacity=46)
        canvas.alpha_composite(layer)
        d = ImageDraw.Draw(canvas)
        d.rounded_rectangle(box, radius=ch // 2, outline=(214, 225, 242, 255), width=1)
        d.ellipse([box[0] + 16, box[1] + ch // 2 - 4, box[0] + 24, box[1] + ch // 2 + 4],
                  fill=BLUE)
        d.text((box[0] + 32 + (tw) / 2, box[1] + ch // 2), text, font=f_chip,
               fill=INK, anchor="mm")

    foot_y = chip_y + (chips[-1][1] + chips[-1][3]) + 34
    d.text((110, foot_y), "github.com/bryanhull/muse-for-3ds", font=f_foot,
           fill=(122, 132, 150))
    canvas.convert("RGB").save(path, optimize=True)


def make_feature(frames, scenario, path, sideways=None):
    top, bot = frames[scenario]
    dev = device_sideways(top, bot, sideways) if sideways is not None \
        else device_upright(top, bot)
    feature_card(dev).save(path, optimize=True)


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    names = ["signin", "home", "chat", "thinking", "recording", "voice",
             "recording_cw", "autorotate_cw", "reader", "choices", "pair", "confirm",
             "settings", "settings_confirm"]
    frames = render_frames(names)

    make_hero(frames, os.path.join(OUT_DIR, "hero.png"))
    for name in ("reader", "choices", "pair", "confirm", "settings", "settings_confirm"):
        make_feature(frames, name, os.path.join(OUT_DIR, name + ".png"))
    make_feature(frames, "signin", os.path.join(OUT_DIR, "signin.png"))
    make_feature(frames, "home", os.path.join(OUT_DIR, "home.png"))
    make_feature(frames, "chat", os.path.join(OUT_DIR, "chat.png"))
    make_feature(frames, "recording", os.path.join(OUT_DIR, "recording.png"))
    make_feature(frames, "recording_cw", os.path.join(OUT_DIR, "sideways.png"), sideways=True)
    make_feature(frames, "autorotate_cw", os.path.join(OUT_DIR, "autorotate.png"), sideways=True)

    for name in sorted(os.listdir(OUT_DIR)):
        p = os.path.join(OUT_DIR, name)
        if name.endswith(".png"):
            with Image.open(p) as im:
                print("%-16s %4dx%-4d %6.1f KB" % (name, im.width, im.height,
                                                  os.path.getsize(p) / 1024.0))
    return 0


if __name__ == "__main__":
    sys.exit(main())
