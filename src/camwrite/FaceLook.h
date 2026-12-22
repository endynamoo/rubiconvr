#pragma once

// Face-look (docs/FACE-LOOK.md, DESIGN.md M3 "the AC faces where you look"): the headset's yaw, and as an
// option its pitch, drive the game's own camera rig (ChrCam's follow camera, its m_camRot), so the AC turns
// and aims where the player looks, while the head camera stays derived from the head: its yaw base B is
// ours, never read back from the rig we write (section 3 there: a naive write spins). Pure (no Windows or
// game code): face_look_selftest. The thread, the bridge reads and writes and the log are in
// render/FaceLook.cpp.
//
// rubiconvr_face_look.txt next to the game's exe, one word or setting per line, '#' starts a comment:
//   probe                 the read-only probe: which fields follow the camera's yaw and pitch (FieldScan.h)
//   on                    the write path
//   pitch on|off          write the pitch too (default off)
//   smooth 0.06           the AC's yaw follows the look with this time constant, seconds (0..2; 0: at once)
//   deadzone 0            degrees the look may leave the AC's facing before the AC follows (0..45)
//   absorb on|off         the game's own turns (the stick, lock-on) turn the view base too (default on)
//   pitchsign auto|1|-1   m_camRot.x against the camera's pitch (default auto: measured at engage)
//   pitchlimit 60         the written pitch is clamped to +-this many degrees (5..89)
//   recenter              each time the file is saved with it: the head's reference is taken again
//   field yaw|pitch HEX   the follow camera's float to write instead of m_camRot's (default 1e4 / 1e0)
// No file, or nothing but comments: off.

#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "camwrite/CamConfig.h"
#include "camwrite/CamMath.h"
#include "xr/StereoMath.h"

