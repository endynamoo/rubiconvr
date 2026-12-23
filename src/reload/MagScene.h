#pragma once
// Manual reloads: which magazines are in the picture (docs/RELOAD.md "The magazine and its well"). It keeps the AC's body,
// both guns and the hands' flow for the last few game frames, and lists what to draw for the frame an image was drawn
// from: at boost speed the AC moves 0.7 m a frame, so a magazine placed with another frame's body would shake.
//
// Everything on the AC is kept in the AC's own space and put into the world with the image's own frame; what falls is in
// the world. Not thread-safe (reload/MagazineView.cpp has the lock). Pure: magazine_selftest.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "body/BodyPose.h"
#include "reload/HipRack.h"
#include "reload/MagMesh.h"
#include "reload/MagMotion.h"
#include "reload/PartGlow.h"
#include "reload/ReloadTypes.h"
#include "reload/WellMath.h"

namespace rv::reload {

inline constexpr int kMostItems = 32;
inline constexpr int kMostLights = 6;  // things lit by the picture around them; the others share the first light

// What of a thing is drawn: itself, its outline (the shape a little larger, behind it: after it), or the soft glow round it.
// Hole: nothing at all, but the outline after it leaves it out. For a thing that the game draws itself.
enum class Layer : uint8_t { Itself, Outline, Glow, Hole };

struct DrawItem {
    Shape shape = Shape::Box;
    Layer layer = Layer::Itself;
    Place at;             // in the world
    V3 scale{1, 1, 1};
    float solid = 1;      // 0..1
    float shines = 0;     // over 0: a spark, this bright
    float glow = 0;       // 0..1: the orange that says "here"
    float stretch = 0;    // a glow round a line along x: half its length, in widths of the glow
    float hidden = 0;     // how solid it stays behind the scene, at least
    int light = 0;        // which light
};

// The lights, by what stands in them: each eases by itself, so a thing keeps its own.
inline constexpr int kLightHand = 0, kLightWell = 1, kLightFall = 3, kLightShown = 5;  // well: +0 left, +1 right; fall: +0, +1

// The magazines at the hips.
inline constexpr float kRackHidden = 0.45f;  // how solid behind the AC's own chest and thighs: they stand where hips are
inline constexpr float kRackHalo = 1.25f;    // metres round it that glow

// What the image can show, from between the eyes: the magazines at the hips are asked for only then, so looking ahead
// costs nothing.
struct Sight {
    Xf camera;             // x right, y up, z ahead
    float tanH = 1, tanV = 1;
    float eyes = 0;        // metres: either eye this far to a side
    bool Sees(V3 at, float radius) const {
        const V3 d = at - camera.t;
        const float x = std::fabs(camwrite::Dot(d, camera.r0)) - eyes, y = std::fabs(camwrite::Dot(d, camera.r1)), z = camwrite::Dot(d, camera.r2);
        return z > -radius && x - z * tanH < radius * std::sqrt(1 + tanH * tanH) && y - z * tanV < radius * std::sqrt(1 + tanV * tanV);
    }
};

// A weapon's own part that glows: a hole where the game draws it, then the glow round its length, then its outline. The hole
// first, so that neither lies over the game's part. The glow is a sheet through the part, turned to the eye about its length.
inline constexpr int kPlateItems = 3;
inline int PlateItems(const Place& at, V3 size, float solid, float glow, const Xf& camera, DrawItem out[kPlateItems]) {
    Place sheet;
    sheet.ok = true;
    sheet.pos = at.pos;
    sheet.x = at.y;
    sheet.y = camwrite::Cross(at.pos - camera.t, at.y);
    if (!at.ok || !Unit(&sheet.y)) return 0;
    sheet.z = camwrite::Cross(sheet.x, sheet.y);
    const float half = 0.5f * size.y;
    for (int k = 0; k < kPlateItems; ++k) {
        DrawItem& d = out[k];
        d = DrawItem{};
        const bool halo = k == 1;
        d.shape = halo ? Shape::Halo : Shape::Plate;
        d.layer = halo ? Layer::Glow : k ? Layer::Outline : Layer::Hole;
        d.at = halo ? sheet : at;
        const float more = k == 2 ? 2 * kPartLine : 0.0f;
        d.scale = halo ? V3{half + kPartHalo, kPartHalo, kPartHalo} : size + V3{more, more, more};
        d.stretch = halo ? half / kPartHalo : 0.0f;
        d.solid = solid;
        d.glow = glow;
        d.hidden = kPartHidden;
        d.light = kLightShown;
    }
    return kPlateItems;
}

// What the arms' thread knows after it solved a frame.
struct BodyIn {
    uint64_t frame = 0;      // the present count at the camera write
    double at = 0;           // seconds, any steady clock
    bool placed = false;     // the AC's place was read
    V3 pos;                  // world = pos + turn * model
    stereo::Quat turn;
    bool haveWeapon[kArms] = {};
    Xf weapon[kArms];        // the weapon bones, in the AC's space
    bool haveFlow = false;
    Flow flow;
    bool haveRacks = false;
    Racks racks;
    PartNow part[kArms];     // of the parts that glow (Racks::part)
};

class Scene {
public:
    // How many frames back a body still stands in for a missing one.
    static constexpr int kFramesBack = 4;

