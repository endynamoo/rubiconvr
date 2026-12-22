#!/usr/bin/env python3
"""Reads rubiconvr_cam_trace.csv (the camera trace, docs/CAM-TRACE.md; src/camtrace/CamTrace.h) and says
what the camera did frame by frame: which series reverses (a ping-pong), where the camera sits against
the AC over time (a drift: "the camera disconnects"), what frequency the wobble has (a walk-cycle bob
shows at 1-3 Hz, a frame-phase error at half the frame rate), which input it comes with, and a verdict.

    python -I tools/cam_trace_report.py <rubiconvr_cam_trace.csv> [--cam N] [--reversal-mm X]
                                        [--smooth-seconds S]

Standard library only. The statistics are the ones the mod logs ("cam trace:" lines): for a series p,
    step_i = p[i+1] - p[i]
    kink_i = p[i] - (p[i-1] + p[i+1]) / 2
    a reversal: two kinks in a row that oppose, each by more than the threshold along the other.
"""
import argparse
import csv
import math
import sys

COLUMNS = (
    "seq,t_us,present,cam,source,flags,game_write,wrote,have_anchor,from_pose,kicked,kick_timeout,wait_us,"
    "anchor_held,rig_ok,gate_on,have_head,room_on,stereo,native,view_yaw_lock,body_facing,ac_state,"
    "game_x,game_y,game_z,game_fx,game_fy,game_fz,ours_x,ours_y,ours_z,ours_fx,ours_fy,ours_fz,"
    "bone_x,bone_y,bone_z,ac_x,ac_y,ac_z,raw_bone_x,raw_bone_y,raw_bone_z,raw_ac_x,raw_ac_y,raw_ac_z,"
    "rig_x,rig_y,rig_z,rig_off_x,rig_off_y,rig_off_z,anchor_seq,anchor_kick,anchor_age_us,"
    "head_x,head_y,head_z,head_qx,head_qy,head_qz,head_qw,head_yaw_deg,head_frame,base_yaw_deg,"
    "step_x,step_y,step_z,lock_state,lock_base_deg,mech_yaw_deg,lock_inject,lock_head_deg,"
    "room_x,room_y,room_z,eye,eye_shift,game_fov"
).split(",")

BOB_MM = 5.0        # a wobble under this (between 0.5 Hz and a quarter of the frame rate) is not reported
DRIFT_M = 0.05      # a distance whose one-second mean moves more than this "disconnects"
CARRIER_SHARE = 0.3  # an input carries the camera's wobble with at least this share of its size ...
CARRIER_R = 0.5      # ... and this correlation


# ---- Vectors and series ----------------------------------------------------------------------------------

def sub(a, b):
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def add(a, b):
    return (a[0] + b[0], a[1] + b[1], a[2] + b[2])


def dot(a, b):
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def length(a):
    return math.sqrt(dot(a, a))


def unwrap(deg):
    """Degrees with the +-180 wrap taken out, as a series in x."""
    out, turns, last = [], 0.0, 0.0
    for i, d in enumerate(deg):
        if i:
            if d - last > 180.0:
                turns -= 360.0
            elif d - last < -180.0:
                turns += 360.0
        last = d
        out.append((d + turns, 0.0, 0.0))
    return out


def kinks(p):
    """kink_i for i = 1 .. n-2."""
    return [sub(p[i], tuple(0.5 * (p[i - 1][k] + p[i + 1][k]) for k in range(3))) for i in range(1, len(p) - 1)]


def analyze_series(p, seconds, threshold):
    """The mod's Analyze (CamTrace.h): steps, kinks, reversals, the extent."""
    s = {"frames": len(p), "step_min": 0.0, "step_avg": 0.0, "step_max": 0.0, "kink_max": 0.0, "kink_rms": 0.0,
         "reversals": 0, "reversals_per_second": 0.0, "extent": 0.0}
    if not p:
        return s
    lo = tuple(min(v[k] for v in p) for k in range(3))
    hi = tuple(max(v[k] for v in p) for k in range(3))
    s["extent"] = length(sub(hi, lo))
    if len(p) < 2:
        return s
    steps = [length(sub(p[i + 1], p[i])) for i in range(len(p) - 1)]
    s["step_min"], s["step_max"], s["step_avg"] = min(steps), max(steps), sum(steps) / len(steps)
    if len(p) < 3:
        return s
    ks = kinks(p)
    lens = [length(k) for k in ks]
    s["kink_max"] = max(lens)
    s["kink_rms"] = math.sqrt(sum(l * l for l in lens) / len(lens))
    for i in range(1, len(ks)):
        against = -dot(ks[i], ks[i - 1])
        if against > 0 and against > threshold * max(lens[i], lens[i - 1]):
            s["reversals"] += 1
    if seconds > 0:
        s["reversals_per_second"] = s["reversals"] / seconds
    return s


