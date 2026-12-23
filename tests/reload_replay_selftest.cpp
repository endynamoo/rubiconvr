// The magazines' grips against the shoulder weapons' (src/reload/HipReach.h, docs/RELOAD.md "A small place to grab"): both flows and
// the pad as the game reads it, the way carry/Carry.cpp and reload/Reload.cpp run them in one camera write.
//
//   build\bin\reload_replay_selftest.exe                 made-up hands: a rest, a shot, a reach, a dip
//   build\bin\reload_replay_selftest.exe hands.csv ...   a player's own hands from a recording (tools/replay_hands.py makes the file;
//                                                        such files stay out of the repo): what became of every squeeze and reload
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "carry/CarryFlow.h"
#include "input/HolsterHold.h"
#include "input/TriggerHold.h"
#include "reload/ReloadFlow.h"

namespace rl = rv::reload;
namespace rh = rv::reload::hands;
namespace cr = rv::carry;
namespace vr = rv::vrik;
namespace th = rv::triggerhold;
namespace hh = rv::holsterhold;
using rv::camwrite::V3;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

template <class T>
void SetPitch(T& in, float pitch) {
    if constexpr (requires { in.pitch; }) in.pitch = pitch;  // so that it builds against an older flow, to compare
}

struct Hand {
    bool tracked = true, grip = false;
    V3 at, along{0, 0, 1}, up{0, 1, 0};  // from the neck, cm; the way the barrel points, and out of the fist
};

// One player, both flows, the pad.
struct Rig {
    rh::ReloadFlow flow;
    cr::CarryFlow carry;
    rh::Config c;
    cr::Config cc;
    Hand hand[2];
    float pitch = 0;
    rl::Ammo ammo[2];
    rl::WeaponPlan plan[2];
    bool racked[2] = {};
    bool shoulder[2] = {};      // the game sees that grip
    bool ours[2] = {};
    uint32_t paired[2] = {}, seq = 0, clock = 1000;
    double now = 0;
    rh::Output out;
    rl::Flow last;              // with this step's event, or None
    static constexpr float kScale = 8.19f, u = kScale / 100;

