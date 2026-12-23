#!/usr/bin/env python3
"""A mission's frame against its budget, from rubiconvr.log (docs/PERF-MISSION.md "The budget for 72 frames a second").

    python -I tools/mission_budget.py <rubiconvr.log> [from] [to]
    python -I tools/mission_budget.py <a.log> [from] [to] <b.log> [from] [to]     two runs
    python -I tools/mission_budget.py <a.log> <from> <to> <from> <to>             two stretches of one run
    python -I tools/mission_budget.py <a.log> [from] [to] --slotmap               its seconds with `slotmap old` against the others
    python -I tools/mission_budget.py <a.log> --list                              the run in steps of 10 s, to choose from

Times are the log's: 18:59:21. Without them a run with native stereo is cut to its mission (the longest stretch that binds
over 5,000 descriptor tables a frame); any other run is taken whole.

"now" is the slowest third of the seconds: the goal is a steady 72, so the slow places count and not the average. "all" is
every second. Every figure is an average of the log's own lines, one a second; "budget" is a target and not a measurement.
With two stretches the last lines compare only seconds that draw about as much (tables a frame within 7 %).
Standard library only.
"""
import argparse
import re
import statistics
import sys

GOAL_MS = 1000.0 / 72
MISSION_TABLES = 5000
STAMP = re.compile(r"\[(\d\d):(\d\d):(\d\d\.\d+)\] (.*)")
NUM = r"(-?[\d.]+)"

COST = {  # the line `native: cost:`, by what stands before each number
    "scan": rf"cost: scan {NUM} ms", "bytes": rf"\({NUM} bytes", "candidates": rf"{NUM} candidates",
    "fetch": rf"(?:fetch and sift|read) {NUM} \+", "match": rf"\+ match {NUM}", "patch": rf", patch {NUM}", "restore": rf"restore {NUM},",
    "submit": rf"replay submit {NUM}", "prepare": rf"\(prepare {NUM}", "copies": rf"two eye copies {NUM}",
    "left_wait": rf"left eye's GPU {NUM}", "right": rf"the right eye's {NUM}\)", "chain": rf"; total {NUM} ms/frame",
    "mirrors": rf"recording the mirrors {NUM} ms/frame", "calls": rf"ms/frame \({NUM} calls\)", "left_gpu": rf"the left eye's lists on the GPU {NUM}",
}
SLOTS = {"made": rf"{NUM} constant buffers made", "copied": rf"{NUM} descriptors copied", "noting": rf"noting them took {NUM} ms",
         "strays": rf"{NUM} slots in no heap"}
# "frames: 1.0 s, 38 frames; ms each: median ..; without our hold: median .., slowest tenth from .., worst ..; 38 over 13.9"
FRAMES = re.compile(rf"frames: {NUM} s, (\d+) frames; .*without our hold: median {NUM}, slowest tenth from {NUM}, worst {NUM}; (\d+) over .*"
                    r"native stereo (hooked|NOT hooked)")
LONG = re.compile(rf"long: a frame of {NUM} ms.*hold over {NUM},.*next Present {NUM}; the game waited {NUM} ms for a signal WE hold; {NUM} ms for the GPU")

# (what, key, budget, who)
CHAIN = (("prepare", "prepare", 0.8, "RECORD"), ("other submits, copies", "other", 0.7, "PIPE"), ("the scan", "scan", 1.5, "main"),
         ("the writes", "patch", 0.5, "STALL"), ("putting them back", "restore", 0.5, "STALL"), ("right eye's GPU", "right", 4.5, "GPU"),
         ("wake-ups, the rest", "wake", 0.5, ""), ("THE CHAIN", "chain", 9.0, ""), ("after the chain", "tail", GOAL_MS - 9.0, "the game"))


def seconds_of(text):
    m = re.fullmatch(r"(\d\d?):(\d\d)(?::(\d\d(?:\.\d+)?))?", text)
    return int(m[1]) * 3600 + int(m[2]) * 60 + float(m[3] or 0) if m else None


def clock(t):
    t = int(t) % 86400
    return f"{t // 3600:02}:{t // 60 % 60:02}:{t % 60:02}"


