#pragma once
// Manual reloads: where a weapon's magazine well is, and the picture's words in rubiconvr_reload.txt
// (docs/RELOAD.md "The magazine and its well"). Pure: magazine_selftest.
//
// A weapon hangs from the hand's L_/R_Weapon_00 bone: +X of it is the barrel, +Y the right gun's upper side [live] and -Y
// the left one's [guess] (docs/HAND-RAY.md 1). So the well is a place in the WEAPON's frame, metres right, up and forward
// of that bone. The default is a guess for a rifle held by its grip (its muzzle is some 1.3 m ahead of the bone and 1.4 m
// above it, by run51's picture); one weapon's own numbers come from the file (`well id N ...`) and, once seen right, go
// into BuiltInWells.
//
// The words (one a line, `#` starts a comment; the other parts' words are left alone):
//   well R U F [TILT [ROLL [SIZE]]]   every weapon's well: metres right, up and forward of the weapon bone; TILT
//                                     degrees the magazine's foot leans forward; ROLL degrees round the barrel (90: it
//                                     goes in from the weapon's left, toward its right); SIZE of the magazine (1)
//   well left|right R U F ...         that arm's weapon
//   well id N R U F ...               the weapon with that id (reload::Ammo), in either arm
//   well bone                         the well where the weapon's learned plan has its magazine (PartPlanStore.h); without a
//                                     plan at the model's own magazine bone, where it has one
//   well bones                        lists the weapon models' bones in the log, once (read only)
//   mesh show                         a magazine in each well and one beside each hand, all the time
//   mesh test [M]                     one magazine M metres (4) ahead of the camera: the drawing alone, no body needed
//   mesh off                          nothing is drawn (the wells are still there); `off`, the whole feature's word, too
//   mesh auto|box|short|drum|shell    the shape for every weapon (auto: by the weapon's magazine)
//   mesh size S                       every magazine S times as large (0.2..5)
//   mesh light L                      ... L times as bright (0.1..5)
//   mesh nodepth                      drawn over everything (the game's depth is not looked at)
//   mesh xray                         what is hidden shows faintly
//   mesh nosparks                     no sparks when it seats
//   mesh noold                        ours does not fall out of an emptied weapon (the game throws its own)
//   mesh drop                         every 2.5 s each weapon's old magazine falls out, with sparks
//   mesh lag N                        the body of N game frames later (-3..3) than the image's own: when the magazine
//                                     swims against the gun at boost speed, the N that stops it says what is off
//   mesh cost                         the GPU's time for it in the log
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <sstream>
#include <string>
#include <vector>

#include "body/BodyPose.h"
#include "reload/MagMesh.h"
#include "reload/PartGlow.h"
#include "reload/ReloadTypes.h"

namespace rv::reload {

using body::Xf;

// ---- The words ------------------------------------------------------------------------------------------------

struct Well {
    // Metres from the weapon bone, in the weapon's frame. The rifle 10020100, measured in run70's picture: its magazine is
    // the box under the barrel, ahead of the grip. The first guess (0.90 up, 0.80 forward) lay on top of the gun.
    float right = 0, up = -0.20f, forward = 1.80f;
    float tilt = 8.0f, roll = 0;                    // degrees
    float size = 1.0f;                              // the magazine's
};

struct WellRow {
    uint32_t weapon = 0;
    Well well;
};

// One weapon's own numbers, seen right in the headset. None has been looked at yet.
inline const std::vector<WellRow>& BuiltInWells() {
    static const std::vector<WellRow> rows = {};
    return rows;
}

struct PictureConfig {
    // Later beats earlier in Find: every weapon's, the arm's, the built-in row, the file's row.
    Well all;
    bool haveAll = false;
    bool haveArm[kArms] = {};
    Well arm[kArms];
    std::vector<WellRow> byId;
    bool useBone = false, listBones = false;
    // The glow on a weapon's own part (PartGlow.h, which has its words).
    bool partGlow = true;
    PartBox partBox;  // every weapon's; length 0: by its plan
    std::vector<PartBoxRow> partById;

    bool show = false, off = false, noDepth = false, xray = false, sparks = true, old = true, drop = false, cost = false;
    int lag = 0;     // game frames
    float test = 0;  // metres; 0: no
    int shape = -1;  // a Shape; -1: by the weapon
    float size = 1.0f, light = 1.0f;