    explicit Rig(const char* words = "") {
        c = rh::ParseConfig(words).config;
        cc = cr::Config::ForReloads(c);
        for (int i = 0; i < 2; ++i) {
            hand[i].at = {i ? 14.0f : -14.0f, -27, 24};
            Set(i, 30);
        }
    }
    void Set(int i, int rounds) {
        ammo[i] = {};
        ammo[i].ok = true;
        ammo[i].feed = rl::Feed::Magazine;
        ammo[i].weapon = 100 + i;
        ammo[i].magazineSize = 30;
        ammo[i].inMagazine = rounds;
        ammo[i].reserve = 600;
    }
    void NoGun(int i) {
        ammo[i] = {};
        ammo[i].ok = true;
        ammo[i].feed = rl::Feed::Heat;
        ammo[i].weapon = 20;
        ammo[i].inMagazine = 1;
    }
    // A rack on top of it, `back` and `over` the weapon bone, metres of the AC's.
    void Rack(int i, float back = 0.25f, float over = 0.55f) {
        rl::WeaponPlan& w = plan[i];
        w = {};
        w.ok = true;
        w.weapon = 100 + i;
        w.parts = 1;
        w.seconds = 1.5f;
        rl::PartStep& s = w.part[0];
        s.kind = rl::PartKind::Pull;
        s.along = {-1, 0, 0};
        s.travel = 0.3f;
        s.touchSure = 1;
        s.openAt = 0.35f;
        s.touch = {-back, i ? over : -over, 0};
        s.open.t = s.touch;
        s.shut.t = s.touch - s.along * s.travel;
        racked[i] = true;
    }
    static rl::Place Fist(const Hand& h, V3 more = {}) {
        rl::Place p;
        p.y = h.along;
        p.z = h.up;
        return rh::At((h.at + more) * u, rh::TurnOf(p));
    }
    void Step(float dt) {
        now += dt;
        clock = 1000 + static_cast<uint32_t>(now * 1000);
        cr::Input ci;
        ci.mode = rh::Mode::Play;
        ci.dt = dt;
        SetPitch(ci, pitch);
        ci.reload = flow.Grips(c);
        cc.hips = c;
        rh::Input in;
        in.mode = rh::Mode::Play;
        in.dt = dt;
        in.scale = kScale;
        SetPitch(in, pitch);
        for (int i = 0; i < 2; ++i) {
            ci.hand[i].tracked = hand[i].tracked;
            ci.hand[i].body = ci.hand[i].raw = hand[i].at;
            ci.hand[i].grip = hand[i].grip ? cr::Grip::Pressed : cr::Grip::Open;
            ci.hand[i].rest = hand[i].grip;
        }
        const cr::Output co = carry.Step(ci, cc);
        hh::Publish(co.carry.gripTaken, co.withhold, co.press, clock);
        for (int s = 0; s < 2; ++s) {
            const rl::RackPose at = rl::RackAt(c.rack, rh::HipDown(c), c.hipBack, s);
            rl::Place p;
            p.y = at.along;
            p.z = at.into;
            in.rack[s] = rh::At(at.mouth * u, rh::TurnOf(p));
        }
        for (int i = 0; i < 2; ++i) {
            const Hand& h = hand[i];
            rh::HandIn& to = in.hand[i];
            to.pair = co.pairs[i] != paired[i];
            paired[i] = co.pairs[i];
            to.behind = co.behind[i];
            to.tracked = h.tracked;
            to.rest = to.grip = h.grip;
            to.body = h.at;
            to.world = Fist(h);
            to.full = true;
            in.ammo[i] = ammo[i];
            in.ejects[i] = true;
            // The rifle's: 1.80 m ahead of the hand and 0.20 under it (run73 to run76, the median of 174).
            in.well[i] = Fist(h, h.along * (180 / kScale) - h.up * (20 / kScale));
            in.gun[i].ok = true;
            in.gun[i].pos = in.hand[i].world.pos;
            in.gun[i].x = in.hand[i].world.y;
            in.gun[i].y = i ? in.hand[i].world.z : in.hand[i].world.z * -1.0f;
            in.gun[i].z = vr::Cross(in.gun[i].x, in.gun[i].y);
            if (racked[i]) in.plan[i] = &plan[i];
        }
        out = flow.Step(in, c);
        for (int i = 0; i < 2; ++i) ours[i] = out.partGrip[i] || (ours[i] && hand[i].grip);
        th::PublishGrips(ours[0], ours[1], clock);
        rv::padmap::XPad pad{};
        for (int i = 0; i < 2; ++i) pad.buttons = static_cast<uint16_t>(pad.buttons | (hand[i].grip ? hh::kGripButton[i] : 0));
        th::Buttons(&pad, clock);
        hh::Buttons(&pad, clock);
        for (int i = 0; i < 2; ++i) shoulder[i] = (pad.buttons & hh::kGripButton[i]) != 0;
        last = {};
        if (out.flow.eventSeq != seq) {
            seq = out.flow.eventSeq;
            last = out.flow;
            if (last.event != rl::Event::None && rl::Loads(last)) Set(static_cast<int>(last.eventWeapon), 30);
        }
    }
};

// ---- A recording --------------------------------------------------------------------------------------------------------

struct Row {
    float t = 0, pitch = 0;
    Hand hand[2];
    int wants[2] = {};  // this arm's gun is empty in the recording
};
struct Mark {
    float t = 0, till = 0;
    int hand = 0;
    std::string kind, note;
};

bool Read(const char* path, std::vector<Row>* rows, std::vector<Mark>* marks, bool* rack) {
    std::FILE* f = nullptr;
    if (fopen_s(&f, path, "r") || !f) return false;
    char line[1024];
    while (std::fgets(line, sizeof(line), f)) {
        if (line[0] == '#') {  // # mark,T,TILL,HAND,KIND,NOTE
            if (std::strncmp(line, "# no rack", 9) == 0) *rack = false;
            char kind[32] = {}, note[96] = {};
            Mark m;
            if (sscanf_s(line, "# mark,%f,%f,%d,%31[^,],%95[^\n]", &m.t, &m.till, &m.hand, kind, 32u, note, 96u) >= 4) {
                m.kind = kind;
                m.note = note;
                marks->push_back(m);
            }
            continue;
        }
        float v[26];
        int n = 0;
        for (char *p = line, *end = nullptr; n < 26; ++n, p = *end == ',' ? end + 1 : end) {
            v[n] = std::strtof(p, &end);
            if (end == p) break;
        }
        if (n < 26) continue;
        Row r;
        r.t = v[0];
        r.pitch = v[1];
        for (int i = 0; i < 2; ++i) {
            const float* h = v + 2 + 11 * i;
            r.hand[i].tracked = h[0] != 0;
            r.hand[i].at = {h[1], h[2], h[3]};
            r.hand[i].along = {h[4], h[5], h[6]};
            r.hand[i].up = {h[7], h[8], h[9]};
            r.hand[i].grip = h[10] != 0;
            r.wants[i] = v[24 + i] != 0;
        }
        rows->push_back(r);
    }
    std::fclose(f);
    return !rows->empty();
}

