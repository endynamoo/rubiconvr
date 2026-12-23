"""Where the gun is in the recorded picture against where the arms' trace has it, and which lateness explains the difference (docs/ARM-TRUTH.md).

  python tools/arm_truth/drawn_gun.py D:/RubiconVR-recordings/run93 13:16:36.4 13:16:39.0 [--hand l] [--patch -5 45 45 45] [--out sheet.png]

The hand must be still and the gun in view in that stretch, a few seconds long. The recording is the game's window (the left eye). It says:
- the picture's clock: the trace's time a picture belongs to, from how the wall moves as the head turns; without that nothing below is worth much;
- how far the gun stands from its solved place, sideways, picture by picture;
- for every way it could be late, how much of that it explains: `size` 1.0 and a small rest is the answer, a good correlation at another size is none.
Needs numpy, OpenCV and ffmpeg (`FFMPEG` names it). Not while the headset is in use. Reads only.
"""
import argparse
import os
import re
import shutil
import subprocess

import cv2
import numpy as np

W, H = 1280, 702


def rot(q, v):
    u, w = q[:, :3], q[:, 3:4]
    t = 2 * np.cross(u, v)
    return v + w * t + np.cross(u, t)


def mul(a, b):
    ax, ay, az, aw = a.T
    bx, by, bz, bw = b.T
    return np.stack([aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx, aw * bz + ax * by - ay * bx + az * bw,
                     aw * bw - ax * bx - ay * by - az * bz], 1)


CONJ = np.array([-1, -1, -1, 1])


def clock(text):
    h, m, s = text.split(':')
    return int(h) * 3600 + int(m) * 60 + float(s)


class Trace:
    def __init__(self, folder, hand):
        with open(os.path.join(folder, 'rubiconvr_arm_trace.csv'), encoding='utf-8') as f:
            lines = f.read().splitlines()
        names = lines[1].split(',')
        self.a = np.array([[float(x) if x else np.nan for x in l.split(',')] for l in lines[2:] if l.count(',') == len(names) - 1])
        self.c = {n: i for i, n in enumerate(names)}
        m = re.search(r'= (\d\d):(\d\d):(\d\d\.\d+) = qpc (\d+)', lines[0])
        self.t = int(m[1]) * 3600 + int(m[2]) * 60 + float(m[3]) + (self.g('qpc') - int(m[4])) / 1e7
        self.ac, self.turn, self.eye = self.v('ac'), self.q('ac'), self.v('eye')
        yaw = self.g('view_yaw')
        self.co, self.si = np.cos(yaw), np.sin(yaw)
        self.head = mul(self.q('ref') * CONJ, self.q('head'))
        self.hand = self.v(hand + '_hand')
        self.gap = np.r_[True, np.diff(self.t) > 0.05]
        fwd = self.v('fwd')
        self.pitch = np.degrees(np.arcsin(np.clip(fwd[:, 1] / np.linalg.norm(fwd, axis=1), -1, 1)))
        self.side = hand

    def g(self, n):
        return self.a[:, self.c[n]]

    def v(self, k):
        return np.stack([self.g(k + '_' + s) for s in 'xyz'], 1)

    def q(self, k):
        return np.stack([self.g(k + '_q' + s) for s in 'xyzw'], 1)

    def pixel(self, model):
        """A place in the AC's model, in the picture of the same row."""
        w = self.ac + rot(self.turn, model) - self.eye
        x = np.stack([self.co * w[:, 0] - self.si * w[:, 2], w[:, 1], -(self.si * w[:, 0] + self.co * w[:, 2])], 1)
        x = rot(self.head * CONJ, x)
        f = H / 2 / np.tan(1.46352 / 2)
        return np.stack([W / 2 + f * x[:, 0] / -x[:, 2], H / 2 - f * x[:, 1] / -x[:, 2]], 1)

    def before(self, x):
        """The row before's value, in this row."""
        y = np.concatenate([x[:1], x[:-1]])
        y[self.gap] = x[self.gap]
        return y

    def row(self, t):
        return np.clip(np.round(np.interp(t, self.t, np.arange(len(self.t)))).astype(int), 0, len(self.t) - 1)