    Well Find(Arm a, uint32_t weapon) const {
        if (weapon) {
            for (size_t i = byId.size(); i-- > 0;)
                if (byId[i].weapon == weapon) return byId[i].well;
            for (const WellRow& r : BuiltInWells())
                if (r.weapon == weapon) return r.well;
        }
        const int i = static_cast<int>(a);
        return haveArm[i] ? arm[i] : all;
    }
    PartBox BoxOf(uint32_t weapon, const PartStep& s, float reach) const {
        for (size_t i = partById.size(); i-- > 0;)
            if (weapon && partById[i].weapon == weapon) return partById[i].box;
        if (partBox.length > 0) return partBox;
        for (const PartBoxRow& r : kPartBoxes)
            if (r.weapon == weapon && (r.bone < 0 || r.bone == s.bone)) return r.box;
        return GuessBox(s, reach);
    }
    // Where Find took it from, for the log.
    const char* Source(Arm a, uint32_t weapon) const {
        for (const WellRow& r : byId)
            if (weapon && r.weapon == weapon) return "its own line in the file";
        for (const WellRow& r : BuiltInWells())
            if (weapon && r.weapon == weapon) return "its own numbers, seen right before";
        return haveArm[static_cast<int>(a)] ? "the arm's line in the file" : haveAll ? "the file's line for every weapon" : "the default, A GUESS";
    }
};

struct PictureParse {
    PictureConfig config;
    std::vector<std::string> errors;
};

namespace wellparse {

inline bool Number(const std::string& s, float* out) {
    char* end = nullptr;
    const float v = std::strtof(s.c_str(), &end);
    if (end == s.c_str() || *end || !std::isfinite(v)) return false;
    *out = v;
    return true;
}

// Three to six numbers from w[at].
inline bool WellNumbers(const std::vector<std::string>& w, size_t at, Well* out) {
    const size_t n = w.size() - std::min(at, w.size());
    if (n < 3 || n > 6) return false;
    Well r;
    float* const to[6] = {&r.right, &r.up, &r.forward, &r.tilt, &r.roll, &r.size};
    for (size_t i = 0; i < n; ++i)
        if (!Number(w[at + i], to[i])) return false;
    if (std::fabs(r.right) > 20 || std::fabs(r.up) > 20 || std::fabs(r.forward) > 20 || std::fabs(r.tilt) > 180 ||
        std::fabs(r.roll) > 360 || !(r.size >= 0.1f && r.size <= 10))
        return false;
    *out = r;
    return true;
}

// Three to five numbers from w[at].
inline bool BoxNumbers(const std::vector<std::string>& w, size_t at, PartBox* out) {
    const size_t n = w.size() - std::min(at, w.size());
    if (n < 3 || n > 5) return false;
    PartBox r;
    float* const to[5] = {&r.length, &r.wide, &r.thick, &r.ahead, &r.out};
    for (size_t i = 0; i < n; ++i)
        if (!Number(w[at + i], to[i])) return false;
    for (const float v : {r.length, r.wide, r.thick})
        if (!(v >= 0.02f && v <= 10)) return false;
    if (std::fabs(r.ahead) > 10 || std::fabs(r.out) > 10) return false;
    *out = r;
    return true;
}

}  // namespace wellparse

inline PictureParse ParsePicture(const std::string& text) {
    PictureParse p;
    PictureConfig& c = p.config;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        line = line.substr(0, line.find('#'));
        for (char& ch : line) ch = static_cast<char>(ch >= 'A' && ch <= 'Z' ? ch - 'A' + 'a' : ch);
        std::istringstream words(line);
        std::vector<std::string> w;
        for (std::string s; words >> s;) w.push_back(s);
        // A UTF-8 mark at the file's start is no part of the first word.
        if (!w.empty() && w[0].size() > 3 && w[0].compare(0, 3, "\xEF\xBB\xBF") == 0) w[0].erase(0, 3);
        if (w.size() == 1 && (w[0] == "off" || w[0] == "on")) c.off = w[0] == "off";  // the whole feature's word
        if (w.empty() || (w[0] != "well" && w[0] != "mesh" && w[0] != "part_glow" && w[0] != "part_box")) continue;  // another part's
        const std::string k = w.size() > 1 ? w[1] : "";
        bool ok = true;
        if (w[0] == "part_glow") {
            ok = w.size() == 2 && (k == "on" || k == "off");
            if (ok) c.partGlow = k == "on";
        } else if (w[0] == "part_box") {
            PartBox v;
            char* end = nullptr;
            const unsigned long id = k == "id" && w.size() > 2 ? std::strtoul(w[2].c_str(), &end, 0) : 0;
            ok = k == "id" ? id && end && !*end && wellparse::BoxNumbers(w, 3, &v) : wellparse::BoxNumbers(w, 1, &v);
            if (ok && id) c.partById.push_back({static_cast<uint32_t>(id), v});
            else if (ok) c.partBox = v;
        } else if (w[0] == "well") {
            Well v;
            if (k == "bone" && w.size() == 2) c.useBone = true;
            else if (k == "bones" && w.size() == 2) c.listBones = true;
            else if (k == "left" || k == "right") {
                const int i = k == "left" ? 0 : 1;
                ok = wellparse::WellNumbers(w, 2, &v);
                if (ok) {
                    c.arm[i] = v;
                    c.haveArm[i] = true;
                }
            } else if (k == "id") {
                char* end = nullptr;
                const unsigned long id = w.size() > 2 ? std::strtoul(w[2].c_str(), &end, 0) : 0;
                ok = id && end && !*end && wellparse::WellNumbers(w, 3, &v);
                if (ok) c.byId.push_back({static_cast<uint32_t>(id), v});
            } else {
                ok = wellparse::WellNumbers(w, 1, &v);
                if (ok) {
                    c.all = v;
                    c.haveAll = true;
                }
            }
        } else {
            float v = 0;
            const bool one = w.size() == 2, number = w.size() == 3 && wellparse::Number(w[2], &v);
            if (k == "show" && one) c.show = true;
            else if (k == "off" && one) c.off = true;
            else if (k == "nodepth" && one) c.noDepth = true;
            else if (k == "xray" && one) c.xray = true;
            else if (k == "nosparks" && one) c.sparks = false;
            else if (k == "cost" && one) c.cost = true;
            else if (k == "noold" && one) c.old = false;
            else if (k == "drop" && one) c.drop = true;
            else if (k == "lag" && number && std::fabs(v) <= 3 && v == std::floor(v)) c.lag = static_cast<int>(v);
            else if (k == "auto" && one) c.shape = -1;
            else if (k == "box" && one) c.shape = static_cast<int>(Shape::Box);
            else if (k == "short" && one) c.shape = static_cast<int>(Shape::Short);
            else if (k == "drum" && one) c.shape = static_cast<int>(Shape::Drum);
            else if (k == "shell" && one) c.shape = static_cast<int>(Shape::Shell);
            else if (k == "test" && one) c.test = 4.0f;
            else if (k == "test" && number && v >= 0.5f && v <= 200) c.test = v;
            else if (k == "size" && number && v >= 0.2f && v <= 5) c.size = v;
            else if (k == "light" && number && v >= 0.1f && v <= 5) c.light = v;
            else ok = false;
        }
        if (!ok) p.errors.push_back(line);
    }
    return p;
}

