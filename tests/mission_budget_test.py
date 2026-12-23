#!/usr/bin/env python3
"""Tests for tools/mission_budget.py with made-up logs whose answers are known. Standard library only:

    python -I tests/mission_budget_test.py
"""
import importlib.util
import os
import re
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
_spec = importlib.util.spec_from_file_location("mission_budget", os.path.join(ROOT, "tools", "mission_budget.py"))
budget = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(budget)

# As src/pace/FrameTimes.h writes it (tests/frame_times_selftest.cpp has the same line).
FRAMES = ("frames: 1.0 s, 20 frames; ms each: median 11.00, slowest tenth from 19.00, worst 20.00; without our hold: median 11.00, "
          "slowest tenth from 19.00, worst 20.00; 7 over 13.9 (72 a second); native stereo {}")


def stamp(t):
    t %= 86400
    return f"[{int(t) // 3600:02}:{int(t) // 60 % 60:02}:{t % 60:06.3f}] "


def second(t, frames, tables=10000, scan=4.0, chain=15.0, old=None, noting=0.5, new_words=True):
    """What NsReplay.cpp's LogSecond writes, only what the tool reads."""
    parts = "match 2.50 (in order 1.00; 900 inverses: where 0.50, in order 1.00)" if new_words else "match 2.50"
    first = "fetch and sift" if new_words else "read"
    lines = [
        f"native: per second: {frames} frames, replayed {frames} ({frames} with the right eye's constants); skipped: none; game signals held 9 "
        "(released late 0, by another queue's wait or signal 0, as the game waited for one 2 times, 0 of them for nothing: good)",
        f"native: per second: the game's lists bound by address: 14650 root CBVs, 0 root SRVs, {tables * frames} descriptor tables, 360 root-constant sets",
        f"native: cost: scan {scan:.2f} ms (2048000 bytes, 18350 candidates; {first} 1.50 + {parts}, with the prefilter, 3 helper(s)), "
        "patch 1.500, restore 1.400, replay submit 3.00 (prepare 2.00, the two eye copies 0.11, the lists 0.05), wait 4.80 (the left eye's "
        f"GPU 0.10, the right eye's 4.70); total {chain:.2f} ms/frame (max 23.7); recording the mirrors 5.28 ms/frame (25879 calls); 1 writes "
        "skipped (the game had changed the place)",
        f"long: a frame of 25.0 ms (usually 24.2), ended 119 ms ago: no part known to be late; at ms: our work done 3.0, Present back 3.1, hold "
        "over 3.0, first list -, render thread 24.2, camera 25.5, next Present 25.0; the game waited 1.0 ms for a signal WE hold; 9.0 ms for "
        "the GPU; ran: the presenting thread 15.2 of 25.0 ms",
    ]
    if old is not None:
        lines.insert(1, f"native: per second: descriptors (slotmap {'OLD' if old else 'new'}): 20000 constant buffers made and 60000 descriptors "
                        f"copied a frame, in 30000 calls; noting them took {noting:.2f} ms a frame, all recording threads together; 40 heaps, 0 slots "
                        "in no heap we saw made")
    return [stamp(t) + line for line in lines]


def run(logs, *args):
    """The tool's lines for logs {name: lines}; `args` with the names where the files belong."""
    out = []
    with tempfile.TemporaryDirectory() as folder:
        for name, lines in logs.items():
            os.mkdir(os.path.join(folder, name))
            with open(os.path.join(folder, name, "rubiconvr.log"), "w", encoding="utf-8") as f:
                f.write("Rubicon Eyes (RubiconVR)\n" + "\n".join(lines) + "\n")
        code = budget.main([os.path.join(folder, a, "rubiconvr.log") if a in logs else a for a in args], out.append)
    return code, "\n".join(out)


def cells(text, what):
    row = next(line for line in text.splitlines() if line.strip().startswith(what))
    return row.strip()[len(what):].split()


