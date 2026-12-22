#!/usr/bin/env python3
"""Is the drawn gun where the player's hand is, and when? One table for a recorded run (docs/ARM-TRUTH.md).

  python tools/arm_truth/arm_truth.py D:/RubiconVR-recordings/run71 [--hand r|l] [--no-picture] [--flashes] [--from 60] [--seconds 20]

Place, sinking and the solve's own lag come from rubiconvr_arm_trace.csv (body/ArmTrace.h). A run without it (up to run70) is
judged once a second from rubiconvr.log and rubiconvr_hand_trace.csv. The picture's lag needs the arm trace, the hand trace, the
mp4, ffmpeg, OpenCV and SciPy. Everything is read, nothing is written but a scratch file that is removed again.
"""
import argparse
import math
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from datetime import datetime

import numpy as np

TAN_X, TAN_Y = 1.597, 0.898      # the log's `native: frustum`: half the picture
W, H = 1280, 702                 # the size the picture is looked at
FX, FY, CX, CY = W / 2 / TAN_X, H / 2 / TAN_Y, W / 2, H / 2

# ---- Small maths. OpenXR: x right, y up, -z ahead; quaternions x y z w. ----


def qmul(a, b):
    ax, ay, az, aw = np.moveaxis(np.asarray(a, float), -1, 0)
    bx, by, bz, bw = np.moveaxis(np.asarray(b, float), -1, 0)
    return np.stack([aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
                     aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz], -1)


def conj(q):
    return np.asarray(q) * np.array([-1, -1, -1, 1.0])


def rot(q, v):
    q, v = np.asarray(q, float), np.asarray(v, float)
    u, w = q[..., :3], q[..., 3:4]
    t = 2 * np.cross(u, v)
    return v + w * t + np.cross(u, t)


def yaw_quat(a):
    a = np.asarray(a, float) / 2
    return np.stack([0 * a, np.sin(a), 0 * a, np.cos(a)], -1)


def yaw_only(q):
    f = rot(q, np.array([0, 0, -1.0]))
    return yaw_quat(np.arctan2(-f[..., 0], -f[..., 2]))


def matrix(q):
    x, y, z, w = np.moveaxis(q, -1, 0)
    return np.stack([1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w), 2 * (x * y + z * w), 1 - 2 * (x * x + z * z),
                     2 * (y * z - x * w), 2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)], -1).reshape(-1, 3, 3)


def at_times(t, ts, v):
    return np.stack([np.interp(t, ts, v[:, k]) for k in range(v.shape[1])], -1)


def turns_at(t, ts, q):
    q = q.copy()
    q[1:] *= np.cumprod(np.where(np.sum(q[1:] * q[:-1], -1) < 0, -1, 1))[:, None]
    o = at_times(t, ts, q)
    return o / np.maximum(np.linalg.norm(o, axis=-1, keepdims=True), 1e-9)


def flip(v):  # OpenXR's vector in the game's axes (z ahead), and back
    return v * np.array([1, 1, -1.0])


def seen(v):  # x right, y up, z ahead -> degrees up, degrees right, distance
    flat = np.hypot(v[..., 0], v[..., 2])
    return np.degrees(np.arctan2(v[..., 1], flat)), np.degrees(np.arctan2(v[..., 0], v[..., 2])), np.hypot(flat, v[..., 1])


def off_by(real, drawn):
    a, b = seen(real), seen(drawn)
    right = ((b[1] - a[1] + 180) % 360 - 180) * np.cos(np.radians(a[0]))
    c = np.sum(real * drawn, -1) / np.maximum(a[2] * b[2], 1e-9)
    return b[0] - a[0], right, np.degrees(np.arccos(np.clip(c, -1, 1)))


# ---- The files ----


def day_seconds(text):
    h, m, s = text.split(':')
    return int(h) * 3600 + int(m) * 60 + float(s)


def read_csv(path):
    """The first line's clocks, and the columns by name."""
    with open(path, encoding='utf-8', errors='replace') as f:
        first = f.readline()
        names = f.readline().strip().split(',')
        lines = [l for l in f if l.count(',') == len(names) - 1 and l.endswith('\n')]  # the last one may be cut off
    a = np.loadtxt(lines, delimiter=',', ndmin=2)  # doubles hold the clocks exactly for 104 days of uptime
    d = {n: a[:, i] for i, n in enumerate(names)}
    m = re.match(r'# tick (\d+) = ([\d:.]+)', first)
    return (int(m[1]), day_seconds(m[2])), d


def cols(d, *names):
    return np.stack([d[n] for n in names], -1)


def xyz(d, p):
    return cols(d, p + '_x', p + '_y', p + '_z')


def quat(d, p):
    return cols(d, p + '_qx', p + '_qy', p + '_qz', p + '_qw')


def forward(t):
    """True where a time is later than every one before it: two game frames can share a head pose, and a lead can step back."""
    return np.concatenate([[True], t[1:] > np.maximum.accumulate(t)[:-1]])


def put_down(t, p):
    """True where a controller lay still (under 1.5 mm in 5 s, t in seconds): nobody was holding it."""
    out, w = np.zeros(len(t), bool), np.floor((t - t[0]) / 5).astype(int)
    for k in np.unique(w):
        s = np.where(w == k)[0]
        if len(s) > 1 and np.ptp(p[s], axis=0).max() < 0.0015:
            out[s] = True
    return out


class Hands:
    """rubiconvr_hand_trace.csv: the controllers and the head at the headset's rate; times in ns of XrTime."""

    def __init__(self, path):
        self.clock, d = read_csv(path)
        d = {k: v[forward(d['time_ns'])] for k, v in d.items()}
        self.t = d['time_ns'].astype(float)
        self.head_p, self.head_q = cols(d, 'hx', 'hy', 'hz'), cols(d, 'hqx', 'hqy', 'hqz', 'hqw')
        # Up to run70 a row's head was the headset frame before the row's hands (LocateHands ran first).
        self.head_t = self.t if 'display_ns' in d else np.concatenate([[self.t[0] - 8.33e6], self.t[:-1]])
        self.ok = [d[s + 'flags'].astype(int) & 3 == 3 for s in 'lr']
        self.p = [cols(d, s + 'x', s + 'y', s + 'z') for s in 'lr']
        for i in range(2):
            self.ok[i] = self.ok[i] & ~put_down(self.t / 1e9, self.p[i])
        self.aim = [cols(d, s + 'aqx', s + 'aqy', s + 'aqz', s + 'aqw') for s in 'lr']

    def head(self, t):
        return at_times(t, self.head_t, self.head_p), turns_at(t, self.head_t, self.head_q)

    def hand(self, side, t):
        return at_times(t, self.t[self.ok[side]], self.p[side][self.ok[side]])

    def turn(self, side, t):
        return turns_at(t, self.t[self.ok[side]], self.aim[side][self.ok[side]])