    // The weapon's magazine well for the hands, with the AC where they have it. From the newest guns solved (a frame old:
    // the hands ask before this frame's are out; Step puts the magazine right again).
    bool WellOf(Arm arm, const Xf& ac, Place* out) {
        const int i = static_cast<int>(arm);
        *out = Place{};
        if (!now_.placed || !now_.well[i].ok) return false;
        given_[i] = now_.well[i];
        *out = Straight(Through(now_.well[i], ac));
        return out->ok;
    }

    // Every event once, before the Step of its frame. `flow.magazine`: where it was let go (Dropped).
    void Happened(const Flow& flow, const Ammo ammo[kArms], double at) {
        for (int i = 0; i < kArms; ++i)
            if (ammo[i].ok) ammo_[i] = ammo[i];
        if (waiting_ < kWaiting) wait_[waiting_++] = {flow, at};
    }
    void SetAmmo(Arm arm, const Ammo& a) {
        if (a.ok) ammo_[static_cast<int>(arm)] = a;
    }
    // The weapon's own magazine bone, in the weapon bone's space (`well bone`); not ok: it has none.
    void SetBone(Arm arm, bool ok, V3 at) {
        bone_[static_cast<int>(arm)] = {ok, at};
    }

    // ... and the well of its learned plan (`well bone`), which knows the way in as well; weapon 0: none.
    void SetPlan(Arm arm, uint32_t weapon, const Well& w) {
        plan_[static_cast<int>(arm)] = {weapon, w};
    }
    // Where this weapon's well comes from with `well bone`, for the log; null: its numbers.
    const char* FromBone(Arm arm) const {
        const int i = static_cast<int>(arm);
        if (plan_[i].weapon && plan_[i].weapon == ammo_[i].weapon) return "its learned plan, `well bone`";
        return bone_[i].ok ? "its model's magazine bone, `well bone`" : nullptr;
    }

    void Step(const BodyIn& in, const PictureConfig& c) {
        Body b;
        b.at = in.at;
        b.placed = in.placed;
        b.ac = body::FromQs({in.pos, in.turn, V3{1, 1, 1}});
        for (int i = 0; i < kArms; ++i) {
            const Arm arm = static_cast<Arm>(i);
            if (!in.haveWeapon[i]) continue;
            Well w = c.Find(arm, ammo_[i].weapon);
            b.gun[i] = GunOf(in.weapon[i], arm);
            if (c.useBone && plan_[i].weapon && plan_[i].weapon == ammo_[i].weapon) {
                const float size = w.size;
                w = plan_[i].well;
                w.size = size;
            } else if (c.useBone && bone_[i].ok && b.gun[i].ok) {
                const Well by = NumbersOf(b.gun[i], body::Apply(in.weapon[i], bone_[i].at));
                w.right = by.right;
                w.up = by.up;
                w.forward = by.forward;
            }
            b.well[i] = WellPlace(b.gun[i], w);
            b.look[i] = LookFor(c, i, w);
        }
        Speed(in);
        if (in.placed) {
            if (in.haveFlow) Magazine(in.flow, in.haveRacks ? in.racks.onGun : 1.0f, &b);
            if (in.haveRacks) b.racks = in.racks;
            for (int i = 0; i < kArms && in.haveRacks && c.partGlow; ++i) {
                const PartLight& l = in.racks.part[i];
                if (l.at < 0 || l.solid <= 0 || !in.haveWeapon[i] || !in.part[i].ok) continue;
                const Arm arm = static_cast<Arm>(i);
                const PartBox box = c.BoxOf(l.weapon, in.part[i].step, in.part[i].reach);
                b.plate[i] = Straight(Through(PlateAt(in.part[i], arm, box), in.weapon[i]));
                b.plateSize[i] = PlateSize(box);
            }
            for (int k = 0; k < waiting_; ++k) Act(wait_[k].flow, wait_[k].at, b, c);
            if (c.drop && in.at >= nextDrop_) {
                nextDrop_ = in.at + 2.5;
                for (int i = 0; i < kArms; ++i) Out(static_cast<Arm>(i), in.at, b, true);
            }
            waiting_ = 0;
        }
        if (b.magazine.ok) last_ = b.magazine;
        for (Place& g : given_) g = Place{};
        now_ = b;
        bodies_.Put(in.frame, b);
    }

