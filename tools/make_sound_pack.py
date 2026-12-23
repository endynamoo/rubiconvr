#!/usr/bin/env python3
"""Packs the recorded sounds into rubiconvr_sounds.pak, the one file the mod reads them from (src/sound/Pack.h).

    python -I tools/make_sound_pack.py <folder with the wavs> <where to>/rubiconvr_sounds.pak

The folder: 48 kHz PCM wavs, 16 or 24 bit, mono or stereo, named after their moment (empty, take, magnet, home, slam, shut, stow,
draw, rackback, rackhome), more takes numbered from 2: home.wav, home_2.wav. Whatever stands before the name and an underscore is ignored: C_home_2.wav.

The sounds are made from the Sonniss GDC bundle (THIRD_PARTY_NOTICES.md). Its licence lets them go out inside the mod's release. It
does not let them be handed on as files, and a public repository does that: NEITHER THE WAVS NOR THE PACK EVER GO INTO THE REPOSITORY. *.pak is ignored by
git, and tools/check_release_files.ps1 fails on either. docs/RELOAD.md "The recorded sounds" and docs/RELEASING.md have the rest.

It also prints where each sound has its blows, in ms: the times the vibrations go by (src/reload/ReloadFeel.h kRec...).
Standard library only.
"""
import hashlib
import math
import os
import re
import struct
import sys
import wave
import zlib

RATE = 48000
CLIPS = ("empty", "take", "magnet", "home", "slam", "shut", "stow", "draw", "rackback", "rackhome")  # the order is the file's: new ones at the end
MOST_TAKES = 4
MOST_SECONDS = 2.0

# How loud each one is to be on the PC's output beside the game: its loudest 10 ms between 300 and 5000 Hz, dBFS, the mean of the two
# channels, at the word's default. Measured in the game's own mix (run 72, 2026-12-22): a rifle shot -30 there (-21 over all, its weight is
# lower down), the game's own cover springing open -34, its closing clunks -41, the boosters -49 and never over -44. So a
# slam has the edge of a shot without its body, the click of an empty gun is 15 dB clear of the boosters, and none of it reaches
# a shot's loudness.
LOUD = {"empty": -29.0, "take": -32.0, "magnet": -33.0, "home": -29.0, "slam": -27.0, "shut": -28.5, "stow": -30.0, "draw": -31.0,
        "rackback": -30.0, "rackhome": -27.5}
WORD = 0.5  # src/sound/Pack.h kPackVolume
EARS = 10 ** (-2.3 / 20)  # a hand 50 cm ahead, the mean of both ears (src/sound/Place.h HearAt; run 71 measured the same)


def fail(text):
    sys.exit("make_sound_pack: " + text)


def read(path):
    """The wav's samples, folded to mono, -1 to 1."""
    try:
        with wave.open(path, "rb") as w:
            rate, width, channels, frames = w.getframerate(), w.getsampwidth(), w.getnchannels(), w.getnframes()
            raw = w.readframes(frames)
    except (wave.Error, EOFError, OSError) as e:
        fail(f"{path}: {e}")
    if rate != RATE or width not in (2, 3) or channels not in (1, 2):
        fail(f"{path}: {rate} Hz, {8 * width} bit, {channels} channels: it takes 48000 Hz, 16 or 24 bit, one or two")
    if not 48 <= frames <= MOST_SECONDS * RATE or len(raw) != frames * width * channels:
        fail(f"{path}: {frames} samples: from a millisecond to {MOST_SECONDS:g} seconds")
    full = float(1 << (8 * width - 1))
    one = [int.from_bytes(raw[i : i + width], "little", signed=True) / full for i in range(0, len(raw), width)]
    if channels == 2:
        one = [(a + b) / 2 for a, b in zip(one[::2], one[1::2])]
    if max(map(abs, one)) < 0.01:
        fail(f"{path}: there is nothing on it")
    return one


def biquad(x, hz, high):
    """A second-order Butterworth filter (the Audio EQ Cookbook's)."""
    w = 2 * math.pi * hz / RATE
    alpha, c = math.sin(w) / math.sqrt(2), math.cos(w)
    b0 = (1 + c) / 2 if high else (1 - c) / 2
    b1 = -(1 + c) if high else 1 - c
    a0, a1, a2 = 1 + alpha, -2 * c, 1 - alpha
    out, x1, x2, y1, y2 = [], 0.0, 0.0, 0.0, 0.0
    for v in x:
        y = (b0 * v + b1 * x1 + b0 * x2 - a1 * y1 - a2 * y2) / a0
        x2, x1, y2, y1 = x1, v, y1, y
        out.append(y)
    return out