class Frames:
    """What both sources are brought to: one entry a frame (trace) or a second (log), for one hand."""
    source = ''
    wall = tick = None  # seconds of the day; ms
    real = drawn = None  # view base, x right y up z ahead: the player's metres, AC metres
    origin = None       # the arm's origin from the camera, view base
    speed = None        # m/s
    fire = None         # the hand's trigger pulled


def from_trace(path, side):
    (tick0, wall0), d = read_csv(path)
    s = 'lr'[side]
    keep = ((d[s + '_flags'].astype(int) & 5) == 5) & ~put_down(d['head_ns'] / 1e9, xyz(d, s + '_raw'))
    if keep.sum() < 60:
        return None, None
    d = {k: v[keep] for k, v in d.items()}
    f = Frames()
    f.source = 'every frame, from rubiconvr_arm_trace.csv'
    f.tick = d['tick_ms'].astype(float)
    f.head_ns = np.maximum.accumulate(d['head_ns'])
    f.wall = (f.tick - tick0) / 1000 + wall0
    ref = yaw_only(quat(d, 'ref'))
    f.real = flip(rot(conj(ref), xyz(d, s + '_raw') - xyz(d, 'head')))
    found = np.where((d['render_looks'] > 0)[:, None], cols(d, *(f'render_{s}_{a}' for a in 'xyz')), xyz(d, s + '_hand'))
    turn, view = quat(d, 'ac'), conj(yaw_quat(d['view_yaw']))
    f.drawn = rot(view, xyz(d, 'ac') + rot(turn, found) - xyz(d, 'eye'))
    # The origin is without the head's own movement from its reference (one to one).
    moved = flip(rot(conj(ref), xyz(d, 'head') - xyz(d, 'ref')))
    f.origin = rot(view, xyz(d, 'ac') + rot(turn, xyz(d, 'origin')) - xyz(d, 'eye')) + moved
    span = 12
    p, q = xyz(d, 'ac'), d['qpc'].astype(float)
    v = np.zeros(len(q))
    per = np.median(np.diff(q)) / np.median(np.diff(d['head_ns'].astype(float))) * 1e9
    v[span:] = np.linalg.norm(p[span:] - p[:-span], axis=1) / np.maximum((q[span:] - q[:-span]) / per, 1e-3)
    v[:span] = v[span]
    f.speed = v
    f.fire = d[s + '_trigger'] > 0.5
    return f, d


NUM = r'([-+]?\d+\.\d+)'


def from_log(folder, hands, side):
    """run70 and before: the arm's origin once a second, from the goal in the log less the hand in the csv."""
    log = open(os.path.join(folder, 'rubiconvr.log'), encoding='utf-8', errors='replace').read().splitlines()
    clock = lambda l: day_seconds(l[1:l.index(']')])
    goal = re.compile(r'vrik: arms: L goal \(%s,%s,%s\).*?scale %s.*?R goal \(%s,%s,%s\).*?scale %s.*yaw: view %s, the body.s \+Z '
                      r'\(its back\) %s deg(.*?), the view in the model %s' % ((NUM,) * 11))
    head = re.compile(r'head from its start: pos=\(%s,%s,%s\) m, rotation q=\(%s,%s,%s,%s\)' % ((NUM,) * 7))
    rest = re.compile(r"AC eyes: 'Head' \(\w+ pose\) at \(%s,%s,%s\), the AC at \(%s,%s,%s\)" % ((NUM,) * 6))
    ups = [(float(m[1]), float(m[2])) for l in log for m in [re.search(r'eye_forward %s.*eye_up %s' % (NUM, NUM), l)] if m]
    ahead_up = ups[-1] if ups else (1.0, 0.35)
    now = lambda t: (np.array([t]) - hands.clock[1]) * 1e9 + hands.clock[0] * 1e6
    refs, rests, speeds, rows = [], [], [], []
    for l in log:
        if (m := head.search(l)):
            t, v = clock(l), [float(x) for x in m.groups()]
            q = np.array([-v[3], -v[4], v[5], v[6]])
            best = (9, None, None)
            for d in np.arange(-0.02, 0.12, 0.004):
                hp, hq = hands.head(now(t + d))
                y = qmul(hq[0], conj(q))
                e = math.hypot(y[0], y[2])
                if e < best[0]:
                    best = (e, y / np.linalg.norm(y), hp[0] - rot(y / np.linalg.norm(y), np.array([v[0], v[1], -v[2]])))
            if best[0] < 0.01:
                refs.append((t, *best[1], *best[2]))
        elif (m := rest.search(l)):
            rests.append((clock(l), *(float(x) for x in m.groups())))
        elif (m := re.search(r'boost: .*the AC (-?\d+) m/s', l)):
            speeds.append((clock(l), float(m[1])))
        elif (m := goal.search(l)) and not m[11]:
            rows.append((clock(l), m.groups()))
    if not refs or not rests or not rows or not speeds:
        return None
    refs, rests, speeds = np.array(refs), np.array(rests), np.array(speeds)
    near = lambda a, t: a[np.argmin(np.abs(a[:, 0] - t))]
    out = []
    for t, g in rows:
        r, a = near(refs, t), near(rests, t)
        if abs(a[0] - t) > 1.5 or abs(r[0] - t) > 3 or not hands.ok[side][np.argmin(np.abs(hands.t - now(t + 0.05)[0]))]:
            continue
        view, model = math.radians(float(g[8])), math.radians(float(g[11]))
        q = yaw_only(r[1:5])
        hp, _ = hands.head(now(t + 0.05))
        real = flip(rot(conj(q), hands.hand(side, now(t + 0.05)) - hp))[0]
        moved = flip(rot(conj(q), hp[0] - r[5:8]))
        base = rot(conj(yaw_quat(model)), np.array([float(x) for x in g[4 * side:4 * side + 3]]))
        bone = rot(conj(yaw_quat(view)), a[1:4] - a[4:7])
        eye = np.array([bone[0], a[2] + ahead_up[1], bone[2] + ahead_up[0]]) + moved
        origin = base - real * float(g[4 * side + 3]) - eye + moved
        # A second at a jump of the origin (a recentre, the garage) says nothing about the arm.
        if np.abs(origin - moved).max() < 4:
            out.append((t, *real, *(base - eye), *(origin - moved), near(speeds, t)[1]))
    if len(out) < 5:
        return None
    o = np.array(out)
    f = Frames()
    f.source = 'once a second, from the log and the hand trace (no arm trace in this run)'
    f.wall, f.tick = o[:, 0], (o[:, 0] - hands.clock[1]) * 1000 + hands.clock[0]
    f.real, f.drawn, f.origin, f.speed = o[:, 1:4], o[:, 4:7], o[:, 7:10], o[:, 10]
    f.fire = np.zeros(len(o), bool)
    return f


