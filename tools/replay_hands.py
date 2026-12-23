"""A recording's hands for tests/reload_replay_selftest.cpp: python tools/replay_hands.py RUN_FOLDER OUT.csv

Reads rubiconvr.log and rubiconvr_hand_trace.csv of a run (tools/record_run.ps1) and writes every step of both hands from the neck,
the eyes' pitch, whether each gun was empty, and the grips. The grips are NOT in the trace: they are worked out from what the log
says happened (a magazine taken, dropped, a rack let go, a shoulder weapon's round), some hundredths of a second off.
The files are a person's own movements: keep them out of the repo.
"""
import csv, re, sys
import numpy as np

TAKE, GRACE, TAP = 0.055, 0.085, 0.20  # s: a grip counts after this; it may read open this long; a shot is held about this long
AIM = np.radians(21.3)                 # the barrel under the controller's aim (rubiconvr_vrik.txt), measured from run76's arm trace


def ms(s):
    h, m, x = s.split(':')
    return int(h) * 3600 + int(m) * 60 + float(x)


def turn(q, v):
    u = q[:, :3]
    v = np.broadcast_to(v, u.shape)
    t = 2 * np.cross(u, v)
    return v + q[:, 3:] * t + np.cross(u, t)


def trace(path):
    base, head, rows = None, None, []
    for line in open(path, errors='replace'):
        if line[0] == '#':
            m = re.match(r'# tick (\d+) = ([\d:.]+)', line)
            if m: base = int(m[1]) / 1000, ms(m[2])
        elif head is None: head = line.strip().split(',')
        else:
            f = line.strip().split(',')
            if len(f) == len(head):
                try: rows.append([float(x) for x in f])
                except ValueError: pass
    a = np.array(rows)
    d = {h: a[:, i] for i, h in enumerate(head)}
    d['t'] = d['tick_ms'] / 1000 - base[0] + base[1]
    return d


def body(d):
    """As ReloadFlow.h's BodyFrame."""
    pick = lambda *k: np.stack([d[x] for x in k], -1)
    t, hp, hq = d['t'], pick('hx', 'hy', 'hz'), pick('hqx', 'hqy', 'hqz', 'hqw')
    f, u = turn(hq, np.array([0, 0, -1.])), turn(hq, np.array([0, 1., 0]))
    x, z = f[:, 0] - u[:, 0] * f[:, 1], f[:, 2] - u[:, 2] * f[:, 1]
    neck, yaw, y, loose = hp + turn(hq, np.array([0, -0.147, 0.105])), np.zeros(len(t)), None, np.radians(35)
    for i in range(len(t)):
        w = np.arctan2(x[i], -z[i])
        y = w if y is None else y
        off = (w - y + np.pi) % (2 * np.pi) - np.pi
        off = np.clip(off * np.exp(-(min(t[i] - t[i - 1], 0.1) if i else 0) / 3), -loose, loose)
        yaw[i] = y = (w - off + np.pi) % (2 * np.pi) - np.pi
    s, c = np.sin(yaw), np.cos(yaw)
    into = lambda v: np.stack([v[:, 0] * c + v[:, 2] * s, v[:, 1], v[:, 0] * s - v[:, 2] * c], -1)
    hands = []
    for k in 'lr':
        q = pick(k + 'vqx', k + 'vqy', k + 'vqz', k + 'vqw')
        aim, up = into(turn(q, np.array([0, 0, -1.]))), into(turn(q, np.array([0, 1., 0])))
        hands.append((into(pick(k + 'ux', k + 'uy', k + 'uz') - neck) * 100, aim * np.cos(AIM) - up * np.sin(AIM), up * np.cos(AIM) + aim * np.sin(AIM)))
    return t, np.degrees(np.arcsin(np.clip(f[:, 1], -1, 1))), hands


