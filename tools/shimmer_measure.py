#!/usr/bin/env python3
"""Measures how much fine detail shimmers in a headset recording (docs/UPSCALE.md "The shimmer").

    python -I tools/shimmer_measure.py <run.mp4> [--from S --to S]... [--exclude X0,Y0,X1,Y1]... [--eye left|right|all]
                                       [--size W] [--tile N] [--sheet out.png] [--csv out.csv] [--ffmpeg PATH]

For each pair of frames that follow each other, each tile (64 pixels) of the second is moved back over the first by
the shift that fits best (phase correlation, to a part of a pixel), so the view's own turning does not count. What still
differs in the fine detail, over the fine detail there is, is the shimmer: 0 for a picture that only moves; about 1.4 for
two pictures with nothing in common. Tiles without detail, tiles that fit nowhere and the --exclude boxes (the AC's arms,
fractions of the picture, 0..1) are left out. Frames the capture repeated are skipped.

Compare only recordings of the same place and the same movement, with one word changed: the figure also holds the
video's own compression and what the tile's shift cannot follow (parallax, roll).

--sheet writes one frame of each span with the boxes and the tiles used drawn in: look at it before believing a figure.
Needs numpy and ffmpeg. It is heavy work: it stops when a VR game runs or the PC is held (HOLD.txt).
"""
import argparse
import csv
import os
import shutil
import subprocess
import sys

GAMES = ("armoredcore6.exe", "GhostOfTsushima.exe")


def pc_is_free():
    here = os.path.dirname(os.path.abspath(__file__))
    while True:
        for hold in (os.path.join(here, "HOLD.txt"), os.path.join(here, ".worktrees", "HOLD.txt")):
            if os.path.exists(hold):
                return "the PC is held: " + hold
        up = os.path.dirname(here)
        if up == here:
            break
        here = up
    try:
        tasks = subprocess.run(["tasklist", "/fo", "csv", "/nh"], capture_output=True, text=True, check=True).stdout.lower()
    except (OSError, subprocess.CalledProcessError) as e:
        return "the running programs could not be listed (%s)" % e
    for game in GAMES:
        if game.lower() in tasks:
            return game + " is running"
    return None


def probe_size(ffprobe, path):
    out = subprocess.run([ffprobe, "-v", "error", "-select_streams", "v:0", "-show_entries", "stream=width,height", "-of",
                          "csv=p=0", path], capture_output=True, text=True, check=True).stdout.strip().split(",")
    return int(out[0]), int(out[1])


def frames(np, ffmpeg, path, start, end, crop, w, h):
    cmd = [ffmpeg, "-v", "error", "-threads", "2", "-ss", "%.3f" % start, "-i", path, "-t", "%.3f" % (end - start), "-vf",
           "%s,scale=%d:%d:flags=area,format=gray" % (crop, w, h), "-fps_mode", "passthrough", "-f", "rawvideo", "-"]
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE)
    try:
        while True:
            raw = p.stdout.read(w * h)
            if len(raw) < w * h:
                break
            yield np.frombuffer(raw, np.uint8).reshape(h, w).astype(np.float32) / 255.0
    finally:
        p.stdout.close()
        p.wait()
    if p.returncode not in (0, None):
        print("ffmpeg ended with code %d" % p.returncode, file=sys.stderr)


