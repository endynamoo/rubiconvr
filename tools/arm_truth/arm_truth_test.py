#!/usr/bin/env python3
"""arm_truth.py against a made-up run whose errors are known: python tools/arm_truth/arm_truth_test.py"""
import contextlib
import io
import math
import os
import re
import sys
import tempfile

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import arm_truth as at  # noqa: E402

LAG = 0.020     # the drawn hand is this much late
SCALE = 8.19
YAW, REF_YAW = 0.7, -0.4  # the view base in the world; the player's own heading


def write_run(folder, lag=LAG, low=(0.0, 0.0), slow=0.5, old=False, columns=None):
    """90 s at 120 Hz. The hand swings, then rests at 60 to 90 s; the AC boosts in every other 5 s."""
    t = np.arange(0, 90, 1 / 120)
    ns = (t * 1e9).astype(np.int64) + 5 * 10**12

    def hand(t):
        k = np.clip((60 - t) / 0.5, 0, 1)
        shake = 0.003 * np.sin(2 * np.pi * 0.3 * t)  # a hand held still is never still
        return np.stack([0.22 + k * 0.10 * np.sin(2 * np.pi * 0.7 * t) + shake, 1.35 + k * 0.18 * np.sin(2 * np.pi * 0.5 * t), -0.5 - 0 * t], -1)

    head = np.stack([0.02 * np.sin(t), 1.6 + 0 * t, 0.03 * np.cos(0.7 * t)], -1)
    heading = at.yaw_quat(REF_YAW + 0 * t)
    world = lambda v: at.rot(heading, v)
    head_w, raw = world(head), world(hand(t))
    boost = (t // 5).astype(int) % 2 == 1
    goal_low, low_now = np.where(boost, low[1], low[0]), np.zeros(len(t))
    low_now[0] = goal_low[0]
    for i in range(1, len(t)):
        low_now[i] = low_now[i - 1] + (goal_low[i] - low_now[i - 1]) * min(1, (1 / 120) / max(slow, 1e-3))
    ac = np.cumsum(np.where(boost, 30.0, 0.0) / 120)[:, None] * np.array([1.0, 0, 0]) + [100, 5, 200]
    turn, view = at.yaw_quat(YAW + 0.3 + 0 * t), at.yaw_quat(YAW + 0 * t)
    model = lambda base: at.rot(at.conj(turn), at.rot(view, base))  # view base -> the AC's model space
    eye_base = np.array([0, 9.9, 1.0]) + at.flip(head)
    eye = ac + at.rot(view, eye_base)
    origin = np.array([0, 9.9, 1.0]) - low_now[:, None] * np.array([0, 1.0, 0])
    drawn = origin + at.flip(head) + SCALE * at.flip(hand(t - lag) - head)
    n = len(t)
    o, z3, q0 = np.ones(n), np.zeros((n, 3)), np.tile([0, 0, 0, 1.0], (n, 1))
    tick, qpc = np.floor(ns / 1e6), ns // 100
    col = {'frame': np.arange(n), 'tick_ms': tick, 'qpc': qpc, 'head_ns': ns, 'hands_ns': ns - 8 * 10**6, 'hands_tick_ms': tick}

    def add(name, v):
        for i, c in enumerate(('x', 'y', 'z') if v.shape[1] == 3 else ('qx', 'qy', 'qz', 'qw')):
            col[f'{name}_{c}'] = v[:, i]
    add('ref', z3), add('ref', heading), add('head', head_w), add('head', heading)
    col['eye_camera'] = o
    add('origin', model(origin)), add('bone', z3), add('eye', eye)
    col['have_written'] = o
    add('written', eye + 0.26 * at.rot(view, np.array([1.0, 0, 0]))), add('fwd', z3), add('ac', ac), add('ac', turn)
    col['view_yaw'] = YAW * o
    m = model(drawn)
    for look in ('present', 'render'):
        col[look + '_looks'], col[look + '_after_ms'] = o, 4 * o
        for s in 'lr':
            col[f'{look}_{s}_ours'] = o
            add(f'{look}_{s}', m)
    for s in 'lr':
        col[s + '_flags'] = 15 * o
        add(s + '_raw', raw), add(s + '_used', raw), add(s + '_aim', q0)
        for k in ('_goal', '_shoulder', '_hand', '_muzzle', '_barrel'):
            add(s + k, m)
        for k in ('longer', 'off_deg', 'fade', 'trigger', 'err_up', 'err_right', 'err'):
            col[f'{s}_{k}'] = 0 * o
    names = columns or list(col)
    whole = ('_ns', 'tick_ms', 'qpc', 'frame')
    with open(os.path.join(folder, 'rubiconvr_arm_trace.csv'), 'w') as f:
        f.write(f'# tick {int(tick[0])} = 12:00:00.000 = qpc {int(qpc[0])} at 10000000 a second\n' + ','.join(names) + '\n')
        for i in range(n):
            f.write(','.join(str(int(col[c][i])) if c.endswith(whole) else f'{col[c][i]:.5f}' for c in names) + '\n')
        f.write('123,4')  # cut off, as when the game is closed
    names = ['tick_ms', 'time_ns', 'hx', 'hy', 'hz', 'hqx', 'hqy', 'hqz', 'hqw']
    for s in 'lr':
        names += [s + 'flags'] + [s + c for c in ('x', 'y', 'z', 'aqx', 'aqy', 'aqz', 'aqw', 'ux', 'uy', 'uz')]
    if not old:
        names.append('display_ns')
    with open(os.path.join(folder, 'rubiconvr_hand_trace.csv'), 'w') as f:
        f.write(f'# tick {int(tick[0])} = 12:00:00.000\n' + ','.join(names) + '\n')
        for i in range(n):
            h = [*head_w[i], *heading[i]]
            one = [3, *raw[i], 0, 0, 0, 1, *raw[i]]
            f.write(','.join([str(int(tick[i])), str(ns[i])] + [f'{v:.6f}' for v in h + one + one] + ([] if old else [str(ns[i])])) + '\n')
    return col


def table(folder):
    out = io.StringIO()
    argv, sys.argv = sys.argv, ['arm_truth.py', folder, '--no-picture']
    try:
        with contextlib.redirect_stdout(out):
            at.main()
    finally:
        sys.argv = argv
    return out.getvalue()


def cell(text, name, k):
    m = re.search(r'^  ' + re.escape(name) + r'\s+(.*)$', text, re.M)
    assert m, f'no line "{name}" in\n{text}'
    return float(m[1].split()[k])


def names_in_cpp():
    """The columns ArmTrace.cpp writes, read from its source, so a new name there is noticed here."""
    src = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'src', 'body', 'ArmTrace.cpp'), encoding='utf-8').read()
    return src


