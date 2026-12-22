#!/usr/bin/env python3
"""Tests for tools/cam_trace_report.py with synthetic traces. Standard library only:

    python -I tests/cam_trace_report_test.py
"""
import csv
import importlib.util
import io
import math
import os
import re
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
_spec = importlib.util.spec_from_file_location("cam_trace_report", os.path.join(ROOT, "tools", "cam_trace_report.py"))
report = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(report)

FPS = 72.0


def path(t):
    """The AC boosting at 30 m/s along x while weaving and climbing: smooth."""
    return (1000.0 + 30.0 * t + 2.0 * math.sin(0.7 * t), 50.0 + 0.15 * t * t, 5.0 * math.cos(0.5 * t))


def trace(frames=720, lag_alternation=False, bob=0.0, camera_alternation=0.0, drift=0.0, jitter=0.0, rig=True,
          yaw_alternation=0.0, head_wave=0.0, step_alternation=0.0):
    """Rows as the mod writes them. cam1 is ours (the game's value, then ours on the bone + the head);
    cam0 is a camera the game writes and we leave alone."""
    rows = []
    for i in range(frames):
        t = i / FPS
        # The frame's own moment in the game's world: the pacing's jitter moves everything alike.
        tw = t + (jitter * (((i * 7919) % 13) / 6.0 - 1.0) if jitter else 0.0)
        place = path(tw)
        raw_ac = path(tw + (1.0 / FPS if lag_alternation and i % 2 else 0.0))
        rig_pos = place
        ac = raw_ac
        step = (0.0, 0.0, 0.0)
        if step_alternation:
            # The read is a frame old and stepped ahead by the velocity, a little too far or too short in turn.
            raw_ac = path(tw - 1.0 / FPS)
            k = 1.0 + (step_alternation if i % 2 else -step_alternation)
            step = tuple((place[n] - raw_ac[n]) * k for n in range(3))
            ac = tuple(raw_ac[n] + step[n] for n in range(3))
        bone_up = 8.0 + bob * math.sin(2 * math.pi * 2.0 * t)
        raw_bone = (raw_ac[0], raw_ac[1] + bone_up, raw_ac[2])
        bone = (ac[0], ac[1] + bone_up, ac[2])
        head = (0.03 * math.sin(2 * math.pi * 0.2 * t) + head_wave * math.sin(2 * math.pi * 1.2 * t),
                0.02 * math.sin(2 * math.pi * 0.15 * t), 0.0)
        alt = camera_alternation if i % 2 else -camera_alternation
        ours = (bone[0] + head[0] + alt, bone[1] + head[1] + drift * t, bone[2] + head[2])
        game = (place[0], place[1] + 3.0, place[2] - 12.0)
        yaw = math.radians(yaw_alternation if i % 2 else -yaw_alternation)
        row = dict.fromkeys(report.COLUMNS, 0.0)
        row.update(seq=2 * i + 1, t_us=round(t * 1e6), present=100 + i, cam=1, game_write=1, wrote=1, have_anchor=1,
                   kicked=1, rig_ok=1 if rig else 0, gate_on=1, have_head=1, stereo=1, native=1, ac_state=1,
                   game_x=game[0], game_y=game[1], game_z=game[2], game_fz=1.0,
                   ours_x=ours[0], ours_y=ours[1], ours_z=ours[2], ours_fx=math.sin(yaw), ours_fz=math.cos(yaw),
                   bone_x=bone[0], bone_y=bone[1], bone_z=bone[2], ac_x=ac[0], ac_y=ac[1], ac_z=ac[2],
                   raw_bone_x=raw_bone[0], raw_bone_y=raw_bone[1], raw_bone_z=raw_bone[2],
                   raw_ac_x=raw_ac[0], raw_ac_y=raw_ac[1], raw_ac_z=raw_ac[2],
                   step_x=step[0], step_y=step[1], step_z=step[2],
                   anchor_seq=i + 1, anchor_kick=i + 1, anchor_age_us=40,
                   head_x=head[0], head_y=head[1], head_z=head[2], head_qw=1.0, head_frame=i, eye=0,
                   eye_shift=0.064, game_fov=0.7854)
        if rig:
            row.update(rig_x=rig_pos[0], rig_y=rig_pos[1], rig_z=rig_pos[2])
        other = dict(row)
        other.update(seq=2 * i, cam=0, wrote=0)
        rows.append(other)
        rows.append(row)
    return rows