    struct Seen {
        bool body = false;  // the frame's AC was known (or one of a few frames before it)
        int late = 0;       // ... that many frames before
        int things = 0;     // magazines, not sparks
        int racks = 0;      // of these, at the hips
        int parts = 0;      // weapons' own parts that glow; no magazines
    };
    // What to draw into the image of game frame `frame`, the solid ones first. `sight`: what that image can show.
    int Items(uint64_t frame, const PictureConfig& c, const Sight& sight, double now, DrawItem* out, int most, Seen* seen) const {
        const Xf& camera = sight.camera;
        int n = 0;
        *seen = Seen{};
        auto add = [&](const Place& at, const Look& look, int light, float solid) {
            if (!at.ok || n >= most || solid <= 0) return;
            DrawItem& d = out[n++];
            d = DrawItem{};
            d.shape = look.shape;
            d.at = at;
            d.scale = V3{look.size, look.size, look.size};
            d.solid = solid;
            d.light = light;
            ++seen->things;
        };
        if (c.off) return 0;
        if (c.test > 0) {
            // Upright, turning slowly about its own middle.
            Place p;
            p.ok = true;
            const float a = static_cast<float>(std::fmod(now, 12.0) / 12.0) * 6.2831853f;
            p.z = V3{0, 1, 0};
            p.y = V3{std::sin(a), 0, std::cos(a)};
            p = Straight(p);
            const Look look = Shaped(c, Look{}, 1.0f);
            p.pos = camera.t + camera.r2 * c.test - p.z * (MiddleOf(look).z * look.size);
            add(p, look, kLightHand, 1);
        }
        int late = 0;
        const int64_t want = static_cast<int64_t>(frame) + c.lag;
        const Body* b = want > 0 ? bodies_.At(static_cast<uint64_t>(want), kFramesBack, &late) : nullptr;
        if (!b || !b->placed) return n;
        seen->body = true;
        seen->late = late;
        add(Straight(Through(b->magazine, b->ac)), b->inHand, kLightHand, 1);
        if (c.show) {
            for (int i = 0; i < kArms; ++i) {
                add(Straight(Through(b->well[i], b->ac)), b->look[i], kLightWell + i, 1);
                const Gun& g = b->gun[i];
                if (!g.ok) continue;
                Place p;
                p.ok = true;
                p.y = g.forward;
                p.z = g.up;
                // Its middle beside the fist, on the arm's outer side.
                p.pos = g.grip + g.right * (i == 0 ? -kBeside : kBeside) - g.up * (MiddleOf(b->look[i]).z * b->look[i].size);
                add(Straight(Through(p, b->ac)), b->look[i], kLightShown, 1);
            }
        }
        for (size_t i = 0; i < falling_.size(); ++i) {
            const float age = static_cast<float>(b->at - falling_[i].at);
            add(FallAt(falling_[i].what, age), falling_[i].what.look, kLightFall + static_cast<int>(i % 2), FallSolid(age));
        }
        for (int i = 0; i < kArms; ++i) {
            const RackSide& r = b->racks.side[i];
            if (r.solid <= 0 || !r.at.ok || n + 3 > most) continue;
            const Look& look = b->look[static_cast<int>(r.weapon)];
            const Place at = Straight(Through(r.at, b->ac));
            const V3 middle = at.pos + at.z * (MiddleOf(look).z * look.size);
            if (!at.ok || !sight.Sees(middle, kRackHalo * look.size)) continue;
            const int first = n;
            if (r.glow > 0) {
                Place flat;  // facing the eyes
                flat.ok = true;
                flat.pos = middle;
                flat.x = camera.r0;
                flat.y = camera.r1;
                flat.z = camera.r2;
                add(flat, Look{Shape::Halo, kRackHalo * look.size}, kLightShown, r.solid);
                out[n - 1].layer = Layer::Glow;
            }
            add(at, look, kLightShown, r.solid);
            if (r.glow > 0) {
                add(at, look, kLightShown, r.solid);
                out[n - 1].layer = Layer::Outline;
            }
            for (int k = first; k < n; ++k) {
                out[k].glow = r.glow;
                out[k].hidden = kRackHidden;
            }
            seen->things -= n - first - 1;
            ++seen->racks;
        }
        for (int i = 0; i < kArms; ++i) {
            const PartLight& l = b->racks.part[i];
            const Place at = Straight(Through(b->plate[i], b->ac));
            const V3 size = b->plateSize[i];
            if (!at.ok || l.solid <= 0 || n + kPlateItems > most || !sight.Sees(at.pos, 0.5f * camwrite::Len(size) + kPartHalo)) continue;
            const int more = PlateItems(at, size, l.solid, l.glow, camera, out + n);
            n += more;
            seen->parts += more > 0;
        }
        if (c.sparks) {
            for (const Burst& s : bursts_) {
                if (!s.well.ok) continue;
                const float age = static_cast<float>(b->at - s.at);
                for (int i = 0; i < kSparks && n < most; ++i) {
                    Place p;
                    float length = 0, bright = 0;
                    if (!Spark(s.well, s.seed, i, age, &p, &length, &bright)) continue;
                    DrawItem& d = out[n++];
                    d = DrawItem{};
                    d.shape = Shape::Spark;
                    d.at = Straight(Through(p, b->ac));
                    d.scale = V3{0.022f, 0.022f, length};
                    d.shines = bright;
                    if (!d.at.ok) --n;
                }
            }
        }
        return n;
    }

