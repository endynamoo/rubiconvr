#pragma once

// The camera trace (docs/CAM-TRACE.md): the instrument for "the camera ping-pongs" and "the camera
// disconnects from the head bone" (the owner, run46..run48, 2026-12-22). Until now the camera write was
// only logged once a second; nobody had seen the per-frame signal. With `on` in rubiconvr_cam_trace.txt
// the camera write (render/CamWrite.cpp) appends one fixed-size Record per camera per game write (and per
// write of ours) into a preallocated ring for the next N seconds; a low-priority thread
// (render/CamTraceLive.cpp) then writes rubiconvr_cam_trace.csv next to the game and logs which series
// reverses. tools/cam_trace_report.py reads the CSV (drift, spectrum, cross-correlation, a verdict).
//
// The pure parts, no Windows and no game code (cam_trace_selftest): the switch file's words, the record,
// the ring and its hand-over, the CSV's text, and the statistics (steps, kinks, reversals).
//
// The cost: off, one relaxed atomic load per game write of a camera. On, per record: two atomic adds, one
// more load and about 250 bytes of stores (no allocation, no I/O, no lock).

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace rv::camtrace {

inline constexpr const wchar_t* kFile = L"rubiconvr_cam_trace.txt";
inline constexpr const wchar_t* kCsvFile = L"rubiconvr_cam_trace.csv";

// ---- The switch file ----------------------------------------------------------------------------------
//   on | off            record (the next `seconds`) each time the file is saved | never
//   seconds <n>         the window, 1..120 (default 10)
//   reversal_mm <x>     the size of a kink that counts as a ping-pong, 0.01..1000 mm (default 1)
// `#` starts a comment. Unknown words are reported, never fatal.
struct Config {
    bool on = false;
    float seconds = 10.0f;
    float reversalMm = 1.0f;
};

struct ConfigParse {
    Config config;
    std::string notes, errors;
};

inline ConfigParse ParseConfig(const std::string& text) {
    ConfigParse p;
    auto err = [&](const std::string& e) { p.errors += (p.errors.empty() ? "" : "; ") + e; };
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(pos, end - pos);
        pos = end + 1;
        const size_t hash = line.find('#');
        if (hash != std::string::npos) line.resize(hash);
        std::string w[3];  // the line's words (a third one only to notice it)
        int n = 0;
        for (size_t i = 0; i < line.size() && n < 3;) {
            while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) ++i;
            const size_t from = i;
            while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') ++i;
            if (i > from) w[n++] = line.substr(from, i - from);
        }
        if (n < 1) continue;
        for (char& c : w[0])
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        char* tail = nullptr;
        const float v = n >= 2 ? std::strtof(w[1].c_str(), &tail) : 0.0f;
        const bool number = n == 2 && tail && *tail == '\0' && std::isfinite(v);
        if (w[0] == "on" && n == 1) {
            p.config.on = true;
        } else if (w[0] == "off" && n == 1) {
            p.config.on = false;
        } else if (w[0] == "seconds") {
            if (number && v >= 1.0f && v <= 120.0f) p.config.seconds = v;
            else err("seconds needs a number 1..120");
        } else if (w[0] == "reversal_mm") {
            if (number && v >= 0.01f && v <= 1000.0f) p.config.reversalMm = v;
            else err("reversal_mm needs a number 0.01..1000");
        } else {
            err("unknown: " + w[0].substr(0, 31));
        }
    }
    char note[96];
    std::snprintf(note, sizeof(note), "%s, %.0f s, a reversal is a kink over %.2f mm", p.config.on ? "on" : "off",
                  p.config.seconds, p.config.reversalMm);
    p.notes = note;
    return p;
}

// ---- The record ---------------------------------------------------------------------------------------