def read(lines):
    """One dict for each second the log describes, in order."""
    rows, others, now, day = [], [], None, 0

    def numbers(table, text):
        found = {k: re.search(p, text) for k, p in table.items()}
        return {k: float(m[1]) for k, m in found.items() if m}

    before = None
    for line in lines:
        m = STAMP.match(line)
        if not m:
            continue
        t = int(m[1]) * 3600 + int(m[2]) * 60 + float(m[3]) + day
        if before is not None and t < before - 43200:  # past midnight
            day += 86400
            t += 86400
        before, text = t, m[4]
        if text.startswith("native: per second: ") and " frames, replayed " in text:
            now = {"t": t, "n": float(re.search(r"second: (\d+) frames", text)[1]), "eyes": float(re.search(r"\((\d+) with the right", text)[1])}
            caught = re.search(r"waited for one (\d+) times", text)
            now["caught"] = float(caught[1]) if caught else 0.0
            rows.append(now)
        elif now and text.startswith("native: per second: descriptors"):
            now.update(numbers(SLOTS, text), old="slotmap OLD" in text)
        elif now and "descriptor tables" in text and "bound by address" in text:
            now["tables"] = float(re.search(r"(\d+) descriptor tables", text)[1]) / max(now["n"], 1)
        elif now and text.startswith("native: cost: scan"):
            now.update(numbers(COST, text))
        elif text.startswith("frames: "):
            f = FRAMES.match(text)
            if f:
                others.append({"t": t, "sec": float(f[1]), "n": float(f[2]), "median": float(f[3]), "tenth": float(f[4]), "worst": float(f[5]),
                               "over": float(f[6]), "alone": f[7] != "hooked"})
        elif text.startswith("pace: headset") and "game frames" in text:
            others.append({"t": t, "pace": float(re.search(rf"game frames {NUM}", text)[1])})
        elif text.startswith("long: a frame of"):
            f = LONG.match(text)
            if f:
                length, hold, waited = float(f[1]), float(f[2]), float(f[4]) + float(f[5])
                others.append({"t": t, "long": length, "tail": length - hold - waited})
    return rows, others


def seconds(rows, others):
    """The rows with what other lines say about the same second; rows of the `frames:` or `pace:` lines alone if there is no replay."""
    frames, paces = [o for o in others if "median" in o], [o for o in others if "pace" in o]
    if not rows:
        if frames:
            return [dict(f, n=f["n"] / f["sec"], frame=f["sec"] * 1000 / f["n"], per="frames") for f in frames]
        return [{"t": p["t"], "n": p["pace"], "frame": 1000 / p["pace"], "per": "pace"} for p in paces if p["pace"] > 0]
    longs = [o for o in others if "long" in o]
    out = []
    for i, r in enumerate(rows):
        if not r["n"]:
            continue
        r = dict(r, frame=1000 / r["n"], per="native")
        since = max(rows[i - 1]["t"] if i else r["t"] - 1, r["t"] - 1.5)
        near = min(frames, key=lambda f: abs(f["t"] - r["t"]), default=None)
        if near and abs(near["t"] - r["t"]) <= 0.7 and near["sec"] < 2:
            r.update({k: near[k] for k in ("median", "tenth", "worst", "over")}, frame=near["sec"] * 1000 / near["n"])
        mine = [o for o in longs if since < o["t"] <= r["t"]]
        if mine:
            r["tail"] = statistics.median(o["tail"] for o in mine)
            r.setdefault("worst", max(o["long"] for o in mine))
        if "chain" in r:
            r["other"] = r["submit"] - r["prepare"]
            r["wake"] = r["chain"] - sum(r.get(k, 0) for k in ("submit", "scan", "patch", "restore", "left_wait", "right"))
        out.append(r)
    return out


def cut(rows, start, end):
    if start is not None:
        past = 86400 if rows and start < rows[0]["t"] - 43200 else 0
        end = end if end is not None else start + 86400
        return [r for r in rows if start + past <= r["t"] - 0.5 and r["t"] - 1 <= end + past]
    # The longest stretch that draws a mission, a second or two of something else in it allowed (not its loading screen).
    best, run = [], []
    for r in rows:
        if r.get("tables", 0) < MISSION_TABLES or r["n"] < 15:
            continue
        run = run + [r] if run and r["t"] - run[-1]["t"] <= 3.5 else [r]
        best = max(best, run, key=len)
    return best or rows