namespace rv::facelook {

using camwrite::CamPose;
using camwrite::V3;

inline constexpr const wchar_t* kFile = L"rubiconvr_face_look.txt";

inline constexpr float kPi = 3.14159265358979f;
inline constexpr float kTwoPi = 6.28318530717959f;
inline constexpr float kDeg = 0.0174532925199433f;  // radians per degree
inline constexpr float kToDeg = 57.2957795130823f;

// ---- Angles (radians; the game's convention: yaw 0 = +Z, positive toward +X, FACE-LOOK.md 2.2) ----------

// To (-pi, pi]. Not finite: 0.
inline float Wrap(float a) {
    if (!std::isfinite(a)) return 0;
    a = std::fmod(a, kTwoPi);
    if (a > kPi) a -= kTwoPi;
    else if (a <= -kPi) a += kTwoPi;
    return a;
}

// The yaw of a direction, the game's atan2(x, z) (its +0x6BF4E0); `fallback` when it points straight up or
// down (the game keeps the old yaw then, too).
inline float YawOf(V3 f, float fallback = 0) {
    return f.x * f.x + f.z * f.z < 1e-10f ? fallback : std::atan2(f.x, f.z);
}
// Its pitch, positive up.
inline float PitchOf(V3 f) { return std::atan2(f.y, std::sqrt(f.x * f.x + f.z * f.z)); }
// The direction on the floor with that yaw.
inline V3 YawDir(float yaw) { return {std::sin(yaw), 0, std::cos(yaw)}; }

// The camera turned to `yaw`, upright, at the same place: the head camera's base (HeadCamera keeps only its
// yaw; acEyes::EyeBase's frame).
inline CamPose WithYaw(CamPose p, float yaw) {
    p.fwd = YawDir(yaw);
    p.up = {0, 1, 0};
    p.right = camwrite::Cross(p.up, p.fwd);
    return p;
}

// Where the head looks, relative to the reference pose (the head camera's g_ref), in the game's convention:
// the same rotation HeadCamera applies (camwrite::HeadFromXr).
struct Look {
    float yaw = 0, pitch = 0;
};
inline Look HeadLook(const stereo::Pose& ref, const stereo::Pose& head, float lastYaw = 0) {
    const camwrite::HeadDelta d = camwrite::HeadFromXr(ref, head);
    const V3 f = camwrite::RotateV(d.q, V3{0, 0, 1});
    return {YawOf(f, lastYaw), PitchOf(f)};
}

// A pose's own yaw on the floor in the game's convention (OpenXR looks down -Z; the game's Z is mirrored).
// HeadLook(ref, head).yaw == Wrap(RefYaw(head) - RefYaw(ref)) for a level head.
inline float RefYaw(const stereo::Pose& p) {
    const stereo::Vec3 f = stereo::Rotate(p.q, {0, 0, -1});
    return YawOf(V3{f.x, 0, -f.z});
}

// `current` moved toward `target` by 1 - e^(-dt/tau), the short way round. tau <= 0: the target at once.
inline float SmoothAngle(float current, float target, float dt, float tau) {
    if (!(tau > 0)) return Wrap(target);
    if (!(dt > 0)) return Wrap(current);
    const float k = 1.0f - std::exp(-dt / tau);
    return Wrap(current + Wrap(target - current) * k);
}

// The dead zone: `target` stays while `look` is within `zone` of it; beyond, it moves to the zone's edge.
inline float DeadZone(float target, float look, float zone) {
    const float d = Wrap(look - target);
    if (std::fabs(d) <= zone) return Wrap(target);
    return Wrap(look - (d > 0 ? zone : -zone));
}

inline float Clamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

// m_camRot.y against the yaw of the camera's forward: the same, or the backward direction's (the character's
// convention, FACE-LOOK.md 2.4). The offset (0 or pi) to add to a world yaw; false when neither is within
// `tol`: then m_camRot.y is not the camera's yaw and nothing is written.
inline bool YawOffset(float camRotYaw, float camYaw, float* offset, float tol = 10 * kDeg) {
    const float d = Wrap(camRotYaw - camYaw);
    if (std::fabs(d) <= tol) {
        *offset = 0;
        return true;
    }
    if (std::fabs(Wrap(d - kPi)) <= tol) {
        *offset = kPi;
        return true;
    }
    return false;
}

// m_camRot.x against the camera's pitch: 1 or -1 once the camera pitches over 3 degrees and the two agree
// in size within 30 %; 0 undecided.
inline int PitchSign(float camRotPitch, float camPitch) {
    if (std::fabs(camPitch) < 3 * kDeg || !std::isfinite(camRotPitch)) return 0;
    const float r = camRotPitch / camPitch;
    if (std::fabs(r - 1) <= 0.3f) return 1;
    if (std::fabs(r + 1) <= 0.3f) return -1;
    return 0;
}

// ---- The switch file -----------------------------------------------------------------------------------

struct Config {
    bool probe = false;
    bool on = false;
    bool pitch = false;
    float smooth = 0.06f;          // seconds
    float deadZone = 0;            // radians
    bool absorb = true;
    int pitchSign = 0;             // 0: auto
    float pitchLimit = 60 * kDeg;  // radians
    bool recenter = false;
    uint32_t yawField = 0x1E4;     // in the follow camera (bridge::layout::kFollowCamYaw)
    uint32_t pitchField = 0x1E0;   // (bridge::layout::kFollowCamRot)