def main():
    good = bad = 0

    def check(what, ok, value=''):
        nonlocal good, bad
        good, bad = good + bool(ok), bad + (not ok)
        print(('ok    ' if ok else 'FAIL  ') + what + (f'  ({value})' if value != '' else ''))

    with tempfile.TemporaryDirectory(prefix='arm_truth_test_') as d:
        write_run(d, lag=0.0)
        s = table(d)
        check('a perfect arm: no error', cell(s, 'all', 3) < 0.1 and cell(s, 'all', 4) < 0.1, cell(s, 'all', 3))
        check('a perfect arm: no lag', abs(cell(s, 'solved hand late, ms: moving', 0)) < 1, cell(s, 'solved hand late, ms: moving', 0))
        check('a perfect arm: nothing sinks', cell(s, 'wander up and down, deg', 1) < 0.2)
    with tempfile.TemporaryDirectory(prefix='arm_truth_test_') as d:
        write_run(d, low=(0.93, 2.0))
        s = table(d)
        v = cell(s, 'solved hand late, ms: moving', 0)
        check('20 ms late is found, though the place is wrong as well', abs(v - 20) < 3, v)
        for n in ('rising', 'sinking'):
            v = cell(s, '   ' + n, 0)
            check(f'   and while {n}', abs(v - 20) < 4, v)
        a, b = cell(s, 'standing (< 1 m/s)', 5), cell(s, 'boosting (20 m/s and more)', 5)
        check('the origin 0.93 m low standing, 2 m boosting', abs(a + 0.93) < 0.05 and abs(b + 2.0) < 0.05, f'{a} {b}')
        # The hand rests 0.50 ahead, 0.22 right and 0.25 under the eyes.
        flat, up = SCALE * math.hypot(0.5, 0.22), SCALE * -0.25
        want = lambda low: math.degrees(math.atan2(up - low, flat) - math.atan2(up, flat))
        # The worst: only a stretch with a whole change of speed in it has the whole of it, the median stretch has a part.
        v = cell(s, 'wander up and down, deg', 2)
        check('a still hand wanders by what the origin does', abs(v - abs(want(2.0) - want(0.93))) < 1.0, f'{v}, {abs(want(2.0) - want(0.93)):.1f} planted')
        v = cell(s, 'boosting (20 m/s and more)', 1)
        check('drawn too low has a minus', v < -8, v)
        check('the sample\'s age is read', abs(cell(s, 'hand sample older than the head, ms', 0) - 8) < 0.1)
        check('it is under a minute', float(re.search(r'\((\d+) s\)', s)[1]) < 60)
    h = np.array([0.0, 0.0, 1.0])
    check('up and right as the player says it', at.off_by(h, np.array([0, 0.1, 1]))[0] > 5 and at.off_by(h, np.array([0.1, 0, 1]))[1] > 5)
    t = np.arange(0, 20, 0.01)
    p = np.stack([np.where(t < 10, 0.01 * np.sin(t), 0.5), 0 * t, 0 * t], -1)
    q = at.put_down(t, p)
    check('a controller put down is told from a held one', q[t >= 10].all() and not q[t < 10].any())
    src = names_in_cpp()
    check('ArmTrace.cpp still has the names used here', all(n in src for n in (
        'frame,tick_ms,qpc,head_ns,hands_ns', '"ref"', '"head"', ',eye_camera', '"origin"', '"eye"', ',have_written', '"written"', '"ac"', ',view_yaw',
        '%s_looks,%s_after_ms', '_ours', '%s_flags', '"_raw"', '"_goal"', '"_hand"', '"_muzzle"', '"_barrel"', '%s_trigger')))
    print(f'arm_truth_test: {good} ok, {bad} fail')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