def mean(rows, key):
    got = [r[key] for r in rows if r.get(key) is not None]
    return sum(got) / len(got) if got else None


def slowest(rows):
    return sorted(rows, key=lambda r: -r["frame"])[:max(1, (len(rows) + 2) // 3)]


def fmt(v, digits=1):
    return "-" if v is None else f"{v:.{digits}f}"


def table(head, body, out):
    wide = [max(len(str(r[i])) for r in [head] + body) for i in range(len(head))]
    for r in [head] + body:
        out("  " + "  ".join(str(c).ljust(w) if i == 0 or i == len(head) - 1 and not str(c)[:1].isdigit() else str(c).rjust(w)
                             for i, (c, w) in enumerate(zip(r, wide))).rstrip())


def describe(name, rows, out):
    worst = [r["worst"] for r in rows if "worst" in r]
    frames = sum(r["n"] for r in rows)
    line = f"{name}: {clock(rows[0]['t'] - 1)} to {clock(rows[-1]['t'])}, {len(rows)} seconds, {frames:.0f} frames, {1000 / mean(rows, 'frame'):.0f} a second"
    out(line + (f", {mean(rows, 'tables'):.0f} tables a frame" if mean(rows, "tables") else ""))
    over = [r for r in rows if "over" in r]
    if over:
        late, n = sum(r["over"] for r in over), sum(r["n"] * (r["sec"] if r["per"] == "frames" else 1) for r in [dict({"sec": 1}, **r) for r in over])
        out(f"  over {GOAL_MS:.1f} ms without our hold: {late:.0f} frames ({100 * late / n:.1f} %); the worst {max(worst):.1f} ms"
            f" -> steady 72: {'yes' if late <= n / 100 else 'NO'} (yes: 1 in 100 at most)")
    else:
        slow = sum(r["frame"] > GOAL_MS for r in rows)
        out(f"  seconds under 72 frames: {slow} of {len(rows)}" + (f"; the longest frame logged {max(worst):.1f} ms" if worst else "") +
            " (no `frames:` lines: single frames are not all known)")


def report(stretches, out=print):
    for name, rows in stretches:
        describe(name, rows, out)
    slow = [slowest(rows) for _, rows in stretches]
    names = [name for name, _ in stretches]
    two = len(stretches) == 2
    head = ["", *(["now", "all"] if not two else [n[:14] for n in names] + ["change"]), "budget", "over", "who"]

    def line(what, key, budget, who, digits=1):
        a = [mean(s, key) for s in slow]
        if all(v is None for v in a):
            return None
        last = a[-1]
        mid = [fmt(a[0], digits), fmt(mean(stretches[0][1], key), digits)] if not two else \
            [fmt(a[0], digits), fmt(a[1], digits), "-" if None in a else f"{a[1] - a[0]:+.{digits}f}"]
        over = "" if budget is None or last is None else ("ok" if last <= budget + 0.05 else f"+{last - budget:.1f}")
        return [what, *mid, fmt(budget), over, who]

    out("")
    out("  ms a frame" + (", the slowest third of the seconds (now) and all" if not two else ", the slowest third of the seconds of each"))
    body = [line("THE FRAME", "frame", GOAL_MS, "")]
    body += [line("  median, without our hold", "median", GOAL_MS, ""), line("  slowest tenth from", "tenth", GOAL_MS, "")]
    body += [line(*row) for row in CHAIN]
    body += [line("left eye's lists, GPU", "left_gpu", 6.0, "GPU")]
    body += [line("noting descriptors, all threads", "noting", None, "PIPE", 2), line("the mirrors, all threads", "mirrors", None, "RECORD")]
    table(head, [b for b in body if b], out)
    counts = [line("tables bound", "tables", None, "", 0), line("descriptors made + copied", "descs", None, "", 0), line("mirrored calls", "calls", None, "", 0),
              line("candidates of the scan", "candidates", None, "", 0), line("KB scanned", "kb", None, "", 0),
              line("frames a second caught by our hold", "caught", None, "")]
    counts = [c for c in counts if c]
    if counts:
        out("")
        out("  a frame, the same seconds")
        table(head[:-3], [c[:-3] for c in counts], out)
    for (name, rows), s in zip(stretches, slow):
        if any(r.get("alone") for r in rows) or rows[0]["per"] != "native":
            out(f"  {name}: no replay in this stretch, so its frame is the game's own with what else of the mod is on. The budget leaves the game 12.6.")
        elif mean(s, "strays"):
            out(f"  {name}: {mean(s, 'strays'):.0f} descriptor slots in no heap we saw made: those still go the slow way")
    if two:
        matched(stretches, out)


def matched(stretches, out):
    (na, a), (nb, b) = stretches
    pairs = []
    for r in b:
        like = [q["frame"] for q in a if q.get("tables") and r.get("tables") and abs(q["tables"] - r["tables"]) <= 0.07 * r["tables"]]
        if like:
            pairs.append(r["frame"] - statistics.mean(like))
    out("")
    if len(pairs) >= 3:
        spread = statistics.stdev(pairs) / len(pairs) ** 0.5
        sure = abs(statistics.mean(pairs)) > 2 * spread
        out(f"  Where both draw about as much ({len(pairs)} seconds of {nb} beside {na}): a frame is {statistics.mean(pairs):+.1f} ms "
            f"(+-{2 * spread:.1f}){'' if sure else ': no difference that can be told from chance'}")
    elif mean(a, "tables") and mean(b, "tables"):
        out("  No seconds that draw about as much in both: the change may be the place and not the mod")
    else:
        d = mean(b, "frame") - mean(a, "frame")
        out(f"  All seconds: a frame is {d:+.1f} ms in {nb} (what each of them draws is not known: compare the same place)")


def listing(rows, out=print):
    body, start = [], 0
    while start < len(rows):
        end = start
        while end < len(rows) and rows[end]["t"] < rows[start]["t"] + 10:
            end += 1
        part = rows[start:end]
        start = end
        body.append([clock(part[0]["t"] - 1), fmt(1000 / mean(part, "frame"), 0), fmt(mean(part, "tables"), 0), fmt(mean(part, "chain")),
                     "slotmap old" if any(r.get("old") for r in part) else ""])
    table(["from", "fps", "tables", "chain", ""], body, out)


def main(argv=None, out=print):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0], usage=__doc__[__doc__.index("    python"):__doc__.index("Times are")])
    ap.add_argument("what", nargs="+", help="logs and times")
    ap.add_argument("--slotmap", action="store_true")
    ap.add_argument("--list", action="store_true")
    a = ap.parse_args(argv)
    asked, log, times = [], None, []
    for w in a.what + [None]:
        t = seconds_of(w) if w else None
        if t is not None:
            times.append(t)
            continue
        if log:
            for i in range(0, max(len(times), 1), 2):
                asked.append((log, *(times[i:i + 2] + [None, None])[:2]))
        elif times:
            ap.error("name the log first, then the times")
        log, times = w, []
    known, stretches = {}, []
    for path, start, end in asked:
        if path not in known:
            try:
                with open(path, encoding="utf-8", errors="replace") as f:
                    known[path] = seconds(*read(f))
            except OSError as e:
                out(f"{path}: {e.strerror}")
                return 2
        rows = known[path] if a.list and start is None else cut(known[path], start, end)
        folder = re.split(r"[\\/]", path)
        name = folder[-2] if len(folder) > 1 and folder[-1].lower() == "rubiconvr.log" else folder[-1]
        if not rows:
            out(f"{name}: no second of the game in that stretch")
            return 1
        for r in rows:
            if "made" in r:
                r["descs"] = r["made"] + r["copied"]
            if "bytes" in r:
                r["kb"] = r["bytes"] / 1024
        if a.list:
            listing(rows, out)
        else:
            stretches.append((name, rows))
    if a.list:
        return 0
    if a.slotmap:
        rows = stretches[0][1]
        stretches = [("slotmap old", [r for r in rows if r.get("old")]), ("slotmap new", [r for r in rows if r.get("old") is False])]
        if not all(rows for _, rows in stretches):
            out("--slotmap: this stretch does not have both (`slotmap old` in rubiconvr_native.txt for a while, then without it)")
            return 1
    if len(stretches) > 2:
        ap.error("two stretches at most")
    if len(stretches) == 2 and stretches[0][0] == stretches[1][0]:
        stretches = [(clock(rows[0]["t"] - 1), rows) for _, rows in stretches]
    report(stretches, out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
