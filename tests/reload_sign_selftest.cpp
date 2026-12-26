// The sign at each gun (docs/RELOAD.md "The sign at the gun"): what it says through real reloads (the hands' own flow, and the times of run91 and
// run96), that it never flickers and goes at once, where it stands (reload/SignPlace.h) with the hands of the recordings, its words; then drawn on
// Direct3D's software device.
//   --png <folder> [--back <folder>]  pictures as the eyes see them, over <back>'s *.rgba, 2560x1440, from recordings of ours
//   --trace <rubiconvr_arm_trace.csv> where the signs of a recorded flight would have stood
//   --gpu                             times it on this PC's own card, some seconds
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "draw_rig.h"
#include "reload/PartPlain.h"
#include "reload/ReloadConfig.h"
#include "reload/ReloadFlow.h"
#include "reload/SignConfig.h"
#include "reload/SignFlow.h"
#include "reload/SignPass.h"
#include "reload/SignPlace.h"

using namespace rv;
using namespace rv::reload;
using namespace rv::reload::sign;

namespace {

int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_failures;
}

constexpr float kDeg = 0.017453292f;
constexpr float kApart = 0.52f;  // metres between the AC's eyes: 64 mm of the pilot's

// ---- A view and two guns, for the pictures ---------------------------------------------------------------------------------------

struct View {
    float yaw = 0, up = 0;
    float tanH = 1.5945f, tanV = 0.8969f;  // the game's picture with `fit width` (run96)
};
V3 Way(float yaw, float up) { return {std::sin(yaw * kDeg) * std::cos(up * kDeg), std::sin(up * kDeg), std::cos(yaw * kDeg) * std::cos(up * kDeg)}; }
Sight SightOf(const View& v) {
    Sight s;
    s.eye = {100, 20, -40};
    s.forward = Way(v.yaw, v.up);
    s.right = vrik::UnitOr(vrik::Cross({0, 1, 0}, s.forward), {1, 0, 0});
    s.up = vrik::Cross(s.forward, s.right);
    s.tanH = v.tanH;
    s.tanV = v.tanV;
    return s;
}
Eye EyeOf(const Sight& s, bool right) {
    Eye e;
    e.right = s.right;
    e.up = s.up;
    e.forward = s.forward;
    e.pos = s.eye + s.right * (right ? 0.5f * kApart : -0.5f * kApart);
    e.p00 = 1 / s.tanH;
    e.p11 = 1 / s.tanV;
    return e;
}
// A gun whose bone is seen so many degrees to the right and up of the middle, this far off, pointing that way (degrees, the same).
GunAt GunSeen(const Sight& s, float across, float up, float away, float points = 0, float pointsUp = 0) {
    const auto in = [&](float a, float e) { const V3 w = Way(a, e); return s.right * w.x + s.up * w.y + s.forward * w.z; };
    GunAt g;
    g.ok = true;
    g.grip = s.eye + in(across, up) * away;
    g.forward = in(points, pointsUp);
    g.up = vrik::UnitOr(V3{0, 1, 0} - g.forward * g.forward.y, s.up);
    return g;
}
Shown Of(Picture p, float since = 1.0f, int left = 5, int size = 30) {
    Shown s;
    s.now = s.before = p;
    s.solid = StrengthOf(p);
    s.size = SizeOf(p);
    s.since = since;
    s.left = left;
    s.share = static_cast<float>(left) / static_cast<float>(size);
    return s;
}
EyePicture PictureOf(rig::Gpu& g, const Sight& s, bool right, bool depth = true) {
    EyePicture p;
    p.image = g.image.Get();
    p.eye = EyeOf(s, right);
    p.lens = rig::kLens;
    if (depth) {
        p.depth = g.depth.Get();
        p.depthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    }
    p.timed = true;
    return p;
}
std::vector<uint8_t> Draw(rig::Gpu& g, SignPass& pass, const rig::Scene& s, const EyePicture& p, const std::vector<Sign>& signs) {
    rig::Show(g, s);
    if (!pass.Draw(g.queue.Get(), p, signs.data(), static_cast<int>(signs.size()))) std::printf("      not drawn: %s\n", pass.Why());
    pass.WaitIdle(60000);
    return rig::Read(g);
}
rig::Scene Load(const rig::Gpu& g, const std::string& path) {
    rig::Scene s = rig::Flat(g, 0.2f, 0.2f, 0.2f, 120);
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "rb") || !f) return s;
    if (std::fread(s.rgba.data(), 1, s.rgba.size(), f) != s.rgba.size()) std::printf("      %s is not %ux%u\n", path.c_str(), g.w, g.h);
    std::fclose(f);
    return s;
}
std::vector<uint8_t> Crop(const std::vector<uint8_t>& p, UINT w, UINT x0, UINT y0, UINT cw, UINT ch) {
    std::vector<uint8_t> o(static_cast<size_t>(cw) * ch * 4);
    for (UINT y = 0; y < ch; ++y) std::memcpy(o.data() + static_cast<size_t>(y) * cw * 4, p.data() + (static_cast<size_t>(y0 + y) * w + x0) * 4, static_cast<size_t>(cw) * 4);
    return o;
}

