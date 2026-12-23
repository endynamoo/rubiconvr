"""What the button icons' probe brought home (docs/BUTTON-ICONS.md), as pictures and as lines for src/ui/IconTable.h.

  python tools/icon_sheet.py look  <run folder>                 every texture as a PNG with its shapes numbered, every screen as a PNG,
                                                                and quads.csv: which rectangle of which texture each UI draw shows, and where
  python tools/icon_sheet.py table <texture.dds> <labels.txt>   the `atlas` and `place` lines

labels.txt has a line for each button: its name (src/ui/ButtonArt.h Name) and its rectangle, or the number a shape has in the picture:
  A 128 64 48 48
  LUpDown #17 play
`menu`, `play` and `bare` at the end go into the table as they are.

What it reads and writes are pictures of the game's: they stay in the run's folder on this PC and never go into the repository. The table
has rectangles and numbers only. Needs numpy and Pillow.
"""
import csv
import struct
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

# DXGI_FORMAT: (texels a block's side, bytes a block), as src/ui/IconFind.h FormatOf.
FORMATS = {27: (1, 4), 28: (1, 4), 29: (1, 4), 87: (1, 4), 90: (1, 4), 91: (1, 4), 70: (4, 8), 71: (4, 8), 72: (4, 8), 73: (4, 16), 74: (4, 16),
           75: (4, 16), 76: (4, 16), 77: (4, 16), 78: (4, 16), 79: (4, 8), 80: (4, 8), 81: (4, 8), 82: (4, 16), 83: (4, 16), 84: (4, 16),
           97: (4, 16), 98: (4, 16), 99: (4, 16), 60: (1, 1), 61: (1, 1), 65: (1, 1), 48: (1, 2), 49: (1, 2)}
WRITABLE = {27, 28, 29, 87, 90, 91, 70, 71, 72, 76, 77, 78, 97, 98, 99}