# ---- The table ----


def line(name, *cells):
    print(f'  {name:<34}' + ''.join(f'{c:>11}' for c in cells))


def place_table(f):
    up, right, whole = off_by(f.real, f.drawn)
    elev = seen(f.real)[0]
    print(f'\nPLACE: the drawn hand against the real one, degrees as the player sees them\n  {f.source}')
    line('', 'n', 'up', 'right', 'whole', '90 %', 'origin m')
    level = (elev > -30) & (elev < 20)
    for name, sel in (('all', whole >= 0), ('standing (< 1 m/s)', f.speed < 1), ('moving (1 to 20 m/s)', (f.speed >= 1) & (f.speed < 20)),
                      ('boosting (20 m/s and more)', f.speed >= 20), ('trigger pulled', f.fire), ('hand high (over +20 deg)', elev >= 20),
                      ('hand level (-30 to +20 deg)', level), ('   level, standing', level & (f.speed < 1)),
                      ('   level, boosting', level & (f.speed >= 20)), ('hand low (under -30 deg)', elev <= -30)):
        if sel.sum() == 0:
            line(name, 0)
            continue
        line(name, sel.sum(), f'{np.median(up[sel]):+.1f}', f'{np.median(right[sel]):+.1f}', f'{np.median(whole[sel]):.1f}',
             f'{np.percentile(whole[sel], 90):.1f}', f'{np.median(f.origin[sel][:, 1]):+.2f}')
    print('  (medians, and what 90 % stay under; up +: drawn too high, right +: too far right;\n   origin: how far above the camera the arm is measured from. A controller lying still is left out.)')