void Pictures(const std::string& folder, const std::string& back) {
    rig::Gpu g;
    g.w = 2560;
    g.h = 1440;
    SignPass pass;
    if (!rig::Open(g, false) || !pass.Make(g.device.Get(), rig::kFormat, g.w, g.h)) return;
    {
        // The sheet: every picture, large, over dark, middling and bright, and three moments of what moves.
        rig::Gpu& s = g;
        struct Cell {
            Picture p;
            float since, wave;
            int left;
            bool leftGun;
        };
        const Cell cells[] = {{Picture::Low, 0, 1, 5, false},      {Picture::Low, 0, 1, 12, true},      {Picture::Empty, 0.35f, 0, 0, false},   {Picture::Empty, 0.70f, 1, 0, false}, {Picture::Empty, 1.2f, 1, 0, true},
                              {Picture::Magazine, 0.7f, 1, 0, false}, {Picture::Rack, 0.05f, 1, 0, false}, {Picture::Rack, 0.80f, 1, 0, false}, {Picture::Press, 0.1f, 1, 0, false}, {Picture::Spent, 0, 1, 0, false}};
        const float backs[3] = {0.05f, 0.35f, 0.92f};
        std::vector<uint8_t> sheet;
        const UINT cell = 256;
        std::vector<uint8_t> all(static_cast<size_t>(cell) * 10 * cell * 3 * 4);
        for (UINT row = 0; row < 3; ++row) {
            const Sight sight = SightOf({});
            const std::vector<uint8_t> bg = rig::Flat(s, backs[row], backs[row] * 1.02f, backs[row] * 1.05f).rgba;
            for (UINT i = 0; i < 10; ++i) {
                const Cell& c = cells[i];
                Sign one;
                one.where.ok = true;
                one.where.at = sight.eye + sight.forward * 4;
                one.where.x = sight.right;
                one.where.y = sight.up;
                one.where.half = 4 * std::tan(6 * kDeg);
                one.shown = Of(c.p, c.since, c.left);
                one.wave = c.wave;
                one.left = c.leftGun;
                rig::Scene scene;
                scene.rgba = bg;
                scene.metres.assign(static_cast<size_t>(g.w) * g.h, 100.0f);
                EyePicture to = PictureOf(g, sight, false);
                to.eye.pos = sight.eye;
                const std::vector<uint8_t> p = Crop(Draw(g, pass, scene, to, {one}), g.w, g.w / 2 - cell / 2, g.h / 2 - cell / 2, cell, cell);
                for (UINT y = 0; y < cell; ++y) std::memcpy(all.data() + ((static_cast<size_t>(row) * cell + y) * cell * 10 + i * cell) * 4, p.data() + static_cast<size_t>(y) * cell * 4, cell * 4);
            }
        }
        rig::Write(folder + "/sheet.png", cell * 10, cell * 3, all);
    }
    struct Shot {
        const char *name, *back;
        View view;
        float right[5], left[5];  // GunSeen's numbers; the third 0: no such gun
        Picture onRight, onLeft;
        float since;
    };
    const Shot shots[] = {
        {"aim_empty", "aim", {0, 0}, {13, -21, 3.6f, -4, 6}, {-40, -55, 3.6f, 0, -10}, Picture::Empty, Picture::None, 0.75f},
        {"fight_low", "fight", {0, 0}, {11, -24, 3.4f, -4, 1}, {-40, -45, 3.6f, 0, -10}, Picture::Low, Picture::None, 0.75f},
        {"fight_both", "fight", {0, 0}, {11, -24, 3.4f, -4, 1}, {-44, -40, 3.1f, 6, 0}, Picture::Low, Picture::Empty, 0.75f},
        {"down_empty", "down", {0, -30}, {25, -7, 3.6f, -20, 25}, {-40, -55, 3.6f, 0, -10}, Picture::Empty, Picture::None, 0.75f},
        {"rack", "rack", {0, -8}, {8, -26, 3.3f, 6, 8}, {-40, -55, 3.6f, 0, -10}, Picture::Rack, Picture::None, 0.55f},
        {"snow_both", "snow", {0, 0}, {42, -60, 3.4f, 0, -20}, {-44, -58, 3.1f, 6, 0}, Picture::Magazine, Picture::Empty, 0.75f},
        {"city_both", "city", {0, 0}, {18, -36, 3.4f, -12, 0}, {-44, -58, 3.1f, 6, 0}, Picture::Empty, Picture::Low, 0.75f},
    };
    for (const Shot& s : shots) {
        const rig::Scene scene = Load(g, back + "/" + s.back + ".rgba");
        const Sight sight = SightOf(s.view);
        const GunAt guns[2] = {GunSeen(sight, s.left[0], s.left[1], s.left[2], s.left[3], s.left[4]), GunSeen(sight, s.right[0], s.right[1], s.right[2], s.right[3], s.right[4])};
        std::vector<Sign> signs;
        for (int i = 0; i < 2; ++i) {
            const Picture p = i ? s.onRight : s.onLeft;
            if (p == Picture::None) continue;
            Sign one;
            one.where = PlaceOf(guns, i, sight, SizeOf(p), 1, true);
            one.shown = Of(p, s.since, i ? 5 : 3);
            one.shown.solid *= one.where.keep;
            one.wave = 0.8f;
            one.left = i == 0;
            const Eye e = EyeOf(sight, false);
            const rig::Px at = rig::Where(g, e, one.where.at);
            std::printf("      %s: the %s gun's sign at %.0f %.0f, keep %.2f%s\n", s.name, i ? "right" : "left", at.x, at.y, one.where.keep, one.where.edge ? ", at the edge" : "");
            signs.push_back(one);
        }
        std::vector<std::vector<uint8_t>> eyes;
        for (const bool right : {false, true}) eyes.push_back(Draw(g, pass, scene, PictureOf(g, sight, right), signs));
        rig::Write(folder + "/" + s.name + ".png", g.w, g.h, eyes[0]);
        rig::WriteRow(folder + "/" + s.name + "_eyes.png", g, eyes);
    }
}

// ---- The words -------------------------------------------------------------------------------------------------------------------------

bool Has(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }
void Words() {
    const ConfigParse none = ParseConfig("");
    Check(none.config.on && none.errors.empty() && none.config.size == 1 && none.config.bright == 1 && none.config.low == 0.2f && none.config.count && !none.config.tick && none.config.edge &&
              none.config.test == Picture::None && !Config{}.on, "an empty file switches it on with its defaults; no file is off");
    const ConfigParse all = ParseConfig("\xEF\xBB\xBFSIZE 1.4\nbright = 0.7 # a note\nlow 0.3\r\ncount off\ntick\nedge off\nlog off\ntest rack\n");
    Check(all.errors.empty() && all.config.size == 1.4f && all.config.bright == 0.7f && all.config.low == 0.3f && !all.config.count && all.config.tick && !all.config.edge && !all.config.log &&
              all.config.test == Picture::Rack && Has(all.notes, "TEST: PULL the part on top"), "every word, in any case, with marks and notes");
    bool tests = true;
    for (const auto& [word, picture] : {std::pair<const char*, Picture>{"low", Picture::Low}, {"empty", Picture::Empty}, {"magazine", Picture::Magazine}, {"rack", Picture::Rack}, {"press", Picture::Press}, {"off", Picture::None}})
        tests = tests && ParseConfig(std::string("test ") + word).config.test == picture;
    Check(tests, "`test` shows each of them");
    const ConfigParse bad = ParseConfig("size 9\nlow 20\ntest gun\nwobble 3\ncount maybe\n");
    Check(Has(bad.errors, "line 1: size takes 0.5 to 2") && Has(bad.errors, "line 2: low takes 0 to 0.5") && Has(bad.errors, "line 3: ") && Has(bad.errors, "line 4: no word of this file: wobble") &&
              Has(bad.errors, "line 5: ") && bad.config.size == 1 && bad.config.low == 0.2f && bad.config.on, "what it cannot use is named by its line, and changes nothing");
    Check(!ParseConfig("off").config.on && ParseConfig("off\non\n").config.on, "off, and the last word wins (the launcher's choice goes under the file)");
    bool names = true;
    for (int i = 0; i < kPictures; ++i) names = names && *NameOf(static_cast<Picture>(i));
    Check(names, "every picture has a name in the log");
}

// ---- What a gun needs, from the hands' own flow ------------------------------------------------------------------------------------------

constexpr float kStep = 1.0f / 72.0f;

// A pilot with two guns, and the reload as it ships (common/ShippedSwitches.h). Hands in cm from the neck; each gun's well is under its fist.
struct Pilot {
    hands::ReloadFlow flow;
    hands::Config c = hands::ParseConfig("on\nsound on\ngrab zone\nzone_size 30\nzone_front 20\nzone_keep 3\nreach 35\neject flick\nquick_grip off\n").config;
    hands::Mode mode = hands::Mode::Play;
    V3 hand[2] = {Front(0), Front(1)};
    bool grip[2] = {}, trigger[2] = {};
    Ammo ammo[2];
    WeaponPlan plan[2];
    float pending[2] = {-1, -1};  // s until the game has counted the rounds of a loaded gun (run91: 0.36)
    int bonus[2] = {};
    float scale = 8.19f, now = 0;
    hands::Output out;
    Says says;
    GunSign sign[2];
    Config words = ParseConfig("").config;
    // What was seen, with its time: each change of what a sign says.
    struct Turn {
        float at;
        Picture what;
    };
    std::vector<Turn> turns[2];
    float worst = 0;  // the largest change of `solid` in a step
    float before[2] = {};