    bool Any() const { return probe || on; }
};

struct ConfigParse {
    Config config;
    std::vector<std::string> notes;   // what was understood, for the log
    std::vector<std::string> errors;  // "line 3: ..."
};

// `followSize`: the follow camera's size, for the field offsets' check.
inline ConfigParse ParseConfig(std::string_view text, uint32_t followSize = 0xAD0) {
    using camwrite::detail::Hex;
    using camwrite::detail::Lower;
    using camwrite::detail::Number;
    using camwrite::detail::Words;
    ConfigParse r;
    Config& c = r.config;
    int lineNo = 0;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(start, end - start);
        start = end + 1;
        ++lineNo;
        const size_t hash = line.find('#');
        if (hash != std::string_view::npos) line = line.substr(0, hash);
        const std::vector<std::string> w = Words(line);
        if (!w.empty()) {
            const std::string key = Lower(w[0]);
            const std::string v1 = w.size() >= 2 ? Lower(w[1]) : "";
            auto error = [&](const std::string& what) { r.errors.push_back("line " + std::to_string(lineNo) + ": " + what); };
            auto onOff = [&](bool* out) {
                if (w.size() == 2 && (v1 == "on" || v1 == "off")) {
                    *out = v1 == "on";
                    r.notes.push_back(key + " " + v1);
                } else {
                    error(key + " takes on or off");
                }
            };
            float v = 0;
            if (key == "probe" && w.size() == 1) {
                c.probe = true;
                r.notes.push_back("probe");
            } else if (key == "on" && w.size() == 1) {
                c.on = true;
                r.notes.push_back("on");
            } else if (key == "off" && w.size() == 1) {
                c.on = false;
                r.notes.push_back("off");
            } else if (key == "pitch") {
                onOff(&c.pitch);
            } else if (key == "absorb") {
                onOff(&c.absorb);
            } else if (key == "smooth") {
                if (w.size() == 2 && Number(w[1], &v) && v >= 0 && v <= 2) {
                    c.smooth = v;
                    r.notes.push_back("smooth " + w[1] + " s");
                } else {
                    error("smooth needs seconds, 0..2");
                }
            } else if (key == "deadzone") {
                if (w.size() == 2 && Number(w[1], &v) && v >= 0 && v <= 45) {
                    c.deadZone = v * kDeg;
                    r.notes.push_back("deadzone " + w[1] + " deg");
                } else {
                    error("deadzone needs degrees, 0..45");
                }
            } else if (key == "pitchsign") {
                if (w.size() == 2 && (v1 == "auto" || v1 == "1" || v1 == "-1" || v1 == "+1")) {
                    c.pitchSign = v1 == "auto" ? 0 : (v1 == "-1" ? -1 : 1);
                    r.notes.push_back("pitchsign " + v1);
                } else {
                    error("pitchsign takes auto, 1 or -1");
                }
            } else if (key == "pitchlimit") {
                if (w.size() == 2 && Number(w[1], &v) && v >= 5 && v <= 89) {
                    c.pitchLimit = v * kDeg;
                    r.notes.push_back("pitchlimit " + w[1] + " deg");
                } else {
                    error("pitchlimit needs degrees, 5..89");
                }
            } else if (key == "recenter" && w.size() == 1) {
                c.recenter = true;
                r.notes.push_back("recenter");
            } else if (key == "field") {
                uint32_t off = 0;
                if (w.size() == 3 && (v1 == "yaw" || v1 == "pitch") && Hex(w[2], &off) && (off & 3) == 0 && off >= 8 &&
                    off + 4 <= followSize) {
                    (v1 == "yaw" ? c.yawField : c.pitchField) = off;
                    r.notes.push_back("field " + v1 + " +0x" + w[2]);
                } else {
                    error("field takes yaw or pitch and a 4-aligned hex offset inside the follow camera");
                }
            } else {
                error("unknown setting '" + w[0] + "'");
            }
        }
        if (end == text.size()) break;
    }
    return r;
}

// ---- The controller: what to write each tick (FACE-LOOK.md 4) -----------------------------------------

inline constexpr float kJump = 45 * kDeg;     // a game change bigger than this in one tick: a jump
// The hold check, per tick (one per game frame) after a write of ours that moved the field by at least
// kMeaningful: HELD when the game's next value is within a quarter of that move from ours, REVERTED when it
// is within a quarter of it from the game's value before our write (the stick moves both alike, so a tick
// where it dominates is neither). Writes stop after a second with kRevertTicks reverts, three times the helds.
inline constexpr float kMeaningful = 0.5f * kDeg;
inline constexpr int kRevertTicks = 10;

struct Inputs {
    bool want = false;       // `on`, and the bridge allows the write
    bool acEyes = false;     // the head camera sits at the AC's eyes in play (not the garage: its gate)
    bool follow = false;     // ChrCam in mode 0 (Follow) long enough, its follow camera a ChrFollowCam2
    bool haveRot = false;    // the yaw and pitch fields read
    float rotYaw = 0, rotPitch = 0;
    bool haveCam = false;    // ChrCam's forward read
    float camYaw = 0, camPitch = 0;
    bool haveHead = false;
    Look head;               // relative to the head camera's reference
    uint32_t refGen = 0;     // changes whenever that reference is taken again
    float refYaw = 0;        // RefYaw(the reference)
    bool haveFacing = false; // the yaw the head camera last turned from (the engage keeps the view)
    float facingYaw = 0;
    float dt = 0;            // seconds since the last tick
};

enum class State : uint8_t {
    Off,         // not wanted, or the head camera is not at the AC's eyes (garage, menus, scenes)
    Waiting,     // wanted, waiting for the rig (mode 0, the follow camera, the head)
    Refused,     // the yaw field is not the camera's yaw: nothing written (retried when the AC eyes return)
    Engaged,     // writing
    Suspended,   // another mode (aim, throw, fall): no writes, the view base kept
    NotHolding,  // the game undid the writes: stopped until the file changes
};