class Columns(unittest.TestCase):
    def test_the_mods_header(self):
        with open(os.path.join(ROOT, "src", "camtrace", "CamTrace.h"), encoding="utf-8") as f:
            text = f.read()
        block = re.search(r"kCsvHeader =((?:\s*\"[^\"]*\")+);", text).group(1)
        self.assertEqual("".join(re.findall(r"\"([^\"]*)\"", block)).split(","), list(report.COLUMNS))

    def test_load_and_main(self):
        rows = trace(frames=200)
        with tempfile.TemporaryDirectory() as d:
            name = os.path.join(d, "trace.csv")
            with open(name, "w", newline="") as f:
                w = csv.DictWriter(f, fieldnames=report.COLUMNS)
                w.writeheader()
                w.writerows(rows)
            loaded = report.load(name)
            self.assertEqual(len(loaded), 400)
            self.assertAlmostEqual(loaded[1]["ours_y"], rows[1]["ours_y"])
            out, sys.stdout = sys.stdout, io.StringIO()
            try:
                code = report.main([name])
                text = sys.stdout.getvalue()
            finally:
                sys.stdout = out
            self.assertEqual(code, 0)
            self.assertIn("Verdict: ", text)
            self.assertIn("camera - acPos", text)
            bad = os.path.join(d, "bad.csv")
            with open(bad, "w") as f:
                f.write("a,b\n1,2\n")
            err, sys.stderr = sys.stderr, io.StringIO()
            try:
                self.assertEqual(report.main([bad]), 2)
            finally:
                sys.stderr = err


class Statistics(unittest.TestCase):
    def test_reversals_as_the_mod_counts_them(self):
        smooth = [path(i / FPS) for i in range(720)]
        s = report.analyze_series(smooth, 719 / FPS, 0.001)
        self.assertEqual(s["reversals"], 0)
        self.assertAlmostEqual(s["step_avg"], 30.0 / FPS, delta=0.02)
        pong = [(p[0] + (0.003 if i % 2 else -0.003), p[1], p[2]) for i, p in enumerate(smooth)]
        s = report.analyze_series(pong, 719 / FPS, 0.001)
        self.assertGreaterEqual(s["reversals"], 715)
        self.assertAlmostEqual(s["kink_max"], 0.006, delta=0.002)
        self.assertEqual(report.analyze_series(pong, 10, 0.02)["reversals"], 0)
        self.assertEqual(report.analyze_series([], 1, 0.001)["frames"], 0)
        self.assertEqual(report.analyze_series([(0, 0, 0), (3, 4, 0)], 1, 0.001)["extent"], 5.0)

    def test_smooth_fit(self):
        # A quadratic goes completely; a 2 Hz wave stays whole; an alternation stays whole.
        quad = [(1.0 + 2.0 * i + 0.01 * i * i, 0.0, -3.0 * i) for i in range(300)]
        self.assertLess(max(report.length(v) for v in report.smooth_residual(quad, 54)), 1e-6)
        wave = [(0.1 * math.sin(2 * math.pi * 2.0 * i / FPS), 0.0, 0.0) for i in range(720)]
        res = report.smooth_residual(wave, 54)
        self.assertEqual(len(res), 720 - 108)
        times = [i / FPS for i in range(54, 720 - 54)]
        self.assertAlmostEqual(report.amplitude_at(res, times, 2.0), 0.1, delta=0.01)
        self.assertLess(report.amplitude_at(res, times, 5.0), 0.01)
        hz, amp = report.spectrum_peak(res, times, FPS)
        self.assertAlmostEqual(hz, 2.0, delta=0.15)
        alt = [(0.004 if i % 2 else -0.004, 0.0, 0.0) for i in range(720)]
        self.assertAlmostEqual(report.alternation(report.smooth_residual(alt, 54)), 0.004, delta=0.0002)
        self.assertLess(report.alternation(res), 0.001)
        self.assertEqual(report.smooth_residual(wave[:50], 54), [])

    def test_correlation_and_unwrap(self):
        a = [(math.sin(0.3 * i), math.cos(0.2 * i), 0.0) for i in range(200)]
        self.assertAlmostEqual(report.correlation(a, a)[0], 1.0, places=6)
        self.assertAlmostEqual(report.correlation(a, [(-x, -y, 0.0) for x, y, _ in a])[0], -1.0, places=6)
        later = [(0.0, 0.0, 0.0)] + a[:-1]
        r, lag = report.correlation(a, later, (-1, 0, 1))
        self.assertEqual(lag, 1)
        self.assertAlmostEqual(r, 1.0, places=6)
        self.assertEqual(report.correlation(a, [(0.0, 0.0, 0.0)] * 200)[0], 0.0)
        self.assertEqual([v[0] for v in report.unwrap([170, 178, -176, -170, 175])], [170, 178, 184, 190, 175])