    static V3 Front(int i) { return {i ? 15.0f : -15.0f, -20, 40}; }
    Pilot() {
        for (int i = 0; i < 2; ++i) {
            ammo[i].ok = true;
            ammo[i].feed = Feed::Magazine;
            ammo[i].weapon = 10020100 + static_cast<uint32_t>(i);
            ammo[i].magazineSize = 30;
            ammo[i].inMagazine = 30;
            ammo[i].reserve = 300;
            ammo[i].total = 1.5f;
        }
        Run(0.5f);
        for (auto& t : turns) t.clear();
        now = 0;
    }
    V3 Hip(int side) const { return {(side ? 1 : -1) * c.hipOut, -hands::HipDown(c), -c.hipBack}; }
    Place World(V3 cm) const {
        Place p;
        p.ok = true;
        p.pos = cm * (scale / 100);
        p.x = {-1, 0, 0};
        p.y = {0, 0, 1};
        p.z = {0, 1, 0};
        return p;
    }
    Place GunBone(int i) const {
        const Place fist = World(hand[i]);
        Place g;
        g.ok = true;
        g.pos = fist.pos;
        g.x = fist.y;
        g.y = i ? fist.z : fist.z * -1.0f;
        g.z = vrik::Cross(g.x, g.y);
        return g;
    }
    void Step() {
        now += kStep;
        hands::Input in;
        in.mode = mode;
        in.dt = kStep;
        in.scale = scale;
        for (int i = 0; i < 2; ++i) {
            if (pending[i] >= 0 && (pending[i] -= kStep) < 0) {
                const int all = ammo[i].inMagazine + ammo[i].reserve;
                ammo[i].inMagazine = std::min(all, ammo[i].magazineSize + bonus[i]);
                ammo[i].reserve = all - ammo[i].inMagazine;
            }
            hands::HandIn& h = in.hand[i];
            h.tracked = true;
            h.rest = h.grip = grip[i];
            h.trigger = trigger[i];
            h.body = hand[i];
            h.world = World(hand[i]);
            h.full = true;
            in.ammo[i] = ammo[i];
            in.ejects[i] = true;
            in.gun[i] = GunBone(i);
            in.well[i] = World(hand[i] + V3{0, -8, 0});
            const RackPose at = RackAt(c.rack, hands::HipDown(c), c.hipBack, i);
            Place r;
            r.y = at.along;
            r.z = at.into;
            in.rack[i] = hands::At(at.mouth * (scale / 100), hands::TurnOf(r));
            plan[i] = ForHands({}, ammo[i], static_cast<Arm>(i), kPlainUp);
            if (plan[i].ok) in.plan[i] = &plan[i];
        }
        out = flow.Step(in, c);
        if (out.flow.eventSeq != seq) {
            seq = out.flow.eventSeq;
            if (Loads(out.flow)) {
                const int w = static_cast<int>(out.flow.eventWeapon);
                pending[w] = 0.36f;
                bonus[w] = out.flow.bonus;
            }
        }
        says = SaysOf(in, out, 0.5f, 0);
        for (int i = 0; i < 2; ++i) {
            sign[i].Step(says.play ? &says.gun[i] : nullptr, words, 1, kStep);
            if (turns[i].empty() ? sign[i].Says() != Picture::None : sign[i].Says() != turns[i].back().what) turns[i].push_back({now, sign[i].Says()});
            const float solid = sign[i].Now().solid;
            worst = std::max(worst, std::fabs(solid - before[i]));
            before[i] = solid;
        }
    }
    void Run(float s) {
        for (int n = static_cast<int>(s / kStep + 0.5f); n > 0; --n) Step();
    }
    void Move(int i, V3 to, float s) {
        const V3 from = hand[i];
        const int n = std::max(1, static_cast<int>(s / kStep + 0.5f));
        for (int k = 1; k <= n; ++k) {
            hand[i] = vrik::Lerp(from, to, hands::SmoothStep(static_cast<float>(k) / static_cast<float>(n)));
            Step();
        }
    }
    // Shots, ten a second, until so many are left.
    void Fire(int i, int left) {
        while (ammo[i].inMagazine > left) {
            --ammo[i].inMagazine;
            Run(0.1f);
        }
    }
    // The other hand takes a magazine at its hip and brings it to gun i.
    // (`far`: behind the hip, so that its own empty gun is not over the magazine that hangs there: that one would take it.)
    void Take(int i, bool far_ = false) {
        const int h = 1 - i;
        if (far_) Move(h, {h ? 60.0f : -60.0f, 0, 20}, 0.3f);
        if (far_) Move(h, {h ? 60.0f : -60.0f, -40, -25}, 0.3f);
        Move(h, Hip(h) + (far_ ? V3{h ? 10.0f : -10.0f, -14, -14} : V3{0, 4, 6}), 0.4f);
        grip[h] = true;
        Run(far_ ? 0.45f : 0.1f);  // with both empty the hands' flow waits a moment for which one is meant
    }
    void Bring(int i) {
        const int h = 1 - i;
        Move(h, hand[i] + V3{0, -8 - c.holdUp - 14, -c.holdAhead}, 0.4f);
        for (int n = 0; n < 150 && out.partAt[i] < 0 && ammo[i].inMagazine == 0 && pending[i] < 0; ++n) Step();
    }
    // ... and pulls what is on top of it.
    void PullRack(int i) {
        const int h = 1 - i;
        const V3 top = hand[i] + V3{0, kPlainUp / scale * 100, kPlainAhead / scale * 100};
        grip[h] = false;
        Move(h, top + V3{0, 3, 0}, 0.3f);
        grip[h] = true;
        Run(0.05f);
        Move(h, top + V3{0, 3, -12}, 0.25f);
        grip[h] = false;
        Run(0.2f);
    }
    std::string Text(int i) const {
        std::string s;
        for (const Turn& t : turns[i]) s += (s.empty() ? "" : ", ") + std::to_string(t.at).substr(0, 5) + " " + NameOf(t.what);
        return s;
    }
    bool Went(int i, std::initializer_list<Picture> want) const {
        std::vector<Picture> w(want), g;
        for (const Turn& t : turns[i]) g.push_back(t.what);
        if (g == w) return true;
        std::printf("      it went: %s\n", Text(i).c_str());
        return false;
    }
    uint32_t seq = 0;
};

void ByHand() {
    using P = Picture;
    for (int i = 0; i < 2; ++i) {
        const char* side = i ? "the right gun" : "the left gun";
        std::printf("      %s\n", side);
        Pilot p;
        p.Fire(i, 0);
        Check(p.says.gun[i].needs == P::Empty && p.out.wants[i], "run empty: it wants a magazine, as the hips' glow has it");
        p.Run(2);
        p.Take(i);
        Check(p.out.flow.stage != Stage::Idle && p.says.gun[i].needs == P::Magazine && !p.out.wants[i], "... which the other hand has: the magazine to the gun");
        p.Bring(i);
        Check(p.out.partAt[i] >= 0 && p.says.gun[i].needs == P::Rack, "it is in: now the part on top, the one that glows");
        const float atRack = p.now;
        p.PullRack(i);
        const float gone = p.turns[i].back().at;
        p.Run(1.5f);
        Check(p.ammo[i].inMagazine >= 30 && p.Went(i, {P::Low, P::Empty, P::Magazine, P::Rack, P::None}), "low, empty, the magazine, the part, and nothing any more, each once");
        Check(p.turns[1 - i].empty() && p.sign[i].Now().solid == 0, "the other gun, full, never had one");
        Check(gone > atRack && p.worst <= kStep / kOut * 1.6f, "it comes and goes softly: no step of it is a jump");
    }
    {
        Pilot p;
        p.Fire(1, 0);
        p.Run(1);
        // The gun itself down onto the magazine at its own hip, without the grip, as it ships.
        const RackPose at = RackAt(p.c.rack, hands::HipDown(p.c), p.c.hipBack, 1);
        p.Move(1, at.mouth + at.into * 22.0f + V3{0, 8, 0}, 0.4f);
        p.Move(1, at.mouth + V3{0, 6, 0}, 0.12f);
        p.Run(1.5f);
        Check(p.ammo[1].inMagazine == 30 && p.Went(1, {P::Low, P::Empty, P::Magazine, P::None}), "the quick reload: the magazine, and done; the part shuts itself and is never asked for");
    }
    {
        // Both empty at once: the right one is loaded first.
        Pilot p;
        p.ammo[0].inMagazine = 1;
        p.Fire(1, 0);
        p.Fire(0, 0);
        p.Run(1);
        Check(p.says.gun[0].needs == P::Empty && p.says.gun[1].needs == P::Empty && p.sign[0].Now().solid > 0.99f && p.sign[1].Now().solid > 0.99f, "both guns empty: both say so");
        p.Take(1, true);
        Check(p.says.gun[0].needs == P::Empty && p.says.gun[1].needs == P::Magazine, "... one is being loaded: each has its own step");
        p.Bring(1);
        Check(p.says.gun[0].needs == P::Empty && p.says.gun[1].needs == P::Rack, "... the part on the one, a magazine for the other");
        p.PullRack(1);
        p.Run(0.5f);
        Check(p.says.gun[0].needs == P::Empty && p.sign[0].Says() == P::Empty && p.sign[1].Says() == P::None, "... and the other's is still there when the first is done");
        p.Move(1, Pilot::Front(1), 0.2f);
        p.Move(0, Pilot::Front(0), 0.3f);
        p.Take(0);
        p.Bring(0);
        p.PullRack(0);
        p.Run(1);
        Check(p.sign[0].Says() == P::None && p.ammo[0].inMagazine >= 30, "both loaded: nothing");
    }
    {
        Pilot p;
        p.Fire(1, 0);
        p.Take(1);
        p.grip[0] = false;
        p.Move(0, Pilot::Front(0), 0.4f);
        p.Run(0.5f);
        Check(p.Went(1, {P::Low, P::Empty, P::Magazine, P::Empty}), "a magazine that is dropped on the way: it is empty again");
    }
    {
        Pilot p;
        p.ammo[1].reserve = 0;
        p.Fire(1, 0);
        p.Run(0.8f);
        const bool waits = p.sign[1].Says() == P::None;
        p.Run(1);
        const float first = p.sign[1].Now().solid;
        p.Run(6);
        Check(waits && p.Went(1, {P::Low, P::None, P::Spent}) && first > 0.99f && p.sign[1].Now().solid < 0.5f && p.sign[1].Now().solid > 0.3f,
              "the last round of all: nothing to load, said once and then only half as bright");
    }
    {
        // A menu in the middle.
        Pilot p;
        p.Fire(1, 0);
        p.Run(1);
        p.mode = hands::Mode::Paused;
        p.Run(0.17f);
        const bool out = p.sign[1].Now().solid <= 0;
        p.Run(3);
        p.mode = hands::Mode::Play;
        p.Run(0.2f);
        Check(out && p.sign[1].Now().solid > 0.95f && p.Went(1, {P::Low, P::Empty, P::None, P::Empty}), "a menu: gone within 0.17 s, and there again after it");
    }
}