def smooth_residual(p, half):
    """p minus a smooth fit: a quadratic fitted to the 2*half+1 samples around each one (by index), in
    O(n) with prefix sums. Returns the residuals of samples half .. n-1-half (the ends have no full
    window). A path's speed and acceleration go; a wobble faster than about 1 / window stays."""
    n = len(p)
    if half < 2 or n < 2 * half + 1:
        return []
    m = float(half)
    width = 2 * half + 1
    # The fitted value at the centre: (S0 * (3m^2 + 3m - 1) - 5 * S2) * 3 / ((2m - 1)(2m + 1)(2m + 3)),
    # S0 the window's sum, S2 its sum of j^2 x (j the offset from the centre).
    scale = 3.0 / ((2 * m - 1) * (2 * m + 1) * (2 * m + 3))
    a = 3 * m * m + 3 * m - 1
    out = [[0.0, 0.0, 0.0] for _ in range(n - 2 * half)]
    for k in range(3):
        mean = sum(v[k] for v in p) / n
        p0, p1, p2 = [0.0], [0.0], [0.0]
        for i, v in enumerate(p):
            x = v[k] - mean
            p0.append(p0[-1] + x)
            p1.append(p1[-1] + i * x)
            p2.append(p2[-1] + i * i * x)
        for i in range(half, n - half):
            lo, hi = i - half, i - half + width
            s0 = p0[hi] - p0[lo]
            s1 = p1[hi] - p1[lo]
            s2 = (p2[hi] - p2[lo]) - 2 * i * s1 + i * i * s0
            out[i - half][k] = (p[i][k] - mean) - scale * (a * s0 - 5 * s2)
    return [tuple(v) for v in out]


def amplitude_at(res, times, hz):
    """The size of the `hz` wave in the residuals (its amplitude, the axes combined)."""
    n = len(res)
    if n < 4:
        return 0.0
    w = 2 * math.pi * hz
    c = [math.cos(w * t) for t in times]
    s = [math.sin(w * t) for t in times]
    total = 0.0
    for k in range(3):
        x = [v[k] for v in res]
        mean = sum(x) / n
        re = sum((xi - mean) * ci for xi, ci in zip(x, c))
        im = sum((xi - mean) * si for xi, si in zip(x, s))
        total += re * re + im * im
    return 2.0 * math.sqrt(total) / n


def alternation(res):
    """The size of the every-other-frame alternation (+a, -a, +a ...) in the residuals: half the frame rate."""
    n = len(res)
    if n < 4:
        return 0.0
    total = 0.0
    for k in range(3):
        acc = sum(v[k] if i % 2 == 0 else -v[k] for i, v in enumerate(res))
        total += (acc / n) ** 2
    return math.sqrt(total)


def spectrum_peak(res, times, fps):
    """(hz, amplitude) of the largest wave between 0.5 Hz and 0.45 of the frame rate."""
    if len(res) < 8 or fps <= 2:
        return (0.0, 0.0)
    top = 0.45 * fps
    freqs, f = [], 0.5
    while f <= top:
        freqs.append(f)
        f += 0.1 if f < 6.0 else 0.5
    best = (0.0, 0.0)
    for f in freqs:
        a = amplitude_at(res, times, f)
        if a > best[1]:
            best = (f, a)
    return best


def correlation(a, b, lags=(0,)):
    """The largest (by size) normalised correlation of two vector series over the lags (b later by lag)."""
    best = (0.0, 0)
    for lag in lags:
        if lag >= 0:
            x, y = a[:len(a) - lag] if lag else a, b[lag:]
        else:
            x, y = a[-lag:], b[:len(b) + lag]
        n = min(len(x), len(y))
        if n < 4:
            continue
        x, y = x[:n], y[:n]
        mx = tuple(sum(v[k] for v in x) / n for k in range(3))
        my = tuple(sum(v[k] for v in y) / n for k in range(3))
        sxy = sxx = syy = 0.0
        for u, v in zip(x, y):
            du, dv = sub(u, mx), sub(v, my)
            sxy += dot(du, dv)
            sxx += dot(du, du)
            syy += dot(dv, dv)
        r = sxy / math.sqrt(sxx * syy) if sxx > 1e-18 and syy > 1e-18 else 0.0
        if abs(r) > abs(best[0]):
            best = (r, lag)
    return best


