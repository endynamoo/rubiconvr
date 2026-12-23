"""Makes the program icon from the project's mark, so that it can be made again.

The mark is assets/icon/eye.png: the maintainer's own drawing, an eye with a galaxy for its iris (400 x 400). Nothing of the
game is in it. The launcher shows the same file on its first page.

The icon is the drawing in a circle with a dark rim, so it sits on light and dark taskbars alike. A small icon goes closer:
at 16 to 32 px only the iris, the lid and the lashes can still be told apart.

    python tools/make_icon.py                      writes assets/icon/rubiconvr.ico
    python tools/make_icon.py --preview FILE.png   also writes every size side by side, on a light and a dark ground

Needs Pillow. The .ico is committed: builds do not run this.
"""

import argparse
import io
import struct
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
MARK = ROOT / "assets" / "icon" / "eye.png"
OUT = ROOT / "assets" / "icon" / "rubiconvr.ico"

RIM = (21, 20, 18)  # look::kGround
SIZES = [16, 20, 24, 32, 40, 48, 64, 128, 256]
SUPER = 8


def draw_icon(px):
    # The middle of the iris, how much of the drawing is seen around it, and the rim's share of the icon.
    middle, reach, rim = ((200, 203), 128, 0.03) if px <= 24 else ((200, 203), 150, 0.03) if px <= 48 else ((200, 200), 192, 0.025)
    n = px * SUPER
    box = (middle[0] - reach, middle[1] - reach, middle[0] + reach, middle[1] + reach)
    drawing = Image.open(MARK).convert("L").resize((n, n), Image.LANCZOS, box=box)
    img = Image.merge("RGB", (drawing,) * 3)
    disc = Image.new("L", (n, n), 0)
    edge = round(max(rim * px, 0.75) * SUPER)
    ImageDraw.Draw(disc).ellipse((edge, edge, n - 1 - edge, n - 1 - edge), fill=255)
    img = Image.composite(img, Image.new("RGB", (n, n), RIM), disc)
    whole = Image.new("L", (n, n), 0)
    ImageDraw.Draw(whole).ellipse((0, 0, n - 1, n - 1), fill=255)
    img.putalpha(whole)
    return img.resize((px, px), Image.LANCZOS)


def ico(images):
    """An .ico with every size as PNG at 256 and as a plain bitmap below (older dialogs read only those)."""
    blobs = []
    for img in images:
        px = img.width
        if px >= 256:
            out = io.BytesIO()
            img.save(out, "PNG", optimize=True)
            blobs.append(out.getvalue())
            continue
        flipped = img.transpose(Image.FLIP_TOP_BOTTOM)
        r, g, b, a = flipped.split()
        pixels = Image.merge("RGBA", (b, g, r, a)).tobytes()
        mask_row = ((px + 31) // 32) * 4
        mask = bytearray(mask_row * px)
        alpha = a.load()
        for y in range(px):
            for x in range(px):
                if alpha[x, y] < 128:
                    mask[y * mask_row + x // 8] |= 0x80 >> (x % 8)
        header = struct.pack("<IiiHHIIiiII", 40, px, px * 2, 1, 32, 0, len(pixels) + len(mask), 0, 0, 0, 0)
        blobs.append(header + pixels + bytes(mask))
    head = struct.pack("<HHH", 0, 1, len(images))
    at = len(head) + 16 * len(images)
    entries = b""
    for img, blob in zip(images, blobs):
        size = 0 if img.width >= 256 else img.width
        entries += struct.pack("<BBBBHHII", size, size, 0, 0, 1, 32, len(blob), at)
        at += len(blob)
    return head + entries + b"".join(blobs)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--preview", type=Path)
    args = parser.parse_args()
    images = [draw_icon(px) for px in SIZES]
    OUT.write_bytes(ico(images))
    print(f"{OUT}: {len(SIZES)} sizes, {OUT.stat().st_size} bytes")
    if args.preview:
        sheet = Image.new("RGB", (sum(SIZES) + 12 * (len(SIZES) + 1), 2 * 280), (32, 32, 32))
        ImageDraw.Draw(sheet).rectangle((0, 280, sheet.width, 560), fill=(240, 240, 240))
        x = 12
        for img in images:
            for y in (12, 292):
                sheet.paste(img, (x, y), img)
            x += img.width + 12
        sheet.save(args.preview)


if __name__ == "__main__":
    main()