inline const char* StateText(State s) {
    switch (s) {
        case State::Off: return "off";
        case State::Waiting: return "waiting";
        case State::Refused: return "REFUSED";
        case State::Engaged: return "on";
        case State::Suspended: return "suspended";
        case State::NotHolding: return "NOT HOLDING";
    }
    return "?";
}

struct Outputs {
    bool view = false;  // the head camera's yaw base is ours: viewYaw
    float viewYaw = 0;
    bool writeYaw = false;
    float yaw = 0;      // the yaw field's new value
    bool writePitch = false;
    float pitch = 0;    // the pitch field's new value
};

// The second's numbers, for the log and the hold check.
struct Second {
    int ticks = 0, writes = 0;
    int checked = 0, held = 0, reverted = 0;  // the hold check's ticks (kMeaningful moves of ours)
    int jumps = 0;
    float gameTurn = 0;  // the game's own change, summed (radians): the stick, lock-on
    float oursAbs = 0;   // our changes, summed absolute
    // For the log: the share of our moves the game's next change took back (a regression; ~0 held, ~1 undone).
    float oursSq = 0, undoDot = 0;
    float Undo() const { return oursSq > 0 ? -undoDot / oursSq : 0; }
};

class Controller {
public:
    // `on` went away: everything starts again.
    void Reset() { *this = Controller{}; }
    // The file changed while `on` stays: a stop (NotHolding, Refused) is lifted; an engaged state and its
    // view base are kept (the view does not jump when a setting is tuned live).
    void Rearm() {
        if (state_ == State::NotHolding || state_ == State::Refused) state_ = State::Off;
    }

    Outputs Tick(const Config& c, const Inputs& in) {
        Outputs o;
        ++sec_.ticks;
        if (!in.want || !in.acEyes) {
            if (state_ != State::NotHolding) state_ = State::Off;
            engaged_ = false;
            return o;
        }
        if (state_ == State::NotHolding) return o;
        if (!engaged_) {
            if (!in.follow || !in.haveRot || !in.haveCam || !in.haveHead) {
                if (state_ != State::Refused) state_ = State::Waiting;
                return o;
            }
            if (state_ == State::Refused) return o;
            if (!YawOffset(in.rotYaw, in.camYaw, &offset_)) {
                state_ = State::Refused;
                refusedDiff_ = Wrap(in.rotYaw - in.camYaw);
                return o;
            }
            engaged_ = true;
            engagedNow_ = true;
            base_ = Wrap(in.haveFacing ? in.facingYaw : in.camYaw);
            smoothed_ = Wrap(in.rotYaw - offset_);
            target_ = DeadZone(smoothed_, Wrap(base_ + in.head.yaw), c.deadZone);
            lastLeft_ = in.rotYaw;
            ourLast_ = 0;
            refGen_ = in.refGen;
            refYaw_ = in.refYaw;
            pitchSign_ = c.pitchSign;
            pitchWriting_ = false;
        } else if (in.haveRot) {
            // The game's own change since we left the field: the stick, lock-on, a reset.
            const float delta = Wrap(in.rotYaw - lastLeft_);
            if (ourLast_ != 0) {
                sec_.undoDot += ourLast_ * delta;
                sec_.oursSq += ourLast_ * ourLast_;
                const float moved = std::fabs(ourLast_);
                if (moved >= kMeaningful) {
                    ++sec_.checked;
                    if (std::fabs(delta) < 0.25f * moved) ++sec_.held;
                    else if (std::fabs(Wrap(in.rotYaw - beforeLast_)) < 0.25f * moved) ++sec_.reverted;
                }
            }
            if (std::fabs(delta) > kJump) {
                ++sec_.jumps;
                base_ = Wrap(base_ + delta);
                target_ = Wrap(target_ + delta);
            } else if (c.absorb) {
                base_ = Wrap(base_ + delta);
                target_ = Wrap(target_ + delta);
            }
            sec_.gameTurn += delta;
            lastLeft_ = in.rotYaw;
            ourLast_ = 0;
        }
        if (in.refGen != refGen_) {  // a new reference (recenter): the view's yaw stays where it was
            base_ = Wrap(base_ + Wrap(in.refYaw - refYaw_));
            refGen_ = in.refGen;
            refYaw_ = in.refYaw;
        }
        o.view = true;
        o.viewYaw = base_;
        if (!in.follow || !in.haveRot || !in.haveHead) {
            state_ = in.follow ? State::Engaged : State::Suspended;
            return o;
        }
        state_ = State::Engaged;
        // Where the game's camera is now, then toward where the head looks.
        smoothed_ = Wrap(in.rotYaw - offset_);
        target_ = DeadZone(target_, Wrap(base_ + in.head.yaw), c.deadZone);
        smoothed_ = SmoothAngle(smoothed_, target_, in.dt, c.smooth);
        o.writeYaw = true;
        o.yaw = Wrap(smoothed_ + offset_);
        beforeLast_ = in.rotYaw;
        ourLast_ = Wrap(o.yaw - in.rotYaw);
        sec_.oursAbs += std::fabs(ourLast_);
        lastLeft_ = o.yaw;
        ++sec_.writes;
        if (c.pitch) {
            if (!pitchSign_ && in.haveCam && !pitchWriting_) pitchSign_ = PitchSign(in.rotPitch, in.camPitch);
            if (pitchSign_) {
                const float want = Clamp(in.head.pitch, -c.pitchLimit, c.pitchLimit);
                if (!pitchWriting_) {
                    pitchSmoothed_ = Clamp(in.rotPitch * static_cast<float>(pitchSign_), -c.pitchLimit, c.pitchLimit);
                    pitchWriting_ = true;
                }
                pitchSmoothed_ = Clamp(SmoothAngle(pitchSmoothed_, want, in.dt, c.smooth), -c.pitchLimit, c.pitchLimit);
                o.writePitch = true;
                o.pitch = pitchSmoothed_ * static_cast<float>(pitchSign_);
            }
        } else {
            pitchWriting_ = false;
        }
        return o;
    }

