#!/usr/bin/env python3
"""Turn the PPM frames written by preview.exe into 2x PNG contact sheets.

Each out/<name>.png stacks the 400x240 top screen above the 320x240 bottom
screen, doubled with nearest-neighbour scaling so pixels stay crisp.

For rotated scenarios (*_cw / *_ccw) it also writes out/<name>_held.png: the
screens as the player sees them while holding the console sideways (both
screens turned upright, side by side - top screen on the right for _cw,
on the left for _ccw).
"""
import os
import sys

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
W = 400
BG = (17, 17, 18)


def held_view(name, t, b):
    """Compose the sideways-held view for a rotated scenario."""
    cw = name.endswith("_cw")
    # Rotate each physical screen back so it reads upright to the player.
    if cw:
        t = t.transpose(Image.ROTATE_270)  # console turned CW
        b = b.transpose(Image.ROTATE_270)
    else:
        t = t.transpose(Image.ROTATE_90)   # console turned CCW
        b = b.transpose(Image.ROTATE_90)
    gap = 10
    cw_ = t.width + gap + b.width
    ch = max(t.height, b.height)
    sheet = Image.new("RGB", (cw_, ch), BG)
    top_x, bot_x = (b.width + gap, 0) if cw else (0, b.width + gap)
    sheet.paste(t, (top_x, (ch - t.height) // 2))
    sheet.paste(b, (bot_x, (ch - b.height) // 2))
    return sheet.resize((sheet.width * 2, sheet.height * 2), Image.NEAREST)


def main():
    scenario = sys.argv[1] if len(sys.argv) > 1 else ""
    out_arg = sys.argv[2] if len(sys.argv) > 2 else ""
    if not out_arg:
        out_arg = "out"
    out = out_arg if os.path.isabs(out_arg) else os.path.join(HERE, out_arg)

    # List the directory instead of globbing OUT so paths containing square
    # brackets or other glob metacharacters are treated literally.
    try:
        names = os.listdir(out)
    except OSError:
        names = []
    tops = sorted(os.path.join(out, n) for n in names if n.endswith("_top.ppm"))
    if scenario:
        tops = [p for p in tops if os.path.basename(p)[:-8] == scenario]
    if not tops:
        print("no frames found in", out)
        return 1
    for top in tops:
        name = os.path.basename(top)[:-8]
        bot = os.path.join(out, name + "_bot.ppm")
        t = Image.open(top).convert("RGB")
        b = Image.open(bot).convert("RGB")
        sheet = Image.new("RGB", (W, 240 + 10 + 240), BG)
        sheet.paste(t, (0, 0))
        sheet.paste(b, ((W - 320) // 2, 250))
        sheet = sheet.resize((W * 2, sheet.height * 2), Image.NEAREST)
        sheet.save(os.path.join(out, name + ".png"))
        if name.endswith("_cw") or name.endswith("_ccw"):
            held_view(name, t, b).save(os.path.join(out, name + "_held.png"))
        os.remove(top)
        os.remove(bot)
        print("wrote %s" % os.path.join(out, name + ".png"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