    // For the log: the newest guns, and their wells in the AC's space.
    const Gun& GunNow(Arm a) const { return now_.gun[static_cast<int>(a)]; }
    const Place& WellNow(Arm a) const { return now_.well[static_cast<int>(a)]; }
    const Look& LookNow(Arm a) const { return now_.look[static_cast<int>(a)]; }
    uint32_t WeaponNow(Arm a) const { return ammo_[static_cast<int>(a)].weapon; }
    Feed FeedNow(Arm a) const { return ammo_[static_cast<int>(a)].feed; }
    // Why the hands get no well for this arm's weapon; "" when they do.
    const char* NoWell(Arm a) const {
        if (!bodies_.Newest()) return "the arms are not solved (rubiconvr_vrik.txt `arms on`, in a mission)";
        if (!now_.placed) return "the AC's place is not read";
        if (!now_.gun[static_cast<int>(a)].ok) return "its bone is not in this AC's skeleton";
        return now_.well[static_cast<int>(a)].ok ? "" : "its numbers make no place";
    }
    V3 Velocity() const { return velocity_; }
    uint32_t Fell() const { return fell_; }

private:
    static constexpr float kBeside = 0.75f;  // metres from the grip, `mesh show`'s second magazine
    static constexpr int kWaiting = 8;

    struct Body {
        double at = 0;
        bool placed = false;
        Xf ac;
        Gun gun[kArms];
        Place well[kArms];
        Look look[kArms];
        Place magazine;  // the hands', in the AC's space; not ok: none
        Look inHand;
        Racks racks;     // the same space
        Place plate[kArms];  // round the weapons' parts that glow, the same space; not ok: none
        V3 plateSize[kArms];
    };
    struct Drop_ {
        Falling what;
        double at = 0;
    };
    struct Burst {
        Place well;  // in the AC's space
        uint32_t seed = 0;
        double at = 0;
    };

    static V3 MiddleOf(const Look& l) {
        static const std::array<V3, kShapes> middles = [] {
            std::array<V3, kShapes> m;
            for (int i = 0; i < kShapes; ++i) m[static_cast<size_t>(i)] = MakeMesh(static_cast<Shape>(i)).Centre();
            return m;
        }();
        return middles[static_cast<size_t>(l.shape)];
    }
    static Look Shaped(const PictureConfig& c, Look l, float size) {
        if (c.shape >= 0) l.shape = static_cast<Shape>(c.shape);
        l.size *= c.size * size;
        return l;
    }
    Look LookFor(const PictureConfig& c, int arm, const Well& w) const { return Shaped(c, LookOf(ammo_[arm]), w.size); }

