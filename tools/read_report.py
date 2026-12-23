"""Reads a tester's report (docs/CRASH-REPORT.md): unpacks it into a new folder and tells its story in about twenty lines.

    python -I tools/read_report.py <rubicon-report-...zip> [new folder]

Without a folder it makes one beside the zip, of the zip's name. The folder must not exist yet.

The zip comes from a stranger. So: only the names the launcher gives (never a path of the zip's own making), stored or deflated
entries only, limits on number and size, and what is unpacked is counted as it comes out, not by what the zip says of itself.
Nothing of it is run or opened by another program, and control characters are taken out of what is printed.
"""
import os
import re
import sys
import zipfile
import zlib

MOST_ZIP = 64 << 20       # GitHub takes 25 MB
MOST_FILES = 120
MOST_FILE = 48 << 20      # the launcher cuts a log at 21 MB
MOST_ALL = 160 << 20
NAMES = re.compile(r"(?:report\.txt|run\.txt|run-earlier-[0-9]\.txt|rubiconvr(?:\.[0-9]{1,2})?\.log|launcher\.(?:log|ini)|"
                   r"switches/rubiconvr_[a-z0-9_]{1,60}\.txt(?:\.off)?)", re.ASCII)
WARNS = re.compile(r"\b(?:FAILED|FATAL|REFUSED|FAULTED|PAUSED|STOPPED|REMOVED|GAVE UP|NO FRAME|RECURSION|DIFFER|IGNORED|NOT HOLDING|NOT READ|"
                   r"NOT MEASURING|did NOT|did not answer|could not|failed(?! 0\b))\b")
STAMP = re.compile(r"\[(\d\d:\d\d:\d\d\.\d{3})\] (.*)")


class Refused(Exception):
    pass


def clean(text, most=230):
    """For the console: no control characters (an escape can rewrite a terminal), no endless line."""
    text = "".join(c if c.isprintable() else "?" for c in text)
    return text if len(text) <= most else text[:most] + " ..."


def unpack(path, folder):
    """The zip's files as {name: text}, written below the new folder. Raises Refused."""
    if os.path.getsize(path) > MOST_ZIP:
        raise Refused("the zip is larger than %d MB" % (MOST_ZIP >> 20))
    files, skipped, total = {}, [], 0
    try:
        with zipfile.ZipFile(path) as z:
            entries = z.infolist()
            if len(entries) > MOST_FILES:
                raise Refused("%d files in it: no report of ours has so many" % len(entries))
            for e in entries:
                if not NAMES.fullmatch(e.filename) or e.filename in files:
                    skipped.append(e.filename)
                    continue
                if e.flag_bits & 1 or e.compress_type not in (zipfile.ZIP_STORED, zipfile.ZIP_DEFLATED):
                    raise Refused("%s is encrypted or packed in a way the launcher does not use" % e.filename)
                parts, size = [], 0
                with z.open(e) as f:
                    while part := f.read(1 << 16):
                        size += len(part)
                        total += len(part)
                        if size > MOST_FILE or total > MOST_ALL:
                            raise Refused("%s swells beyond the limit" % e.filename)
                        parts.append(part)
                files[e.filename] = b"".join(parts)
    except (zipfile.BadZipFile, zlib.error, EOFError, OSError, NotImplementedError, RuntimeError, ValueError) as error:
        raise Refused("the zip is broken: %s" % clean(str(error)))
    if not files:
        raise Refused("nothing of ours is in it")
    os.mkdir(folder)  # fails if it is there
    for name, data in files.items():
        to = os.path.join(folder, *name.split("/"))
        if "/" in name:
            os.makedirs(os.path.dirname(to), exist_ok=True)
        with open(to, "xb") as f:
            f.write(data)
    return {n: d.decode("utf-8", "replace") for n, d in files.items()}, skipped


def values(text):
    out = {}
    for line in text.split("--- the log's last lines")[0].splitlines():
        name, colon, value = line.partition(": ")
        if colon:
            out.setdefault(name, value)
    return out


def last_lines(run, log):
    """The log's last lines: from the shared memory, which has a few more than the file after a crash."""
    ring = run.partition("--- the log's last lines")[2]
    text = ring if ring.count("\n") > 3 else log[-20000:]
    return [line for line in text.splitlines() if STAMP.match(line)]