def pictures(folder, t0, t1):
    name = os.path.basename(os.path.normpath(folder))
    with open(os.path.join(folder, name + '_start.txt'), encoding='utf-8-sig') as f:
        start = clock(re.search(r'T(\d\d:\d\d:\d\d\.\d+)', f.read())[1])
    r = subprocess.run([os.environ.get('FFMPEG') or shutil.which('ffmpeg') or 'ffmpeg', '-v', 'info', '-ss', '%.4f' % (t0 - start), '-i', os.path.join(folder, name + '.mp4'), '-t', '%.4f' % (t1 - t0),
                        '-fps_mode', 'passthrough', '-vf', 'scale=%d:%d,showinfo' % (W, H), '-f', 'rawvideo', '-pix_fmt', 'gray', '-'], capture_output=True, check=False)
    ts = np.array([float(x) for x in re.findall(rb'pts_time:([0-9.]+)', r.stderr)])
    f = np.frombuffer(r.stdout, np.uint8).reshape(-1, H, W)
    n = min(len(ts), len(f))
    return f[:n], ts[:n] + t0


def clock_offset(tr, f, t):
    """Seconds to add to a picture's time to have its row's: the wall's up and down against the head's nodding."""
    win = cv2.createHanningWindow((900, 230), cv2.CV_32F)
    move, a, b = [], [], []
    for i in range(1, len(t)):
        x, y = [cv2.GaussianBlur(np.minimum(p[20:250, 190:1090], 170), (0, 0), 2).astype(np.float32) for p in (f[i - 1], f[i])]
        (_, dy), ok = cv2.phaseCorrelate(x, y, win)
        if ok > 0.1:
            move.append(dy), a.append(t[i - 1]), b.append(t[i])
    if len(move) < 20:
        return None, 0
    move, a, b = np.array(move), np.array(a), np.array(b)
    best = (0, None)
    for ms in range(-500, 301, 2):
        nod = np.interp(b + ms / 1000, tr.t, tr.pitch) - np.interp(a + ms / 1000, tr.t, tr.pitch)
        r = np.corrcoef(nod, move)[0, 1]
        if r > best[0]:
            best = (r, ms / 1000)
    return best[1], best[0]


def track(tr, f, t, patch):
    place = tr.pixel(tr.hand)
    edges = lambda p: cv2.magnitude(*[cv2.Sobel(cv2.GaussianBlur(np.minimum(p, 200), (0, 0), 1.2).astype(np.float32), 5, *d) for d in ((1, 0), (0, 1))])
    dx, dy, hw, hh = patch

    def run(first):
        c = place[tr.row(t[first])]
        x, y = int(c[0] + dx), int(c[1] + dy)
        if x - hw < 0 or y - hh < 0 or x + hw > W or y + hh > H:
            return None
        small = edges(f[first])[y - hh:y + hh, x - hw:x + hw]
        out = np.full((len(t), 3), np.nan)
        for i in range(len(t)):
            c = place[tr.row(t[i])]
            xa, ya = max(int(c[0] + dx) - hw - 90, 0), max(int(c[1] + dy) - hh - 50, 0)
            part = edges(f[i])[ya:int(c[1] + dy) + hh + 50, xa:int(c[0] + dx) + hw + 90]
            if part.shape[0] <= 2 * hh or part.shape[1] <= 2 * hw:
                continue
            _, v, _, at = cv2.minMaxLoc(cv2.matchTemplate(part, small, cv2.TM_CCOEFF_NORMED))
            out[i] = xa + at[0] + hw - c[0] - dx, ya + at[1] + hh - c[1] - dy, v
        return out
    # The picture that finds the most others is the template.
    tries = [run(i) for i in np.linspace(0, len(t) - 1, 7).astype(int)]
    tries = [r for r in tries if r is not None]
    return max(tries, key=lambda r: np.sum(r[:, 2] > 0.55)) if tries else None