def still_table(f):
    """The real hand's direction within 4 degrees for 1.5 s and more: how far the drawn one wanders from it."""
    print('\nSINKING: a real hand held still (its direction within 4 deg for 1.5 s or more)')
    step = np.median(np.diff(f.tick))
    if step > 200:
        print('  not measured: one value a second is too few')
        return
    rd, dd = np.stack(seen(f.real)[:2], -1), np.stack(seen(f.drawn)[:2], -1)
    i, found = 0, []
    while i < len(rd) - 1:
        j, lo, hi = i, rd[i].copy(), rd[i].copy()
        while j + 1 < len(rd) and f.tick[j + 1] - f.tick[j] < 100:
            lo2, hi2 = np.minimum(lo, rd[j + 1]), np.maximum(hi, rd[j + 1])
            if (hi2 - lo2).max() > 4:
                break
            lo, hi, j = lo2, hi2, j + 1
        if f.tick[j] - f.tick[i] >= 1500:
            e = dd[i:j + 1, 0] - rd[i:j + 1, 0]
            found.append((f.wall[i], (f.tick[j] - f.tick[i]) / 1000, e.max() - e.min(), e[-20:].mean() - e[:20].mean(), np.ptp(f.speed[i:j + 1])))
            i = j + 1
        else:
            i += max(1, (j - i) // 4)
    if not found:
        print('  no such moment in this run')
        return
    a = np.array(found)
    line('', 'n', 'median', 'worst')
    line('wander up and down, deg', len(a), f'{np.median(a[:, 2]):.1f}', f'{a[:, 2].max():.1f}')
    line('sinks from start to end, deg', len(a), f'{-np.median(a[:, 3]):+.1f}', f'{-a[:, 3].min():+.1f}')
    w = a[a[:, 2].argmax()]
    print(f'  the worst: from {clock_text(w[0])} for {w[1]:.1f} s, the AC\'s speed changed by {w[4]:.0f} m/s')


def lift_table(f):
    """After the real hand rose 15 degrees within half a second and stopped: the error's course."""
    if np.median(np.diff(f.tick)) > 200:
        return
    elev = seen(f.real)[0]
    err = off_by(f.real, f.drawn)[0]
    n = max(1, int(round(500 / np.median(np.diff(f.tick)))))
    marks, courses, last = (0, 0.25, 0.5, 1.0, 1.5), [], -1e9
    for i in range(n, len(elev) - 4 * n):
        if elev[i] - elev[i - n] > 15 and abs(elev[i + n // 5] - elev[i]) < 1.5 and f.tick[i] - last > 1500 and np.ptp(elev[i:i + 2 * n]) < 6 \
                and f.tick[i + 3 * n] - f.tick[i - n] < 2300:
            last = f.tick[i]
            courses.append([err[i + int(m * 2 * n)] for m in marks])
    print('\nAFTER A LIFT (the real hand up 15 deg within 0.5 s, then held): drawn minus real, degrees up')
    if not courses:
        print('  no such lift in this run')
        return
    line('seconds after it', *(f'{m:g}' for m in marks))
    line(f'median of {len(courses)}', *(f'{v:+.1f}' for v in np.median(np.array(courses), 0)))


def solve_lag(d, hands, side):
    """The drawn hand against the controller's path: which moment's hand was drawn, against the moment the camera is for."""
    s = 'lr'[side]
    head_t = d['head_ns'].astype(float)
    print('\nLAG inside the mod (the solved hand against the controller\'s path; -: ahead of the camera\'s moment, as the lead wants it)')
    age = (head_t - d['hands_ns']) / 1e6
    line('', 'all', '10 %', '90 %')
    line('hand sample older than the head, ms', *(f'{v:+.1f}' for v in (np.median(age), *np.percentile(age, [10, 90]))))
    if hands is None:
        return
    # From the arm's own origin and in the player's metres, so that a wrong or moving origin is not taken for a lag.
    ref = yaw_only(quat(d, 'ref'))
    turned = lambda v: rot(conj(yaw_quat(d['view_yaw'])), rot(quat(d, 'ac'), v))
    moved = flip(rot(conj(ref), xyz(d, 'head') - xyz(d, 'ref')))
    now = flip(rot(conj(ref), xyz(d, s + '_raw') - xyz(d, 'head')))
    scale = np.median(np.linalg.norm(turned(xyz(d, s + '_goal') - xyz(d, 'origin')) - moved, axis=1) / np.maximum(np.linalg.norm(now, axis=1), 0.05))
    drawn = (turned(xyz(d, s + '_hand') - xyz(d, 'origin')) - moved) / scale
    reached = np.linalg.norm(xyz(d, s + '_goal') - xyz(d, s + '_hand'), axis=1) < 0.1
    lags = np.arange(-40, 121, 4.0)
    path = [flip(rot(conj(ref), hands.hand(side, head_t - l * 1e6) - xyz(d, 'head'))) for l in lags]
    turn = np.where(reached, np.linalg.norm(np.gradient(path[10], head_t / 1e9, axis=0), axis=1), 0)
    rise = np.gradient(path[10][:, 1], head_t / 1e9)
    for name, sel in (('solved hand late, ms: moving', turn > 0.2), ('   rising', (turn > 0.2) & (rise > 0.15)), ('   sinking', (turn > 0.2) & (rise < -0.15))):
        if sel.sum() < 60:
            line(name, 'too few')
            continue
        # By windows, each with its own standing error taken off, so a wrong place is not taken for a lag.
        costs = np.zeros(len(lags))
        best = []
        window = (head_t[sel] // 5e8).astype(int)
        for w in np.unique(window):
            k = np.where(sel)[0][window == w]
            if len(k) < 15:
                continue
            e = np.array([np.sum((drawn[k] - p[k] - (drawn[k] - p[k]).mean(0)) ** 2) for p in path])
            costs += e
            best.append(lags[e.argmin()])
        if best:
            line(name, f'{lowest(lags, costs):+.1f}', *(f'{v:+.0f}' for v in np.percentile(best, [10, 90])))


def lowest(x, y):
    k = int(np.argmin(y))
    if k in (0, len(y) - 1):
        return float(x[k])
    return float(x[k] + (y[k - 1] - y[k + 1]) / (2 * (y[k - 1] - 2 * y[k] + y[k + 1])) * (x[1] - x[0]))


def health(d, side):
    s = 'lr'[side]
    print('\nIS IT DRAWN AS SOLVED')
    looked = d['render_looks'] > 0
    ours = d[f'render_{s}_ours'][looked] > 0
    gap = np.linalg.norm(cols(d, *(f'render_{s}_{a}' for a in 'xyz')) - xyz(d, s + '_hand'), axis=1)[looked]
    line('render thread looked, % of frames', f'{100 * looked.mean():.1f}')
    if looked.any():
        line('   found our arm, %', f'{100 * ours.mean():.2f}')
        look, now = cols(d, *(f'render_{s}_{a}' for a in 'xyz')), xyz(d, s + '_hand')
        far = lambda b: np.linalg.norm(look[1:] - b, axis=1)
        use = looked[1:] & (np.linalg.norm(now[1:] - now[:-1], axis=1) > 0.01) & (np.diff(d['frame']) == 1)
        if use.sum() > 30:
            new, old = far(now[1:])[use], far(now[:-1])[use]
            line('   this answer / the last / neither, %', *(f'{100 * v.mean():.1f}' for v in ((new < 0.002), (old < 0.002) & (new >= 0.002), (new >= 0.002) & (old >= 0.002))))
            print('   (what the game\'s pose array held while the hand moved. With `at pose` the answer goes in right after the solve, so this is\n    near 100 % even if the picture is of the answer before. Only LAG in the picture can tell the two apart.)')
        line('   hand from the solved one, cm', f'{100 * np.median(gap):.1f}', f'{100 * np.percentile(gap, 99):.1f}', '  (median, 99 %)')
    w = d['have_written'] > 0
    if w.any():
        e = np.linalg.norm(xyz(d, 'written') - xyz(d, 'eye'), axis=1)[w] * 100
        line('camera as written from the eye, cm', f'{np.median(e):.1f}', f'{np.percentile(e, 99):.1f}', '  (median, 99 %; half the eyes\' distance is right)')
    reach = np.linalg.norm(xyz(d, s + '_goal') - xyz(d, s + '_hand'), axis=1) * 100
    line('solved hand short of its goal, cm', f'{np.median(reach):.1f}', f'{np.percentile(reach, 99):.1f}', '  (median, 99 %)')
    line('hand measured from', 'the camera' if np.median(d['eye_camera']) else 'the bone')


def clock_text(t):
    return f'{int(t // 3600):02d}:{int(t % 3600 // 60):02d}:{t % 60:06.3f}'


# ---- The picture ----


def picture(folder, d, hands, side, seconds, at_second=None):
    print('\nLAG in the picture (the gun followed in the video)')
    try:
        import cv2
        import scipy.sparse as sp
        import scipy.sparse.linalg as sl
    except ImportError as e:
        print(f'  not measured: {e}')
        return
    run = os.path.basename(os.path.normpath(folder))
    video, start_file = os.path.join(folder, run + '.mp4'), os.path.join(folder, run + '_start.txt')
    ffmpeg = os.environ.get('FFMPEG') or shutil.which('ffmpeg') or os.path.expandvars(
        r'%LOCALAPPDATA%\hermes\tools\ffmpeg-9.0.1-win32-x64\bin\ffmpeg.exe')
    if not os.path.exists(video) or not os.path.exists(start_file) or not os.path.exists(ffmpeg):
        print('  not measured: no video, no start file or no ffmpeg')
        return
    s = 'lr'[side]
    ms = int(open(start_file, encoding='utf-8-sig').readline())
    local = datetime.fromtimestamp(ms / 1000)
    start = local.hour * 3600 + local.minute * 60 + local.second + local.microsecond / 1e6
    to_ns = lambda wall: (wall - hands.clock[1]) * 1e9 + hands.clock[0] * 1e6
    # The stretch where the gun moves most in the picture while it is in it.
    ht = d['head_ns'].astype(float)
    eye, turn, ac = xyz(d, 'eye'), quat(d, 'ac'), xyz(d, 'ac')
    ref = yaw_only(quat(d, 'ref'))
    view, head_q = conj(yaw_quat(d['view_yaw'])), quat(d, 'head')

    def in_head(model, direction=False):
        w = rot(turn, model) if direction else ac + rot(turn, model) - eye
        return rot(conj(head_q), rot(ref, flip(rot(view, w))))

    def pixel(v):
        z = np.maximum(-v[..., 2], 1e-3)
        return np.stack([CX + FX * v[..., 0] / z, CY - FY * v[..., 1] / z], -1)

    muzzle, barrel, grip = in_head(xyz(d, s + '_muzzle')), in_head(xyz(d, s + '_barrel'), True), in_head(xyz(d, s + '_hand'))
    mid = muzzle - barrel * 1.2
    px = pixel(mid)
    inside = (mid[:, 2] < -0.5) & (px[:, 0] > 60) & (px[:, 0] < W - 60) & (px[:, 1] > 60) & (px[:, 1] < H - 40)
    speed = np.where(inside, np.minimum(np.linalg.norm(np.gradient(px, ht / 1e9, axis=0), axis=1), 900), 0)
    grid = np.arange(ht[0], ht[-1], 5e8)
    share = np.array([speed[(ht >= g) & (ht < g + seconds * 1e9)].sum() for g in grid])
    t0 = (grid[share.argmax()] - to_ns(start)) / 1e9 - 0.3
    t0 = max(t0, 0) if at_second is None else at_second
    tmp = tempfile.mkdtemp(prefix='arm_truth_')
    raw = os.path.join(tmp, 'gray.raw')
    try:
        r = subprocess.run([ffmpeg, '-v', 'info', '-threads', '4', '-ss', f'{t0:.3f}', '-t', f'{seconds:g}', '-copyts', '-i', video, '-fps_mode', 'passthrough',
                            '-vf', f'scale={W}:{H}:flags=area,format=gray,showinfo', '-f', 'rawvideo', '-y', raw],
                           capture_output=True, text=True, errors='replace')
        pts = np.array([float(x) for x in re.findall(r'pts_time:\s*([\d.]+)', r.stderr)])
        m = np.fromfile(raw, np.uint8)
        n = min(len(pts), m.size // (W * H))
        if n < 120:
            print('  not measured: too little of the video could be read')
            return
        m, pts = m[:n * W * H].reshape(n, H, W), pts[:n]
        nominal = to_ns(start + pts)

        # 1. The video's clock: the background's turn against the head's.
        lk = dict(winSize=(17, 17), maxLevel=4, criteria=(3, 20, 0.02))
        om, ok = np.zeros((n - 1, 3)), np.zeros(n - 1, bool)
        for i in range(n - 1):
            p = cv2.goodFeaturesToTrack(m[i][:330], 200, 0.005, 14, blockSize=5)
            if p is None or pts[i + 1] - pts[i] > 0.05:
                continue
            q, st, _ = cv2.calcOpticalFlowPyrLK(m[i], m[i + 1], p, None, **lk)
            g = st.ravel() == 1
            if g.sum() < 25:
                continue
            a, b = p[g, 0], q[g, 0]
            x, y = (a[:, 0] - CX) / FX, -(a[:, 1] - CY) / FY
            u, v = (b[:, 0] - CX) / FX - x, -(b[:, 1] - CY) / FY - y
            A = np.concatenate([np.stack([-x * y, 1 + x * x, y], -1), np.stack([-1 - y * y, x * y, -x], -1)])
            B, w = np.concatenate([u, v]), np.ones(2 * len(x))
            for _ in range(8):
                z = np.linalg.lstsq(A * w[:, None], B * w, rcond=None)[0]
                e = (A @ z - B) * FX
                w = 1 / (1 + (np.tile(np.hypot(e[:len(x)], e[len(x):]), 2) / 0.5) ** 2)
            om[i], ok[i] = z, True
        if ok.sum() < 60:
            print('  not measured: the background cannot be followed')
            return

        def head_turn(shift):
            _, q = hands.head(nominal + shift * 1e6)
            r_ = qmul(conj(q[:-1]), q[1:])
            return 2 * r_[:, :3] * np.sign(r_[:, 3:4])
        shifts = np.arange(-300, 1201, 10.0)
        cost = lambda sh: np.log1p((np.linalg.norm(head_turn(sh)[ok] - om[ok], axis=1) / math.radians(0.08)) ** 2)
        c = np.array([cost(x).mean() for x in shifts])
        fine = np.arange(shifts[c.argmin()] - 14, shifts[c.argmin()] + 15, 2.0)
        cf = np.array([cost(x) for x in fine])
        clock = lowest(fine, cf.mean(1))
        third = [fine[cf[:, k].mean(1).argmin()] for k in np.array_split(np.arange(cf.shape[1]), 4)]
        t = nominal + clock * 1e6
        line('video clock, ms after its nominal start', f'{clock:.0f}', f'  quarters {min(third):.0f}..{max(third):.0f}')

        # 2. Points on the gun, followed.
        hp, hq = hands.head(t)
        ihq = conj(hq)
        at = lambda v: at_times(t, ht, v)
        mz, bl, gr = at(muzzle), at(barrel), at(grip)
        clahe = cv2.createCLAHE(3.0, (12, 8))
        obs, live, ids, nid = [], np.zeros((0, 2), np.float32), np.zeros(0, int), 0
        A = clahe.apply(m[0])
        for i in range(n - 1):
            if i % 4 == 0:
                mask = np.zeros((H, W), np.uint8)
                side_ = np.cross(bl[i], [0, 1.0, 0])
                side_ /= max(np.linalg.norm(side_), 1e-6)
                last = None
                for k in np.linspace(0, 3.6, 13):
                    c_, half = mz[i] - bl[i] * k, 0.07 if k < 0.6 else 0.26
                    quad = np.array([c_ + side_ * half, c_ - side_ * half, c_ + side_ * half - [0, 2 * half, 0], c_ - side_ * half - [0, 2 * half, 0]])
                    if (quad[:, 2] > -0.4).any():
                        break
                    now = pixel(quad)
                    if last is not None:
                        hull = cv2.convexHull(np.concatenate([last, now]).astype(np.float32))
                        cv2.fillConvexPoly(mask, np.clip(hull, -3000, 3000).astype(np.int32), 255)
                    last = now
                for p in live:
                    cv2.circle(mask, (int(p[0]), int(p[1])), 5, 0, -1)
                q = cv2.goodFeaturesToTrack(A, 90, 0.01, 5, mask=mask, blockSize=5) if mask.any() else None
                if q is not None:
                    q = q[:, 0]
                    live, ids = np.vstack([live, q]).astype(np.float32), np.concatenate([ids, np.arange(nid, nid + len(q))])
                    obs.append(np.c_[np.arange(nid, nid + len(q)), np.full(len(q), i), q])
                    nid += len(q)
            B = clahe.apply(m[i + 1])
            if len(live):
                p = live[:, None]
                q, a1, _ = cv2.calcOpticalFlowPyrLK(A, B, p, None, **lk)
                b, a2, _ = cv2.calcOpticalFlowPyrLK(B, A, q, None, **lk)
                q0 = q[:, 0]
                g = (a1.ravel() == 1) & (a2.ravel() == 1) & (np.abs(b - p).max(axis=(1, 2)) < 0.5) & (q0 > 9).all(1) & (q0[:, 0] < W - 9) & (q0[:, 1] < H - 9)
                live, ids = q0[g], ids[g]
                obs.append(np.c_[ids, np.full(len(ids), i + 1), live])
            A = B
        o = np.concatenate(obs) if obs else np.zeros((0, 4))
        o = o[np.lexsort((o[:, 1], o[:, 0]))]
        _, inv, cnt = np.unique(o[:, 0], return_inverse=True, return_counts=True)
        o = o[cnt[inv] >= 12]
        if len(o) < 2000:
            print('  not measured: the gun gives too few points to follow')
            return

        # 3. The gun as a rigid body moved by the controller, `place` and `aim` ms late: its points' places on it, a slow
        # drift of the whole (1 s knots) and the lag that fits best.
        scale = float(np.median(np.linalg.norm(rot(view, ac + rot(turn, xyz(d, s + '_goal')) - eye), axis=1) /
                                np.maximum(np.linalg.norm(xyz(d, s + '_raw') - xyz(d, 'head'), axis=1), 0.05)))
        base = matrix(ihq)

        def model(place, aim):
            p = hands.hand(side, t - place * 1e6)
            return scale * rot(ihq, p - hp), matrix(qmul(ihq, hands.turn(side, t - aim * 1e6)))

        def solve(o, geo, times=4):
            """Every point's place on the gun and the slow drift, for one lag: the misses in pixels, the points' numbers, and
            where the model has each of them in the picture (for another geometry too)."""
            G, M = geo
            _, j = np.unique(o[:, 0], return_inverse=True)
            f, x, y = o[:, 1].astype(int), (o[:, 2] - CX) / FX, -(o[:, 3] - CY) / FY
            nj, N = j.max() + 1, len(o)
            a = (t[f] - t[0]) / 1e9
            k0 = np.floor(a).astype(int)
            w1, nk = a - k0, k0.max() + 2
            iw = 1 / np.maximum(-G[f, 2], 1.0)
            ro, co, va, rhs, r = [], [], [], [], np.arange(N)
            for blk, (xy, F, row) in enumerate(((x, FX, 0), (y, FY, 1))):
                P = (M[f, row] + xy[:, None] * M[f, 2]) * (iw * F)[:, None]
                Q = (base[f, row] + xy[:, None] * base[f, 2]) * (iw * F)[:, None]
                rhs.append(-(G[f, row] + xy * G[f, 2]) * iw * F)
                for k in range(3):
                    ro += [r + blk * N] * 3
                    co += [3 * j + k, 3 * nj + 3 * k0 + k, 3 * nj + 3 * (k0 + 1) + k]
                    va += [P[:, k], Q[:, k] * (1 - w1), Q[:, k] * w1]
            J = sp.csr_matrix((np.concatenate(va), (np.concatenate(ro), np.concatenate(co))), shape=(2 * N, 3 * nj + 3 * nk))
            rhs = np.concatenate(rhs)
            reg = np.concatenate([np.full(3 * nj, 4.0), np.full(3 * nk, 8.0)])
            r0 = np.concatenate([np.tile([0, 0.6, -2.5], nj), np.zeros(3 * nk)])
            w = np.ones(2 * N)
            for _ in range(times):
                Jw = J.multiply(w[:, None]).tocsr()
                z = sl.spsolve((Jw.T @ Jw + sp.diags(reg)).tocsc(), Jw.T @ (rhs * w) + reg * r0)
                e = J @ z - rhs
                e = np.hypot(e[:N], e[N:])
                w = np.tile(1 / np.sqrt(1 + (e / 2) ** 2), 2)

            def where(geo):
                on, drift = z[:3 * nj].reshape(-1, 3)[j], z[3 * nj:].reshape(-1, 3)
                c_ = drift[k0] * (1 - w1)[:, None] + drift[k0 + 1] * w1[:, None]
                return pixel(geo[0][f] + np.einsum('nij,nj->ni', geo[1][f], on) + np.einsum('nij,nj->ni', base[f], c_))
            return e, j, where

        # Which points are the gun's: those that ANY of the lags explains. Chosen at one assumed lag they would pull the answer
        # to it (run70: from -12 to +67 ms, by the lag assumed).
        for cut in (6, 4, 3, 2.5):
            least = None
            for l in np.arange(-40, 101, 20.0):
                e, j, _ = solve(o, model(l, l))
                order = np.lexsort((e, j))
                first = np.concatenate([[0], np.cumsum(np.bincount(j))])
                mid_e = e[order][(first[:-1] + first[1:]) // 2]
                least = mid_e if least is None else np.minimum(least, mid_e)
            o = o[least[j] < cut]
            if len(o) < 1500:
                print('  not measured: the points do not move with the hand (is the gun in the picture?)')
                return
        lags = np.arange(-40, 101, 10.0)
        stretch = ((t[o[:, 1].astype(int)] - t[0]) // 4e9).astype(int)

        def fit(o):
            """The best lag over all, and for each 4 s where it is clear (None: at the end of the grid, or too flat)."""
            loss = np.array([np.log1p((solve(o, model(l, l))[0] / 2) ** 2) for l in lags])
            one = []
            for sel in [np.ones(len(o), bool)] + [stretch == k for k in range(stretch.max() + 1)]:
                c = loss[:, sel].mean(1) if sel.sum() > 800 else np.zeros(len(lags))
                clear = np.ptp(c) > (0.1 if sel.all() else 0.3) and 0 < c.argmin() < len(lags) - 1
                one.append(lowest(lags, c) if clear else None)
            return one[0], one[1:]
        whole, parts = fit(o)
        # The same points again, moved to where a gun with no lag at all would have them, with their own misses (turned round
        # at random, a point at a time): what the method makes of a 0 in this very stretch.
        start_at = model(whole or 0.0, whole or 0.0)
        _, j, where = solve(o, start_at)
        flip_ = np.random.default_rng(5).choice([-1, 1], j.max() + 1)[j]
        planted = o.copy()
        planted[:, 2:4] = where(model(0.0, 0.0)) + flip_[:, None] * (o[:, 2:4] - where(start_at))
        whole0, parts0 = fit(planted)
        pairs = np.array([(a_, b_) for a_, b_ in zip(parts, parts0) if a_ is not None and b_ is not None]).reshape(-1, 2)
        diff = pairs[:, 0] - pairs[:, 1]
        text = lambda v: 'unclear' if v is None else f'{v:+.0f}'
        line('gun later than the head, ms', text(whole), f'  a planted 0 gives {text(whole0)}')
        line('   the 4 s stretches', '  ' + ' '.join(text(v) for v in parts))
        if whole is None or whole0 is None or abs(whole0) > 6 or len(diff) < 3:
            print('  NOT CERTAIN: do not use these numbers. More of the gun moving in the picture is needed, with the head still.')
        else:
            line('   by stretch, less its planted 0', f'{diff.mean():+.0f}', f'+- {diff.std(ddof=1) / math.sqrt(len(diff)):.0f}', f'n {len(diff)}')
        print(f'  ({j.max() + 1} points on the gun, video {t0:.1f} to {t0 + seconds:.1f} s. The aim filter counts as lag here.'
              '\n   The window\'s picture: what the headset adds after it is not in here.)')
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


# ---- The game's own arm for a picture or two ----

SW, SH = 320, 176   # the size the flashes are looked for at
FLASH = 0.25        # how much less a picture's gun is like its neighbours' than they are like each other (docs/ARM-TRUTH.md)


def ffmpeg_and_video(folder):
    video = os.path.join(folder, os.path.basename(os.path.normpath(folder)) + '.mp4')
    ffmpeg = os.environ.get('FFMPEG') or shutil.which('ffmpeg') or os.path.expandvars(
        r'%LOCALAPPDATA%\hermes\tools\ffmpeg-9.0.1-win32-x64\bin\ffmpeg.exe')
    return ffmpeg, video


_f = {}


def _flash_open(raw, n, t_row, use, muzzle, barrel, grip):
    _f.update(m=np.memmap(raw, np.uint8, 'r', shape=(n, SH, SW)), row=t_row, use=use, z=muzzle, b=barrel, g=grip)


def _gun_outline(j):
    a, b = _f['z'][j] - _f['b'][j] * 0.7, _f['g'][j]
    side = np.cross(_f['b'][j], [0, 1.0, 0])
    side /= max(np.linalg.norm(side), 1e-6)
    out = []
    for c in np.linspace(0, 1, 6):
        x = a + (b - a) * c
        if x[2] > -0.6:
            break
        for w, h in ((-0.3, 0.2), (0.3, 0.2), (-0.3, -0.5), (0.3, -0.5)):
            q = x + side * w + [0, h, 0]
            out.append((CX + FX * q[0] / -q[2], CY - FY * q[1] / -q[2]))
    return np.array(out) * (SW / W) if len(out) >= 8 else None


def _flash_score(i):
    """The gun's patch in this picture against the median of its neighbours', each moved so that the gun lies still."""
    import cv2
    m, row, use = _f['m'], _f['row'], _f['use']
    if not 4 <= i < len(m) - 4 or row[i] < 0 or not use[row[i]]:
        return math.nan
    around = [i + o for o in (-4, -3, -2, -1, 1, 2, 3, 4) if row[i + o] >= 0 and use[row[i + o]]]
    here = _gun_outline(row[i])
    if len(around) < 5 or here is None:
        return math.nan
    lo = np.clip(here.min(0) - 3, 0, [SW, SH]).astype(int)
    w, h = np.clip(here.max(0) + 3, 0, [SW, SH]).astype(int) - lo
    if w < 14 or h < 14 or w * h < 350:
        return math.nan
    mask = np.zeros((SH, SW), np.uint8)
    cv2.fillConvexPoly(mask, cv2.convexHull(np.clip(here, -900, 900).astype(np.float32)).astype(np.int32), 1)
    mask = mask[lo[1]:lo[1] + h, lo[0]:lo[0] + w] > 0
    moved = []
    for j in around:
        there = _gun_outline(row[j])
        if there is None:
            continue
        k = min(len(there), len(here))
        dx, dy = (here[:k] - there[:k]).mean(0)
        moved.append(cv2.warpAffine(m[j].astype(np.float32), np.float32([[1, 0, dx], [0, 1, dy]]), (SW, SH), borderMode=cv2.BORDER_REPLICATE))
    if len(moved) < 5:
        return math.nan
    moved = np.array(moved)

    def like(picture, model):
        best, t = -1.0, model[lo[1]:lo[1] + h, lo[0]:lo[0] + w]
        for y in range(lo[1] - 8, lo[1] + 9, 2):
            for x in range(lo[0] - 8, lo[0] + 9, 2):
                if y < 0 or x < 0 or y + h > SH or x + w > SW:
                    continue
                q = picture[y:y + h, x:x + w]
                k = mask & (q < 225) & (t < 225)  # not the muzzle's fire
                if k.sum() < 120:
                    continue
                a, b = q[k] - q[k].mean(), t[k] - t[k].mean()
                best = max(best, float((a * b).sum() / math.sqrt((a * a).sum() * (b * b).sum() + 1e-6)))
        return best
    others = [like(moved[k], np.median(np.delete(moved, k, 0), 0)) for k in range(len(moved))]
    return float(np.median(others) - like(m[i].astype(np.float32), np.median(moved, 0)))


def flashes(folder, d, hands, side, f):
    """How many pictures of the run do not have the gun where all the pictures around them have it."""
    from multiprocessing import Pool
    print('\nTHE GAME\'S OWN ARM for a picture or two (counted in the video)')
    ffmpeg, video = ffmpeg_and_video(folder)
    start_file = os.path.splitext(video)[0] + '_start.txt'
    if not all(os.path.exists(x) for x in (ffmpeg, video, start_file)):
        print('  not measured: no video, no start file or no ffmpeg')
        return
    s = 'lr'[side]
    local = datetime.fromtimestamp(int(open(start_file, encoding='utf-8-sig').readline()) / 1000)
    start = local.hour * 3600 + local.minute * 60 + local.second + local.microsecond / 1e6
    tmp = tempfile.mkdtemp(prefix='arm_truth_')
    raw = os.path.join(tmp, 'gray.raw')
    try:
        r = subprocess.run([ffmpeg, '-v', 'info', '-threads', '4', '-i', video, '-fps_mode', 'passthrough', '-vf',
                            f'scale={SW}:{SH}:flags=area,format=gray,showinfo', '-f', 'rawvideo', '-y', raw], capture_output=True, text=True, errors='replace')
        pts = np.array([float(x) for x in re.findall(r'pts_time:\s*([\d.]+)', r.stderr)])
        n = min(len(pts), os.path.getsize(raw) // (SW * SH))
        if n < 200:
            print('  not measured: too little of the video could be read')
            return
        pts, m = pts[:n], np.memmap(raw, np.uint8, 'r', shape=(n, SH, SW))
        nominal = (start + pts - hands.clock[1]) * 1e9 + hands.clock[0] * 1e6

        # The video's clock: the whole picture's shift from one to the next against the head's turn.
        import cv2
        ht = d['head_ns']
        busy = np.where((nominal > ht[0]) & (nominal < ht[-1]))[0][:-1]
        busy = busy[:: max(1, len(busy) // 4000)]
        shift = np.array([cv2.phaseCorrelate(m[i][:88].astype(np.float32), m[i + 1][:88].astype(np.float32))[0] for i in busy])

        def cost(ms):
            _, q0 = hands.head(nominal[busy] + ms * 1e6)
            _, q1 = hands.head(nominal[busy + 1] + ms * 1e6)
            turn = qmul(conj(q0), q1)
            turn = 2 * turn[:, :3] * np.sign(turn[:, 3:4])
            want = np.stack([turn[:, 1] * FX, turn[:, 0] * FY], -1) * (SW / W)
            return np.log1p(np.sum((shift - want) ** 2, 1) / 0.5).mean()
        grid = np.arange(-300, 1201, 10.0)
        clock = lowest(grid, np.array([cost(x) for x in grid]))
        t = nominal + clock * 1e6

        ref, view, head_q = yaw_only(quat(d, 'ref')), conj(yaw_quat(d['view_yaw'])), quat(d, 'head')
        in_head = lambda v: rot(conj(head_q), rot(ref, flip(rot(view, v))))
        place = lambda v: in_head(xyz(d, 'ac') + rot(quat(d, 'ac'), v) - xyz(d, 'eye'))
        use = ((d[s + '_flags'].astype(int) & 36) == 4) & (d[s + '_fade'] > 0.95) & ~put_down(ht / 1e9, xyz(d, s + '_raw'))
        row = np.clip(np.searchsorted(ht, t), 1, len(ht) - 1)
        row = np.where(np.abs(ht[row - 1] - t) < np.abs(ht[row] - t), row - 1, row)
        row = np.where(np.abs(ht[row] - t) < 3e7, row, -1)
        with Pool(min(6, os.cpu_count() or 1), _flash_open, (raw, n, row, use, place(xyz(d, s + '_muzzle')), in_head(rot(quat(d, 'ac'), xyz(d, s + '_barrel'))),
                                                             place(xyz(d, s + '_hand')))) as pool:
            score = np.array(pool.map(_flash_score, range(n), chunksize=60))
        del m
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    seen_ = np.isfinite(score)
    if seen_.sum() < 200:
        print('  not measured: the gun is hardly ever in the picture')
        return
    bad = seen_ & (score >= FLASH)
    speed = np.interp(t, f.head_ns, f.speed)
    fire = np.interp(t, f.head_ns, f.fire.astype(float)) > 0.5
    runs = np.split(np.where(bad)[0], np.where(np.diff(np.where(bad)[0]) > 1)[0] + 1) if bad.any() else []
    line('', 'pictures', 'wrong', '%', 'a second')
    rate = 1 / np.median(np.diff(pts))
    for name, sel in (('all with the gun in view', seen_), ('standing (< 1 m/s)', seen_ & (speed < 1)), ('moving (1 to 20 m/s)', seen_ & (speed >= 1) & (speed < 20)),
                      ('boosting (20 m/s and more)', seen_ & (speed >= 20)), ('firing', seen_ & fire), ('not firing', seen_ & ~fire)):
        if sel.sum():
            line(name, sel.sum(), (bad & sel).sum(), f'{100 * (bad & sel).sum() / sel.sum():.1f}', f'{sum(sel[r_[0]] for r_ in runs) / (sel.sum() / rate):.1f}')
    line('lasting 1 / 2 / more pictures', *(str(sum(k(len(r_)) for r_ in runs)) for k in (lambda x: x == 1, lambda x: x == 2, lambda x: x > 2)))
    print(f'  (video clock {clock:.0f} ms. `a second`: how many begin in a second of the gun being in view.)')
    print('  video seconds: ' + ' '.join(f'{pts[r_[0]]:.2f}' for r_ in runs[:40]) + (' ...' if len(runs) > 40 else ''))


def main():
    a = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    a.add_argument('run')
    a.add_argument('--hand', choices='rl', default='r')
    a.add_argument('--no-picture', action='store_true')
    a.add_argument('--flashes', action='store_true', help='count the pictures with the game\'s own arm in them (2 minutes more)')
    a.add_argument('--from', dest='at_second', type=float, help='the picture from this second of the video (else: where the gun moves most)')
    a.add_argument('--seconds', type=float, default=20)
    a = a.parse_args()
    began, side = time.time(), 'lr'.index(a.hand)
    trace, hand_file = os.path.join(a.run, 'rubiconvr_arm_trace.csv'), os.path.join(a.run, 'rubiconvr_hand_trace.csv')
    hands = Hands(hand_file) if os.path.exists(hand_file) else None
    print(f'{os.path.basename(os.path.normpath(a.run))}, the {"right" if side else "left"} hand')
    if os.path.exists(trace):
        f, d = from_trace(trace, side)
    else:
        f, d = (from_log(a.run, hands, side) if hands else None), None
    if f is None:
        sys.exit('nothing to judge: no arm trace with a posed arm in it, and no log with a hand trace beside it')
    place_table(f)
    still_table(f)
    lift_table(f)
    if d is not None:
        ahead = {k: v[forward(d['head_ns'])] for k, v in d.items()}
        solve_lag(ahead, hands, side)
        health(d, side)
        if not a.no_picture and hands is not None:
            if a.flashes:
                flashes(a.run, ahead, hands, side, f)
            picture(a.run, ahead, hands, side, a.seconds, a.at_second)
    print(f'\n({time.time() - began:.0f} s)')


if __name__ == '__main__':
    main()