class Budget(unittest.TestCase):
    def test_one_run(self):
        # Nine seconds: six at 50 frames, three at 40; the slowest third is those three.
        lines = [x for i in range(9) for x in second(68000 + i, 40 if i in (2, 3, 7) else 50, scan=6.0 if i in (2, 3, 7) else 3.0)]
        code, text = run({"run90": lines}, "run90")
        self.assertEqual(code, 0)
        self.assertEqual(cells(text, "THE FRAME"), ["25.0", "21.7", "13.9", "+11.1"])
        self.assertEqual(cells(text, "the scan"), ["6.0", "4.0", "1.5", "+4.5", "main"])
        self.assertEqual(cells(text, "prepare")[:2], ["2.0", "2.0"])
        self.assertEqual(cells(text, "other submits, copies")[:4], ["1.0", "1.0", "0.7", "+0.3"])
        self.assertEqual(cells(text, "after the chain")[:2], ["12.0", "12.0"])  # 25 - 3 - 1 - 9
        self.assertEqual(cells(text, "tables bound"), ["10000", "10000"])
        self.assertEqual(cells(text, "KB scanned"), ["2000", "2000"])
        self.assertIn("seconds under 72 frames: 9 of 9", text)

    def test_the_older_words(self):
        code, text = run({"run77": second(68000, 40, new_words=False)}, "run77")
        self.assertEqual((code, cells(text, "the scan")[0]), (0, "4.0"))

    def test_the_mission_alone(self):
        # A menu, the loading screen (one frame, many tables), the mission with a gap of a second, the garage.
        lines = [x for i in range(5) for x in second(100 + i, 120, tables=1500)] + second(106, 1, tables=90000)
        lines += [x for i in range(10) for x in second(110 + i, 40, tables=300 if i == 4 else 11000)]
        lines += [x for i in range(5) for x in second(130 + i, 120, tables=1500)]
        _, text = run({"run90": lines}, "run90")
        self.assertIn("run90: 00:01:49 to 00:01:59, 9 seconds, 360 frames", text)
        _, text = run({"run90": lines}, "run90", "00:02:09", "00:02:20")
        self.assertIn("5 seconds, 600 frames, 120 a second", text)

    def test_two_runs(self):
        a = [x for i in range(9) for x in second(68000 + i, 40, tables=10000 + 100 * i)]
        b = [x for i in range(9) for x in second(70000 + i, 50, tables=10000 + 100 * i, scan=2.0)]
        _, text = run({"run90": a, "run91": b}, "run90", "run91")
        self.assertEqual(cells(text, "THE FRAME"), ["25.0", "20.0", "-5.0", "13.9", "+6.1"])
        self.assertEqual(cells(text, "the scan")[:3], ["4.0", "2.0", "-2.0"])
        self.assertIn("(9 seconds of run91 beside run90): a frame is -5.0 ms (+-0.0)", text)
        far = [x for i in range(9) for x in second(70000 + i, 50, tables=6000)]
        _, text = run({"run90": a, "run91": far}, "run90", "run91")
        self.assertIn("No seconds that draw about as much in both", text)

    def test_chance_is_called_chance(self):
        a = [x for i in range(9) for x in second(68000 + i, 40 + i % 3)]
        b = [x for i in range(9) for x in second(70000 + i, 40 + (i + 1) % 3)]
        self.assertIn("no difference that can be told from chance", run({"run90": a, "run91": b}, "run90", "run91")[1])

    def test_slotmap_in_one_run(self):
        lines = [x for i in range(16) for x in second(68000 + i, 40 if i < 8 else 50, old=i < 8, noting=20.0 if i < 8 else 0.5)]
        _, text = run({"run90": lines}, "run90", "--slotmap")
        self.assertEqual(cells(text, "THE FRAME")[:3], ["25.0", "20.0", "-5.0"])
        self.assertEqual(cells(text, "noting descriptors, all threads")[:3], ["20.00", "0.50", "-19.50"])
        self.assertEqual(cells(text, "descriptors made + copied")[:2], ["80000", "80000"])
        code, text = run({"run90": second(68000, 40)}, "run90", "--slotmap")
        self.assertEqual(code, 1)

    def test_two_stretches_of_one_run_and_midnight(self):
        lines = [x for i in range(20) for x in second(86390 + i, 40 if i < 10 else 50)]
        _, text = run({"run90": lines}, "run90", "23:59:50", "23:59:58", "00:00:02", "00:00:09")
        self.assertEqual(cells(text, "THE FRAME")[:3], ["25.0", "20.0", "-5.0"])

    def test_the_game_without_our_hooks(self):
        lines = [stamp(68000 + i) + FRAMES.format("NOT hooked (the game's own frames)") for i in range(6)]
        code, text = run({"run92": lines}, "run92")
        self.assertEqual(code, 0)
        self.assertIn("6 seconds, 120 frames, 20 a second", text)
        self.assertEqual(cells(text, "median, without our hold")[:2], ["11.0", "11.0"])
        self.assertIn("over 13.9 ms without our hold: 42 frames (35.0 %); the worst 20.0 ms -> steady 72: NO", text)
        self.assertIn("run92: no replay in this stretch", text)
        # Beside a run with the replay: what native stereo costs.
        _, text = run({"run92": lines, "run93": [x for i in range(6) for x in second(68000 + i, 40)]}, "run92", "run93")
        self.assertEqual(cells(text, "THE FRAME")[:3], ["50.0", "25.0", "-25.0"])

    def test_frames_lines_beside_the_replay(self):
        lines = [x for i in range(6) for x in second(68000 + i, 40) + [stamp(68000.2 + i) + FRAMES.format("hooked")]]
        _, text = run({"run90": lines}, "run90")
        self.assertEqual(cells(text, "slowest tenth from")[:2], ["19.0", "19.0"])
        self.assertIn("-> steady 72: NO", text)

    def test_an_old_run_without_either(self):
        lines = [stamp(68000 + i) + "pace: headset 120.0 Hz; game frames 60.0; held avg 0.00 ms (max 0.00)" for i in range(4)]
        self.assertIn("4 seconds, 240 frames, 60 a second", run({"run92": lines}, "run92")[1])

    def test_nothing_there(self):
        self.assertEqual(run({"run90": ["[18:00:00.000] loader: attached"]}, "run90")[0], 1)
        self.assertEqual(run({}, "nowhere.log")[0], 2)

    def test_the_words_of_the_log(self):
        """The words the tool looks for stand in the mod's own source: a changed line is noticed here."""
        def read(*path):
            with open(os.path.join(ROOT, *path), encoding="utf-8") as f:
                return f.read()

        replay = re.sub(r'"\s*\n\s*"', "", read("src", "render", "NsReplay.cpp"))
        for words in ("native: per second: %llu frames, replayed %llu (%llu with the right eye's constants)", "as the game waited for one %llu times",
                      "%llu descriptor tables", "native: cost: scan %.2f ms (%llu bytes, %llu candidates; fetch and sift %.2f + match %.2f",
                      "patch %.3f, restore %.3f, replay submit %.2f (prepare %.2f, the two eye copies %.2f", "the right eye's %.2f); total %.2f ms/frame",
                      "recording the mirrors %.2f ms/frame (%llu calls)", "%.0f constant buffers made and %.0f descriptors copied a frame",
                      "noting them took %.2f ms", "%zu slots in no heap"):
            self.assertIn(words, replay)
        self.assertIn('Log("frames: %s; native stereo %s"', read("src", "render", "FramePace.cpp"))
        self.assertIn("pace: %s", read("src", "render", "FramePace.cpp"))


if __name__ == "__main__":
    unittest.main()