def loudest(x, ms=10):
    """The loudest `ms` of it, dBFS."""
    n = RATE * ms // 1000
    x = x + [0.0] * n
    total = most = 0.0
    for i, v in enumerate(x):
        total += v * v - (x[i - n] ** 2 if i >= n else 0.0)
        most = max(most, total)
    return 10 * math.log10(most / n + 1e-12)


def blows(x):
    """[(ms, dB under the loudest)]: where it is struck."""
    step = RATE // 500
    e = [math.sqrt(sum(v * v for v in x[i : i + step]) / step) for i in range(0, len(x) - step + 1, step)]
    top = max(e)
    e = [20 * math.log10(v / top + 1e-6) for v in e]
    out, k = [], 0
    while k < len(e):
        before = max(e[max(0, k - 5) : k], default=-99.0)
        if max(e[k : k + 4]) > max(-22.0, before + 5):
            out.append((2 * k, round(max(e[k : k + 6]))))
            k += 6
        else:
            k += 1
    return out


def find(folder):
    """{(clip, take): path}, takes from 0."""
    found = {}
    for name in sorted(os.listdir(folder)):
        m = re.fullmatch(r"(?:.*_)?(" + "|".join(CLIPS) + r")(?:_(\d+))?\.wav", name, re.IGNORECASE)
        if not m:
            if name.lower().endswith(".wav"):
                print(f"  not a moment's name, left out: {name}")
            continue
        key = CLIPS.index(m[1].lower()), int(m[2] or 1) - 1
        if key in found:
            fail(f"{name} and {os.path.basename(found[key])} are the same take")
        found[key] = os.path.join(folder, name)
    for clip, take in found:
        if not 0 <= take < MOST_TAKES:
            fail(f"{CLIPS[clip]}: take {take + 1}: there are at most {MOST_TAKES}")
        if any((clip, t) not in found for t in range(take)):
            fail(f"{CLIPS[clip]}: take {take + 1} is there, one before it is not")
    if not found:
        fail(f"no sound of ours in {folder}")
    for clip, name in enumerate(CLIPS):
        if (clip, 0) not in found:
            print(f"  WARNING: none for `{name}`: that moment will be silent")
    return found


def build(folder):
    sounds = []
    for (clip, take), path in sorted(find(folder).items()):
        x = read(path)
        level = 10 ** ((LOUD[CLIPS[clip]] - loudest(biquad(biquad(x, 300, True), 5000, False))) / 20) / (WORD * EARS)
        if level > 1:
            print(f"  {CLIPS[clip]} {take + 1}: too quiet a recording for its place: {20 * math.log10(level):.1f} dB short")
            level = 1.0
        data = struct.pack(f"<{len(x)}h", *(max(-32768, min(32767, round(v * 32767))) for v in x))
        sounds.append((clip, take, len(x), level, data))
        print(f"  {CLIPS[clip]:9s}{take + 1}  {1000 * len(x) / RATE:4.0f} ms  level {level:.3f}  blows at " + ", ".join(f"{ms} ({db})" for ms, db in blows(x)))
    at = 32 + 32 * len(sounds)
    table = samples = b""
    for clip, take, n, level, data in sounds:
        table += struct.pack("<HHIQfIQ", clip, take, n, at + len(samples), level, zlib.crc32(data), 0)
        samples += data
    return struct.pack("<8sIIIIQ", b"RVSOUNDS", 1, RATE, len(sounds), 32, at + len(samples)) + table + samples


def main():
    if len(sys.argv) != 3 or not os.path.isdir(sys.argv[1]):
        sys.exit(__doc__)
    out = sys.argv[2]
    if os.path.basename(out) != "rubiconvr_sounds.pak":
        fail("the mod reads rubiconvr_sounds.pak and no other name")
    pack = build(sys.argv[1])
    with open(out + ".new", "wb") as f:
        f.write(pack)
    os.replace(out + ".new", out)  # whole or not at all: the mod may be starting
    print(f"{os.path.abspath(out)}: {len(pack)} bytes\nSHA-256 {hashlib.sha256(pack).hexdigest()}")


if __name__ == "__main__":
    main()