void Replay(const char* path, const char* words) {
    std::vector<Row> rows;
    std::vector<Mark> marks;
    bool rack = true;
    if (!Read(path, &rows, &marks, &rack)) return Check(false, path);
    struct Tale {
        float took = -1, seated = -1, loaded = -1, dropped = -1, fires = -1;
        int grabs = 0;
        float fired = 0;
    };
    std::vector<Tale> tale(marks.size());
    Rig r(words);
    r.NoGun(0);
    if (rack) r.Rack(1);
    bool empty[2] = {};
    for (size_t k = 0; k < rows.size(); ++k) {
        const Row& now = rows[k];
        for (int i = 0; i < 2; ++i) {
            r.hand[i] = now.hand[i];
            if (now.wants[i] && !empty[i]) r.Set(i, 0);
            if (!now.wants[i] && empty[i]) r.Set(i, 30);  // ... and loaded, by the end of what the recording had
            empty[i] = now.wants[i] != 0;
        }
        r.pitch = now.pitch;
        r.Step(k ? std::min(now.t - rows[k - 1].t, 0.1f) : 0.01f);
        for (size_t m = 0; m < marks.size(); ++m) {
            const Mark& w = marks[m];
            Tale& s = tale[m];
            const float after = now.t - w.t;
            if (after < -0.05f || now.t > w.till) continue;
            if (r.shoulder[w.hand] && now.t < w.till) {
                if (s.fires < 0) s.fires = after;
                s.fired += k ? now.t - rows[k - 1].t : 0;
            }
            const rl::Event e = r.last.event;
            if (e == rl::Event::Grabbed && static_cast<int>(r.last.hand) == w.hand) {
                ++s.grabs;
                if (s.took < 0) s.took = after;
                // A template, so that it still builds against the headers from before `grab reach` (REPLAY_ONLY).
                [&](const auto& o) {
                    if constexpr (requires { o.grabCm; })
                        if (w.kind != "real") std::printf("    %.3f: the shot of %.3f became a %s: hand %.0f from the place, moved %.0f, eyes %.0f, its well %.0f\n", now.t, w.t,
                                                          r.last.own ? "quick reload" : "grab", o.grabCm[w.hand], o.movedCm[w.hand], r.pitch, o.quickCm[w.hand]);
                }(r.out);
            }
            if (e == rl::Event::Dropped) s.dropped = after;
            if (e == rl::Event::Seated) s.seated = after;
            if (e != rl::Event::None && rl::Loads(r.last) && s.loaded < 0) s.loaded = after;
        }
    }
    std::printf("%s, words \"%s\"\n", path, words);
    std::printf("  %-10s %-6s %-34s | shoulder at  for | grabbed | seated | LOADED | dropped\n", "at", "kind", "in the recording");
    int shots = 0, quiet = 0, late = 0, grabbed = 0, real = 0, loaded = 0;
    float sum = 0;
    for (size_t m = 0; m < marks.size(); ++m) {
        const Mark& w = marks[m];
        const Tale& s = tale[m];
        const auto n = [](float v) {
            char b[16];
            std::snprintf(b, sizeof(b), v < 0 ? "   -" : "%4.2f", v);
            return std::string(b);
        };
        std::printf("  %-10.3f %-6s %-34s |  %s  %4.2f |  %s   |  %s  |  %s  |  %s\n", w.t, w.kind.c_str(), w.note.c_str(), n(s.fires).c_str(), s.fired,
                    n(s.took).c_str(), n(s.seated).c_str(), n(s.loaded).c_str(), n(s.dropped).c_str());
        if (w.kind == "shot" || w.kind == "lost") {
            ++shots;
            quiet += s.fires < 0;
            late += s.fires > 0.06f;
            grabbed += s.grabs > 0;
        } else {
            ++real;
            loaded += s.loaded >= 0;
            if (s.loaded >= 0) sum += s.loaded;
        }
    }
    std::printf("  SHOTS %d: silent %d, late %d, taken for a grab %d. RELOADS %d: loaded %d, on average %.2f s after the grip closed\n", shots, quiet, late,
                grabbed, real, loaded, loaded ? sum / loaded : 0.0f);
}
#ifndef REPLAY_ONLY
// ---- Made-up hands ------------------------------------------------------------------------------------------------------