// ---- Places -----------------------------------------------------------------------------------------------------

inline bool Unit(V3* v) {
    const float l = camwrite::Len(*v);
    if (!(l > 1e-6f) || !std::isfinite(l)) return false;
    *v = *v * (1.0f / l);
    return true;
}

// The place with straight, unit axes that turn the game's way (x cross y = z): z kept, y made square to it. A place
// from another part may be a little off, or mirrored: a mirrored mesh would show its inside.
inline Place Straight(Place p) {
    if (!p.ok || !Unit(&p.z)) return Place{};
    p.y = p.y - p.z * camwrite::Dot(p.y, p.z);
    if (!Unit(&p.y)) {
        p.y = std::fabs(p.z.y) < 0.9f ? V3{0, 1, 0} : V3{0, 0, 1};
        p.y = p.y - p.z * camwrite::Dot(p.y, p.z);
        Unit(&p.y);
    }
    p.x = camwrite::Cross(p.y, p.z);
    if (!body::Finite(p.pos)) return Place{};
    return p;
}

// A place in the space `m` maps to, and back (m: straight unit axes).
inline Place Through(const Place& p, const Xf& m) {
    Place o = p;
    o.pos = body::Apply(m, p.pos);
    o.x = body::ApplyDir(m, p.x);
    o.y = body::ApplyDir(m, p.y);
    o.z = body::ApplyDir(m, p.z);
    return o;
}
inline Place Back(const Place& p, const Xf& m) {
    auto dir = [&](V3 d) { return V3{camwrite::Dot(d, m.r0), camwrite::Dot(d, m.r1), camwrite::Dot(d, m.r2)}; };
    Place o = p;
    o.pos = dir(p.pos - m.t);
    o.x = dir(p.x);
    o.y = dir(p.y);
    o.z = dir(p.z);
    return o;
}