    // The AC's own speed, for what falls off it: evened out, and a jump (a restart, a cut) is none.
    void Speed(const BodyIn& in) {
        if (!in.placed) return;
        const double dt = in.at - lastAt_;
        const V3 step = in.pos - lastPos_;
        if (lastAt_ > 0 && dt > 0.001 && dt < 0.1) {
            const V3 v = step * static_cast<float>(1.0 / dt);
            velocity_ = camwrite::Len(v) > 400.0f ? V3{} : velocity_ + (v - velocity_) * 0.3f;
        } else if (dt >= 0.1 || lastAt_ <= 0) {
            velocity_ = V3{};
        }
        if (dt > 0.001 || lastAt_ <= 0) {
            lastAt_ = in.at;
            lastPos_ = in.pos;
        }
    }

    // The hands' magazine, from the world into the AC's space. On the well's line it goes with the gun as it is now, not
    // as it was when the hands asked. `onGun`: how far the quick reload's has come from the hip to it.
    void Magazine(const Flow& f, float onGun, Body* b) const {
        if (f.stage == Stage::Idle || !f.magazine.ok) return;
        const int w = static_cast<int>(WeaponOf(f));
        b->magazine = Straight(Back(f.magazine, b->ac));
        b->inHand = b->look[w];
        const float k = f.stage == Stage::Seating ? (f.own ? std::clamp(onGun, 0.0f, 1.0f) : 1.0f) : f.stage == Stage::Magnet ? std::clamp(f.pull, 0.0f, 1.0f) : 0.0f;
        if (!b->magazine.ok || k <= 0 || !given_[w].ok || !b->well[w].ok) return;
        const Place moved = Through(Back(b->magazine, XfOf(given_[w])), XfOf(b->well[w]));
        Place p = b->magazine;
        p.pos = p.pos + (moved.pos - p.pos) * k;
        p.y = p.y + (moved.y - p.y) * k;
        p.z = p.z + (moved.z - p.z) * k;
        p = Straight(p);
        if (p.ok) b->magazine = p;
    }
    static Xf XfOf(const Place& p) {
        Xf x;
        x.r0 = p.x;
        x.r1 = p.y;
        x.r2 = p.z;
        x.t = p.pos;
        return x;
    }

    void Act(const Flow& f, double at, const Body& b, const PictureConfig& c) {
        const int w = static_cast<int>(f.eventWeapon);
        switch (f.event) {
            case Event::OldOut:
                if (c.old) Out(f.eventWeapon, at, b, false);
                break;
            case Event::Dropped: {
                // The hands say where; else where it was last seen.
                const Place from = f.magazine.ok ? f.magazine : Through(last_, b.ac);
                if (f.magazine.ok || last_.ok) Fall(from, b.look[w], false, at);
                break;
            }
            case Event::Seated: {
                // Where it went in: with the hands' made-up wells (`sim`) that is not the gun's own.
                const Place p = last_.ok ? last_ : b.well[w];
                if (p.ok) Sparks(p, at);
                break;
            }
            default: break;
        }
        if (f.event == Event::Dropped || f.event == Event::Seated) last_ = Place{};
    }
    void Out(Arm arm, double at, const Body& b, bool sparks) {
        const int i = static_cast<int>(arm);
        if (!b.well[i].ok) return;
        Fall(Through(b.well[i], b.ac), b.look[i], true, at);
        if (sparks) Sparks(b.well[i], at);
    }
    void Fall(const Place& from, const Look& look, bool thrown, double at) {
        Drop_& d = falling_[fell_ % falling_.size()];
        ++fell_;
        d.at = at;
        d.what = Drop(from, velocity_, look, MiddleOf(look), thrown, fell_);
    }
    void Sparks(const Place& well, double at) {
        Burst& s = bursts_[burst_ % bursts_.size()];
        ++burst_;
        s = {well, burst_, at};
    }

    ByFrame<Body> bodies_;
    Body now_;
    Place given_[kArms];  // the wells handed out since the last Step
    Ammo ammo_[kArms];
    struct {
        bool ok = false;
        V3 at;
    } bone_[kArms];
    struct {
        uint32_t weapon = 0;
        Well well;
    } plan_[kArms];
    struct {
        Flow flow;
        double at = 0;
    } wait_[kWaiting];
    int waiting_ = 0;
    Place last_;  // the magazine as last seen on its way, in the AC's space
    std::array<Drop_, 4> falling_;
    std::array<Burst, 2> bursts_;
    uint32_t fell_ = 0, burst_ = 0;
    V3 velocity_, lastPos_;
    double lastAt_ = 0, nextDrop_ = 0;
};

}  // namespace rv::reload