enum Flag : uint32_t {
    kGameWrite = 1u << 0,    // this pass saw the game write this camera (`game` is that value)
    kWrote = 1u << 1,        // ours was written (`ours` is that value); else the game's stays
    kHaveAnchor = 1u << 2,   // an anchor was held (bone, acPos, the raw sources)
    kFromPose = 1u << 3,     // the bone from the moving pose (else the rest pose)
    kKicked = 1u << 4,       // this pass asked the anchor thread for the frame's read (KickAndWait)
    kKickTimeout = 1u << 5,  // ... waited for it and it did not come in time (no wait since 3027ef0: never set)
    kAnchorHeld = 1u << 6,   // the newest anchor read failed: the last good one was held
    kRigOk = 1u << 7,        // follow +0x160 was read with the anchor (`rig`, `rigOff`)
    kGateOn = 1u << 8,       // the in-play gate is on (the head camera may take the camera)
    kHaveHead = 1u << 9,     // a head pose (`headPos`, `headQ`)
    kRoomOn = 1u << 10,      // room scale placed the head (`room`)
    kStereo = 1u << 11,      // a per-eye write (`eye`)
    kNative = 1u << 12,      // native stereo: the left eye written, `shift` to the right eye
    kViewYawLock = 1u << 13, // the view turned from the body lock's base (`lockBase`)
    kBodyFacing = 1u << 14,  // the eyes faced the body's yaw (`bodyFwd`), else the game camera's
};

// One camera of one pass. 256 bytes, plain data, no pointers.
struct Record {
    int64_t qpc = 0;          //   0 QueryPerformanceCounter when the game's write was seen (else at ours)
    uint64_t present = 0;     //   8 real Presents so far: the frame this camera is drawn in
    int64_t anchorQpc = 0;    //  16 QPC of the anchor thread's read (0: none); the age is qpc - anchorQpc
    uint32_t seq = 0;         //  24 the record's number in the window
    uint32_t anchorSeq = 0;   //  28 the anchor thread's read counter
    uint32_t anchorKick = 0;  //  32 the newest Kick() that read came after
    uint32_t headFrame = 0;   //  36 the head pose's frame id (the same twice: a pose used again)
    uint32_t waitUs = 0;      //  40 how long KickAndWait waited this pass
    uint32_t flags = 0;       //  44 Flag bits
    uint8_t cam = 0;          //  48 the camera slot (0..3)
    uint8_t source = 0;       //  49 who ran the pass: 0 watcher, 1 Present, 2 main, 3 GX
    uint8_t lockState = 0;    //  50 body lock: 0 waiting, 1 idle, 2 turning, 3 locked, 4 still
    uint8_t acState = 0;      //  51 the AC eyes' state (CamWrite.cpp g_acState)
    int8_t eye = -1;          //  52 the eye written (0 left, 1 right; -1 not stereo)
    uint8_t pad[3] = {};      //  53
    float game[6] = {};       //  56 the game's camera: position, forward
    float ours[6] = {};       //  80 what we wrote: position, forward
    float bone[3] = {};       // 104 the anchor bone as used (after the rig's shift and the step ahead)
    float acPos[3] = {};      // 116 the AC's place as used (after the rig's shift and the step ahead)
    float rawBone[3] = {};    // 128 the bone as read (before the shift)
    float rawAc[3] = {};      // 140 PlayerIns +0x5F0 as read
    float rig[3] = {};        // 152 ChrFollowCam2 +0x160 as read
    float rigOff[3] = {};     // 164 the slowly averaged offset rig -> +0x5F0 in use
    float headPos[3] = {};    // 176 the head from its start, metres
    float headQ[4] = {};      // 188 its rotation (x, y, z, w)
    float baseYaw = 0;        // 204 the yaw the view turned from, radians
    float lockBase = 0;       // 208 body lock: the view's base, degrees
    float mechYaw = 0;        // 212 the mech's front, degrees
    float inject = 0;         // 216 the auto-turn's stick
    float lockHead = 0;       // 220 the head's yaw as the lock saw it, degrees
    float room[3] = {};       // 224 room scale's head centre
    float shift = 0;          // 236 native stereo: the right eye's distance
    float step[3] = {};       // 240 the step ahead added to the anchor (its velocity x the read's age)
    float gameFov = 0;        // 252 the game's vertical FOV, radians
};
static_assert(sizeof(Record) == 256, "the trace's record is 256 bytes");

// ---- The ring -----------------------------------------------------------------------------------------
// Preallocated by the trace thread, written from the camera write's passes, read by the trace thread
// only after Close() (no writer left inside). A window longer than the ring keeps the newest records.
class Ring {
public:
    enum State : int { kIdle = 0, kRecording = 1, kClosing = 2, kDone = 3 };