void Weapons() {
    // What no hand reloads has no sign, empty or not.
    for (const Feed f : {Feed::Heat, Feed::Single, Feed::Melee, Feed::None, Feed::Unknown}) {
        Pilot p;
        p.ammo[0].feed = f;
        p.ammo[0].inMagazine = 1;
        p.Run(0.5f);
        p.ammo[0].inMagazine = 0;
        p.Run(3);
        if (!p.turns[0].empty() || p.sign[0].Now().solid > 0) {
            Check(false, "a weapon that cools by itself, one that takes single shells, a blade: never a sign");
            return;
        }
    }
    Check(true, "a weapon that cools by itself, one that takes single shells, a blade: never a sign");
    Pilot p;
    p.Fire(1, 0);
    p.Run(1);
    p.ammo[1].ok = false;  // in its holster, or its reload runs by itself so that its parts can be learned
    p.Run(0.3f);
    const bool still = p.sign[1].Now().solid > 0.99f;
    p.Run(0.5f);
    Check(still && p.sign[1].Now().solid == 0, "a gun that is not read keeps its sign for a moment, one that is put away loses it");
    Check(LowAt(30, 0.2f) == 6 && LowAt(18, 0.2f) == 3 && LowAt(12, 0.2f) == 2 && LowAt(200, 0.2f) == 40 && LowAt(5, 0.2f) == 1 && LowAt(3, 0.2f) == 0 && LowAt(1, 0.5f) == 0 && LowAt(30, 0) == 0,
          "low is a fifth: 6 of 30, 3 of 18, 2 of 12; never one of three");
    GunSays g;
    g.known = true;
    g.size = 30;
    g.left = 7;
    const Config c = ParseConfig("").config;
    const Picture seven = Wanted(g, c);
    g.left = 6;
    Check(seven == Picture::None && Wanted(g, c) == Picture::Low, "... the seventh is not");
}

// ---- The recorded reloads ----------------------------------------------------------------------------------------------------------------------

// Seconds after the old magazine flew out, from the `reload:` lines of run91 and run96; under 0: it did not happen.
struct Recorded {
    const char* what;
    int size;
    bool springs;    // its part springs up by itself: it is pressed
    float taken, seated, loaded, counted;
    bool quick;
};
const Recorded kRecorded[] = {
    {"run91 12:25:00, the rack in one second", 30, false, 4.516f, 5.140f, 6.140f, 6.501f, false},
    {"run91 12:25:10, a perfect one", 30, false, 2.710f, 3.417f, 4.000f, 4.366f, false},
    {"run91 12:25:26, nobody came for the rack", 30, false, 3.458f, 3.805f, 5.652f, 6.016f, false},
    {"run91 12:25:36", 30, false, 1.055f, 1.402f, 2.083f, 2.447f, false},
    {"run91 12:25:43", 30, false, 0.819f, 1.165f, 2.153f, 2.515f, false},
    {"run96 10:14:53, slammed in", 30, false, 1.779f, 2.362f, 3.404f, 3.766f, false},
    {"run96 10:15:25, quick", 30, false, 1.156f, 1.449f, 1.464f, 1.819f, true},
    {"run96 10:15:30, quick", 30, false, 1.141f, 1.432f, 1.445f, 1.806f, true},
    {"run96 10:15:35, quick", 30, false, 0.946f, 1.239f, 1.249f, 1.612f, true},
    {"run96 10:31:12, quick, a part that springs up", 18, true, 4.187f, 4.477f, 4.493f, 4.869f, true},
};
void FromTheLogs() {
    const Config c = ParseConfig("").config;
    bool all = true, soon = true, gone = true, never = true, order = true;
    for (const Recorded& r : kRecorded) {
        GunSign s;
        std::vector<Picture> went;
        float emptyAt = -1, goneAt = -1;
        for (float t = -2; t < r.counted + 2; t += kStep) {
            GunSays g;
            g.known = true;
            g.weapon = 10020100;
            g.size = r.size;
            g.left = t < 0 ? std::max(1, static_cast<int>(-t * 10)) : t >= r.counted ? r.size : 0;
            if (t >= 0 && t < r.loaded) g.needs = t >= r.seated ? r.quick ? Picture::None : r.springs ? Picture::Press : Picture::Rack : t >= r.taken ? Picture::Magazine : Picture::Empty;
            s.Step(&g, c, 1, kStep);
            const Shown n = s.Now();
            if (went.empty() || went.back() != s.Says()) went.push_back(s.Says());
            if (emptyAt < 0 && t >= 0 && n.now == Picture::Empty && n.mix > 0.98f && n.solid > 0.98f) emptyAt = t;
            if (goneAt < 0 && t >= r.loaded && n.solid <= 0) goneAt = t - r.loaded;
            if (t > r.loaded + 0.2f && n.solid > 0) never = false;
        }
        const std::vector<Picture> want = r.quick ? std::vector<Picture>{Picture::None, Picture::Low, Picture::Empty, Picture::Magazine, Picture::None}
                                                  : std::vector<Picture>{Picture::None, Picture::Low, Picture::Empty, Picture::Magazine, Picture::Rack, Picture::None};
        if (went != want) {
            std::printf("      %s: %zu pictures\n", r.what, went.size());
            order = false;
        }
        soon = soon && emptyAt >= 0 && emptyAt <= 0.2f;
        gone = gone && goneAt >= 0 && goneAt <= 0.2f;
        all = all && emptyAt >= 0;
    }
    Check(all && soon, "ten recorded reloads: EMPTY is whole within 0.2 s of the last shot");
    Check(order, "... then the magazine, then the part, each once and in its order; a quick one goes from the magazine to nothing");
    Check(gone && never, "... gone within 0.2 s of the last step, and not back while the game still counts the rounds");
    // run96, 10:20:32: empty, a pause after 3.5 s, some moments of play between two menus, and out of the mission.
    GunSign s;
    float most = 0, inMenus = 0;
    for (float t = 0; t < 42.5f; t += kStep) {
        const bool play = t < 3.489f || (t >= 12.770f && t < 12.788f) || (t >= 13.075f && t < 13.080f) || (t >= 34.193f && t < 36.444f) || (t >= 41.897f && t < 42.192f);
        GunSays g;
        g.known = true;
        g.weapon = 10020100;
        g.size = 30;
        g.needs = Picture::Empty;
        s.Step(play ? &g : nullptr, c, 1, kStep);
        if (t > 1 && t < 3.4f) most = std::max(most, s.Now().solid);
        if (t > 3.7f && t < 34) inMenus = std::max(inMenus, s.Now().solid);
    }
    Check(most > 0.99f && inMenus == 0, "run96 10:20:32, empty and into the menus: nothing shows there, not even at the 18 ms of play between two of them");
}