def happened(log):
    """Marks (from, till, hand, kind, note), grips (from, till, hand) and the times each gun was empty."""
    side = {'left': 0, 'right': 1, 'L': 0, 'R': 1}
    ev = [(ms(m[1]), m[2]) for m in (re.match(r'\[([\d:.]+)\] (reload: .*)', l) for l in open(log, errors='replace')) if m]
    marks, grips, empty, since = [], [], [[], []], [None, None]
    end = lambda k, what, most: next(((q, m) for q, m in ev[k + 1:] if q - ev[k][0] <= most and re.search(what, m)), None)
    for k, (t, m) in enumerate(ev):
        x = re.search(r"the (left|right) arm's old magazine is out", m)
        if x and since[side[x[1]]] is None: since[side[x[1]]] = t
        x = re.search(r"(?:of |in )the (left|right) arm's weapon", m)
        if x and since[side[x[1]]] is not None and ('LOADED' in m or ('SEATED' in m and 'NOT loaded' not in m)):
            empty[side[x[1]]].append((since[side[x[1]]], t + 1.0))
            since[side[x[1]]] = None
        x = re.search(r'the (left|right) hand took a magazine (\d+) cm', m)
        if x:
            n = end(k, 'magazine is dropped|SEATED', 6)
            if not n: continue
            h = side[x[1]]
            if 'dropped' in n[1]:
                # Dropped after a way to the gun: a real one that failed. On the spot: a shot.
                near = end(k, 'the magnet has', n[0] - t)
                marks.append([t - TAKE, h, 'real' if near else 'lost', 'dropped after %.2f s' % (n[0] - t)])
                grips.append((t - TAKE, n[0] - GRACE, h))
                continue
            shut = end(k, r'is SHUT', 8)
            on = [q for q, w in ev if n[0] < q <= (shut[0] if shut else n[0]) and 'hand is on part' in w]
            marks.append([t - TAKE, h, 'real', 'seated %.2f, loaded %.2f' % (n[0] - t, (shut or n)[0] - t)])
            if shut and len(on) > 1 and 'by the' in shut[1]:
                grips += [(t - TAKE, max(n[0] + 0.02, on[0] + 0.05), h), (on[-1] - 0.005, shut[0] - 0.07, h)]
            else: grips.append((t - TAKE, (shut[0] - 0.07) if on and 'by the' in shut[1] else n[0] + 0.05, h))
        x = re.search(r"QUICK: the (left|right) arm", m)
        if x:
            n = end(k, 'let go|SEATED', 3)
            if not n: continue
            go = 'let go' in n[1]
            marks.append([t - 0.02, side[x[1]], 'real', 'quick, %s %.2f' % ('LET GO' if go else 'loaded', n[0] - t)])
            grips.append((t - 0.02, n[0] - (0.1 if go else 0), side[x[1]]))
        x = re.search(r'probe: ([LR]) shoulder: rounds \d+ -> \d+', m)
        if x:
            grips.append((t - 0.08, t - 0.08 + TAP, side[x[1]]))
            if not marks or t - marks[-1][0] > 0.15 or marks[-1][1] != side[x[1]]: marks.append([t - 0.08, side[x[1]], 'shot', 'fired'])
    for i in (0, 1):
        if since[i] is not None: empty[i].append((since[i], ev[-1][0]))
    marks.sort()
    return marks, grips, empty


def main():
    run, out = sys.argv[1], sys.argv[2]
    lost = {ms(x) for x in sys.argv[3:]}  # grabs that were shots although their magazine went in, by the log's clock
    t, pitch, hands = body(trace(run + '/rubiconvr_hand_trace.csv'))
    marks, grips, empty = happened(run + '/rubiconvr.log')
    was = lambda i, a: any(b <= a <= c for b, c in empty[i])
    closed, wants, keep = np.zeros((2, len(t)), int), np.zeros((2, len(t)), int), np.zeros(len(t), bool)
    for m in marks:
        if any(abs(m[0] + TAKE - x) < 0.02 for x in lost):
            m[2] = 'lost'
            grips = [(a, min(b, a + 0.25), h) if abs(a - m[0]) < 0.01 else (a, b, h) for a, b, h in grips]
    for a, b, h in grips: closed[h][(t >= a) & (t < b)] = 1
    for i in (0, 1):
        for a, b in empty[i]: wants[i][(t >= a) & (t < b)] = 1
    marks = [m for m in marks if was(0, m[0]) or was(1, m[0])]  # without an empty gun every grip is a shot anyway
    for m in marks: keep |= (t > m[0] - 2.5) & (t < m[0] + 4)
    with open(out, 'w', newline='') as f:
        f.write('# a player\'s hands, from %s: t, pitch, each hand (tracked, place, along, up, grip), each gun empty\n' % run)
        if not any('NOT loaded' in l for l in open(run + '/rubiconvr.log', errors='replace')): f.write('# no rack\n')
        for k, m in enumerate(marks):
            nxt = next((n[0] for n in marks[k + 1:] if n[1] == m[1]), 1e9)
            f.write('# mark,%.3f,%.3f,%d,%s,%s\n' % (m[0], min(nxt - 0.06, m[0] + 4), m[1], m[2], m[3]))
        w = csv.writer(f)
        for i in np.flatnonzero(keep):
            row = ['%.3f' % t[i], '%.1f' % pitch[i]]
            for h, (p, fw, up) in enumerate(hands):
                row += [1] + ['%.1f' % x for x in p[i]] + ['%.3f' % x for x in fw[i]] + ['%.3f' % x for x in up[i]] + [closed[h][i]]
            w.writerow(row + [wants[0][i], wants[1][i]])
    print(out, len(marks), 'marks', int(keep.sum()), 'steps')


main()
