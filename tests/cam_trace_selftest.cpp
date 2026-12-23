// The camera trace's pure parts (src/camtrace/CamTrace.h): the switch file, the ring and its hand-over,
// the CSV's text, the statistics (steps, kinks, reversals) and the window's summary. Run:
//   build\bin\cam_trace_selftest.exe
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "camtrace/CamTrace.h"

using namespace rv::camtrace;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(double a, double b, double eps) { return std::fabs(a - b) <= eps; }

size_t Columns(const char* line) {
    size_t n = 1;
    for (const char* c = line; *c; ++c)
        if (*c == ',') ++n;
    return n;
}

constexpr double kFps = 72.0;

// A smooth path: boosting at 30 m/s along x while turning and climbing (accelerations of a few m/s^2).
P3 Path(double t) { return {30.0 * t + 2.0 * std::sin(0.7 * t), 8.0 + 0.5 * t * t * 0.3, 5.0 * std::cos(0.5 * t)}; }

std::vector<P3> Series(int frames, double alternate, double bobHz, double bob) {
    std::vector<P3> p;
    for (int i = 0; i < frames; ++i) {
        const double t = i / kFps;
        P3 v = Path(t);
        v.x += (i & 1) ? alternate : -alternate;
        v.y += bob * std::sin(2.0 * 3.141592653589793 * bobHz * t);
        p.push_back(v);
    }
    return p;
}

Record Frame(int i, uint8_t cam, P3 game, P3 ours, P3 ac, P3 bone) {
    Record r;
    r.seq = static_cast<uint32_t>(i);
    r.qpc = 1000 + static_cast<int64_t>(i) * 1000000 / 72;  // a 1 MHz clock
    r.present = 100 + static_cast<uint64_t>(i);
    r.cam = cam;
    r.flags = kGameWrite | kWrote | kHaveAnchor | kRigOk | kHaveHead | kKicked;
    r.game[0] = static_cast<float>(game.x), r.game[1] = static_cast<float>(game.y), r.game[2] = static_cast<float>(game.z);
    r.game[5] = 1;
    r.ours[0] = static_cast<float>(ours.x), r.ours[1] = static_cast<float>(ours.y), r.ours[2] = static_cast<float>(ours.z);
    r.ours[5] = 1;
    r.acPos[0] = static_cast<float>(ac.x), r.acPos[1] = static_cast<float>(ac.y), r.acPos[2] = static_cast<float>(ac.z);
    r.bone[0] = static_cast<float>(bone.x), r.bone[1] = static_cast<float>(bone.y), r.bone[2] = static_cast<float>(bone.z);
    for (int k = 0; k < 3; ++k) {
        r.rawAc[k] = r.acPos[k];
        r.rawBone[k] = r.bone[k];
        r.rig[k] = r.acPos[k];
    }
    r.headQ[3] = 1;
    r.headFrame = static_cast<uint32_t>(i);
    r.anchorSeq = static_cast<uint32_t>(i + 1);
    r.anchorQpc = r.qpc - 40;
    return r;
}

const NamedStats* Find(const Summary& s, const char* name) {
    for (const NamedStats& n : s.series)
        if (!std::strcmp(n.name, name)) return &n;
    return nullptr;
}
}  // namespace