// ---- No flicker, and no word from the hands ------------------------------------------------------------------------------------------------------

void Steady() {
    const Config c = ParseConfig("").config;
    GunSays low, empty;
    low.known = empty.known = true;
    low.weapon = empty.weapon = 1;
    low.size = empty.size = 30;
    low.left = 3;
    empty.needs = Picture::Empty;
    float least = 1, step = 0;
    int turns = 0;
    for (int every = 1; every <= 20; ++every) {
        GunSign s;
        for (int n = 0; n < 40; ++n) s.Step(&low, c, 1, kStep);
        Picture was = s.Says();
        Shown before = s.Now();
        int here = 0;
        for (int n = 0; n < 288; ++n) {  // four seconds
            s.Step((n / every) % 2 ? &low : &empty, c, 1, kStep);
            const Shown now = s.Now();
            here += s.Says() != was;
            was = s.Says();
            least = std::min(least, now.solid);
            if (now.now == before.now) step = std::max(step, std::fabs(now.mix - before.mix));
            before = now;
        }
        turns = std::max(turns, here);
    }
    std::printf("      low and empty in quick turns: at most %d changes of the picture in 4 s, never under %.2f solid\n", turns, least);
    Check(turns <= 12 && least > 0.75f && step < 0.2f, "low and empty in quick turns: the sign stays, and no picture is shorter than a third of a second");
    int seen = 0;
    {
        GunSign s;
        GunSays none = low;
        none.left = 30;
        Picture was = Picture::None;
        for (int n = 0; n < 288; ++n) {
            s.Step(n % 9 == 0 ? &empty : &none, c, 1, kStep);  // a single step, again and again
            seen += s.Says() != was || s.Now().solid > 0;
            was = s.Says();
        }
    }
    Check(seen == 0, "a word of one step alone is no word");
    {
        // The fade where it must not be: eased as well.
        GunSign s;
        for (int n = 0; n < 40; ++n) s.Step(&empty, c, 1, kStep);
        float most = 0, was = s.Now().solid;
        for (int n = 0; n < 40; ++n) {
            s.Step(&empty, c, n % 12 < 6 ? 0.0f : 1.0f, kStep);
            most = std::max(most, std::fabs(s.Now().solid - was));
            was = s.Now().solid;
        }
        Check(most < 0.13f, "a hand that trembles at the edge of the free middle does not make it blink");
    }
    {
        GunSign l;
        for (int n = 0; n < 40; ++n) l.Step(&low, c, 1, kStep);
        const bool three = l.Now().left == 3;
        GunSays full = low;
        full.left = 30;
        bool own = true;
        int went = 0;
        for (int n = 0; n < 40 && l.Now().solid > 0; ++n, ++went) {
            l.Step(&full, c, 1, kStep);
            own = own && l.Now().left == 3;
        }
        Check(three && own && went > 5, "a low gun that is filled up: its sign goes with the number it had");
    }
    Says s;
    s.play = true;
    s.tickMs = 1000;
    Check(Holds(s, 1000) && Holds(s, 1100) && !Holds(s, 1101) && Holds(s, 990) && !Holds(s, 90000), "the hands' word holds for a tenth of a second, also when it is newer than the look at the clock");
    s.play = false;
    Check(!Holds(s, 1000), "... and not in a menu");
    GunSign g;
    for (int n = 0; n < 40; ++n) g.Step(&empty, c, 1, kStep);
    float t = 0;
    for (; g.Now().solid > 0 && t < 1; t += kStep) g.Step(nullptr, c, 1, kStep);
    Check(t + 0.1f <= 0.28f, "the hands fall silent: out within 0.28 s, by itself");
    g = GunSign{};
    g.Step(&empty, c, 1, NAN);
    g.Step(&empty, c, NAN, 5);
    for (int n = 0; n < 40; ++n) g.Step(&empty, c, 1, kStep);
    Check(g.Now().solid > 0.99f && std::isfinite(g.Now().since), "a clock that says nonsense is survived");

    LowTick tick;
    int ticks = 0;
    for (int magazine = 0; magazine < 3; ++magazine) {
        for (int left = 30; left >= 0; --left) {
            GunSays r = low;
            r.left = left;
            for (int n = 0; n < 7; ++n) ticks += tick.Step(r, true, 0.2f);
        }
    }
    GunSays other = low;
    other.weapon = 2;
    const bool swapped = tick.Step(other, true, 0.2f);
    Check(ticks == 3 && !swapped && !tick.Step(other, true, 0.2f), "`tick`: once a magazine, and not for a gun that is low when it is drawn");
}

// ---- Where ------------------------------------------------------------------------------------------------------------------------------------------