def fit_line(y, x):
    """y = a + b x by least squares: (a, b, the rms left, the largest left, what is left)."""
    n = len(y)
    mx, my = sum(x) / n, sum(y) / n
    sxx = sum((v - mx) ** 2 for v in x)
    b = sum((u - mx) * (v - my) for u, v in zip(x, y)) / sxx if sxx > 1e-9 else 0.0
    a = my - b * mx
    left = [v - (a + b * u) for u, v in zip(x, y)]
    rms = math.sqrt(sum(v * v for v in left) / n)
    return a, b, rms, max(abs(v) for v in left), left


def quarters(values):
    """The mean of the first and of the last quarter (how a value moved over the window)."""
    q = max(1, len(values) // 4)
    return sum(values[:q]) / q, sum(values[-q:]) / q


def slow_range(values, chunk):
    """How far the value's slow part moved: the spread of its means over stretches of `chunk` samples (a
    second): an every-other-frame alternation or a 2 Hz swing averages out, a drift does not."""
    chunk = max(1, chunk)
    means = [sum(values[i:i + chunk]) / len(values[i:i + chunk]) for i in range(0, len(values), chunk)
             if len(values[i:i + chunk]) * 2 >= chunk]
    return max(means) - min(means) if means else 0.0


# ---- The trace --------------------------------------------------------------------------------------------

def load(path):
    with open(path, newline="") as f:
        reader = csv.DictReader(f)
        missing = [c for c in COLUMNS if c not in (reader.fieldnames or [])]
        if missing:
            raise ValueError("not a camera trace: no column " + ", ".join(missing[:5]))
        return [{k: float(v) for k, v in row.items() if k in COLUMNS_SET} for row in reader]


COLUMNS_SET = frozenset(COLUMNS)


def v3(row, prefix):
    return (row[prefix + "_x"], row[prefix + "_y"], row[prefix + "_z"])


def pick_camera(rows):
    counts = {}
    for r in rows:
        if r["game_write"] and r["wrote"]:
            counts[int(r["cam"])] = counts.get(int(r["cam"]), 0) + 1
    return max(counts, key=lambda c: (counts[c], -c)) if counts else None


def analyze(rows, cam=None, reversal_mm=1.0, smooth_seconds=1.5):
    """Everything the report prints, as a dictionary (the tests read it)."""
    out = {"records": len(rows), "cam": None, "lines": [], "findings": [], "carriers": [], "stats": {}, "peaks": {}}
    say = out["lines"].append
    thr = reversal_mm / 1000.0
    if cam is None:
        cam = pick_camera(rows)
    out["cam"] = cam
    if cam is None:
        out["findings"].append("empty")
        out["verdict"] = ("No camera in this trace has both a game write and a write of ours: the head camera was not "
                          "on (or not in play) while it recorded. Record again in a sortie.")
        return out

    writes = [r for r in rows if int(r["cam"]) == cam and r["game_write"]]
    alternate = any(r["stereo"] and not r["native"] for r in writes)
    if alternate:
        writes = [r for r in writes if int(r["eye"]) == 0]
    frames = [r for r in writes if r["wrote"]]
    out["game_writes"] = len(writes)

    def most(flag):
        return bool(frames) and sum(1 for r in frames if r[flag]) * 2 >= len(frames)

    need = [f for f in ("have_anchor", "rig_ok", "have_head", "room_on") if most(f)]
    if "have_anchor" not in need and "rig_ok" in need:
        need.remove("rig_ok")
    kept = [r for r in frames if all(r[f] for f in need)]
    out["frames"] = len(kept)
    out["dropped"] = len(frames) - len(kept)
    if len(kept) < 16:
        out["findings"].append("empty")
        out["verdict"] = "Only %d frames with a write of ours on cam%d: too few to analyse." % (len(kept), cam)
        return out
    f = kept
    t = [r["t_us"] / 1e6 for r in f]
    seconds = t[-1] - t[0]
    dts = sorted(t[i + 1] - t[i] for i in range(len(t) - 1))
    fps = 1.0 / dts[len(dts) // 2] if dts[len(dts) // 2] > 0 else 0.0
    out["seconds"], out["fps"] = seconds, fps
    anchor, rig, head, room = ("have_anchor" in need), ("rig_ok" in need), ("have_head" in need), ("room_on" in need)

    same_present = sum(1 for i in range(1, len(writes)) if writes[i]["present"] == writes[i - 1]["present"])
    stale_head = sum(1 for i in range(1, len(f)) if head and f[i]["head_frame"] == f[i - 1]["head_frame"])
    stale_anchor = sum(1 for i in range(1, len(f)) if anchor and f[i]["anchor_seq"] == f[i - 1]["anchor_seq"])
    timeouts = sum(1 for r in f if r["kick_timeout"])
    held = sum(1 for r in f if r["anchor_held"])
    ages = [r["anchor_age_us"] for r in f if anchor and r["anchor_age_us"] >= 0]
    out.update(same_present=same_present, stale_head=stale_head, stale_anchor=stale_anchor, kick_timeouts=timeouts,
               held=held)
    say("cam%d: %d records in the file; %d game writes of this camera, ours written at %d, %d analysed (%d left out, "
        "without %s); %.2f s at %.1f frames a second%s" %
        (cam, len(rows), len(writes), len(frames), len(f), out["dropped"], "/".join(need) or "-", seconds, fps,
         " (alternate-eye stereo: the LEFT eye's frames only)" if alternate else ""))
    say("the frame's anchor: late (KickAndWait timed out) at %d, held (a failed read) at %d, the same read as the "
        "frame before at %d%s; the head pose the same as the frame before at %d; %d game writes in a Present that "
        "already had one; bone from the %s pose; room scale %s" %
        (timeouts, held, stale_anchor,
         "; age min/avg/max %.0f/%.0f/%.0f us" % (min(ages), sum(ages) / len(ages), max(ages)) if ages else "",
         stale_head, same_present, "moving" if most("from_pose") else "rest", "on" if room else "off"))
    gaps = sum(1 for d in dts if fps > 0 and d > 1.5 / fps)
    if gaps:
        say("%d frame gaps over 1.5 frames (the longest %.1f ms): a hitch there is the frame rate's, not the camera's"
            % (gaps, dts[-1] * 1000.0))

    # ---- The series ----
    S = {}      # name -> [(x, y, z)] one per analysed frame
    DEG = set()
    S["camera (ours)"] = [v3(r, "ours") for r in f]
    S["game camera"] = [v3(r, "game") for r in f]
    S["camera - game camera"] = [sub(a, b) for a, b in zip(S["camera (ours)"], S["game camera"])]
    if anchor:
        S["anchor bone"] = [v3(r, "bone") for r in f]
        S["acPos"] = [v3(r, "ac") for r in f]
        S["bone as read"] = [v3(r, "raw_bone") for r in f]
        S["PlayerIns+0x5F0"] = [v3(r, "raw_ac") for r in f]
        S["step ahead"] = [v3(r, "step") for r in f]
        S["acPos before the step"] = [sub(a, b) for a, b in zip(S["acPos"], S["step ahead"])]
        S["bone - +0x5F0 as read"] = [sub(a, b) for a, b in zip(S["bone as read"], S["PlayerIns+0x5F0"])]
        S["bone - acPos"] = [sub(a, b) for a, b in zip(S["anchor bone"], S["acPos"])]
        S["camera - acPos"] = [sub(a, b) for a, b in zip(S["camera (ours)"], S["acPos"])]
        S["camera - bone"] = [sub(a, b) for a, b in zip(S["camera (ours)"], S["anchor bone"])]
        S["game camera - acPos"] = [sub(a, b) for a, b in zip(S["game camera"], S["acPos"])]
    if rig:
        S["rig follow+0x160"] = [v3(r, "rig") for r in f]
        S["rig offset"] = [v3(r, "rig_off") for r in f]
        S["+0x5F0 - rig"] = [sub(a, b) for a, b in zip(S["PlayerIns+0x5F0"], S["rig follow+0x160"])]
        S["camera - rig"] = [sub(a, b) for a, b in zip(S["camera (ours)"], S["rig follow+0x160"])]
    if head:
        S["head"] = [v3(r, "head") for r in f]
        S["head yaw"] = unwrap([r["head_yaw_deg"] for r in f])
        DEG.add("head yaw")
    if room:
        S["room offset"] = [v3(r, "room") for r in f]
    S["camera yaw"] = unwrap([math.degrees(math.atan2(r["ours_fx"], r["ours_fz"])) for r in f])
    S["game camera yaw"] = unwrap([math.degrees(math.atan2(r["game_fx"], r["game_fz"])) for r in f])
    S["view base yaw"] = unwrap([r["base_yaw_deg"] for r in f])
    DEG.update(("camera yaw", "game camera yaw", "view base yaw"))
    if anchor:
        S["mech yaw"] = unwrap([r["mech_yaw_deg"] for r in f])
        DEG.add("mech yaw")
        if most("view_yaw_lock"):
            S["body lock base"] = unwrap([r["lock_base_deg"] for r in f])
            DEG.add("body lock base")

    say("")
    say("Frame to frame (a reversal: a kink over %.2f mm, or %.2f deg for a yaw):" % (reversal_mm, reversal_mm * 0.1))
    say("  %-24s %9s %9s %9s %9s %9s %6s %7s %10s" %
        ("series", "step min", "avg", "max", "kink max", "rms", "rev", "rev/s", "within"))
    for name, p in S.items():
        deg = name in DEG
        st = analyze_series(p, seconds, thr * 100.0 if deg else thr)
        out["stats"][name] = st
        k = 1.0 if deg else 1000.0
        say("  %-24s %9.2f %9.2f %9.2f %9.2f %9.2f %6d %7.1f %8.3f %s" %
            (name, st["step_min"] * k, st["step_avg"] * k, st["step_max"] * k, st["kink_max"] * k, st["kink_rms"] * k,
             st["reversals"], st["reversals_per_second"], st["extent"], "deg" if deg else "m  "))
    say("  (steps and kinks in mm, or degrees for the yaws)")

    # ---- The camera against the AC over time (a drift: "disconnects") ----
    against = "acPos" if anchor else "game camera"
    rel = S["camera - acPos"] if anchor else S["camera - game camera"]
    say("")
    say("The camera against the %s, second by second (mean of camera - %s, metres):" % (against, against))
    say("  %6s %9s %9s %9s %9s %7s" % ("second", "x", "y", "z", "distance", "frames"))
    table, start = [], t[0]
    sec = 0
    while start + sec < t[-1]:
        chunk = [rel[i] for i in range(len(f)) if start + sec <= t[i] < start + sec + 1]
        if chunk:
            m = tuple(sum(v[k] for v in chunk) / len(chunk) for k in range(3))
            table.append((sec, m, len(chunk)))
            say("  %6d %9.3f %9.3f %9.3f %9.3f %7d" % (sec, m[0], m[1], m[2], length(m), len(chunk)))
        sec += 1
    out["drift_table"] = table

    drift = {}

    def note_drift(key, text, values, unit="m"):
        first, last = quarters(values)
        slow = slow_range(values, int(round(fps)))
        drift[key] = {"min": min(values), "max": max(values), "first": first, "last": last, "slow": slow}
        say("  %s: %.3f .. %.3f %s; second to second it moved %.3f; the first quarter's mean %.3f, the last "
            "quarter's %.3f (%+.3f)" % (text, min(values), max(values), unit, slow, first, last, last - first))

    say("")
    say("Distances that should hold:")
    explained = None
    if anchor:
        note_drift("bone_ac", "the bone's distance from acPos", [length(v) for v in S["bone - acPos"]])
        note_drift("bone_ac_y", "the bone's height over acPos", [v[1] for v in S["bone - acPos"]])
        note_drift("raw_bone_ac_y", "the bone's height over +0x5F0, as read", [v[1] for v in S["bone - +0x5F0 as read"]])
    if rig:
        note_drift("ac_rig", "acPos off the rig's place (+0x160)",
                   [length(sub(a, b)) for a, b in zip(S["acPos"], S["rig follow+0x160"])])
        note_drift("raw_ac_rig", "+0x5F0 off the rig's place, as read", [length(v) for v in S["+0x5F0 - rig"]])
    if anchor and (head or room):
        # camera - bone in the view base's frame (right, up, forward) should be the eye's offset plus the
        # head's movement times the scale (or room scale's offset): what is left over is a disconnect.
        base = [math.radians(r["base_yaw_deg"]) for r in f]
        local = []
        for d, yaw in zip(S["camera - bone"], base):
            s_, c_ = math.sin(yaw), math.cos(yaw)
            local.append((d[0] * c_ - d[2] * s_, d[1], d[0] * s_ + d[2] * c_))
        drive = S["room offset"] if room else S["head"]
        explained = {}
        for k, axis in enumerate(("right", "up", "forward")):
            a, b, rms, worst, left = fit_line([v[k] for v in local], [v[k] for v in drive])
            first, last = quarters(left)
            slow = slow_range(left, int(round(fps)))
            explained[axis] = {"offset": a, "scale": b, "rms": rms, "max": worst, "trend": last - first, "slow": slow}
            say("  camera - bone, %s: %.3f m + %.2f x the %s's; left over rms %.1f mm, max %.1f mm, second to second "
                "%.1f mm, first to last quarter %+.1f mm" %
                (axis, a, b, "room offset" if room else "head", rms * 1000, worst * 1000, slow * 1000,
                 (last - first) * 1000))
    elif anchor:
        note_drift("cam_bone", "the camera's distance from the bone", [length(v) for v in S["camera - bone"]])
    out["drift"], out["explained"] = drift, explained

    # ---- The wobble: what is left after a smooth fit ----
    # Everything is taken against one reference that follows the AC by the game's own hand (the rig's latched
    # place, else the game's camera): the frames' uneven pacing moves every world position alike and is not
    # a ping-pong; the camera moving against the AC is.
    half = int(round(smooth_seconds * fps / 2.0))
    half = max(4, min(half, (len(f) - 1) // 4))
    res_t = t[half:len(f) - half]
    ref = "rig" if rig else "game camera"
    ref_series = S["rig follow+0x160"] if rig else S["game camera"]
    cam_name = "camera - " + ref
    for name, short in (("PlayerIns+0x5F0", "+0x5F0"), ("acPos", "acPos"), ("anchor bone", "anchor bone"),
                        ("game camera", "game camera")):
        rel_name = "%s - %s" % (short, ref)
        if name in S and name != ("rig follow+0x160" if rig else "game camera") and rel_name not in S:
            S[rel_name] = [sub(u, w) for u, w in zip(S[name], ref_series)]
            out["stats"][rel_name] = analyze_series(S[rel_name], seconds, thr)
    R = {name: smooth_residual(p, half) for name, p in S.items()}
    alt_abs = alternation(R["camera (ours)"])
    alt = alternation(R[cam_name])
    peak = spectrum_peak(R[cam_name], res_t, fps)
    out["alternation"], out["peak"], out["peak_series"] = alt, peak, cam_name
    say("")
    say("What is left after a smooth fit (a quadratic over %.2f s around each frame), against the %s:" %
        ((2 * half + 1) / fps, "rig's place (+0x160)" if rig else "game's camera"))
    say("  %s alternates every other frame (half the frame rate, %.1f Hz) by +-%.2f mm (the camera in the world: "
        "+-%.2f mm)" % (cam_name, fps / 2, alt * 1000, alt_abs * 1000))
    say("  %s: the largest wave is %.1f Hz, +-%.1f mm" % (cam_name, peak[0], peak[1] * 1000))
    say("  %-24s %8s %8s %10s %12s %10s %5s %9s" %
        ("input", "rev", "rev/s", "alt. mm", "at %.1f Hz" % peak[0], "kink corr", "lag", "fit corr"))
    inputs = ["+0x5F0 - " + ref, "acPos - " + ref, "anchor bone - " + ref, "bone - +0x5F0 as read", "rig offset",
              "step ahead", "head", "room offset"] + (["game camera - rig"] if rig else [])
    cam_kinks = kinks(S[cam_name])
    table = {}
    for name in inputs:
        if name not in S:
            continue
        row = {"alt": alternation(R[name]), "at_peak": amplitude_at(R[name], res_t, peak[0]) if peak[0] else 0.0}
        row["kink_r"], row["kink_lag"] = correlation(cam_kinks, kinks(S[name]), (-1, 0, 1))
        row["fit_r"] = correlation(R[cam_name], R[name])[0]
        row["reversals"] = out["stats"][name]["reversals"]
        table[name] = row
        say("  %-24s %8d %8.1f %10.2f %12.2f %10.2f %5d %9.2f" %
            (name, row["reversals"], out["stats"][name]["reversals_per_second"], row["alt"] * 1000,
             row["at_peak"] * 1000, row["kink_r"], row["kink_lag"], row["fit_r"]))
    say("  (alt.: the input's own every-other-frame size; kink corr: its kinks against %s's, at the best of -1/0/+1 "
        "frames; fit corr: its leftover against that one's)" % cam_name)
    out["inputs"] = table
    yaw_alt = alternation(R["camera yaw"])
    out["yaw_alternation"] = yaw_alt
    say("  the camera's yaw alternates by +-%.3f deg; view base yaw +-%.3f%s%s" %
        (yaw_alt, alternation(R["view base yaw"]),
         ", head yaw +-%.3f" % alternation(R["head yaw"]) if head else "",
         ", mech yaw +-%.3f" % alternation(R["mech yaw"]) if anchor else ""))

    # ---- The verdict ----
    v = []
    cam_stats = out["stats"]["camera (ours)"]
    rel_stats = out["stats"][cam_name]
    floor = max(2.0, 0.05 * fps)
    rps = rel_stats["reversals_per_second"]
    pingpong = alt >= thr / 2 or rps >= floor
    carriers = []
    if pingpong:
        out["findings"].append("pingpong")
        every = rps >= 0.5 * fps or alt >= thr / 2
        for name, row in table.items():
            strong = row["alt"] >= CARRIER_SHARE * alt if every and alt > 0 else \
                row["reversals"] >= CARRIER_SHARE * max(1, rel_stats["reversals"])
            if strong and abs(row["kink_r"]) >= CARRIER_R:
                carriers.append(name)
        v.append("PING-PONG: the camera reverses against the %s %.1f times a second (%d in %.1f s at %.0f frames a "
                 "second)%s." %
                 (ref, rps, rel_stats["reversals"], seconds, fps,
                  ", every other frame by +-%.1f mm: a frame-phase error (a value from the frame before or after, on "
                  "alternate frames)" % (alt * 1000) if every else
                  ": now and then, not every frame (single late or repeated values)"))
        if carriers:
            v.append(("It comes in with: %s. " % ", ".join(carriers) + _chain(carriers, ref)).strip())
        else:
            v.append("No recorded input reverses with it: it is made where the camera is put together or when it is "
                     "written (the anchor of another frame than the game's write: late at %d frames, the same read "
                     "twice at %d, held at %d; a head pose used twice at %d; the view's base yaw alternating by "
                     "+-%.3f deg)." % (timeouts, stale_anchor, held, stale_head, alternation(R["view base yaw"])))
    elif cam_stats["reversals_per_second"] >= floor or alt_abs >= thr / 2:
        out["findings"].append("pacing")
        v.append("The camera's path through the world is uneven frame to frame (%.1f reversals a second), but the %s "
                 "is uneven the same way and the camera holds its place against it: that is the frames' pacing (or "
                 "the simulation's steps), not the camera moving against the AC." %
                 (cam_stats["reversals_per_second"], ref))
    bob = peak[1] * 1000 >= BOB_MM and peak[0] <= 0.25 * fps
    if bob:
        bob_carriers = [name for name, row in table.items()
                        if row["at_peak"] >= CARRIER_SHARE * peak[1] and abs(row["fit_r"]) >= CARRIER_R]
        only_head = bob_carriers and all(n in ("head", "room offset") for n in bob_carriers)
        if only_head:
            out["findings"].append("head")
            v.append("The largest slow movement of %s (%.1f Hz, +-%.0f mm) is the player's own head (%s): expected." %
                     (cam_name, peak[0], peak[1] * 1000, ", ".join(bob_carriers)))
        else:
            out["findings"].append("bob")
            carriers += [n for n in bob_carriers if n not in carriers]
            v.append("BOB: %s swings at %.1f Hz by +-%.0f mm (%s)%s." %
                     (cam_name, peak[0], peak[1] * 1000,
                      "a walk cycle's rate" if 0.8 <= peak[0] <= 3.5 else "not a walk cycle's 1-3 Hz",
                      "; it comes in with: " + ", ".join(bob_carriers) if bob_carriers else
                      "; no recorded input swings with it"))
            if "bone - +0x5F0 as read" in bob_carriers:
                v.append("The bone itself moves against the AC's place (the %s pose): the camera rides the animation."
                         % ("moving" if most("from_pose") else "rest"))
    drifted = []
    if explained:
        for axis, e in explained.items():
            if abs(e["trend"]) >= DRIFT_M or e["slow"] >= DRIFT_M:
                drifted.append("camera - bone, %s: %.0f mm second to second not explained by the head (first to last "
                               "quarter %+.0f mm)" % (axis, e["slow"] * 1000, e["trend"] * 1000))
    for key, text in (("bone_ac", "the bone's distance from acPos"), ("ac_rig", "acPos off the rig's place"),
                      ("cam_bone", "the camera's distance from the bone")):
        d = drift.get(key)
        if d and (d["slow"] >= DRIFT_M or abs(d["last"] - d["first"]) >= DRIFT_M):
            drifted.append("%s moved %.3f m second to second, within %.3f .. %.3f m (first to last quarter %+.3f)" %
                           (text, d["slow"], d["min"], d["max"], d["last"] - d["first"]))
    if drifted:
        out["findings"].append("drift")
        v.append("DISCONNECT: " + "; ".join(drifted) + ".")
    if yaw_alt >= 0.05:
        out["findings"].append("yaw")
        v.append("The camera's YAW alternates every other frame by +-%.2f deg (view base +-%.2f deg%s): the view "
                 "itself shakes, whatever the position does." %
                 (yaw_alt, alternation(R["view base yaw"]), ", head +-%.2f" % alternation(R["head yaw"]) if head else ""))
    if not any(x in out["findings"] for x in ("pingpong", "bob", "drift", "yaw")):
        out["findings"].append("smooth")
        v.append("SMOOTH: in this window the camera does not ping-pong against the %s (%.1f reversals a second, "
                 "+-%.2f mm every other frame), has no wave over %.0f mm other than the head's, and keeps its place "
                 "against the bone and the AC. If the owner saw the ping-pong in this very window, it is not in the "
                 "left eye's camera position: look at the right eye (the replay's shift), at the AC drawn a frame "
                 "apart from the camera (+0x5F0 against the rig above), or record a window while it shows." %
                 (ref, rps, alt * 1000, BOB_MM))
    if timeouts or stale_anchor or held:
        v.append("Note: the frame's anchor was late at %d frames, the same read twice at %d, held at %d of %d." %
                 (timeouts, stale_anchor, held, len(f)))
    out["carriers"] = carriers
    out["verdict"] = " ".join(v)
    return out


def _chain(carriers, ref):
    """Which end of the chain +0x5F0 -> (rig shift, step ahead) -> acPos -> bone -> camera the reversal enters at."""
    c = set(carriers)
    raw, ac, bone = "+0x5F0 - " + ref, "acPos - " + ref, "anchor bone - " + ref
    if "head" in c or "room offset" in c:
        return "The head's own pose (or room scale's offset) alternates: the pose's timing, not the AC's place."
    if "step ahead" in c:
        return ("The step ahead (the AC's velocity x the anchor read's age) is what reverses: the velocity or the "
                "age differs on alternate frames%s." % ("" if raw in c else "; +0x5F0 as read does not reverse"))
    if "game camera - rig" in c and raw in c:
        return ("The game's camera and +0x5F0 both reverse against the rig's place: the rig's +0x160 is the odd one "
                "out (read a frame off), not the AC.")
    if raw in c and ac in c:
        return ("+0x5F0 reverses against the %s and the reversal reaches acPos: the AC's place is read a frame early "
                "or late on those frames, and nothing after takes it out." % ref)
    if raw in c:
        return "+0x5F0 reverses against the %s, but acPos as used (after the shift onto the rig) does not." % ref
    if "bone - +0x5F0 as read" in c:
        return "The bone moves against the AC's place from frame to frame: the pose read, not the place."
    if "rig offset" in c:
        return "The averaged offset between the rig and +0x5F0 is what moves."
    if ac in c:
        return "acPos as used reverses against the %s though +0x5F0 as read does not: the shift onto the rig." % ref
    if bone in c:
        return "Only the bone as used reverses: its place on the AC (the rotation it is turned by)."
    return ""


def main(argv=None):
    ap = argparse.ArgumentParser(description="Reads rubiconvr_cam_trace.csv: ping-pong, drift, spectrum, a verdict.")
    ap.add_argument("csv")
    ap.add_argument("--cam", type=int, default=None, help="the camera slot (default: the one with the most writes of ours)")
    ap.add_argument("--reversal-mm", type=float, default=1.0, help="a kink over this is a reversal (default 1)")
    ap.add_argument("--smooth-seconds", type=float, default=1.5, help="the smooth fit's window (default 1.5)")
    args = ap.parse_args(argv)
    try:
        rows = load(args.csv)
    except (OSError, ValueError) as e:
        print("cam_trace_report: %s" % e, file=sys.stderr)
        return 2
    result = analyze(rows, args.cam, args.reversal_mm, args.smooth_seconds)
    for line in result["lines"]:
        print(line)
    print("")
    print("Verdict: " + result["verdict"])
    return 0


if __name__ == "__main__":
    sys.exit(main())