    bool Recording() const { return state_.load(std::memory_order_relaxed) == kRecording; }
    int state() const { return state_.load(std::memory_order_acquire); }

    // The trace thread, from kIdle: `capacity` a power of two, `buffer` already touched.
    bool Arm(Record* buffer, size_t capacity, int64_t startQpc, int64_t endQpc) {
        if (state_.load(std::memory_order_acquire) != kIdle) return false;
        if (!buffer || capacity < 2 || (capacity & (capacity - 1))) return false;
        buffer_ = buffer;
        mask_ = capacity - 1;
        start_ = startQpc;
        end_ = endQpc;
        next_.store(0, std::memory_order_relaxed);
        state_.store(kRecording, std::memory_order_seq_cst);
        return true;
    }

    // A writer: the slot to fill (then End()), or null (not recording, or the window is over). `seq` is set.
    Record* Begin(int64_t qpc) {
        if (state_.load(std::memory_order_relaxed) != kRecording) return nullptr;
        writers_.fetch_add(1, std::memory_order_seq_cst);
        if (state_.load(std::memory_order_seq_cst) != kRecording || qpc >= end_) {
            writers_.fetch_sub(1, std::memory_order_seq_cst);
            return nullptr;
        }
        const uint64_t n = next_.fetch_add(1, std::memory_order_relaxed);
        Record* r = &buffer_[n & mask_];
        r->seq = static_cast<uint32_t>(n);
        return r;
    }
    void End() { writers_.fetch_sub(1, std::memory_order_seq_cst); }

    bool Expired(int64_t qpc) const { return state_.load(std::memory_order_relaxed) == kRecording && qpc >= end_; }

    // The trace thread: no more records; waits (spinning, a few hundred ns at most) for a writer inside.
    bool Close() {
        int expected = kRecording;
        if (!state_.compare_exchange_strong(expected, kClosing, std::memory_order_seq_cst)) return false;
        while (writers_.load(std::memory_order_seq_cst) != 0) {
        }
        state_.store(kDone, std::memory_order_seq_cst);
        return true;
    }

    // After Close(): the records in order (index 0 is the oldest kept).
    size_t Count() const {
        const uint64_t n = next_.load(std::memory_order_relaxed);
        return n > mask_ + 1 ? mask_ + 1 : static_cast<size_t>(n);
    }
    uint64_t Dropped() const {
        const uint64_t n = next_.load(std::memory_order_relaxed);
        return n > mask_ + 1 ? n - (mask_ + 1) : 0;
    }
    const Record& At(size_t i) const { return buffer_[(Dropped() + i) & mask_]; }
    int64_t start() const { return start_; }
    int64_t end() const { return end_; }

    // The trace thread, after the dump: ready for the next Arm.
    void Release() {
        buffer_ = nullptr;
        state_.store(kIdle, std::memory_order_seq_cst);
    }

private:
    std::atomic<int> state_{kIdle};
    std::atomic<int> writers_{0};
    std::atomic<uint64_t> next_{0};
    Record* buffer_ = nullptr;
    size_t mask_ = 0;
    int64_t start_ = 0, end_ = 0;
};

// ---- The CSV ------------------------------------------------------------------------------------------

inline constexpr const char* kCsvHeader =
    "seq,t_us,present,cam,source,flags,game_write,wrote,have_anchor,from_pose,kicked,kick_timeout,wait_us,"
    "anchor_held,rig_ok,gate_on,have_head,room_on,stereo,native,view_yaw_lock,body_facing,ac_state,"
    "game_x,game_y,game_z,game_fx,game_fy,game_fz,ours_x,ours_y,ours_z,ours_fx,ours_fy,ours_fz,"
    "bone_x,bone_y,bone_z,ac_x,ac_y,ac_z,raw_bone_x,raw_bone_y,raw_bone_z,raw_ac_x,raw_ac_y,raw_ac_z,"
    "rig_x,rig_y,rig_z,rig_off_x,rig_off_y,rig_off_z,anchor_seq,anchor_kick,anchor_age_us,"
    "head_x,head_y,head_z,head_qx,head_qy,head_qz,head_qw,head_yaw_deg,head_frame,base_yaw_deg,"
    "step_x,step_y,step_z,lock_state,lock_base_deg,mech_yaw_deg,lock_inject,lock_head_deg,"
    "room_x,room_y,room_z,eye,eye_shift,game_fov";