struct Dice {
    uint32_t s = 7;
    float operator()(float lo, float hi) {
        s = s * 1664525u + 1013904223u;
        return lo + (hi - lo) * static_cast<float>(s >> 8) / 16777216.0f;
    }
};
void Stands() {
    const Sight s = SightOf({});
    const GunAt none;
    {
        const GunAt right[2] = {none, GunSeen(s, 12, -18, 3.4f)}, left[2] = {GunSeen(s, -12, -18, 3.4f), none};
        const Where r = PlaceOf(right, 1, s, 1, 1, true), l = PlaceOf(left, 0, s, 1, 1, true);
        const V3 dr = r.at - s.eye, dl = l.at - s.eye;
        Check(r.ok && l.ok && !r.edge && vrik::Dot(dr, s.right) > 1.2f && std::fabs(vrik::Dot(dr, s.right) + vrik::Dot(dl, s.right)) < 0.01f && std::fabs(vrik::Dot(dr, s.up) - vrik::Dot(dl, s.up)) < 0.01f,
              "beside the gun, outward: to the right of the right one, to the left of the left one");
        const float deg = std::atan(r.half / vrik::Len(dr)) / kDeg;
        std::printf("      a gun 12 degrees to the right, 18 down: its sign %.0f to the right, %.0f down, %.1f degrees high\n", std::atan2(vrik::Dot(dr, s.right), vrik::Dot(dr, s.forward)) / kDeg,
                    -std::asin(vrik::Dot(dr, s.up) / vrik::Len(dr)) / kDeg, 2 * deg);
        Check(r.keep == 1 && deg > 4 && deg < 6.3f && vrik::Len(dr) < 3.4f && std::fabs(vrik::Dot(r.x, vrik::UnitOr(dr, {}))) < 1e-3f && std::fabs(r.x.y) < 0.01f && r.y.y > 0.8f,
              "about a hand large, nearer than the gun, turned to the pilot and upright");
        // The head turns: the sign stays at the gun.
        float moved = 0;
        const V3 at = PlaceOf(right, 1, SightOf({5, -4}), 1, 1, true).at;
        for (float yaw = 4; yaw <= 14; yaw += 2) {
            const Where w = PlaceOf(right, 1, SightOf({yaw, -yaw}), 1, 1, true);
            moved = std::max(moved, vrik::Len(w.at - at));
        }
        Check(moved < 0.02f, "it goes with the gun, not with the head");
        // Far out in the world, at any speed: only what is between the eyes and the gun counts.
        Sight there = s;
        GunAt gun[2] = {none, right[1]};
        const V3 off{2100, 300, -1800};
        there.eye = there.eye + off;
        gun[1].grip = gun[1].grip + off;
        Check(vrik::Len(PlaceOf(gun, 1, there, 1, 1, true).at - r.at - off) < 0.005f, "... the same two kilometres on: the AC's own speed is not in it");
    }
    // Any gun anywhere, both hands.
    Dice dice;
    int covered = 0, onLine = 0, outside = 0, bad = 0, whole = 0, count = 0;
    for (int n = 0; n < 40000; ++n) {
        const Sight v = SightOf({dice(-180, 180), dice(-60, 50)});
        const GunAt guns[2] = {GunSeen(v, dice(-170, 60), dice(-85, 40), dice(1, 6), dice(-40, 40), dice(-50, 40)), GunSeen(v, dice(-60, 170), dice(-85, 40), dice(1, 6), dice(-40, 40), dice(-50, 40))};
        for (int i = 0; i < 2; ++i) {
            const float scale = n % 3 ? 1.0f : 0.7f, words = n % 5 ? 1.0f : 1.6f;
            const Where w = PlaceOf(guns, i, v, scale, words, true);
            if (!w.ok) {
                ++bad;
                continue;
            }
            ++count;
            whole += w.keep > 0.99f;
            const V3 look = w.at - v.eye;
            const float half = std::atan(w.half / vrik::Len(look)) / kDeg;
            covered += w.keep > 0.01f && DegBetween(look, v.forward) - half < kMiddleDeg - kFadeDeg;
            for (const GunAt& g : guns) {
                const V3 line = g.grip + g.forward * 60 - v.eye;
                onLine += w.keep > 0.01f && DegBetween(line, v.forward) < kAimsWithin - 7 && DegBetween(line, look) < half + 1;
            }
            for (const bool right : {false, true}) {
                const Eye e = EyeOf(v, right);
                for (int k = 0; k < 4; ++k) {
                    const V3 p = ToView(e, w.at + w.x * ((k & 1 ? 0.9f : -0.9f) * w.half) + w.y * ((k & 2 ? 0.9f : -0.9f) * w.half));  // they are round
                    if (!(p.z > 0.2f && std::fabs(p.x / p.z) < v.tanH && std::fabs(p.y / p.z) < v.tanV) && outside < 3)
                        std::printf("      out: %.2f %.2f %.2f at %.2f, half %.1f deg\n", p.x / p.z, p.y / p.z, p.z, vrik::Len(look), half);
                    outside += !(p.z > 0.2f && std::fabs(p.x / p.z) < v.tanH && std::fabs(p.y / p.z) < v.tanV);
                }
            }
        }
    }
    std::printf("      %d places: %.0f %% wholly seen\n", count, 100.0 * whole / count);
    Check(bad == 0 && covered == 0, "the middle of the view stays free, wherever the hands are");
    Check(onLine == 0, "... and where either gun is aimed at");
    Check(outside == 0, "all four corners are in both eyes' pictures, wherever the gun is: at the edge when it is out of sight");
    Check(whole > count / 2, "... and mostly it is to be seen");
    // The gun on its way: up from the hip, behind the back, down past the feet. A hundredth of its way at a time.
    float jump = 0;
    const auto walk = [&](auto way) {
        V3 was;
        for (int k = 0; k <= 400; ++k) {
            const GunAt guns[2] = {none, way(static_cast<float>(k) / 400)};
            const Where w = PlaceOf(guns, 1, s, 1, 1, true);
            const V3 at = vrik::UnitOr(w.at - s.eye, {});
            if (k) jump = std::max(jump, DegBetween(at, was));
            was = at;
        }
    };
    walk([&](float t) { return GunSeen(s, 40 - 30 * t, -85 + 95 * t, 3.4f); });
    walk([&](float t) { return GunSeen(s, 20 + 150 * t, -20 - 20 * t, 3.4f); });
    walk([&](float t) { return GunSeen(s, 30, -40 - 45 * t, 3.0f - t); });
    std::printf("      the largest step of the sign for a gun that moves 0.25 to 0.4 degrees: %.2f\n", jump);
    Check(jump < 1.0f, "it never jumps on the way, also where it goes to the picture's edge");
    {
        const GunAt down[2] = {none, GunSeen(s, 25, -70, 3)};
        const Where on = PlaceOf(down, 1, s, 1, 1, true), off = PlaceOf(down, 1, s, 1, 1, false);
        Check(on.edge && off.edge && ToView(EyeOf(s, false), off.at).y / ToView(EyeOf(s, false), off.at).z < -s.tanV, "a gun that hangs down: its sign waits at the picture's edge; `edge off` leaves it down there");
        const GunAt behind[2] = {GunSeen(s, -160, -30, 3), GunSeen(s, 160, -30, 3)};
        Check(vrik::Dot(PlaceOf(behind, 0, s, 1, 1, true).at - s.eye, s.right) < 0 && vrik::Dot(PlaceOf(behind, 1, s, 1, 1, true).at - s.eye, s.right) > 0, "a gun behind the back: on its own side");
        GunAt odd[2] = {none, GunSeen(s, 10, -10, 3)};
        odd[1].grip.x = NAN;
        Check(!PlaceOf(odd, 1, s, 1, 1, true).ok && !PlaceOf(odd, 0, s, 1, 1, true).ok, "no place, no sign");
    }
    // The thinnest line on it, at its smallest (`size 0.5`, a gun held far out): half a width of 0.018 of the sign.
    Check(2 * 0.018f * kLeastDeg * 0.5f >= 0.07f, "nothing on it is thinner than 0.07 degrees");
}

// ---- Drawn ---------------------------------------------------------------------------------------------------------------------------------------------

Sign SignAt(const Sight& s, Picture p, float across, float up, float away, bool left = false) {
    Sign o;
    const V3 look = Way(across, up);
    const V3 dir = s.right * look.x + s.up * look.y + s.forward * look.z;
    o.where.ok = true;
    o.where.at = s.eye + dir * away;
    o.where.x = vrik::UnitOr(vrik::Cross({0, 1, 0}, dir), s.right);
    o.where.y = vrik::Cross(dir, o.where.x);
    o.where.half = away * std::tan(6 * kDeg);
    o.shown = Of(p);
    o.wave = 1;
    o.left = left;
    return o;
}
int Differs(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, size_t at) {
    int d = 0;
    for (size_t c = 0; c < 3; ++c) d = std::max(d, std::abs(a[at * 4 + c] - b[at * 4 + c]));
    return d;
}
// Amber: much red, little blue.
bool Amber(const std::vector<uint8_t>& p, size_t at) { return p[at * 4] > 150 && p[at * 4 + 2] < 90; }

