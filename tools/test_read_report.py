"""Tests tools/read_report.py: a report as the launcher makes it, and zips a stranger could send. Run:
    python tools/test_read_report.py
"""
import importlib.util
import io
import os
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
SCRIPT = os.path.join(HERE, "read_report.py")
spec = importlib.util.spec_from_file_location("read_report", SCRIPT)
rr = importlib.util.module_from_spec(spec)
spec.loader.exec_module(rr)

RUN = """rubicon run 1\r
verdict: crashed\r
bad: yes\r
says: The game crashed after 12 minutes.\r
started: 2026-12-22 18:58:17\r
seconds: 720.4\r
from: the window\r
mod: 0.0.1 (abc1234)\r
exit code: 0xC0000005, access violation\r
Windows' entry: d3d12core.dll, version 10.0.1.2, at +0x1fcb2, code 0xc0000005\r
last frame before the end: 0.1 s, it took 13.9 ms\r
last step: the right eye\r
situation: play\r
headset: focused, 900 frames sent, 899 with a picture\r
asked to close: no\r
left in order: no\r
no picture 1: 3.1 s, 40.0 s after the start, in the game, loading\r
last minute: 72/14 71/15 31/210 72/14\r
--- the log's last lines\r
[19:10:17.100] a: one\r
[19:10:17.200] b: two\r
[19:10:17.300] c: three\r
[19:10:17.400] d: \x1b[2Jfour\r
"""
LOG = "[18:58:18.000] hooks: FAILED to hook x at 00AB\r\n[18:58:19.000] hooks: FAILED to hook x at 00CD\r\n[18:58:20.000] fine: all well\r\n"
REPORT = "Rubicon Eyes, a tester's report\r\n\r\ngame: 1.9.0.0\r\nWindows: build 26300.1 25H2\r\nGraphics card: Test card\r\nheadset: VirtualDesktopXR 1.0.9, headset Quest 3\r\n"


class ReadReport(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.n = 0

    def tearDown(self):
        self.temp.cleanup()

    def zip(self, files, method=zipfile.ZIP_DEFLATED):
        self.n += 1
        path = os.path.join(self.temp.name, "r%d.zip" % self.n)
        with zipfile.ZipFile(path, "w", method) as z:
            for name, data in files:
                z.writestr(zipfile.ZipInfo(name), data, method)
        return path

    def read(self, path):
        folder = os.path.join(self.temp.name, "out%d" % self.n)
        done = subprocess.run([sys.executable, "-I", SCRIPT, path, folder], capture_output=True, timeout=120)
        return done.returncode, done.stdout.decode("utf-8", "replace") + done.stderr.decode("utf-8", "replace"), folder

    def test_story(self):
        code, text, folder = self.read(self.zip([("report.txt", REPORT), ("run.txt", RUN), ("rubiconvr.log", LOG), ("switches/rubiconvr_hud.txt.off", "x")]))
        self.assertEqual(code, 0, text)
        for want in ("The game crashed after 12 minutes.", "d3d12core.dll", "access violation", "game 1.9.0.0", "Test card", "Quest 3", "the right eye",
                     "31 frames, the longest 210 ms, 1 s before the end (usual: 72 a second)", "off by hand: rubiconvr_hud.txt.off", "[19:10:17.300] c: three",
                     "warnings: 1 kinds", "2 times", "3.1 s, 40.0 s after"):
            self.assertIn(want, text)
        self.assertNotIn("\x1b", text)
        self.assertLessEqual(len(text.splitlines()), 26, text)
        with open(os.path.join(folder, "rubiconvr.log"), "rb") as f:
            self.assertEqual(f.read(), LOG.encode())

    def test_odd_names_stay_in_the_zip(self):
        odd = ["../evil.txt", "/abs.txt", "C:\\x.txt", "switches/../../evil.txt", "run.txt:stream", "evil.exe", "switches/", "CON", "RUN.TXT", "run.txt\n",
               "switches/rubiconvr_\u0661.txt"]
        code, text, folder = self.read(self.zip([("run.txt", RUN)] + [(n, "x") for n in odd]))
        self.assertEqual(code, 0, text)
        self.assertIn("NOT OURS", text)
        self.assertEqual(os.listdir(folder), ["run.txt"])
        self.assertFalse([n for n in os.listdir(self.temp.name) if "evil" in n])

    def test_twice_the_same_name(self):
        import warnings
        with warnings.catch_warnings():
            warnings.simplefilter("ignore")
            code, text, folder = self.read(self.zip([("run.txt", RUN), ("run.txt", "other")]))
        self.assertEqual(code, 0, text)
        with open(os.path.join(folder, "run.txt"), "rb") as f:
            self.assertEqual(f.read(), RUN.encode())

    def refused(self, path, why):
        code, text, folder = self.read(path)
        self.assertEqual(code, 1, text)
        self.assertIn(why, text)
        self.assertNotIn("Traceback", text)
        self.assertFalse(os.path.exists(folder))

    def test_a_bomb(self):
        self.refused(self.zip([("rubiconvr.log", b"\0" * (rr.MOST_FILE + 1))]), "swells")

    def test_a_bomb_that_lies_about_its_size(self):
        path = self.zip([("rubiconvr.log", b"\0" * (rr.MOST_FILE + 1))])
        with open(path, "rb") as f:
            data = bytearray(f.read())
        at = data.rfind(b"PK\1\2")
        data[at + 24:at + 28] = struct.pack("<I", 10)
        with open(path, "wb") as f:
            f.write(data)
        code, text, folder = self.read(path)
        self.assertEqual(code, 1, text)
        self.assertFalse(os.path.exists(folder))

    def test_too_many(self):
        self.refused(self.zip([("switches/rubiconvr_%d.txt" % i, "") for i in range(rr.MOST_FILES + 1)]), "so many")

    def test_other_packing(self):
        self.refused(self.zip([("run.txt", RUN)], zipfile.ZIP_LZMA), "packed in a way")

    def test_broken(self):
        path = self.zip([("run.txt", RUN)])
        with open(path, "rb") as f:
            data = f.read()
        for cut in (data[:40], data[:-10], b"", b"PK" * 50, data[:60] + b"\xff" * 20 + data[80:]):
            self.n += 1
            other = os.path.join(self.temp.name, "cut%d.zip" % self.n)
            with open(other, "wb") as f:
                f.write(cut)
            self.refused(other, "broken")

    def test_nothing_of_ours(self):
        self.refused(self.zip([("holiday.jpg", "x")]), "nothing of ours")

    def test_a_folder_that_is_there(self):
        path = self.zip([("run.txt", RUN)])
        done = subprocess.run([sys.executable, "-I", SCRIPT, path, self.temp.name], capture_output=True, timeout=60)
        self.assertEqual(done.returncode, 2)

    def test_empty_files(self):
        code, text, _ = self.read(self.zip([("run.txt", ""), ("rubiconvr.log", ""), ("report.txt", b"\xff\xfe\0")]))
        self.assertEqual(code, 0, text)


if __name__ == "__main__":
    unittest.main()