class Dds:
    def __init__(self, path):
        self.path = Path(path)
        data = self.path.read_bytes()
        head = struct.unpack("<37I", data[:148])
        if head[0] != 0x20534444 or head[21] != 0x30315844:
            sys.exit(f"{path}: not one of the probe's DDS files")
        self.height, self.width, self.format = head[3], head[4], head[32]
        self.block, self.bytes = FORMATS.get(self.format, (0, 0))
        self.data = data[148:]
        self.row = (self.width + self.block - 1) // self.block * self.bytes if self.block else 0

    def rgba(self):
        if self.format in (60, 61, 65):
            a = np.frombuffer(self.data, np.uint8).reshape(self.height, self.width)
            return np.dstack([np.full_like(a, 255)] * 3 + [a])
        if self.format in (48, 49):
            a = np.frombuffer(self.data, np.uint8).reshape(self.height, self.width, 2)
            return np.dstack([a[..., 0]] * 3 + [a[..., 1]])
        if self.block == 1:
            a = np.frombuffer(self.data, np.uint8).reshape(self.height, self.width, 4)
            return a[..., [2, 1, 0, 3]].copy() if self.format >= 87 else a.copy()
        return np.array(Image.open(self.path).convert("RGBA"))

    def whole(self, x, y, w, h):
        b = self.block
        x0, y0 = x // b * b, y // b * b
        return x0, y0, (x + w + b - 1) // b * b - x0, (y + h + b - 1) // b * b - y0

    def number(self, x, y, w, h):
        """FNV-1a, 64 bits, of the whole blocks' bytes: src/ui/IconFind.h HashRows."""
        x, y, w, h = self.whole(x, y, w, h)
        n, out = w // self.block * self.bytes, 14695981039346656037
        for r in range(y // self.block, (y + h) // self.block):
            start = r * self.row + x // self.block * self.bytes
            for v in self.data[start:start + n]:
                out = ((out ^ v) * 1099511628211) & 0xFFFFFFFFFFFFFFFF
        return out


def shapes(alpha, near=2, smallest=8):
    """Boxes (x, y, w, h) round what hangs together, `near` texels of nothing allowed; in reading order."""
    solid = alpha > 24
    grown = solid.copy()
    for _ in range(near):
        g = grown.copy()
        g[1:] |= grown[:-1]
        g[:-1] |= grown[1:]
        g[:, 1:] |= grown[:, :-1]
        g[:, :-1] |= grown[:, 1:]
        grown = g
    parent, box, before = [], [], []

    def root(i):
        while parent[i] != i:
            parent[i] = parent[parent[i]]
            i = parent[i]
        return i

    for y in range(grown.shape[0]):  # runs of each row, joined with those they touch in the row above
        edge = np.flatnonzero(np.diff(np.concatenate(([0], grown[y].view(np.int8), [0]))))
        runs = []
        for a, b in zip(edge[::2], edge[1::2]):
            i = len(parent)
            parent.append(i)
            inside = np.flatnonzero(solid[y, a:b])
            box.append([a + inside[0], y, a + inside[-1] + 1, y + 1] if len(inside) else None)
            for c, d, j in before:
                if c < b and a < d:
                    parent[root(j)] = root(i)
            runs.append((a, b, i))
        before = runs
    joined = {}
    for i, b in enumerate(box):
        if b is None:
            continue
        r = joined.setdefault(root(i), list(b))
        r[0], r[1], r[2], r[3] = min(r[0], b[0]), min(r[1], b[1]), max(r[2], b[2]), max(r[3], b[3])
    out = [(int(a), int(b), int(c - a), int(d - b)) for a, b, c, d in joined.values() if c - a >= smallest and d - b >= smallest]
    return sorted(out, key=lambda r: (r[1] // 16, r[0]))


def flat(rgba, back=(70, 90, 120)):
    a = rgba[..., 3:4].astype(np.float32) / 255
    return Image.fromarray((rgba[..., :3] * a + np.array(back, np.float32) * (1 - a)).astype(np.uint8))


# DXGI_FORMAT of a vertex's element: numpy's type, how many, what one is worth.
ELEMENTS = {2: ("<f4", 4, 1), 6: ("<f4", 3, 1), 16: ("<f4", 2, 1), 10: ("<f2", 4, 1), 34: ("<f2", 2, 1), 35: ("<u2", 2, 65535), 37: ("<i2", 2, 32767), 38: ("<i2", 2, 1), 36: ("<u2", 2, 1),
            11: ("<u2", 4, 65535), 13: ("<i2", 4, 32767), 14: ("<i2", 4, 1), 28: ("u1", 4, 255), 87: ("u1", 4, 255)}


def reach(d, blob, want):
    """The least and the most of an element over a draw's vertices, or None."""
    element = next((e for e in d["layout"].split("|") if e.upper().startswith(want)), None)
    if not element:
        return None
    place, form = element.split("@")[1].split(":")
    slot, offset = place.split(".")
    view = next((v for v in d["vertices"].split("|") if v.startswith(slot + "=")), None)
    if not view or "=-" in view or int(form) not in ELEMENTS:
        return None
    span, rest = view.split("=")[1].split("/")
    start, size = map(int, span.split(":"))
    stride, skipped = map(int, rest.split("+"))
    count = int(d["count"])
    if d["indexed"] == "1":
        if not d["indices"] or d["indices"].startswith("-"):
            return None
        where, width = d["indices"].split("/")
        first, n = map(int, where.split(":"))
        index = np.frombuffer(blob, "<u4" if width == "4" else "<u2", n // int(width), first).astype(np.int64) + int(d["base"])
    else:
        index = np.arange(count, dtype=np.int64) + int(d["first"])
    kind, n, worth = ELEMENTS[int(form)]
    at = index * stride - skipped + int(offset)
    at = at[(at >= 0) & (at + np.dtype(kind).itemsize * n <= size)]
    if not len(at):
        return None
    v = np.array([np.frombuffer(blob, kind, n, start + int(a)) for a in at], dtype=np.float64) / worth
    return v.min(axis=0), v.max(axis=0)


def look(folder):
    folder = Path(folder)
    size = {}
    for path in sorted(folder.glob("tex_*.dds")):
        t = Dds(path)
        size[int(path.stem.split("_")[1])] = (t.width, t.height)
        if not t.block:
            print(f"{path.name}: format {t.format} is not read here")
            continue
        try:
            rgba = t.rgba()
        except (OSError, NotImplementedError, ValueError) as e:
            print(f"{path.name}: {e}")
            continue
        found = shapes(rgba[..., 3])
        picture = flat(rgba)
        draw = ImageDraw.Draw(picture)
        for i, (x, y, w, h) in enumerate(found):
            draw.rectangle((x - 1, y - 1, x + w, y + h), outline=(255, 200, 0))
            draw.text((x + 1, y - 11 if y > 11 else y + h), f"#{i}", fill=(255, 255, 0))
        picture.save(path.with_suffix(".png"))
        opaque = "" if rgba[..., 3].min() < 250 else ", all opaque"
        print(f"{path.name}: {len(found)} shapes{opaque}")
    for path in sorted(folder.glob("shot_*.bmp")):
        Image.open(path).save(path.with_suffix(".png"))
    with open(folder / "quads.csv", "w", newline="") as f:
        out = csv.writer(f)
        out.writerow(["shot", "order", "list", "texture", "x", "y", "w", "h", "position_least", "position_most", "table", "ps", "blend", "count"])
        lines = known = 0
        for path in sorted(folder.glob("shot_*_draws.csv")):
            shot = path.stem.split("_")[1]
            blob = (folder / f"shot_{shot}.bin").read_bytes()
            with open(path, newline="") as g:
                for d in csv.DictReader(g):
                    uv, pos = reach(d, blob, "TEXCOORD"), reach(d, blob, "POSITION")
                    w, h = size.get(int((d["textures"].split("|")[0] or "0")), (0, 0))
                    rect = [round(uv[0][0] * w, 1), round(uv[0][1] * h, 1), round((uv[1][0] - uv[0][0]) * w, 1), round((uv[1][1] - uv[0][1]) * h, 1)] if uv and w else [""] * 4
                    span = [" ".join(f"{v:.4g}" for v in p) for p in pos] if pos else ["", ""]
                    out.writerow([int(shot), d["order"], d["list"], d["textures"], *rect, *span, d["tables"], d["ps"], d["blend"], d["count"]])
                    lines += 1
                    known += rect[0] != ""
    print(f"quads.csv: {lines} draws, the rectangle in the texture worked out for {known}")


def table(texture, labels):
    t = Dds(texture)
    if t.format not in WRITABLE:
        sys.exit(f"format {t.format}: nothing can be put into this one (src/ui/IconFind.h Code)")
    rgba = t.rgba()
    found = shapes(rgba[..., 3])
    print(f"atlas {t.width} {t.height} {t.format}")
    for line in Path(labels).read_text(encoding="utf-8").splitlines():
        words = line.split("#", 1)[0].split() if line.lstrip().startswith("#") else line.split()
        if not words:
            continue
        name, rest = words[0], words[1:]
        if rest[0].startswith("#"):
            x, y, w, h = found[int(rest[0][1:])]
            rest = rest[1:]
        else:
            x, y, w, h = map(int, rest[:4])
            rest = rest[4:]
        print(" ".join(["place", name, str(x), str(y), str(w), str(h), f"{t.number(x, y, w, h):016x}", *rest]))
        # What stands beside the picture in the same blocks would be cleared with it.
        bx, by, bw, bh = t.whole(x, y, w, h)
        edge = rgba[by:by + bh, bx:bx + bw, 3].copy()
        edge[y - by:y - by + h, x - bx:x - bx + w] = 0
        if edge.max(initial=0) > 24:
            print(f"# {name}: something else stands in the same blocks, right beside it", file=sys.stderr)


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "look":
        look(sys.argv[2])
    elif len(sys.argv) == 4 and sys.argv[1] == "table":
        table(sys.argv[2], sys.argv[3])
    else:
        sys.exit(__doc__)