inline constexpr double kRadToDeg = 57.29577951308232;

// The yaw of a rotation, degrees: where it turns +Z on the floor (atan2(x, z), as the game's yaw).
inline double QuatYawDeg(const float q[4]) {
    const double x = q[0], y = q[1], z = q[2], w = q[3];
    return std::atan2(2.0 * (x * z + w * y), 1.0 - 2.0 * (x * x + y * y)) * kRadToDeg;
}

// One row (no line end). `startQpc` and `qpcPerSec` give the times in microseconds from the window's start.
inline int CsvRow(char* out, size_t size, const Record& r, int64_t startQpc, double qpcPerSec) {
    const double us = 1e6 / (qpcPerSec > 0 ? qpcPerSec : 1.0);
    const long long t = static_cast<long long>(std::llround(static_cast<double>(r.qpc - startQpc) * us));
    const long long age =
        r.anchorQpc ? static_cast<long long>(std::llround(static_cast<double>(r.qpc - r.anchorQpc) * us)) : -1;
    auto bit = [&](uint32_t f) { return (r.flags & f) ? 1 : 0; };
    return std::snprintf(
        out, size,
        "%u,%lld,%llu,%u,%u,%u,%d,%d,%d,%d,%d,%d,%u,%d,%d,%d,%d,%d,%d,%d,%d,%d,%u,"
        "%.5f,%.5f,%.5f,%.6f,%.6f,%.6f,%.5f,%.5f,%.5f,%.6f,%.6f,%.6f,"
        "%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,"
        "%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%u,%u,%lld,"
        "%.5f,%.5f,%.5f,%.6f,%.6f,%.6f,%.6f,%.4f,%u,%.4f,"
        "%.5f,%.5f,%.5f,%u,%.4f,%.4f,%.4f,%.4f,"
        "%.5f,%.5f,%.5f,%d,%.5f,%.5f",
        r.seq, t, static_cast<unsigned long long>(r.present), static_cast<unsigned>(r.cam),
        static_cast<unsigned>(r.source), r.flags, bit(kGameWrite), bit(kWrote), bit(kHaveAnchor), bit(kFromPose),
        bit(kKicked), bit(kKickTimeout), r.waitUs, bit(kAnchorHeld), bit(kRigOk), bit(kGateOn), bit(kHaveHead),
        bit(kRoomOn), bit(kStereo), bit(kNative), bit(kViewYawLock), bit(kBodyFacing), static_cast<unsigned>(r.acState),
        r.game[0], r.game[1], r.game[2], r.game[3], r.game[4], r.game[5], r.ours[0], r.ours[1], r.ours[2], r.ours[3],
        r.ours[4], r.ours[5],
        r.bone[0], r.bone[1], r.bone[2], r.acPos[0], r.acPos[1], r.acPos[2], r.rawBone[0], r.rawBone[1], r.rawBone[2],
        r.rawAc[0], r.rawAc[1], r.rawAc[2],
        r.rig[0], r.rig[1], r.rig[2], r.rigOff[0], r.rigOff[1], r.rigOff[2], r.anchorSeq, r.anchorKick, age,
        r.headPos[0], r.headPos[1], r.headPos[2], r.headQ[0], r.headQ[1], r.headQ[2], r.headQ[3], QuatYawDeg(r.headQ),
        r.headFrame, static_cast<double>(r.baseYaw) * kRadToDeg,
        r.step[0], r.step[1], r.step[2], static_cast<unsigned>(r.lockState), r.lockBase, r.mechYaw, r.inject,
        r.lockHead,
        r.room[0], r.room[1], r.room[2], static_cast<int>(r.eye), r.shift, r.gameFov);
}

// ---- The statistics -----------------------------------------------------------------------------------
// A series is one value per frame (a position in metres; a scalar sits in x).
//   step_i  = p[i+1] - p[i]                      the frame-to-frame move
//   kink_i  = p[i] - (p[i-1] + p[i+1]) / 2       how far the sample sits off the line through its
//                                                neighbours: the step in against the step out, halved
//   a reversal at i: kink_i and kink_(i+1) oppose, each by more than the threshold along the other: the
//   step between them goes against the steps before and after it. A smooth path's kinks (acceleration:
//   a dt^2 / 2) keep their side from frame to frame and never count; a +-a alternation makes kinks of 2a
//   that swap sides every frame and counts on every frame. A constant speed underneath changes nothing.

