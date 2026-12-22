"""Makes the launcher's icon from code, so that it can be made again.

An original mark (a fan mod: no game logos, art or fonts): a machine's eye. Two circles, one for each
of your eyes, cross; what they share is the eye, a coral-red iris in dark steel. Transparent
background, so it sits on light and dark taskbars alike.

Every size is drawn on its own grid, supersampled and averaged down; the small sizes (32 px and
under) leave out the outer rings so the eye still reads at 16 px.

    python tools/make_icon.py            writes assets/icon/rubiconvr.ico
    python tools/make_icon.py --preview FILE.png   also writes the 256, 48, 32 and 16 px sizes side by side

Needs Pillow. The .ico is committed: builds do not run this.
"""

import argparse
import io
import math
import struct
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "assets" / "icon" / "rubiconvr.ico"

STEEL = (27, 31, 38, 255)
EDGE = (120, 132, 148, 255)
CORAL = (226, 58, 46, 255)
EMBER = (255, 150, 96, 255)
WHITE = (255, 240, 228, 255)

SIZES = [16, 20, 24, 32, 40, 48, 64, 256]
SUPER = 8


def disc(draw, cx, cy, r, fill):
    draw.ellipse((cx - r, cy - r, cx + r, cy + r), fill=fill)


def almond(size, half_width, half_height, cx, cy):
    """A mask of the area two circles share: half_width wide each side, half_height tall."""
    radius = (half_width**2 + half_height**2) / (2 * half_height)
    off = radius - half_height
    masks = []
    for sign in (1, -1):
        m = Image.new("L", (size, size), 0)
        disc(ImageDraw.Draw(m), cx, cy + sign * off, radius, 255)
        masks.append(m)
    out = Image.new("L", (size, size), 0)
    out.paste(masks[0], mask=masks[1])
    return out


def draw_icon(px):
    n = px * SUPER
    c = n / 2
    small = px <= 32
    img = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)

    if not small:  # the two circles, one for each of your eyes
        width = max(1, round(n * 0.022))
        r = n * 0.33
        for dx in (-0.145, 0.145):
            x = c + n * dx
            draw.ellipse((x - r, c - r, x + r, c + r), outline=EDGE, width=width)

    hw, hh = (0.5, 0.36) if small else (0.47, 0.285)
    rim = 0.045 if small else 0.03
    img.paste(Image.new("RGBA", (n, n), EDGE), mask=almond(n, n * hw, n * hh, c, c))
    inner = almond(n, n * (hw - rim * 1.9), n * (hh - rim), c, c)
    img.paste(Image.new("RGBA", (n, n), STEEL), mask=inner)

    iris = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    idraw = ImageDraw.Draw(iris)
    ri = n * (0.27 if small else 0.215)
    disc(idraw, c, c, ri, CORAL)
    if not small:
        for i in range(24):  # the iris's teeth, like a lens
            a = math.tau * i / 24
            idraw.line((c + math.cos(a) * ri * 0.72, c + math.sin(a) * ri * 0.72,
                        c + math.cos(a) * ri * 0.95, c + math.sin(a) * ri * 0.95),
                       fill=STEEL, width=max(1, round(n * 0.009)))
    disc(idraw, c, c, ri * 0.62, EMBER if small else STEEL)
    if not small:
        disc(idraw, c, c, ri * 0.50, EMBER)
        disc(idraw, c, c, ri * 0.24, WHITE)
    else:
        disc(idraw, c, c, ri * 0.30, WHITE)
    clipped = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    clipped.paste(iris, mask=inner)
    img.alpha_composite(clipped)
    return img.resize((px, px), Image.BOX)


def bitmap(im):
    """The plain icon image every Windows reads: a 32-bit bitmap, bottom row first, and its mask."""
    w, h = im.size
    head = struct.pack("<IiiHHIIiiII", 40, w, h * 2, 1, 32, 0, w * h * 4, 0, 0, 0, 0)
    r, g, b, a = im.transpose(Image.FLIP_TOP_BOTTOM).split()
    return head + Image.merge("RGBA", (b, g, r, a)).tobytes() + bytes((w + 31) // 32 * 4 * h)


def write_ico(images, path):
    blobs = []
    for im in images:
        if im.width < 256:  # only the largest is compressed, as Windows' own icons are
            blobs.append(bitmap(im))
            continue
        buf = io.BytesIO()
        im.save(buf, "PNG", optimize=True)
        blobs.append(buf.getvalue())
    head = struct.pack("<HHH", 0, 1, len(images))
    at = len(head) + 16 * len(images)
    entries = b""
    for im, blob in zip(images, blobs):
        side = im.width % 256  # 0 means 256
        entries += struct.pack("<BBBBHHII", side, side, 0, 0, 1, 32, len(blob), at)
        at += len(blob)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(head + entries + b"".join(blobs))


def main():
    parser = argparse.ArgumentParser(description="Makes assets/icon/rubiconvr.ico")
    parser.add_argument("--preview", type=Path)
    args = parser.parse_args()
    images = [draw_icon(px) for px in SIZES]
    write_ico(images, OUT)
    print(f"wrote {OUT.relative_to(ROOT)} ({OUT.stat().st_size} bytes, {len(images)} sizes)")
    if args.preview:
        sheet = Image.new("RGBA", (900, 280), (240, 240, 240, 255))
        ImageDraw.Draw(sheet).rectangle((450, 0, 900, 280), fill=(32, 32, 32, 255))
        for side in (0, 450):
            x = side + 12
            for px in (256, 48, 32, 16):
                im = images[SIZES.index(px)]
                sheet.alpha_composite(im, (x, 12))
                x += px + 12
        sheet.save(args.preview)


if __name__ == "__main__":
    main()