void Drawn() {
    const bool debug = rig::Debug();
    rig::Gpu g;
    g.w = 1280;
    g.h = 720;
    if (!rig::Open(g, true)) {
        std::printf("SKIP: no Direct3D 12 WARP device here\n");
        return;
    }
    SignPass pass;
    const bool made = pass.Make(g.device.Get(), rig::kFormat, g.w, g.h);
    Check(made && pass.Fits(rig::kFormat, g.w, g.h) && !pass.Fits(rig::kFormat, g.w + 1, g.h) && pass.Room(SignPass::kSlots) && !pass.Lost() && pass.Linear(), "the shaders compile and everything is made, once");
    if (!made) return;
    const Sight s = SightOf({});
    const rig::Scene grey = rig::Flat(g, 0.4f, 0.4f, 0.4f, 300);
    {
        rig::Show(g, grey);
        Sign off = SignAt(s, Picture::Empty, 20, -15, 3);
        off.shown.solid = 0;
        Sign nothing = SignAt(s, Picture::None, 20, -15, 3), nowhere = SignAt(s, Picture::Empty, 20, -15, 3);
        nowhere.where.ok = false;
        const Sign all[] = {off, nothing, nowhere};
        bool ok = true;
        for (const Sign& one : all) ok = ok && pass.Draw(g.queue.Get(), PictureOf(g, s, false), &one, 1);
        Check(ok && rig::Read(g) == grey.rgba && pass.GpuMs() == 0 && pass.Room(SignPass::kSlots), "nothing to show: the picture is untouched to the bit, and the card gets no work");
    }
    {
        // Both eyes: the amber ring's middle is where the maths of each eye has it.
        double worst = 0;
        double apart = 1e9;
        for (const float away : {2.2f, 3.4f, 5.0f}) {
            for (const bool left : {false, true}) {
                const Sign one = SignAt(s, Picture::Empty, left ? -26.0f : 26.0f, -18, away, left);
                double at[2] = {};
                for (const bool right : {false, true}) {
                    const EyePicture to = PictureOf(g, s, right);
                    const std::vector<uint8_t> p = Draw(g, pass, grey, to, {one});
                    double x0 = 1e9, x1 = -1e9, y0 = 1e9, y1 = -1e9;
                    for (UINT y = 0; y < g.h; ++y)
                        for (UINT x = 0; x < g.w; ++x)
                            if (Amber(p, static_cast<size_t>(y) * g.w + x)) {
                                x0 = std::min(x0, x + 0.0);
                                x1 = std::max(x1, x + 1.0);
                                y0 = std::min(y0, y + 0.0);
                                y1 = std::max(y1, y + 1.0);
                            }
                    // The box of the ring's outer edge, by the test's own maths: the plate's outline at 1 - 0.065 + 0.048 of its half.
                    double wx0 = 1e9, wx1 = -1e9, wy0 = 1e9, wy1 = -1e9;
                    for (int k = 0; k < 720; ++k) {
                        const float a = static_cast<float>(k) * 0.5f * kDeg, h = 0.983f, r = 0.323f;
                        const float cx = std::cos(a) >= 0 ? h - r : r - h, cy = std::sin(a) >= 0 ? h - r : r - h;
                        const rig::Px q = rig::Where(g, to.eye, one.where.at + one.where.x * ((cx + r * std::cos(a)) * one.where.half) + one.where.y * ((cy + r * std::sin(a)) * one.where.half));
                        wx0 = std::min(wx0, q.x);
                        wx1 = std::max(wx1, q.x);
                        wy0 = std::min(wy0, q.y);
                        wy1 = std::max(wy1, q.y);
                    }
                    worst = std::max({worst, std::fabs(x0 - wx0), std::fabs(x1 - wx1), std::fabs(y0 - wy0), std::fabs(y1 - wy1)});
                    at[right] = (x0 + x1) / 2;
                }
                apart = std::min(apart, at[0] - at[1]);
            }
        }
        std::printf("      the ring's edges are at most %.2f pixels from where they belong; the eyes see it at least %.0f pixels apart\n", worst, apart);
        Check(worst < 1.6 && apart > 25, "both eyes see the same sign, each from its own place: it stands an arm away");
    }
    {
        // Behind the gun: the left half of the picture is something 2 m away.
        const Sign one = SignAt(s, Picture::Empty, 0, 0, 3.4f);
        rig::Scene half = grey;
        for (UINT y = 0; y < g.h; ++y)
            for (UINT x = 0; x < g.w / 2; ++x) half.metres[static_cast<size_t>(y) * g.w + x] = 2.0f;
        EyePicture to = PictureOf(g, s, false);
        to.eye.pos = s.eye;
        const std::vector<uint8_t> p = Draw(g, pass, half, to, {one}), open = Draw(g, pass, grey, to, {one});
        double hidden = 0, there = 0, clear = 0, same = 0;
        int alpha = 0;
        for (UINT y = 0; y < g.h; ++y) {
            for (UINT x = 0; x < g.w; ++x) {
                const size_t at = static_cast<size_t>(y) * g.w + x;
                (x < g.w / 2 ? hidden : clear) += Differs(p, grey.rgba, at);
                (x < g.w / 2 ? there : same) += Differs(open, grey.rgba, at);
                alpha += p[at * 4 + 3] != 77;
            }
        }
        std::printf("      behind something: %.0f %% of it is left; beside it %.0f %%\n", 100 * hidden / there, 100 * clear / same);
        Check(hidden < 0.42 * there && hidden > 0.02 * there && clear > 0.99 * same, "behind the gun only a shadow of it is left, beside the gun all of it");
        Check(alpha == 0, "the picture's own alpha is left alone");
        to.depth = nullptr;
        const std::vector<uint8_t> over = Draw(g, pass, half, to, {one});
        Check(over == open, "without a depth it is drawn over everything");
    }
    {
        // Told apart without colours: by how light the pictures are, and by what is hollow.
        const auto grays = [&](Picture w, float since) {
            Sign one = SignAt(s, w, 0, 0, 3.4f);
            one.shown = Of(w, since);
            one.shown.solid = one.shown.size = 1;
            EyePicture to = PictureOf(g, s, false);
            to.eye.pos = s.eye;
            const std::vector<uint8_t> p = Draw(g, pass, rig::Flat(g, 0.1f, 0.1f, 0.1f, 300), to, {one});
            std::vector<float> o(p.size() / 4);
            for (size_t i = 0; i < o.size(); ++i) o[i] = 0.30f * p[i * 4] + 0.59f * p[i * 4 + 1] + 0.11f * p[i * 4 + 2];
            return o;
        };
        double least = 1e9;
        const Picture all[] = {Picture::Low, Picture::Empty, Picture::Magazine, Picture::Rack, Picture::Press, Picture::Spent};
        std::vector<std::vector<float>> seen;
        for (const Picture w : all) seen.push_back(grays(w, 0.8f));
        for (size_t a = 0; a < seen.size(); ++a)
            for (size_t b = a + 1; b < seen.size(); ++b) {
                int n = 0;
                for (size_t i = 0; i < seen[a].size(); ++i) n += std::fabs(seen[a][i] - seen[b][i]) > 60;
                least = std::min(least, static_cast<double>(n));
            }
        std::printf("      in grey, the two most alike differ in %.0f pixels\n", least);
        Check(least > 450, "every picture is told from every other in plain grey");
        const std::vector<float> down = grays(Picture::Empty, 0.25f), up = grays(Picture::Empty, 1.1f);
        int n = 0;
        for (size_t i = 0; i < down.size(); ++i) n += std::fabs(down[i] - up[i]) > 60;
        Check(n > 400, "the magazine moves up into the gun");
    }
    {
        // The left gun's points the other way; its number does not.
        const auto shot = [&](Picture w, bool left) {
            Sign one = SignAt(s, w, 0, 0, 3.4f, left);
            EyePicture to = PictureOf(g, s, false);
            to.eye.pos = s.eye;
            return Draw(g, pass, grey, to, {one});
        };
        const std::vector<uint8_t> l = shot(Picture::Rack, true), r = shot(Picture::Rack, false), nl = shot(Picture::Low, true), nr = shot(Picture::Low, false);
        int off = 0;
        for (UINT y = 0; y < g.h; ++y)
            for (UINT x = 0; x < g.w; ++x) off += Differs(l, r, static_cast<size_t>(y) * g.w + x) > 0 && std::abs(l[(static_cast<size_t>(y) * g.w + x) * 4] - r[(static_cast<size_t>(y) * g.w + (g.w - 1 - x)) * 4]) > 40;
        Check(off < 60 && l != r && nl == nr, "each gun's picture has the barrel to the middle of the view; the number is never mirrored");
    }
    {
        const Sign two[] = {SignAt(s, Picture::Empty, -26, -18, 3, true), SignAt(s, Picture::Rack, 26, -18, 3)};
        const std::vector<uint8_t> both = Draw(g, pass, grey, PictureOf(g, s, false), {two[0], two[1]}), a = Draw(g, pass, grey, PictureOf(g, s, false), {two[0]}), b = Draw(g, pass, grey, PictureOf(g, s, false), {two[1]});
        int off = 0, seenA = 0, seenB = 0;
        for (size_t i = 0; i < both.size() / 4; ++i) {
            const bool inA = Differs(a, grey.rgba, i) > 0;
            off += Differs(both, inA ? a : b, i) > 0;
            seenA += inA;
            seenB += Differs(b, grey.rgba, i) > 0;
        }
        Check(off == 0 && seenA > 5000 && seenB > 5000, "both at once are the same two as alone");
    }
    // As the Present thread would: more than the slots hold, without waiting.
    const Sign one = SignAt(s, Picture::Empty, 20, -15, 3);
    int drawn = 0;
    for (int n = 0; n < 40; ++n)
        if (pass.Room(2)) drawn += pass.Draw(g.queue.Get(), PictureOf(g, s, false), &one, 1) && pass.Draw(g.queue.Get(), PictureOf(g, s, true), &one, 1);
    Check(drawn >= 4 && pass.WaitIdle(60000), "forty frames at once: both eyes or neither, and nobody waits");
    pass.GpuMs();
    pass.Release();
    Check(!pass.Made() && !pass.Draw(g.queue.Get(), PictureOf(g, s, false), &one, 1) && pass.Make(g.device.Get(), DXGI_FORMAT_R10G10B10A2_UNORM, g.w, g.h) && !pass.Linear(),
          "freed and made again, also for a picture without a view for linear light");
    if (debug) Check(rig::Errors(g.device.Get()) == 0, "the Direct3D debug layer has nothing to say");
}