struct P3 {
    double x = 0, y = 0, z = 0;
};
inline P3 operator+(P3 a, P3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
inline P3 operator-(P3 a, P3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
inline P3 operator*(P3 a, double s) { return {a.x * s, a.y * s, a.z * s}; }
inline double Dot(P3 a, P3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
inline double Len(P3 a) { return std::sqrt(Dot(a, a)); }

struct SeriesStats {
    size_t frames = 0;
    double stepMin = 0, stepAvg = 0, stepMax = 0;  // metres
    double kinkMax = 0, kinkRms = 0;               // metres
    size_t reversals = 0;
    double reversalsPerSecond = 0;
    double extent = 0;  // the diagonal of the box the series stayed in, metres (a relative series: its drift)
    P3 mean;
};

inline SeriesStats Analyze(const std::vector<P3>& p, double seconds, double thresholdM) {
    SeriesStats s;
    s.frames = p.size();
    if (p.empty()) return s;
    P3 lo = p[0], hi = p[0], sum;
    for (const P3& v : p) {
        lo = {v.x < lo.x ? v.x : lo.x, v.y < lo.y ? v.y : lo.y, v.z < lo.z ? v.z : lo.z};
        hi = {v.x > hi.x ? v.x : hi.x, v.y > hi.y ? v.y : hi.y, v.z > hi.z ? v.z : hi.z};
        sum = sum + v;
    }
    s.extent = Len(hi - lo);
    s.mean = sum * (1.0 / static_cast<double>(p.size()));
    if (p.size() < 2) return s;
    double total = 0;
    s.stepMin = 1e300;
    for (size_t i = 0; i + 1 < p.size(); ++i) {
        const double d = Len(p[i + 1] - p[i]);
        total += d;
        if (d < s.stepMin) s.stepMin = d;
        if (d > s.stepMax) s.stepMax = d;
    }
    s.stepAvg = total / static_cast<double>(p.size() - 1);
    if (p.size() < 3) return s;
    P3 prev;
    double squares = 0;
    for (size_t i = 1; i + 1 < p.size(); ++i) {
        const P3 k = p[i] - (p[i - 1] + p[i + 1]) * 0.5;
        const double kl = Len(k);
        squares += kl * kl;
        if (kl > s.kinkMax) s.kinkMax = kl;
        if (i > 1) {
            const double pl = Len(prev);
            const double against = -Dot(k, prev);
            // Each opposes the other by more than the threshold: -k.prev / |prev| and -k.prev / |k|.
            if (against > 0 && against > thresholdM * (kl > pl ? kl : pl)) ++s.reversals;
        }
        prev = k;
    }
    s.kinkRms = std::sqrt(squares / static_cast<double>(p.size() - 2));
    if (seconds > 0) s.reversalsPerSecond = static_cast<double>(s.reversals) / seconds;
    return s;
}

// Degrees unwrapped (a yaw passing +-180 is not a 360-degree step), as a series in x.
inline std::vector<P3> Unwrapped(const std::vector<double>& deg) {
    std::vector<P3> out;
    out.reserve(deg.size());
    double turns = 0, last = 0;
    for (size_t i = 0; i < deg.size(); ++i) {
        if (i) {
            const double d = deg[i] - last;
            if (d > 180.0) turns -= 360.0;
            else if (d < -180.0) turns += 360.0;
        }
        last = deg[i];
        out.push_back({deg[i] + turns, 0, 0});
    }
    return out;
}

// One log line's worth: "name: N frames, step min/avg/max mm, kink max/rms mm, R reversals (r/s), extent".
// `unit`: "mm" (the series is in metres) or "deg".
inline std::string StatsText(const char* name, const SeriesStats& s, bool degrees) {
    const double k = degrees ? 1.0 : 1000.0;
    char buf[320];
    std::snprintf(buf, sizeof(buf),
                  "%s: %zu frames, step min/avg/max %.2f/%.2f/%.2f %s, kink max %.2f rms %.2f %s, %zu reversals (%.1f/s), "
                  "stayed within %.3f %s",
                  name, s.frames, s.stepMin * k, s.stepAvg * k, s.stepMax * k, degrees ? "deg" : "mm", s.kinkMax * k,
                  s.kinkRms * k, degrees ? "deg" : "mm", s.reversals, s.reversalsPerSecond, s.extent,
                  degrees ? "deg" : "m");
    return buf;
}

// ---- The window's summary -----------------------------------------------------------------------------

struct NamedStats {
    const char* name = "";
    bool degrees = false;
    bool input = false;  // one of the camera's inputs (the verdict names the worst)
    SeriesStats stats;
};

struct Summary {
    int cam = -1;            // the slot analysed (the one with the most writes of ours)
    size_t records = 0;      // every record of the window
    size_t frames = 0;       // that slot's game writes
    size_t wrote = 0;        // ... with ours written
    size_t kickTimeouts = 0, held = 0, noAnchor = 0;
    size_t samePresent = 0;  // game writes of that slot in a Present that already had one
    size_t staleHead = 0;    // frames whose head pose was the frame before's
    size_t staleAnchor = 0;  // frames whose anchor read was the frame before's
    double seconds = 0;      // first to last of that slot's frames
    double ageMinUs = 0, ageAvgUs = 0, ageMaxUs = 0;
    bool alternateEyes = false;  // alternate-eye stereo: only the left eye's frames are in the series
    std::vector<NamedStats> series;
    const char* worstInput = "";  // the input with the most reversals ("" when none reverses)
    size_t worstReversals = 0;
};

inline P3 F3(const float* f) { return {f[0], f[1], f[2]}; }

// The statistics of one window. `records` in order; `qpcPerSec` for the times.
inline Summary Summarize(const std::vector<Record>& records, double qpcPerSec, double thresholdM) {
    Summary out;
    out.records = records.size();
    size_t perCam[256] = {};
    for (const Record& r : records)
        if ((r.flags & kGameWrite) && (r.flags & kWrote)) ++perCam[r.cam];
    size_t best = 0;
    for (int c = 0; c < 256; ++c)
        if (perCam[c] > best) {
            best = perCam[c];
            out.cam = c;
        }
    if (out.cam < 0) return out;

    std::vector<const Record*> f;
    bool have = false;
    uint64_t lastPresent = 0;
    for (const Record& r : records) {
        if (r.cam != out.cam || !(r.flags & kGameWrite)) continue;
        if ((r.flags & kStereo) && !(r.flags & kNative)) {
            out.alternateEyes = true;
            if (r.eye != 0) continue;
        }
        if (have && r.present == lastPresent) ++out.samePresent;
        have = true;
        lastPresent = r.present;
        f.push_back(&r);
    }
    out.frames = f.size();
    if (f.empty()) return out;
    out.seconds = qpcPerSec > 0 ? static_cast<double>(f.back()->qpc - f.front()->qpc) / qpcPerSec : 0;

    std::vector<P3> ours, game, bone, ac, rawBone, rawAc, rig, rigOff, head, room, step, acUnstepped;
    std::vector<P3> oursAc, oursBone, oursGame, oursRig, boneAc, rawAcRig, gameAc;
    std::vector<double> headYaw, baseYaw, mechYaw, lockBase, oursYaw, gameYaw;
    double ageSum = 0;
    size_t ages = 0;
    const double us = qpcPerSec > 0 ? 1e6 / qpcPerSec : 0;
    const Record* last = nullptr;
    for (const Record* r : f) {
        const bool wrote = (r->flags & kWrote) != 0, anchor = (r->flags & kHaveAnchor) != 0;
        if (wrote) ++out.wrote;
        if (r->flags & kKickTimeout) ++out.kickTimeouts;
        if (r->flags & kAnchorHeld) ++out.held;
        if (!anchor) ++out.noAnchor;
        if (last && (r->flags & kHaveHead) && (last->flags & kHaveHead) && r->headFrame == last->headFrame)
            ++out.staleHead;
        if (last && anchor && (last->flags & kHaveAnchor) && r->anchorSeq == last->anchorSeq) ++out.staleAnchor;
        last = r;
        game.push_back(F3(r->game));
        gameYaw.push_back(std::atan2(r->game[3], r->game[5]) * kRadToDeg);
        if (wrote) {
            ours.push_back(F3(r->ours));
            oursGame.push_back(F3(r->ours) - F3(r->game));
            oursYaw.push_back(std::atan2(r->ours[3], r->ours[5]) * kRadToDeg);
            baseYaw.push_back(static_cast<double>(r->baseYaw) * kRadToDeg);
        }
        if (anchor) {
            bone.push_back(F3(r->bone));
            ac.push_back(F3(r->acPos));
            rawBone.push_back(F3(r->rawBone));
            rawAc.push_back(F3(r->rawAc));
            step.push_back(F3(r->step));
            acUnstepped.push_back(F3(r->acPos) - F3(r->step));
            boneAc.push_back(F3(r->bone) - F3(r->acPos));
            gameAc.push_back(F3(r->game) - F3(r->acPos));
            if (r->flags & kRigOk) {
                rig.push_back(F3(r->rig));
                rigOff.push_back(F3(r->rigOff));
                rawAcRig.push_back(F3(r->rawAc) - F3(r->rig));
                if (wrote) oursRig.push_back(F3(r->ours) - F3(r->rig));
            }
            if (wrote) {
                oursAc.push_back(F3(r->ours) - F3(r->acPos));
                oursBone.push_back(F3(r->ours) - F3(r->bone));
            }
            mechYaw.push_back(r->mechYaw);
            if (r->flags & kViewYawLock) lockBase.push_back(r->lockBase);
            if (r->anchorQpc) {
                const double age = static_cast<double>(r->qpc - r->anchorQpc) * us;
                if (!ages || age < out.ageMinUs) out.ageMinUs = age;
                if (!ages || age > out.ageMaxUs) out.ageMaxUs = age;
                ageSum += age;
                ++ages;
            }
        }
        if (r->flags & kHaveHead) {
            head.push_back(F3(r->headPos));
            headYaw.push_back(QuatYawDeg(r->headQ));
        }
        if (r->flags & kRoomOn) room.push_back(F3(r->room));
    }
    if (ages) out.ageAvgUs = ageSum / static_cast<double>(ages);

    auto add = [&](const char* name, const std::vector<P3>& p, bool input, bool degrees = false) {
        if (p.size() < 3) return;
        NamedStats n;
        n.name = name;
        n.input = input;
        n.degrees = degrees;
        // Each series over its own share of the window (a series missing frames has fewer seconds).
        const double sec = out.seconds * static_cast<double>(p.size()) / static_cast<double>(f.size());
        n.stats = Analyze(p, sec, degrees ? thresholdM * 100.0 : thresholdM);  // 1 mm <-> 0.1 deg
        out.series.push_back(n);
    };
    add("camera (ours)", ours, false);
    add("game camera", game, true);
    add("anchor bone", bone, true);
    add("acPos", ac, true);
    add("bone as read", rawBone, true);
    add("PlayerIns+0x5F0", rawAc, true);
    add("rig follow+0x160", rig, true);
    add("rig offset", rigOff, true);
    add("step ahead", step, true);
    add("acPos before the step", acUnstepped, true);
    add("head", head, true);
    add("room offset", room, true);
    add("camera - acPos", oursAc, false);
    add("camera - bone", oursBone, false);
    add("camera - rig", oursRig, false);
    add("camera - game camera", oursGame, false);
    add("bone - acPos", boneAc, true);
    add("+0x5F0 - rig", rawAcRig, true);
    add("game camera - acPos", gameAc, false);
    add("camera yaw", Unwrapped(oursYaw), false, true);
    add("game camera yaw", Unwrapped(gameYaw), false, true);
    add("head yaw", Unwrapped(headYaw), true, true);
    add("view base yaw", Unwrapped(baseYaw), true, true);
    add("mech yaw", Unwrapped(mechYaw), true, true);
    add("body lock base", Unwrapped(lockBase), true, true);
    for (const NamedStats& n : out.series) {
        // The game camera is an input only without the AC's eyes; its reversals never name the culprit here.
        if (!n.input || !std::strcmp(n.name, "game camera")) continue;
        if (n.stats.reversals > out.worstReversals) {
            out.worstReversals = n.stats.reversals;
            out.worstInput = n.name;
        }
    }
    return out;
}

}  // namespace rv::camtrace