class Verdicts(unittest.TestCase):
    def test_smooth_path(self):
        r = report.analyze(trace())
        self.assertEqual(r["cam"], 1)
        self.assertEqual(r["frames"], 720)
        self.assertAlmostEqual(r["fps"], FPS, delta=0.1)
        self.assertEqual(r["findings"], ["smooth"])
        self.assertEqual(r["stats"]["camera (ours)"]["reversals"], 0)
        self.assertEqual(r["carriers"], [])
        self.assertIn("SMOOTH", r["verdict"])
        self.assertEqual(len(r["drift_table"]), 10)
        self.assertAlmostEqual(r["drift_table"][3][1][1], 8.0, delta=0.05)  # the camera 8 m over the AC
        self.assertAlmostEqual(r["explained"]["up"]["offset"], 0.0, delta=0.002)
        self.assertAlmostEqual(r["explained"]["right"]["scale"], 1.0, delta=0.02)

    def test_one_frame_lag_on_alternate_frames(self):
        r = report.analyze(trace(lag_alternation=True))
        self.assertIn("pingpong", r["findings"])
        self.assertNotIn("bob", r["findings"])
        self.assertNotIn("drift", r["findings"])
        self.assertGreater(r["stats"]["camera (ours)"]["reversals_per_second"], 60)
        self.assertGreater(r["stats"]["PlayerIns+0x5F0"]["reversals_per_second"], 60)
        self.assertEqual(r["stats"]["rig follow+0x160"]["reversals"], 0)
        self.assertEqual(r["stats"]["camera - acPos"]["reversals"], 0)
        self.assertAlmostEqual(r["alternation"], 30.0 / FPS / 2, delta=0.03)  # half a frame of travel
        self.assertIn("+0x5F0 - rig", r["carriers"])
        self.assertIn("acPos - rig", r["carriers"])
        self.assertNotIn("head", r["carriers"])
        self.assertNotIn("game camera - rig", r["carriers"])
        self.assertIn("frame-phase", r["verdict"])
        self.assertIn("+0x5F0 reverses against the rig", r["verdict"])

    def test_lag_without_the_rig_is_seen_against_the_game_camera(self):
        r = report.analyze(trace(lag_alternation=True, rig=False))
        self.assertIn("pingpong", r["findings"])
        self.assertEqual(r["peak_series"], "camera - game camera")
        self.assertIn("+0x5F0 - game camera", r["carriers"])

    def test_two_hz_bob(self):
        r = report.analyze(trace(bob=0.15))
        self.assertIn("bob", r["findings"])
        self.assertNotIn("pingpong", r["findings"])
        self.assertEqual(r["stats"]["camera (ours)"]["reversals"], 0)
        self.assertAlmostEqual(r["peak"][0], 2.0, delta=0.15)
        self.assertAlmostEqual(r["peak"][1], 0.15, delta=0.02)
        self.assertIn("bone - +0x5F0 as read", r["carriers"])
        self.assertNotIn("head", r["carriers"])
        self.assertNotIn("+0x5F0 - rig", r["carriers"])
        self.assertIn("walk cycle", r["verdict"])
        self.assertNotIn("drift", r["findings"])  # a swing is not a drift: the second's mean holds
        self.assertGreater(r["drift"]["raw_bone_ac_y"]["max"] - r["drift"]["raw_bone_ac_y"]["min"], 0.28)

    def test_alternation_no_input_explains(self):
        r = report.analyze(trace(camera_alternation=0.004))
        self.assertIn("pingpong", r["findings"])
        self.assertEqual(r["carriers"], [])
        self.assertAlmostEqual(r["alternation"], 0.004, delta=0.0003)
        self.assertIn("No recorded input", r["verdict"])

    def test_step_ahead_that_alternates(self):
        r = report.analyze(trace(step_alternation=0.05))  # 5 % of a frame's travel: about 2 cm at 30 m/s
        self.assertIn("pingpong", r["findings"])
        self.assertAlmostEqual(r["alternation"], 0.05 * 30.0 / FPS, delta=0.004)
        self.assertIn("step ahead", r["carriers"])
        self.assertIn("acPos - rig", r["carriers"])
        self.assertNotIn("+0x5F0 - rig", r["carriers"])
        self.assertEqual(r["stats"]["acPos before the step"]["reversals"], 0)
        self.assertIn("The step ahead", r["verdict"])

    def test_step_ahead_that_is_right(self):
        r = report.analyze(trace(step_alternation=1e-9))
        self.assertEqual(r["findings"], ["smooth"])

    def test_drift(self):
        r = report.analyze(trace(drift=0.03))  # 3 cm a second upwards: 30 cm over the window
        self.assertEqual(r["findings"], ["drift"])
        self.assertIn("DISCONNECT", r["verdict"])
        self.assertGreater(r["explained"]["up"]["trend"], 0.15)
        self.assertGreater(r["drift_table"][-1][1][1] - r["drift_table"][0][1][1], 0.25)

    def test_uneven_pacing_is_not_a_ping_pong(self):
        r = report.analyze(trace(jitter=0.0015))
        self.assertGreater(r["stats"]["camera (ours)"]["reversals_per_second"], 10)
        self.assertEqual(r["stats"]["camera - rig"]["reversals"], 0)
        self.assertEqual(r["findings"], ["pacing", "smooth"])

    def test_head_movement_is_expected(self):
        r = report.analyze(trace(head_wave=0.04))
        self.assertEqual(r["findings"], ["head", "smooth"])
        self.assertAlmostEqual(r["peak"][0], 1.2, delta=0.15)

    def test_yaw_alternation(self):
        r = report.analyze(trace(yaw_alternation=0.3))
        self.assertIn("yaw", r["findings"])
        self.assertAlmostEqual(r["yaw_alternation"], 0.3, delta=0.02)

    def test_no_writes_of_ours(self):
        rows = trace(frames=100)
        for row in rows:
            row["wrote"] = 0
        r = report.analyze(rows)
        self.assertEqual(r["findings"], ["empty"])
        self.assertEqual(report.analyze([])["findings"], ["empty"])
        self.assertEqual(report.analyze(trace(frames=10))["findings"], ["empty"])

    def test_alternate_eyes_use_the_left_eye(self):
        rows = trace(frames=400)
        for row in rows:
            row["native"] = 0
            i = int(row["present"]) - 100
            row["eye"] = i % 2
            if row["cam"] == 1:
                row["ours_x"] += 0.032 if i % 2 else -0.032
        r = report.analyze(rows)
        self.assertEqual(r["frames"], 200)
        self.assertNotIn("pingpong", r["findings"])


if __name__ == "__main__":
    unittest.main()