int main() {
    // ---- The switch file ----
    {
        const ConfigParse d = ParseConfig("");
        Check(!d.config.on && d.config.seconds == 10.0f && d.config.reversalMm == 1.0f && d.errors.empty(),
              "an empty file: off, 10 s, 1 mm");
        const ConfigParse a = ParseConfig("on\nseconds 20\n# a comment\nreversal_mm 0.5 # half\n");
        Check(a.config.on && a.config.seconds == 20.0f && a.config.reversalMm == 0.5f && a.errors.empty(),
              "on, seconds 20, reversal_mm 0.5, comments");
        Check(ParseConfig("ON\r\nSeconds 3\r\n").config.on && ParseConfig("ON\r\nSeconds 3\r\n").config.seconds == 3.0f,
              "capitals and CRLF");
        Check(!ParseConfig("on\noff\n").config.on, "the last of on/off wins");
        const ConfigParse b = ParseConfig("on\nseconds 0\nseconds 500\nseconds x\nfast\nreversal_mm -1\n");
        Check(b.config.on && b.config.seconds == 10.0f && b.config.reversalMm == 1.0f, "bad numbers keep the defaults");
        Check(b.errors.find("seconds") != std::string::npos && b.errors.find("unknown: fast") != std::string::npos &&
                  b.errors.find("reversal_mm") != std::string::npos,
              "bad words are reported");
        Check(a.notes.find("on, 20 s") != std::string::npos, "the notes say what is set");
    }

    // ---- The ring ----
    {
        static Record buf[8];
        Ring ring;
        Check(!ring.Recording() && ring.Begin(5) == nullptr, "idle: no slot");
        Check(!ring.Arm(buf, 6, 0, 100) && !ring.Arm(nullptr, 8, 0, 100), "a capacity that is not a power of two, or no buffer: not armed");
        Check(ring.Arm(buf, 8, 10, 100) && ring.Recording(), "armed");
        Check(!ring.Arm(buf, 8, 10, 100), "not armed twice");
        for (int i = 0; i < 3; ++i) {
            Record* r = ring.Begin(20 + i);
            if (r) {
                r->qpc = 20 + i;
                ring.End();
            }
        }
        Check(!ring.Expired(99) && ring.Expired(100), "expired at the window's end");
        Check(ring.Begin(100) == nullptr, "no slot once the window is over");
        Check(ring.Close() && ring.state() == Ring::kDone && !ring.Close(), "closed once");
        Check(ring.Begin(30) == nullptr, "no slot after the close");
        Check(ring.Count() == 3 && ring.Dropped() == 0 && ring.At(0).qpc == 20 && ring.At(2).qpc == 22 && ring.At(2).seq == 2,
              "the three records, in order, numbered");
        ring.Release();
        Check(ring.state() == Ring::kIdle && ring.Arm(buf, 8, 0, 1000), "released, armed again");
        for (int i = 0; i < 13; ++i) {
            Record* r = ring.Begin(i);
            r->qpc = i;
            ring.End();
        }
        ring.Close();
        Check(ring.Count() == 8 && ring.Dropped() == 5 && ring.At(0).qpc == 5 && ring.At(7).qpc == 12 && ring.At(0).seq == 5,
              "a full ring keeps the newest, in order");
        ring.Release();
    }
    {
        // Two writers against a close: every record that got a slot is whole (qpc == seq + 1), none after.
        // Neither runs far ahead of the other. Flat out they write 4096 records in well under a millisecond, so one that Windows stops
        // in the middle of a record would come back laps later and finish it on top of a newer one (seen on a busy PC: a record
        // 26 laps old). The mod's ring holds 65536 and takes a few a frame: a lap is minutes.
        static std::vector<Record> big(1 << 12);
        Ring ring;
        ring.Arm(big.data(), big.size(), 0, INT64_MAX);
        std::atomic<bool> go{false};
        std::atomic<uint64_t> after{0};
        std::atomic<bool> closed{false};
        std::atomic<int> written[2]{};
        auto writer = [&](int me) {
            while (!go.load()) {
            }
            for (int i = 0; i < 200000; ++i) {
                written[me].store(i);
                while (i > written[1 - me].load() + 1000 && !closed.load()) std::this_thread::yield();
                Record* r = ring.Begin(1);
                if (!r) {
                    if (!closed.load()) continue;
                    break;
                }
                if (closed.load()) after.fetch_add(1);
                r->qpc = static_cast<int64_t>(r->seq) + 1;
                r->present = r->seq;
                ring.End();
            }
        };
        std::thread a(writer, 0), b(writer, 1);
        go.store(true);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        ring.Close();
        closed.store(true);
        const size_t count = ring.Count();
        bool whole = true;
        for (size_t i = 0; i < count; ++i) whole = whole && ring.At(i).qpc == static_cast<int64_t>(ring.At(i).seq) + 1;
        a.join();
        b.join();
        bool same = count == ring.Count();
        for (size_t i = 0; i < count; ++i) same = same && ring.At(i).qpc == static_cast<int64_t>(ring.At(i).seq) + 1;
        Check(whole && same && after.load() == 0, "two writers and a close: whole records, none written after it");
    }

    // ---- The CSV ----
    {
        Record r = Frame(3, 1, {1, 2, 3}, {1.5, 9.25, 3}, {1, 0, 3}, {1, 8, 3});
        r.flags |= kKickTimeout | kNative | kStereo;
        r.eye = 0;
        r.waitUs = 1000;
        r.headQ[1] = 0.70710678f, r.headQ[3] = 0.70710678f;  // 90 degrees about up
        char row[2048];
        const int n = CsvRow(row, sizeof(row), r, 1000, 1e6);
        Check(n > 0 && n < static_cast<int>(sizeof(row)), "a row fits");
        Check(Columns(kCsvHeader) == Columns(row), "as many values as the header names");
        Check(Columns(kCsvHeader) == 80, "80 columns");
        const std::string s = row;
        Check(s.rfind("3,41666,103,1,0,", 0) == 0, "seq, microseconds from the start, present, cam, source");
        Check(s.find(",1.50000,9.25000,3.00000,") != std::string::npos, "ours");
        Check(s.find(",4,0,40,") != std::string::npos, "the anchor's seq, kick and age in microseconds");
        Check(s.find(",90.0000,3,") != std::string::npos, "the head's yaw in degrees, then its frame");
        Check(Near(QuatYawDeg(r.headQ), 90.0, 1e-3), "a quarter turn about up is 90 degrees of yaw");
        Record none;
        CsvRow(row, sizeof(row), none, 0, 1e6);
        Check(Columns(row) == 80 && std::string(row).find(",0,0,-1,") != std::string::npos, "no anchor: age -1");
    }

    // ---- The statistics ----
    const double mm = 0.001;
    {
        const double seconds = 719 / kFps;
        const SeriesStats smooth = Analyze(Series(720, 0, 0, 0), seconds, mm);
        Check(smooth.frames == 720 && smooth.reversals == 0, "a smooth fast path: no reversal");
        Check(Near(smooth.stepAvg, 30.0 / kFps, 0.02) && smooth.stepMin > 0.3 && smooth.stepMax < 0.5,
              "its steps are the speed over the frame rate");
        Check(smooth.kinkMax < 0.002, "its kinks are the acceleration's (under 2 mm)");

        const SeriesStats pong = Analyze(Series(720, 0.003, 0, 0), seconds, mm);
        Check(pong.reversals >= 715 && Near(pong.reversalsPerSecond, 72.0, 1.0),
              "a 3 mm alternation under 30 m/s: a reversal every frame");
        Check(Near(pong.kinkMax, 0.006, 0.002), "its kinks are twice the alternation");
        Check(Analyze(Series(720, 0.0003, 0, 0), seconds, mm).reversals == 0, "a 0.3 mm alternation is under the 1 mm threshold");
        Check(Analyze(Series(720, 0.0003, 0, 0), seconds, 0.0002).reversals > 600, "... and over a 0.2 mm one");

        const SeriesStats bob = Analyze(Series(720, 0, 2.0, 0.15), seconds, mm);
        Check(bob.reversals == 0, "a 2 Hz bob of 15 cm is smooth frame to frame: no reversal (the report's spectrum names it)");
        Check(bob.kinkMax > smooth.kinkMax, "... but its kinks are larger than the path's");

        // One late frame (the sample of the frame before, used again): one or two reversals, not a stream.
        std::vector<P3> late = Series(720, 0, 0, 0);
        late[300] = late[299];
        const SeriesStats one = Analyze(late, seconds, mm);
        Check(one.reversals >= 1 && one.reversals <= 3 && one.stepMin == 0.0, "one repeated sample: a zero step and a reversal or two");

        Check(Analyze({}, 1, mm).frames == 0 && Analyze({{1, 2, 3}}, 1, mm).reversals == 0 &&
                  Analyze({{0, 0, 0}, {1, 0, 0}}, 1, mm).stepMax == 1.0,
              "0, 1 and 2 samples: no crash");
        const SeriesStats box = Analyze({{0, 0, 0}, {3, 0, 0}, {3, 4, 0}}, 1, mm);
        Check(Near(box.extent, 5.0, 1e-9) && Near(box.mean.x, 2.0, 1e-9), "the extent is the box's diagonal; the mean");
        Check(StatsText("x", pong, false).find("reversals") != std::string::npos, "the text names the reversals");

        const std::vector<P3> yaw = Unwrapped({170, 178, -176, -170, 175, 179});
        Check(Near(yaw[2].x, 184, 1e-9) && Near(yaw[3].x, 190, 1e-9) && Near(yaw[4].x, 175, 1e-9),
              "a yaw through +-180 unwraps, both ways");
    }

    // ---- The summary: which series reverses ----
    {
        // The AC boosts smoothly; the anchor's acPos (and the bone on it) is a frame early on every other
        // frame; the camera sits on the bone. cam0 is another camera the game writes and we leave.
        std::vector<Record> recs;
        for (int i = 0; i < 720; ++i) {
            const double t = i / kFps;
            const P3 ac = Path(t + ((i & 1) ? 1.0 / kFps : 0.0));
            const P3 rig = Path(t);
            const P3 bone = ac + P3{0, 8, 0};
            const P3 game = rig + P3{0, 3, -12};
            Record r = Frame(i, 1, game, bone, ac, bone);
            r.rig[0] = static_cast<float>(rig.x), r.rig[1] = static_cast<float>(rig.y), r.rig[2] = static_cast<float>(rig.z);
            if (i == 100) r.flags |= kKickTimeout;
            if (i == 200) r.headFrame = 199;
            recs.push_back(r);
            Record other = Frame(i, 0, game, game, ac, bone);
            other.flags = kGameWrite;
            recs.push_back(other);
        }
        const Summary s = Summarize(recs, 1e6, mm);
        Check(s.cam == 1 && s.records == 1440 && s.frames == 720 && s.wrote == 720, "the camera with our writes is analysed");
        Check(Near(s.seconds, 719 / kFps, 1e-3), "the window's seconds from the clock");
        Check(s.kickTimeouts == 1 && s.staleHead == 1 && s.staleAnchor == 0 && s.samePresent == 0 && s.noAnchor == 0,
              "late anchors and a head pose used twice are counted");
        Check(Near(s.ageAvgUs, 40, 1e-6) && Near(s.ageMinUs, 40, 1e-6) && Near(s.ageMaxUs, 40, 1e-6), "the anchor's age");
        const NamedStats* cam = Find(s, "camera (ours)");
        const NamedStats* ac = Find(s, "acPos");
        const NamedStats* rig = Find(s, "rig follow+0x160");
        const NamedStats* game = Find(s, "game camera");
        const NamedStats* rel = Find(s, "camera - acPos");
        const NamedStats* acRig = Find(s, "+0x5F0 - rig");
        Check(cam && ac && rig && game && rel && acRig, "the series are there");
        Check(cam && cam->stats.reversals > 700, "the camera reverses every frame");
        Check(ac && ac->stats.reversals > 700 && ac->input, "... and so does acPos");
        Check(rig && rig->stats.reversals == 0 && game && game->stats.reversals == 0, "the rig and the game camera do not");
        Check(rel && rel->stats.reversals == 0 && rel->stats.extent < 1e-3, "the camera never leaves the acPos it was given");
        Check(acRig && acRig->stats.reversals > 700, "+0x5F0 against the rig reverses: the read is a frame off every other frame");
        Check(s.worstReversals > 700 && s.worstInput[0] != '\0' && std::string(s.worstInput) != "game camera" &&
                  std::string(s.worstInput) != "rig follow+0x160" && std::string(s.worstInput) != "head",
              "the worst input is one of the anchor's, never the rig, the head or the game camera");

        // All smooth: nothing is named.
        std::vector<Record> calm;
        for (int i = 0; i < 300; ++i) {
            const P3 ac = Path(i / kFps);
            calm.push_back(Frame(i, 1, ac + P3{0, 3, -12}, ac + P3{0, 8, 0}, ac, ac + P3{0, 8, 0}));
        }
        const Summary c = Summarize(calm, 1e6, mm);
        Check(c.worstReversals == 0 && c.worstInput[0] == '\0', "a smooth window names no input");

        // Alternate-eye stereo: only the left eye's frames make the series (the eyes are 6 cm apart).
        std::vector<Record> aer;
        for (int i = 0; i < 300; ++i) {
            const P3 ac = Path(i / kFps);
            Record r = Frame(i, 1, ac + P3{0, 3, -12}, ac + P3{(i & 1) ? 0.03 : -0.03, 8, 0}, ac, ac + P3{0, 8, 0});
            r.flags |= kStereo;
            r.eye = static_cast<int8_t>(i & 1);
            aer.push_back(r);
        }
        const Summary e = Summarize(aer, 1e6, mm);
        const NamedStats* ecam = Find(e, "camera (ours)");
        Check(e.alternateEyes && e.frames == 150 && ecam && ecam->stats.reversals == 0, "alternate eyes: the left eye's frames only");

        Check(Summarize({}, 1e6, mm).cam == -1, "no records: no camera");
        std::vector<Record> gameOnly(10, Frame(0, 1, {}, {}, {}, {}));
        for (Record& r : gameOnly) r.flags = kGameWrite;
        Check(Summarize(gameOnly, 1e6, mm).cam == -1, "no write of ours: no camera");
    }

    std::printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures ? 1 : 0;
}