// A weapon in the hand: where it hangs, and which way it lies.
struct Gun {
    bool ok = false;
    V3 grip;                 // the weapon bone's place
    V3 right, up, forward;   // forward along the barrel
};

// From the weapon bone's transform in any space. The axes are docs/HAND-RAY.md's: +X the barrel, and up is +Y for the
// right hand's, -Y for the left's (its arm is the right one's mirrored in Y).
inline Gun GunOf(const Xf& bone, Arm arm) {
    Gun g;
    g.grip = bone.t;
    g.forward = bone.r0;
    if (!body::Finite(bone.t) || !Unit(&g.forward)) return g;
    const V3 up = arm == Arm::Right ? bone.r1 : bone.r1 * -1.0f;
    g.up = up - g.forward * camwrite::Dot(up, g.forward);
    if (!Unit(&g.up)) return g;
    g.right = camwrite::Cross(g.up, g.forward);
    g.ok = true;
    return g;
}

// The well, in the gun's own space. As the hands have a magazine in the fist: z the way in (up out of the fist), y along
// the barrel (the way the fingers point).
inline Place WellPlace(const Gun& g, const Well& w) {
    Place p;
    if (!g.ok) return p;
    constexpr float kRad = 0.017453292f;
    const float ct = std::cos(w.tilt * kRad), st = std::sin(w.tilt * kRad);
    const float cr = std::cos(w.roll * kRad), sr = std::sin(w.roll * kRad);
    p.ok = true;
    p.pos = g.grip + g.right * w.right + g.up * w.up + g.forward * w.forward;
    p.y = g.forward * ct + g.up * st;
    const V3 in = g.up * ct - g.forward * st;
    p.z = in * cr + g.right * sr;
    p.x = in * sr - g.right * cr;
    return p;
}

// The numbers that put a well at `at`: what a magazine bone's place says, for the log and the table.
inline Well NumbersOf(const Gun& g, V3 at) {
    Well w;
    const V3 d = at - g.grip;
    w.right = camwrite::Dot(d, g.right);
    w.up = camwrite::Dot(d, g.up);
    w.forward = camwrite::Dot(d, g.forward);
    return w;
}

// ---- Frame by frame -----------------------------------------------------------------------------------------------

// The newest N frames' values, by the present count at the camera write they belong to. The image at Present was drawn
// from the camera of a few presents ago (aer::Tag::recordOf), and the AC moves up to 0.8 m a frame: a place drawn with
// another frame's body would shake. Not thread-safe.
template <class T, int N = 16>
class ByFrame {
public:
    void Put(uint64_t frame, const T& v) {
        if (!frame) return;
        Slot& s = slots_[frame % N];
        s.frame = frame;
        s.value = v;
        if (frame > newest_ || newest_ - frame > 1000) newest_ = frame;
    }
    // The frame's own, else the newest before it (at most `back` frames), else null. `off`: how many frames before.
    const T* At(uint64_t frame, int back, int* off = nullptr) const {
        for (int i = 0; i <= back && i < N && frame > static_cast<uint64_t>(i); ++i) {
            const Slot& s = slots_[(frame - i) % N];
            if (s.frame != frame - i) continue;
            if (off) *off = i;
            return &s.value;
        }
        return nullptr;
    }
    uint64_t Newest() const { return newest_; }
    void Clear() {
        for (Slot& s : slots_) s = Slot{};
        newest_ = 0;
    }

private:
    struct Slot {
        uint64_t frame = 0;
        T value{};
    };
    Slot slots_[N];
    uint64_t newest_ = 0;
};

}  // namespace rv::reload