def explain(tr, off, t, name, moved):
    """`moved`: how far each row's hand would be pushed sideways, px. One size, one zero; the best of a few rows' shift of the clock."""
    ok = off[:, 2] > 0.55
    y = off[ok, 0]
    best = None
    for shift in range(-2, 3):
        x = moved[np.clip(tr.row(t[ok]) + shift, 0, len(tr.t) - 1)]
        use = np.isfinite(x) & (np.abs(x) < 400)
        if use.sum() < 10 or np.std(x[use]) < 0.3:
            continue
        w = np.ones(use.sum())
        a = np.stack([x[use], w], 1)
        for _ in range(8):
            p = np.linalg.lstsq(a * w[:, None], y[use] * w, rcond=None)[0]
            e = y[use] - a @ p
            w = 1 / np.sqrt(1 + (e / 4) ** 2)
        r = np.corrcoef(x[use], y[use])[0, 1]
        if best is None or r > best[0]:
            best = (r, p[0], np.median(np.abs(e)), shift)
    if best is None:
        return '%-58s would not move it (under 0.3 px)' % name
    return '%-58s corr %+.2f, size %.2f, left over %.1f px (rows %+d)' % ((name,) + best)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('run'), ap.add_argument('start'), ap.add_argument('end')
    ap.add_argument('--hand', default='r', choices='lr')
    ap.add_argument('--patch', type=int, nargs=4, default=(-5, 45, 45, 45), help='from the solved hand, and half its size, px of 1280 x 702')
    ap.add_argument('--offset', type=float, help='the picture\'s clock, seconds, where the head does not move enough to find it')
    ap.add_argument('--out', help='a picture of the stretch with the solved place marked')
    a = ap.parse_args()
    tr = Trace(a.run, a.hand)
    f, t = pictures(a.run, clock(a.start), clock(a.end))
    offset, sure = (a.offset, 1.0) if a.offset is not None else clock_offset(tr, f, t)
    if offset is None or sure < 0.6:
        print('the picture\'s clock is not found (%.2f): the head hardly moves here; take it from another stretch of the same run and give it as --offset' % sure)
        return
    print('%d pictures; the picture\'s clock: %+.0f ms to the trace\'s row (%.2f)' % (len(t), offset * 1000, sure))
    t = t + offset
    off = track(tr, f, t, a.patch)
    if off is None or np.sum(off[:, 2] > 0.55) < 10:
        print('the gun is not found: another --patch')
        return
    ok = off[:, 2] > 0.55
    raw = tr.v(a.hand + '_raw')[tr.row(t[0]):tr.row(t[-1])]
    print('the gun found in %d; the real hand moved %.1f cm' % (ok.sum(), np.ptp(raw, axis=0).max() * 100))
    print('beside its solved place: swings %.0f px sideways and %.0f px up and down (5 to 95 %%); 6.8 px are a degree of the view' %
          (np.ptp(np.percentile(off[ok, 0], [5, 95])), np.ptp(np.percentile(off[ok, 1], [5, 95]))))
    here = tr.pixel(tr.hand)[:, 0]
    print(explain(tr, off, t, 'the last answer on this frame\'s body (its facing late)', tr.pixel(tr.before(tr.hand))[:, 0] - here - (tr.pixel(rot(tr.turn * CONJ, rot(tr.before(tr.turn), tr.before(tr.hand))))[:, 0] - here)))
    if 'made' in tr.c:
        hips, back = tr.q('hips'), tr.before(tr.q('hips'))
        late = lambda x: tr.v('hips') + rot(mul(hips, back * CONJ), x - tr.before(tr.v('hips')))
        print(explain(tr, off, t, 'the last answer on this frame\'s hips', tr.pixel(late(tr.before(tr.hand)))[:, 0] - tr.pixel(tr.before(tr.hand))[:, 0]))
        made = tr.before(np.where((tr.g('made') > 0)[:, None], tr.v('made_' + a.hand), np.nan))
        print(explain(tr, off, t, 'as made from the local array after our last write', tr.pixel(made)[:, 0] - tr.pixel(tr.before(tr.hand))[:, 0]))
        chest = tr.q('chest')
        turn = mul(chest, tr.before(chest) * CONJ)
        print(explain(tr, off, t, 'turned as the game\'s own chest turned in a frame', tr.pixel(rot(turn, tr.hand))[:, 0] - here))
        yaw = np.arctan2(2 * (hips[:, 0] * hips[:, 2] + hips[:, 3] * hips[:, 1]), 1 - 2 * (hips[:, 0] ** 2 + hips[:, 1] ** 2))
        own = np.stack([0 * yaw, np.sin(yaw / 2), 0 * yaw, np.cos(yaw / 2)], 1)
        print(explain(tr, off, t, 'turned by the hips\' own turn (not its change)', np.clip(tr.pixel(rot(own, tr.hand))[:, 0] - here, -399, 399)))
    else:
        print('(this trace has no hips yet: builds from 2026-12-23 evening on write them)')
    if a.out:
        pick = np.where(ok)[0][np.linspace(0, ok.sum() - 1, 12).astype(int)]
        sheet = []
        for i in pick:
            p = cv2.cvtColor((np.clip((f[i] / 255.0) ** 0.6 * 1.1, 0, 1) * 255).astype(np.uint8), cv2.COLOR_GRAY2BGR)
            c = tr.pixel(tr.hand)[tr.row(t[i])]
            cv2.circle(p, (int(c[0]), int(c[1])), 7, (0, 255, 0), 2)
            cv2.putText(p, '%+.0f px' % off[i, 0], (12, 44), 0, 1.3, (0, 255, 255), 3)
            sheet.append(p[::2, ::2])
        cv2.imwrite(a.out, np.vstack([np.hstack(sheet[k:k + 4]) for k in (0, 4, 8)]))


if __name__ == '__main__':
    main()