void Cost(UINT width, UINT height, float tanH, float tanV) {
    rig::Gpu g;
    g.w = width;
    g.h = height;
    SignPass pass;
    if (!rig::Open(g, false) || !pass.Make(g.device.Get(), rig::kFormat, g.w, g.h)) {
        std::printf("no graphics card to time it on\n");
        return;
    }
    rig::Show(g, rig::Flat(g, 0.2f, 0.2f, 0.2f, 60));
    View v;
    v.tanH = tanH;
    v.tanV = tanV;
    const Sight s = SightOf(v);
    for (const Picture p : {Picture::Low, Picture::Empty, Picture::Rack}) {
        const Sign two[2] = {SignAt(s, p, -26, -18, 3, true), SignAt(s, p, 26, -18, 3)};
        LARGE_INTEGER t0, t1, f;
        QueryPerformanceFrequency(&f);
        double cpu = 0;
        for (int i = 0; i < 3000;) {  // without a pause, or the card slows its clock down
            if (!pass.Room(1)) {
                YieldProcessor();
                continue;
            }
            pass.GpuMs();
            const EyePicture to = PictureOf(g, s, i % 2 == 1);
            QueryPerformanceCounter(&t0);
            pass.Draw(g.queue.Get(), to, two, 2);
            QueryPerformanceCounter(&t1);
            cpu += static_cast<double>(t1.QuadPart - t0.QuadPart) / static_cast<double>(f.QuadPart);
            ++i;
        }
        pass.WaitIdle(5000);
        std::printf("%-30s on both guns, %ux%u an eye: GPU %.3f ms for both eyes; %.0f us of the thread for both\n", NameOf(p), g.w, g.h, 2 * pass.GpuMs(), cpu / 3000 * 2e6);
    }
}

// ---- A recorded flight -----------------------------------------------------------------------------------------------------------------------------------

void Trace(const std::string& path) {
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "rb") || !f) {
        std::printf("%s is not there\n", path.c_str());
        return;
    }
    std::vector<std::string> names;
    std::string line;
    const auto next = [&] {
        line.clear();
        for (int c; (c = std::fgetc(f)) != EOF;) {
            if (c == '\n') return true;
            if (c != '\r') line += static_cast<char>(c);
        }
        return !line.empty();
    };
    const auto cut = [](const std::string& s) {
        std::vector<std::string> o(1);
        for (const char c : s) {
            if (c == ',') o.emplace_back();
            else o.back() += c;
        }
        return o;
    };
    struct Side {
        int seen = 0, edge = 0, out = 0, faded = 0, gone = 0;
        double across = 0, up = 0;
    } side[2];
    while (next()) {
        if (line.empty() || line[0] == '#') continue;
        const std::vector<std::string> w = cut(line);
        if (names.empty()) {
            names = w;
            continue;
        }
        if (w.size() != names.size()) continue;
        const auto at = [&](const std::string& n) {
            const size_t i = static_cast<size_t>(std::find(names.begin(), names.end(), n) - names.begin());
            return i < w.size() ? std::strtof(w[i].c_str(), nullptr) : 0.0f;
        };
        const auto v3 = [&](const std::string& n) { return V3{at(n + "_x"), at(n + "_y"), at(n + "_z")}; };
        Sight s;
        s.tanH = 1.5945f;
        s.tanV = 0.8969f;
        s.eye = v3("eye");
        s.forward = vrik::UnitOr(v3("fwd"), {0, 0, 1});
        s.right = vrik::UnitOr(vrik::Cross({0, 1, 0}, s.forward), {1, 0, 0});
        s.up = vrik::Cross(s.forward, s.right);
        const V3 ac = v3("ac");
        const stereo::Quat q{at("ac_qx"), at("ac_qy"), at("ac_qz"), at("ac_qw")};
        GunAt guns[2];
        for (int i = 0; i < 2; ++i) {
            const std::string n = i ? "r" : "l";
            const V3 hand = v3(n + "_hand"), barrel = v3(n + "_barrel");
            if (vrik::Len(hand) < 0.1f || vrik::Len(barrel) < 0.5f) continue;
            guns[i].ok = true;
            guns[i].forward = vrik::Rot(q, barrel);
            guns[i].grip = ac + vrik::Rot(q, hand) + guns[i].forward * 0.64f;  // the palm, from the hand's bone
            guns[i].up = vrik::UnitOr(V3{0, 1, 0} - guns[i].forward * guns[i].forward.y, {0, 1, 0});
        }
        for (int i = 0; i < 2; ++i) {
            const Where p = PlaceOf(guns, i, s, 1, 1, true);
            if (!p.ok) continue;
            Side& o = side[i];
            ++o.seen;
            o.edge += p.edge;
            const V3 there = ToView(EyeOf(s, false), PlaceOf(guns, i, s, 1, 1, false).at);  // where it would be without the edge
            o.out += !(there.z > 0.2f && std::fabs(there.x / there.z) < s.tanH && std::fabs(there.y / there.z) < s.tanV);
            o.faded += p.keep < 0.9f;
            o.gone += p.keep < 0.1f;
            Eye middle = EyeOf(s, false);
            middle.pos = s.eye;
            const V3 v = ToView(middle, p.at);
            o.across += std::atan2(v.x, v.z) / kDeg;
            o.up += std::atan2(v.y, std::hypot(v.x, v.z)) / kDeg;
        }
    }
    std::fclose(f);
    for (int i = 0; i < 2; ++i) {
        const Side& o = side[i];
        const double n = std::max(1, o.seen);
        std::printf("the %s gun's sign, %d frames: held in the picture %.0f %%, without that out of it %.0f %%; faded %.1f %%, gone %.1f %%; %.0f degrees across and %.0f up on average\n", i ? "right" : "left", o.seen, 100 * o.edge / n, 100 * o.out / n,
                    100 * o.faded / n, 100 * o.gone / n, o.across / n, o.up / n);
    }
}

}  // namespace

int main(int argc, char** argv) {
    std::string folder, back, trace;
    bool gpu = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--trace" && i + 1 < argc) trace = argv[i + 1];
        gpu |= std::string(argv[i]) == "--gpu";
        if (std::string(argv[i]) == "--png" && i + 1 < argc) folder = argv[i + 1];
        if (std::string(argv[i]) == "--back" && i + 1 < argc) back = argv[i + 1];
    }
    if (gpu) {
        Cost(2560, 1440, 1.5945f, 0.8969f);  // what the game draws with `fit width`
        Cost(2944, 3216, 1.30f, 1.30f);
        return 0;
    }
    if (!trace.empty()) {
        Trace(trace);
        return 0;
    }
    if (!folder.empty()) {
        Pictures(folder, back);
        return 0;
    }
    Words();
    ByHand();
    Weapons();
    FromTheLogs();
    Steady();
    Stands();
    Drawn();
    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