    // The write did not land (the bridge refused it): the field still holds the game's value.
    void WriteFailed(float actualYaw) {
        lastLeft_ = actualYaw;
        ourLast_ = 0;
        if (sec_.writes > 0) --sec_.writes;
    }

    // Once a second: the numbers, and the hold check (the game putting its own value back: writes stop).
    Second EndSecond() {
        const Second s = sec_;
        sec_ = Second{};
        if (state_ == State::Engaged && s.reverted >= kRevertTicks && s.reverted > 3 * s.held) {
            state_ = State::NotHolding;
            engaged_ = false;
        }
        return s;
    }

    State state() const { return state_; }
    bool engaged() const { return engaged_; }
    // True once after each engage (for the log line).
    bool TakeEngaged() {
        const bool e = engagedNow_;
        engagedNow_ = false;
        return e;
    }
    float offset() const { return offset_; }
    float base() const { return base_; }
    float target() const { return target_; }
    float smoothed() const { return smoothed_; }
    int pitchSign() const { return pitchSign_; }
    float refusedDiff() const { return refusedDiff_; }

private:
    State state_ = State::Off;
    bool engaged_ = false, engagedNow_ = false;
    float offset_ = 0;
    float base_ = 0;      // B: the head camera's yaw base (world)
    float target_ = 0;    // T: where the AC should face (world), through the dead zone
    float smoothed_ = 0;  // S: the AC's (the rig's) yaw now (world)
    float lastLeft_ = 0;    // the yaw field's value as we left it (written, or read)
    float ourLast_ = 0;     // our last change to it
    float beforeLast_ = 0;  // its value before that change (the game's)
    uint32_t refGen_ = 0;
    float refYaw_ = 0;
    int pitchSign_ = 0;
    bool pitchWriting_ = false;
    float pitchSmoothed_ = 0;
    float refusedDiff_ = 0;
    Second sec_;
};

// ---- The view base as published to the head camera --------------------------------------------------------

// What the face-look thread publishes for the camera write: the yaw base and the reference it was made
// against. A reader on a newer reference corrects it (a recenter between the two: no jump in the view).
struct ViewBase {
    uint32_t on = 0;
    float yaw = 0;
    uint32_t refGen = 0;
    float refYaw = 0;
};

inline float ViewYawFor(const ViewBase& v, uint32_t refGen, float refYaw) {
    return v.refGen == refGen ? v.yaw : Wrap(v.yaw + Wrap(refYaw - v.refYaw));
}

}  // namespace rv::facelook