def slowest(minute):
    """'60/14 58/20 0/0' (frames / the longest in ms, second by second, the end last): the worst second in words."""
    seconds = [(int(a), int(b)) for a, b in re.findall(r"\b(\d{1,6})/(\d{1,9})\b", minute, re.ASCII)]
    if not seconds:
        return "unknown"
    i = min(range(len(seconds)), key=lambda k: (seconds[k][0], -seconds[k][1]))
    frames = sorted(s[0] for s in seconds)
    return "%d frames, the longest %d ms, %d s before the end (usual: %d a second)" % (
        seconds[i][0], seconds[i][1], len(seconds) - 1 - i, frames[len(frames) // 2])


def warnings(logs):
    """Every warning once: numbers apart, the same line is the same warning."""
    seen = {}
    for name, text in logs:
        for line in text.splitlines():
            if not WARNS.search(line):
                continue
            m = STAMP.match(line)
            when, what = (m.group(1), m.group(2)) if m else ("", line)
            shape = (name, re.sub(r"[0-9A-Fa-f]*\d[0-9A-Fa-f]*", "#", what)[:120])
            first = seen.setdefault(shape, [0, when, when, what])
            first[0] += 1
            first[2] = when
    return [(name, count, first, last, what) for (name, _), (count, first, last, what) in seen.items()]


def story(files, skipped):
    run, log = files.get("run.txt", ""), files.get("rubiconvr.log", "")
    r, s = values(run), values(files.get("report.txt", ""))
    out = []

    def say(name, *what):
        text = ", ".join(w for w in what if w)
        out.append("%-13s %s" % (name, clean(text or "unknown")))

    say("ended", r.get("says") or s.get("last run", ""), "verdict " + r["verdict"] if "verdict" in r else "")
    say("when", r.get("started", ""), "ran " + r["seconds"] + " s" if "seconds" in r else "", "from " + r["from"] if "from" in r else "")
    say("exit code", r.get("exit code", ""), "asked to close: " + r["asked to close"] if "asked to close" in r else "",
        "left in order: " + r["left in order"] if "left in order" in r else "")
    if "Windows' entry" in r:
        say("Windows says", r["Windows' entry"])
    if "graphics card gave up" in r or "graphics driver restarts" in r:
        say("graphics card", "GAVE UP " + r.get("graphics card gave up", ""), "driver restarts: " + r.get("graphics driver restarts", "0"))
    say("versions", "mod " + (r.get("mod") or s.get("mod", "?")), "game " + s.get("game", "?"), "launcher " + s.get("launcher", "?"))
    say("PC", "Windows " + s.get("Windows", "?"), s.get("Graphics card", ""), s.get("Processor", ""), s.get("Memory", ""))
    say("headset", s.get("headset", ""), r.get("headset", ""))
    if "last step" in r:
        say("last step", r["last step"], "in " + r.get("situation", "?"), "last frame " + r.get("last frame before the end", "?"),
            "right eye " + r.get("right eye", "?"), "headset's thread in " + r.get("headset's step", "?"))
    say("slowest", slowest(r.get("last minute", "")))
    gaps = [r[k] for k in r if k.startswith("no picture ")]
    if gaps:
        say("no picture", str(len(gaps)) + " times", "; ".join(gaps[:3]))
    switches = sorted(n[9:] for n in files if n.startswith("switches/"))
    say("switches", "%d files" % len(switches), "off by hand: " + " ".join(n for n in switches if n.endswith(".off")) if any(n.endswith(".off") for n in switches) else "")
    for n in sorted(files):
        if n.startswith("run-earlier-"):
            e = values(files[n])
            say("before that", e.get("started", ""), e.get("says", ""))
    last = last_lines(run, log)
    out.append("the last lines of the log:")
    out += ["  " + clean(line) for line in last[-4:]] or ["  none"]
    found = warnings([(n, files[n]) for n in ("rubiconvr.log", "launcher.log") if n in files])
    out.append("warnings: %d kinds" % len(found))
    for name, count, first, until, what in found[:60]:
        out.append("  %s%s%s  %s" % ("launcher " if name == "launcher.log" else "", first, " to %s, %d times" % (until, count) if count > 1 else "", clean(what, 170)))
    if len(found) > 60:
        out.append("  and %d more" % (len(found) - 60))
    if skipped:
        out.append("NOT OURS, left in the zip: " + clean(", ".join(skipped[:8])))
    return out


def main(argv):
    if not 2 <= len(argv) <= 3:
        print(__doc__.strip())
        return 2
    folder = argv[2] if len(argv) == 3 else os.path.splitext(os.path.abspath(argv[1]))[0]
    if os.path.exists(folder):
        print("there is already something at %s: name a new folder" % folder)
        return 2
    try:
        files, skipped = unpack(argv[1], folder)
    except (Refused, OSError) as error:
        print("REFUSED: %s" % error)
        return 1
    sys.stdout.reconfigure(errors="replace")
    print("\n".join(story(files, skipped)))
    print("unpacked into " + folder)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