// Hand `h` works on the other arm's empty gun; places are given for the right side and mirrored.
struct Try : Rig {
    int h;
    int grabs = 0, quick = 0, loads = 0, presses = 0;
    float held = 0, first = -1;  // the shoulder weapon's grip, s; and when it began
    double begun = 0;
    bool hinted = false;
    Try(int hand_, bool own = false, const char* words = "") : Rig(words), h(hand_) {
        Set(own ? h : 1 - h, 0);
        To(Rest(), 0.01f);
        Run(1.5f);
        Begin();
    }
    static V3 Rest() { return {17, -28, 21}; }    // in front of the belly: run76's pilot
    static V3 Raised() { return {10, -10, 38}; }
    V3 Place() const { return {24, -42 - 0.406f * (c.height - 175), 6}; }  // where run71 to run78's real grabs were
    V3 Mine(V3 p) const { return {h ? p.x : -p.x, p.y, p.z}; }
    void Begin() {
        grabs = quick = loads = presses = 0;
        held = 0, first = -1;
        hinted = false;
        begun = now;
    }
    void Run(float s) {
        for (int n = static_cast<int>(s * 120 + 0.5f); n > 0; --n) {
            const bool was = shoulder[h];
            Step(1 / 120.0f);
            if (shoulder[h]) {
                held += 1 / 120.0f;
                presses += !was;
                if (first < 0) first = static_cast<float>(now - begun);
            }
            hinted = hinted || out.hint[h];
            grabs += last.event == rl::Event::Grabbed && !last.own;
            quick += last.event == rl::Event::Seated && last.own;
            loads += last.event != rl::Event::None && rl::Loads(last);
        }
    }
    void To(V3 p, float s) {
        const V3 from = hand[h].at, to = Mine(p);
        const int n = std::max(1, static_cast<int>(s * 120));
        for (int k = 1; k <= n; ++k) {
            hand[h].at = vr::Lerp(from, to, rh::SmoothStep(static_cast<float>(k) / n));
            Run(1 / 120.0f);
        }
    }
    void Squeeze(float s) {
        hand[h].grip = true;
        Run(s);
        hand[h].grip = false;
    }
};