def tiles_of(np, img, n):
    h, w = img.shape
    return img[: h // n * n, : w // n * n].reshape(h // n, n, w // n, n).swapaxes(1, 2)


class Meter:
    """The shimmer of tiles n x n (arrays [rows, columns, n, n])."""

    def __init__(self, np, n):
        self.np = np
        self.n = n
        hann = np.hanning(n + 2)[1:-1]
        self.window = np.outer(hann, hann).astype(np.float32)
        fy, fx = np.fft.fftfreq(n)[:, None], np.fft.rfftfreq(n)[None, :]
        self.fx, self.fy = fx, fy
        r = np.sqrt(fx * fx + fy * fy)
        self.fine = np.clip((r - 0.06) / 0.06, 0, 1)  # detail finer than about 12 pixels
        self.weight = np.where((fx == 0) | (fx == 0.5), 1.0, 2.0)  # rfft keeps half of the spectrum

    def spectrum(self, tiles):
        np = self.np
        mean = (tiles * self.window).sum((-1, -2), keepdims=True) / self.window.sum()
        return np.fft.rfft2((tiles - mean) * self.window)

    def energy(self, f):
        return (self.np.abs(f * self.fine) ** 2 * self.weight).sum((-1, -2)) / self.n ** 4

    def shift(self, a, b):
        """How far b's picture is moved against a's, and how sharp the fit is."""
        np, n = self.np, self.n
        cross = b * np.conj(a)
        c = np.fft.irfft2(cross / (np.abs(cross) + 1e-9) * np.exp(-((self.fx ** 2 + self.fy ** 2) / (2 * 0.2 ** 2))), s=(n, n))
        flat = c.reshape(c.shape[:-2] + (n * n,))
        best = flat.argmax(-1)
        peak = np.take_along_axis(flat, best[..., None], -1)[..., 0]
        iy, ix = best // n, best % n

        def part(d_y, d_x):
            i = ((iy + d_y) % n) * n + (ix + d_x) % n
            return np.take_along_axis(flat, i[..., None], -1)[..., 0]

        def vertex(lo, hi):
            curve = lo - 2 * peak + hi
            return np.clip(np.where(curve < -1e-9, 0.5 * (lo - hi) / np.where(curve < -1e-9, curve, -1), 0), -0.5, 0.5)

        y = (iy + n // 2) % n - n // 2 + vertex(part(-1, 0), part(1, 0))
        x = (ix + n // 2) % n - n // 2 + vertex(part(0, -1), part(0, 1))
        return x, y, peak / (flat.std(-1) + 1e-9)

    def compare(self, first, second, least):
        """shimmer, tiles counted (a mask), the shift, for two frames cut in tiles."""
        np = self.np
        a, b = self.spectrum(first), self.spectrum(second)
        ea, eb = self.energy(a), self.energy(b)
        x, y, fit = self.shift(a, b)
        # The shift's error is taken out as well as it can be: the best of a few places round it.
        left = None
        for dy in (-0.25, 0.0, 0.25):
            for dx in (-0.25, 0.0, 0.25):
                turn = np.exp(2j * np.pi * (self.fx * (x + dx)[..., None, None] + self.fy * (y + dy)[..., None, None]))
                e = self.energy(b * turn - a)
                left = e if left is None else np.minimum(left, e)
        used = (np.minimum(ea, eb) > least) & (fit > 6) & (np.hypot(x, y) < self.n / 5)
        return np.sqrt(left / np.maximum(0.5 * (ea + eb), 1e-12)), used, np.hypot(x, y)


def write_png(np, path, rgb):
    import struct
    import zlib
    h, w, _ = rgb.shape
    rows = b"".join(b"\0" + rgb[y].tobytes() for y in range(h))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(rows, 6)) + chunk(b"IEND", b""))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("video")
    ap.add_argument("--from", dest="starts", type=float, action="append", default=[], metavar="S")
    ap.add_argument("--to", dest="ends", type=float, action="append", default=[], metavar="S")
    ap.add_argument("--exclude", action="append", default=[], metavar="X0,Y0,X1,Y1")
    ap.add_argument("--eye", choices=("left", "right", "all"), default="all", help="which half of a picture with both eyes")
    ap.add_argument("--size", type=int, default=0, help="the width to work at (0: the recording's own)")
    ap.add_argument("--tile", type=int, default=64)
    ap.add_argument("--least", type=float, default=2e-5, help="the detail a tile must have to count")
    ap.add_argument("--sheet")
    ap.add_argument("--csv")
    ap.add_argument("--ffmpeg", default="ffmpeg")
    a = ap.parse_args()
    if len(a.starts) != len(a.ends) or any(e <= s for s, e in zip(a.starts, a.ends)):
        ap.error("each --from needs its own later --to")
    try:
        boxes = [tuple(float(v) for v in b.split(",")) for b in a.exclude]
    except ValueError:
        ap.error("--exclude takes four numbers 0..1")
    if any(len(b) != 4 for b in boxes):
        ap.error("--exclude takes four numbers 0..1")
    why = pc_is_free()
    if why:
        print("not run: " + why)
        return 2
    import numpy as np

    ffmpeg = shutil.which(a.ffmpeg)
    if not ffmpeg:
        print("no ffmpeg (%s)" % a.ffmpeg)
        return 1
    folder, name = os.path.split(ffmpeg)
    full_w, full_h = probe_size(os.path.join(folder, name.lower().replace("ffmpeg", "ffprobe")), a.video)
    crop = "null"
    if a.eye != "all":
        full_w //= 2
        crop = "crop=%d:%d:%d:0" % (full_w, full_h, 0 if a.eye == "left" else full_w)
    w = a.size or full_w
    h = round(full_h * w / full_w)
    n = a.tile
    meter = Meter(np, n)
    keep = np.ones((h // n, w // n), bool)
    for x0, y0, x1, y1 in boxes:
        for ty in range(keep.shape[0]):
            for tx in range(keep.shape[1]):
                if (tx + 1) * n > x0 * w and tx * n < x1 * w and (ty + 1) * n > y0 * h and ty * n < y1 * h:
                    keep[ty, tx] = False
    rows, sheets = [], []
    spans = list(zip(a.starts, a.ends)) or [(0.0, 1e6)]
    for start, end in spans:
        last, last_tiles, repeats, pairs = None, None, 0, 0
        values, moves, share = [], [], []
        shown = None
        for img in frames(np, ffmpeg, a.video, start, end, crop, w, h):
            if last is not None and float(np.abs(img - last).mean()) < 2e-4:
                repeats += 1
                continue
            tiles = tiles_of(np, img, n)
            if last_tiles is not None:
                s, used, move = meter.compare(last_tiles, tiles, a.least)
                used &= keep
                pairs += 1
                if used.any():
                    values.append(float(np.median(s[used])))
                    moves.append(float(np.median(move[used])))
                    share.append(float(used.sum()) / max(int(keep.sum()), 1))
                    rows.append((start, end, pairs, values[-1], moves[-1], share[-1]))
                    if shown is None or pairs == 30:
                        shown = (img, used.copy())
            last, last_tiles = img, tiles
        if not values:
            print("%.1f-%.1f s: nothing to measure (%d pairs, %d repeated frames)" % (start, end, pairs, repeats))
            continue
        v, m = np.array(values), np.array(moves)
        print("%.1f-%.1f s: shimmer %.3f median, %.3f at the 90th percentile; %d pairs of frames, %d repeated ones skipped; "
              "%.0f%% of the tiles counted; the picture moved %.1f pixels a frame (median)" %
              (start, end, np.median(v), np.percentile(v, 90), len(v), repeats, 100 * np.mean(share), np.median(m)))
        for lo, hi in ((0, 0.5), (0.5, 2), (2, 6), (6, 99)):
            in_band = (m >= lo) & (m < hi)
            if in_band.sum() >= 5:
                print("    moving %g to %g pixels a frame: %.3f (%d pairs)" % (lo, hi, np.median(v[in_band]), in_band.sum()))
        sheets.append(shown)
    if a.sheet and sheets:
        out = []
        for img, used in sheets:
            rgb = np.repeat((img * 255).astype(np.uint8)[:, :, None], 3, 2)
            for ty in range(keep.shape[0]):
                for tx in range(keep.shape[1]):
                    colour = (200, 40, 40) if not keep[ty, tx] else (40, 200, 40) if used[ty, tx] else None
                    if colour:
                        y0, x0 = ty * n, tx * n
                        rgb[y0, x0:x0 + n] = rgb[y0 + n - 1, x0:x0 + n] = colour
                        rgb[y0:y0 + n, x0] = rgb[y0:y0 + n, x0 + n - 1] = colour
            out.append(rgb)
        write_png(np, a.sheet, np.concatenate(out, 0))
        print("sheet: %s (green: counted; red: excluded)" % a.sheet)
    if a.csv:
        with open(a.csv, "w", newline="") as f:
            c = csv.writer(f)
            c.writerow(("from_s", "to_s", "pair", "shimmer", "moved_px", "tiles_share"))
            c.writerows(rows)
    return 0


if __name__ == "__main__":
    sys.exit(main())
