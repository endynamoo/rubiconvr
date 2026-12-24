"""Cuts a clip out of a recording for README.md and CLIPS.md: an animated WebP with 60 pictures a second (the owner, 2026-12-24: "when we cut gifs their
FPS should be 60 so they look smoother"). A GIF can show 50 at most, in 256 colours, and is several times as large.

  python tools/cut_clip.py D:/RubiconVR-recordings/run95/run95.mp4 70.6 5.9 hybrid-mode      -> assets/hybrid-mode.webp

Pictures the recording does not have (record_run.ps1 kept only every other one before 2026-12-24) are calculated from those beside them. It says how many.
Needs ffmpeg (`FFMPEG` names it). Not while somebody plays in the headset.
"""
import argparse
import os
import struct
import subprocess
import sys

FPS = 60
MOST = 9_000_000  # what a page with several of them can carry


def run(ffmpeg, *args):
    subprocess.run([ffmpeg, "-v", "error", "-y", *map(str, args)], check=True)


def pictures(path):
    """How many there are, and how long they last in ms, out of the file itself."""
    data, at, times = open(path, "rb").read(), 12, []
    while at + 8 <= len(data):
        size = struct.unpack("<I", data[at + 4:at + 8])[0]
        if data[at:at + 4] == b"ANMF":
            times.append(int.from_bytes(data[at + 20:at + 23], "little"))
        at += 8 + size + (size & 1)
    return len(times), sum(times)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("recording")
    p.add_argument("start", type=float, help="seconds")
    p.add_argument("seconds", type=float)
    p.add_argument("name", help="of the file in assets, without an ending")
    p.add_argument("--width", type=int, default=640)
    p.add_argument("--quality", type=int, default=60)
    p.add_argument("--filter", default="", help="put before everything else, such as a blur over the pilot's name")
    a = p.parse_args()
    ffmpeg = os.environ.get("FFMPEG", "ffmpeg")
    probe = os.path.join(os.path.dirname(ffmpeg), os.path.basename(ffmpeg).replace("ffmpeg", "ffprobe"))
    seen = subprocess.run([probe, "-v", "error", "-select_streams", "v", "-read_intervals", f"{a.start}%+{a.seconds}", "-show_entries", "packet=pts_time", "-of", "csv=p=0", a.recording],
                          capture_output=True, text=True, check=True).stdout.split()
    real = sum(a.start <= float(t.strip(",")) < a.start + a.seconds for t in seen)
    out = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "assets", a.name + ".webp")
    want = round(a.seconds * FPS)
    steps = [a.filter] if a.filter else []
    steps.append(f"scale={a.width}:-2:flags=lanczos")
    steps.append(f"minterpolate=fps={FPS}:mi_mode=mci:mc_mode=aobmc:me_mode=bidir:vsbmc=1" if real < want * 0.95 else f"fps={FPS}")
    run(ffmpeg, "-ss", a.start, "-t", a.seconds, "-i", a.recording, "-an", "-vf", ",".join(steps), "-c:v", "libwebp_anim", "-lossless", 0, "-q:v", a.quality,
        "-compression_level", 5, "-loop", 0, out)
    n, ms = pictures(out)
    size = os.path.getsize(out)
    print(f"{out}: {size / 1e6:.1f} MB, {n} pictures in {ms / 1000:.2f} s = {n * 1000 / ms:.1f} a second" + (f"; the recording has {real} of them, the others are calculated" if real < want * 0.95 else ""))
    if size > MOST:
        sys.exit("too large: make it shorter, or give a smaller --width or --quality")


if __name__ == "__main__":
    main()