void Cases() {
    for (int h = 0; h < 2; ++h) {
        std::printf("-- the %s hand\n", h ? "right" : "left");
        for (const V3 at : {Try::Rest(), V3{8, -25, 22}, V3{20, -36, 21}, V3{3, -35, 23}, V3{24, -10, 25}, V3{30, -20, 8}, Try::Raised()}) {
            Try p(h);
            p.To(at, 0.4f);
            p.Run(1.3f);
            bool each = true;
            for (int k = 0; k < 4; ++k) {
                p.Begin();
                p.Squeeze(0.18f);
                each = each && p.first >= 0 && p.first < 0.02f && p.presses == 1 && std::fabs(p.held - 0.18f) < 0.02f && p.grabs == 0;
                p.Run(0.4f);
            }
            char s[160];
            std::snprintf(s, sizeof(s), "a gun is empty, the hand rests %.0f out %.0f under %.0f ahead of the neck: four shots are four shots, at once", at.x, -at.y, at.z);
            Check(each, s);
        }
        for (const float height : {155.0f, 175.0f, 195.0f})
            for (const float eyes : {-40.0f, 0.0f}) {
                Try p(h, false, (std::string("height ") + std::to_string(height)).c_str());
                p.To(Try::Raised(), 0.3f);
                p.Run(1);
                p.Begin();
                p.pitch = eyes;
                p.To(p.Place() + V3{-3, 4, 6}, 0.4f);
                p.Squeeze(0.5f);
                char s[160];
                std::snprintf(s, sizeof(s), "%.0f cm tall, the hand goes down to the magazine, the eyes %s: taken, and no shot", height, eyes < 0 ? "on it" : "ahead");
                Check(p.grabs == 1 && p.presses == 0, s);
            }
        // By feel: never a look down, slowly, at the spot; `height` left as it is by somebody much shorter or taller.
        for (const float off : {-20.0f, 0.0f, 20.0f}) {
            Try p(h);
            const V3 own = p.Place() - V3{0, 0.406f * off, 0};
            p.To(Try::Raised(), 0.3f);
            p.Run(1);
            p.Begin();
            p.To(own + V3{-9, 14, 12}, 1);
            bool tick = false;
            for (int k = 0; k < 20; ++k) {
                p.To(own + V3{-9, 14, 12} * (1 - (k + 1) / 20.0f), 0.1f);
                tick = tick || p.hinted;
            }
            p.Run(0.5f);
            p.Squeeze(0.5f);
            char s[160];
            std::snprintf(s, sizeof(s), "%.0f cm tall with the words of 175, the eyes never down, the last 22 cm in 2 s: a tick, and the magazine is taken", 175 + off);
            Check(tick && p.grabs == 1 && p.presses == 0, s);
        }
        // Sitting: hands on the thighs, or on a chair's arms.
        for (const V3 at : {V3{15, -48, 28}, V3{29, -40, 27}, V3{12, -50, 34}}) {
            Try p(h);
            p.To(at, 0.4f);
            p.Run(1.6f);
            p.Begin();
            p.Squeeze(0.2f);
            const bool shot = p.first >= 0 && p.first < 0.02f && p.grabs == 0;
            p.Run(1);
            p.Begin();
            p.To(p.Place() + V3{0, 3, 6}, 0.5f);
            p.Squeeze(0.5f);
            Check(shot && p.grabs == 1 && p.presses == 0, "somebody who sits, the hand on a thigh or a chair's arm: a shot from there, and a magazine from the hip");
        }
        {
            Try p(h);
            p.pitch = -42;
            p.To({22, -40, 19}, 0.6f);
            p.Run(4);
            p.Begin();
            p.Squeeze(0.5f);
            Check(p.grabs == 1 && p.presses == 0, "somebody new looks at the magazine that hangs there, the hand still on it for seconds: taken");
        }
        {
            Try p(h);
            p.To(p.Place(), 0.4f);
            p.Run(0.8f);
            p.Begin();
            p.Squeeze(0.5f);
            Check(p.grabs == 1 && p.presses == 0, "it hovers there most of a second, the eyes ahead: taken");
        }
        {
            Try p(h);
            p.To(p.Place(), 0.4f);
            p.Run(3.2f);
            p.Begin();
            p.Squeeze(0.2f);
            Check(p.grabs == 0 && p.first >= 0 && p.first < 0.02f, "it hangs there for seconds, the eyes ahead: the shoulder weapon's");
        }
        for (const bool looks : {false, true}) {
            Try p(h);
            if (looks) p.pitch = -42;
            p.To(p.Place(), 0.4f);
            p.Begin();
            p.Squeeze(0.2f);
            p.Run(0.5f);
            Check(looks ? p.presses == 0 : p.presses == 1 && p.first < 0.22f && std::fabs(p.held - 0.2f) < 0.03f,
                  looks ? "a grab let go on the spot, the eyes on it: no shot, it was meant for the magazine"
                        : "a squeeze right as the hand got there, open again at once, the eyes ahead: the shot comes after all, as long as it was");
        }
        {
            Try p(h);
            p.Set(0, 30);
            p.Set(1, 30);
            p.pitch = -42;
            p.To(p.Place(), 0.4f);
            p.Begin();
            p.Squeeze(0.2f);
            Check(p.grabs == 0 && p.first >= 0 && p.first < 0.02f, "both guns loaded: a shot, even there with the eyes down");
        }
        // The gun itself.
        for (const bool looks : {false, true}) {
            Try p(h, true);
            p.To(Try::Raised(), 0.3f);
            p.Run(1);
            p.Begin();
            if (looks) p.pitch = -42;
            // Run76, 18:42:19: down and up again in half a second, the grip open before it is all the way up.
            p.hand[h].grip = false;
            const V3 from = p.hand[h].at, low = p.Mine({28, -46, 2});
            for (int k = 1; k <= 60; ++k) {
                const float t = k / 60.0f;
                p.hand[h].at = vr::Lerp(from, low, std::sin(vr::kPi * t));
                p.hand[h].grip = t > 0.35f && t < 0.62f;
                p.Run(1 / 120.0f);
            }
            p.Run(0.4f);
            Check(p.quick == 1 && p.loads == 1 && p.presses == 0, looks ? "a dip of the empty gun to the hip, looking: loaded, and no shot" : "a dip of the empty gun to the hip, the eyes ahead: loaded, and no shot");
        }
        {
            Try p(h, true);
            p.To({28, -17, 17}, 0.5f);
            p.Run(1.3f);
            bool each = true;
            for (int k = 0; k < 3; ++k) {
                p.Begin();
                p.Squeeze(0.2f);
                each = each && p.quick == 0 && p.presses == 1 && p.first < 0.02f;
                p.Run(0.5f);
            }
            Check(each, "the empty gun lies near the hip, as in run76 at 18:41:16: its hand's squeezes are shots");
        }
        {
            // The other hand has a magazine for it meanwhile.
            Try p(1 - h);
            p.pitch = -42;
            p.To(p.Place(), 0.4f);
            p.hand[1 - h].grip = true;
            p.Run(0.4f);
            const bool carries = p.out.flow.stage == rl::Stage::InHand;
            const V3 from = p.hand[h].at, low{h ? 28.0f : -28.0f, -46, 2};
            for (int k = 1; k <= 60; ++k) {
                p.hand[h].at = vr::Lerp(from, low, std::sin(vr::kPi * k / 60));
                p.hand[h].grip = k > 20 && k < 40;
                p.Run(1 / 120.0f);
            }
            p.Run(0.4f);
            Check(carries && p.quick == 1 && p.loads == 1, "... also while the other hand has a magazine for it: that one is not needed");
        }
    }
    {
        // Every grip is somebody's: at random, the game and the reload never both have a new one, and a grip nobody took fires.
        uint32_t seed = 7;
        const auto any = [&seed](float a, float b) {
            seed = seed * 1664525u + 1013904223u;
            return a + (b - a) * static_cast<float>(seed >> 8) / 16777216.0f;
        };
        int silent = 0, both = 0, presses = 0;
        for (int n = 0; n < 200; ++n) {
            Try p(n & 1, n & 2);
            for (int k = 0; k < 6; ++k) {
                p.pitch = any(-60, 20);
                p.To({any(-5, 40), any(-60, 0), any(-15, 45)}, any(0.1f, 1));
                p.Run(any(0, 1.5f));
                p.Begin();
                const bool mine = p.ours[p.h];
                p.Squeeze(any(0.1f, 0.5f));
                const bool took = p.grabs + p.quick > 0 || p.out.flow.stage != rl::Stage::Idle || mine || p.ours[p.h];
                p.Run(0.7f);
                ++presses;
                silent += !took && p.presses == 0;
                both += p.presses > 1;
                p.Set(0, p.h == 0 ? (n & 2 ? 0 : 30) : (n & 2 ? 30 : 0));
                p.Set(1, p.h == 1 ? (n & 2 ? 0 : 30) : (n & 2 ? 30 : 0));
            }
        }
        std::printf("      %d squeezes at random: %d lost, %d twice\n", presses, silent, both);
        Check(silent == 0 && both == 0, "at random: no squeeze that took nothing is lost, and none fires twice");
    }
}
#endif
}  // namespace

int main(int argc, char** argv) {
    const char* words = "";
    int files = 0;
    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--words") && i + 1 < argc) words = argv[++i];
        else Replay(argv[i], words), ++files;
    }
#ifndef REPLAY_ONLY
    if (!files) Cases();
#endif
    if (g_failures) std::printf("%d FAILED\n", g_failures);
    return g_failures ? 1 : 0;
}
