#pragma once

// M3, the AC's eyes: the head's TRUE transform (docs/HEAD-TRANSFORM.md). The owner, 2026-12-22: "can't we
// grab the vector of its space and just hand that to our camera?" Four sources of the head bone in the
// world, chosen by the head file's `source` word (rubiconvr_cam_head.txt):
//   rest  the skeleton's rest pose on PlayerIns +0x5F0, its height only (as before this file; the default:
//         6 m above the real head, which the head file's eye_up -6.0 takes back by hand)
//   body  the rest pose's head on the character's own matrix (the physics module's position, at the feet, and
//         its quaternion): the real place, steady (no animation), turning and leaning with the AC; offsets 0
//   pose  the moving pose's head (Havok's hkaPose, read in sync: body/BodyFind.h ReadPoseBone) on the same
//         matrix: the animated head, position AND orientation (it bobs with the walk and the boost)
//   draw  the head as the renderer drew it: a rigid matrix in a draw's constants (the list mirror's detours,
//         render/DrawHide.cpp), taken relative to the character's matrix of the frame it was drawn in and
//         placed on this frame's; while no such matrix is tracked: pose, then body
// and the probe behind rubiconvr_head_xf.txt, which logs every candidate side by side once a second with how
// steadily each drawn matrix sits against each memory source (rubiconvr_head_xf.log).
//
// This header is pure (no Windows, no D3D12, no game memory): head_xf_selftest.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "body/BodyPose.h"
#include "body/DrawHide.h"

namespace rv::headxf {

using body::Xf;
using camwrite::V3;

// ---- The head file's word -----------------------------------------------------------------------------------

enum class Source : uint8_t { Rest = 0, Pose = 1, Draw = 2, Body = 3 };

inline const char* SourceText(Source s) {
    return s == Source::Pose ? "pose" : s == Source::Draw ? "draw" : s == Source::Body ? "body" : "rest";
}
inline Source SourceOf(int v) { return v == 1 ? Source::Pose : v == 2 ? Source::Draw : v == 3 ? Source::Body : Source::Rest; }
// `word` in lower case. False: not a source.
inline bool ParseSource(const std::string& word, int* out) {
    if (word == "rest") *out = 0;
    else if (word == "pose") *out = 1;
    else if (word == "draw") *out = 2;
    else if (word == "body") *out = 3;
    else return false;
    return true;
}

// The model's front is its -Z: the hands, the fingers and the weapons point there, and its left side is +X
// [live, run51's `vrik: probe:` lines]. The physics module's quaternion turns the model as it is, so the AC's
// front in the world is that quaternion's -Z (its +Z, the "physics" yaw of the facing lines, is the AC's back:
// 180 deg from the chase camera's yaw in every line of run51).
inline constexpr float kModelFrontZ = -1.0f;
inline V3 FrontOf(const Xf& chr) { return chr.r2 * kModelFrontZ; }

// What the anchor came from in the end (a source falls back when it has nothing).
enum class Used : uint8_t { RestToday, RestChr, PoseChr, Draw };
inline const char* UsedText(Used u) {
    switch (u) {
        case Used::RestToday: return "the rest pose on +0x5F0 (height only)";
        case Used::RestChr: return "the rest pose on the character's matrix";
        case Used::PoseChr: return "the moving pose on the character's matrix";
        case Used::Draw: return "the drawn head on the character's matrix";
    }
    return "?";
}

// What the anchor thread has for one frame, and which the source takes. `drawLocal`: the drawn head relative
// to the character's matrix (Tracker::Best), when one is fresh.
struct Choice {
    Used used = Used::RestToday;
    V3 pos;
    bool hasRot = false;
    Xf rot;  // the bone's world axes (t unused)
};
inline Choice Choose(Source want, V3 restToday, bool hasChr, const Xf& chr, const Xf& restChr, bool poseOk, const Xf& poseChr,
                     bool drawOk, const Xf& drawLocal) {
    Choice c;
    c.pos = restToday;
    if (want == Source::Rest) return c;
    if (want == Source::Body) {
        if (hasChr) {
            c.used = Used::RestChr;
            c.pos = restChr.t;
            c.hasRot = true;
            c.rot = restChr;
        }
        return c;
    }
    if (want == Source::Draw && drawOk && hasChr) {
        const Xf w = body::Compose(drawLocal, chr);
        c.used = Used::Draw;
        c.pos = w.t;
        c.hasRot = true;
        c.rot = w;
        return c;
    }
    if (poseOk) {
        c.used = Used::PoseChr;
        c.pos = poseChr.t;
        c.hasRot = true;
        c.rot = poseChr;
        return c;
    }
    if (hasChr) {
        c.used = Used::RestChr;
        c.pos = restChr.t;
        c.hasRot = true;
        c.rot = restChr;
    }
    return c;
}

// ---- A draw's constants: rigid matrices near the head -----------------------------------------------------

// Bytes of each bound buffer looked at (the head hide reads 1 KB; a small bone palette starts further in).
inline constexpr uint32_t kReadBytes = 4096;
inline constexpr float kNear = 3.0f;        // metres from a head candidate
inline constexpr float kRootNear = 1.0f;    // metres from the character's origin: its own (root) matrix
inline constexpr float kSkinNear = 1.0f;    // metres from a head candidate, for a matrix applied to the rest head

// How a matrix gives a head candidate.
enum Interp : uint8_t {
    kWorld = 0,  // its translation is the place (a rigid part's own world matrix, a bone's world matrix)
    kSkin = 1,   // it moves the REST pose's head there (a skinning matrix, or the model's own matrix)
    kRoot = 2,   // its translation is the character's origin (logged for the timing; never the head)
};
inline const char* InterpText(int i) {
    return i == kWorld ? "as a world matrix" : i == kSkin ? "applied to the rest head" : "the character's root";
}

// A place: which bound buffer, where in it, which convention (DrawHide.h's sources and forms).
inline uint32_t PlaceId(int source, uint32_t offset, int form) {
    return (static_cast<uint32_t>(source) << 12) | ((offset / 16) << 2) | static_cast<uint32_t>(form);
}
inline std::string PlaceText(uint32_t place) {
    const int form = static_cast<int>(place & 3), source = static_cast<int>(place >> 12);
    const uint32_t offset = ((place >> 2) & 0x3FF) * 16;
    char t[64];
    if (source < drawhide::kRoots)
        std::snprintf(t, sizeof(t), "root CBV %d +0x%X %s", source, offset, drawhide::FormText(form));
    else
        std::snprintf(t, sizeof(t), "table %d CBV %d +0x%X %s", (source - drawhide::kRoots) / drawhide::kTableCbvs,
                      (source - drawhide::kRoots) % drawhide::kTableCbvs, offset, drawhide::FormText(form));
    return t;
}

// The 12 or 16 floats at `m` in `form` as a transform (after drawhide::TransformAt said they are one).
inline Xf XfOf(const float* m, int form) {
    Xf x;
    if (form == drawhide::kRows) {
        x.r0 = {m[0], m[1], m[2]};
        x.r1 = {m[4], m[5], m[6]};
        x.r2 = {m[8], m[9], m[10]};
        x.t = {m[12], m[13], m[14]};
    } else {
        // Column vectors: p' = R p + t, so the image of each axis is a COLUMN of R.
        x.r0 = {m[0], m[4], m[8]};
        x.r1 = {m[1], m[5], m[9]};
        x.r2 = {m[2], m[6], m[10]};
        x.t = {m[3], m[7], m[11]};
    }
    return x;
}

// What the detours look near, published by the probe's thread.
struct Refs {
    int n = 0;
    V3 centre[3];           // the head candidates (pose, rest on the character's matrix, today's anchor)
    bool hasOrigin = false;
    V3 origin;              // the character's origin (the physics position)
    bool hasRest = false;
    Xf restHead;            // the rest pose's head in MODEL space
};

struct Hit {
    uint32_t place = 0;
    uint8_t interp = kWorld;
    Xf xf;  // the head candidate in the world (kRoot: the root matrix itself)
};

inline bool NearAny(const Refs& r, V3 p, float within = kNear) {
    for (int i = 0; i < r.n; ++i)
        if (camwrite::Len(p - r.centre[i]) <= within) return true;
    return false;
}

// Every rigid (unit scale) matrix in `n` floats of `source`'s buffer that gives a head candidate, or is the
// character's root: emit(Hit). A translation at a camera position (`cameras`) is the camera's own matrix.
template <class F>
inline void ScanBlock(const float* f, size_t n, int source, const Refs& r, const drawhide::P3* cameras, size_t nCameras,
                      F&& emit) {
    if (n > kReadBytes / 4) n = kReadBytes / 4;
    for (size_t i = 0; i + 12 <= n; i += 4) {
        // Most data is no unit axis: one dot product turns it away (the first row is an axis in every form).
        const float* m = f + i;
        const float l0 = m[0] * m[0] + m[1] * m[1] + m[2] * m[2];
        if (!(l0 > 0.8f && l0 < 1.25f)) continue;
        for (int form = 0; form < drawhide::kForms; ++form) {
            drawhide::P3 t;
            if (!drawhide::TransformAt(m, n - i, form, &t)) continue;
            if (drawhide::AtCamera(t, cameras, nCameras)) continue;
            const Xf x = XfOf(m, form);
            if (!body::IsRigid(x)) continue;
            Hit h;
            h.place = PlaceId(source, static_cast<uint32_t>(i * 4), form);
            if (NearAny(r, x.t)) {
                h.interp = kWorld;
                h.xf = x;
                emit(h);
            } else if (r.hasOrigin && camwrite::Len(x.t - r.origin) <= kRootNear) {
                h.interp = kRoot;
                h.xf = x;
                emit(h);
            }
            if (r.hasRest) {
                // Any part's own matrix moves the rest head somewhere: only one that puts it (nearly) on a head
                // candidate is a skinning or model matrix of the head.
                const Xf head = body::Compose(r.restHead, x);
                if (NearAny(r, head.t, kSkinNear)) {
                    h.interp = kSkin;
                    h.xf = head;
                    emit(h);
                }
            }
        }
    }
}

// ---- How steadily one thing sits against another ----------------------------------------------------------

// The offsets d (one a frame, in the character's own axes) of a candidate from a reference: their mean, their
// spread, and the spread of the frame-to-frame step d[k] - d[k-1] while the AC moves. A candidate rigidly on
// the reference in the SAME frame has a constant d: both spreads 0. One a steady frame behind sits the AC's
// travel in a frame behind it (the mean: speed / frame rate along its heading) and steps only by the change of
// its velocity; one that is this frame's in some frames and an older one in others (a stale read, the owner's
// "ping pong") steps by the AC's whole travel in a frame: the step spread is the ping-pong's size.
struct StepStat {
    int n = 0;
    V3 sum;
    bool have = false;
    V3 prev;
    uint32_t prevFrame = 0;
    double sq = 0;
    int steps = 0;
    V3 stepSum;
    double stepSq = 0;

    void Add(V3 d, uint32_t frame, bool moving) {
        ++n;
        sum = sum + d;
        sq += static_cast<double>(camwrite::Dot(d, d));
        if (have && moving && frame != prevFrame && frame - prevFrame <= 2) {
            const V3 s = d - prev;
            ++steps;
            stepSum = stepSum + s;
            stepSq += static_cast<double>(camwrite::Dot(s, s));
        }
        have = true;
        prev = d;
        prevFrame = frame;
    }
    V3 Mean() const { return n ? sum * (1.0f / static_cast<float>(n)) : V3{}; }
    // The standard deviation of the offset itself (metres): how far the candidate wanders on the reference
    // (an animation the reference lacks, or a lag that grows with the AC's speed); -1 with under 2 offsets.
    float Spread() const {
        if (n < 2) return -1.0f;
        const V3 m = Mean();
        const double var = sq / n - static_cast<double>(camwrite::Dot(m, m));
        return var > 0 ? static_cast<float>(std::sqrt(var)) : 0.0f;
    }
    // The standard deviation of the step (metres); -1 with under 2 steps.
    float Jitter() const {
        if (steps < 2) return -1.0f;
        const V3 m = stepSum * (1.0f / static_cast<float>(steps));
        const double var = stepSq / steps - static_cast<double>(camwrite::Dot(m, m));
        return var > 0 ? static_cast<float>(std::sqrt(var)) : 0.0f;
    }
};

// ---- The tracker --------------------------------------------------------------------------------------------

inline constexpr int kRefs = 3;  // 0: pose on the character's matrix, 1: rest on it, 2: today's anchor
inline const char* RefText(int r) { return r == 0 ? "pose" : r == 1 ? "rest(chr)" : "rest(today)"; }
inline constexpr int kLags = 2;  // against the newest read before the draw (0) and the one before that (1)
inline constexpr float kMovingSpeed = 2.0f;  // metres a second: "while the AC moves"

// One read of the anchor thread (one per game frame).
struct ReadRec {
    int64_t qpc = 0;
    bool hasChr = false;
    Xf chr;                 // the character's matrix
    bool has[kRefs] = {};
    V3 ref[kRefs];
    float speed = 0;        // metres a second, from the read before (set by the tracker)
};

struct Sample {
    uint64_t ib = 0;
    uint32_t count = 0, first = 0;
    uint32_t frame = 0;     // the Present count when the draw was recorded
    int64_t qpc = 0;
    Hit hit;
};

struct Slot {
    uint64_t key = 0;       // drawhide::KeyId
    uint64_t ib = 0;
    uint32_t count = 0, first = 0;
    uint32_t place = 0;
    uint8_t interp = kWorld;
    uint32_t firstFrame = 0, lastFrame = 0;
    int frames = 0;         // distinct frames seen
    int recent = 0;         // ... since the last EndSecond
    int lastSecond = 0;     // ... in the second before it
    Xf last;                // newest, in the world
    Xf local;               // ... relative to the character's matrix of the newest read before it
    bool hasLocal = false;
    int64_t qpc = 0;
    StepStat st[kLags][kRefs];
};

// The drawn head for the camera: relative to the character's matrix of the frame it was drawn in.
struct DrawHead {
    bool ok = false;
    Xf local;
    int64_t qpc = 0;
    uint64_t key = 0;
    uint32_t place = 0;
    uint8_t interp = 0;
};

class Tracker {
public:
    static constexpr size_t kMostSlots = 256;
    static constexpr size_t kMostReads = 64;
    static constexpr int kStale = 60;       // frames unseen: a slot is no longer live
    static constexpr float kBestWithin = 1.0f;  // metres from the reference head: beyond it, not the head

    void Reset() { *this = Tracker{}; }

    // In time order.
    void AddRead(ReadRec r, double qpcPerSec) {
        if (!reads_.empty() && reads_.back().hasChr && r.hasChr && r.qpc > reads_.back().qpc && qpcPerSec > 0) {
            const double dt = static_cast<double>(r.qpc - reads_.back().qpc) / qpcPerSec;
            r.speed = dt > 1e-4 ? static_cast<float>(camwrite::Len(r.chr.t - reads_.back().chr.t) / dt) : 0.0f;
        }
        reads_.push_back(r);
        if (reads_.size() > kMostReads) reads_.erase(reads_.begin());
    }
    const std::vector<ReadRec>& Reads() const { return reads_; }

    // False: no read before it (dropped), or already counted in this frame.
    bool AddSample(const Sample& s) {
        int k = -1;
        for (int i = static_cast<int>(reads_.size()) - 1; i >= 0; --i) {
            if (reads_[static_cast<size_t>(i)].qpc <= s.qpc) {
                k = i;
                break;
            }
        }
        if (k < 0) return false;
        const uint64_t key = drawhide::KeyId(s.ib, s.count, s.first);
        Slot* slot = Find(key, s.hit.place, s.hit.interp);
        if (!slot) {
            slot = Make();
            slot->key = key;
            slot->ib = s.ib;
            slot->count = s.count;
            slot->first = s.first;
            slot->place = s.hit.place;
            slot->interp = s.hit.interp;
            slot->firstFrame = s.frame;
        } else if (slot->lastFrame == s.frame) {
            return false;
        }
        slot->lastFrame = s.frame;
        ++slot->frames;
        ++slot->recent;
        slot->last = s.hit.xf;
        slot->qpc = s.qpc;
        newestFrame_ = std::max(newestFrame_, s.frame);
        for (int lag = 0; lag < kLags; ++lag) {
            if (k - lag < 0) break;
            const ReadRec& r = reads_[static_cast<size_t>(k - lag)];
            if (!r.hasChr) continue;
            if (lag == 0) {
                slot->local = body::RelTo(s.hit.xf, r.chr);
                slot->hasLocal = true;
            }
            // The root's own matrix is held against the character's origin, not a head.
            for (int ref = 0; ref < kRefs; ++ref) {
                const bool root = slot->interp == kRoot;
                if (!root && !r.has[ref]) continue;
                const V3 from = root ? r.chr.t : r.ref[ref];
                slot->st[lag][ref].Add(body::ToLocalDir(r.chr, s.hit.xf.t - from), s.frame, r.speed >= kMovingSpeed);
            }
        }
        return true;
    }

    // Once a second (after the log): the frames seen this second become the last second's.
    void EndSecond() {
        for (Slot& s : slots_) {
            s.lastSecond = s.recent;
            s.recent = 0;
        }
    }

    const std::vector<Slot>& Slots() const { return slots_; }
    uint32_t NewestFrame() const { return newestFrame_; }
    bool Live(const Slot& s) const { return newestFrame_ - s.lastFrame <= static_cast<uint32_t>(kStale); }

    // The reference a slot is judged by: the pose when it has been compared with it, else the rest pose on
    // the character's matrix; -1: neither.
    static int RefOf(const Slot& s) { return s.st[0][0].n ? 0 : s.st[0][1].n ? 1 : -1; }
    static float Off(const Slot& s) {
        const int r = RefOf(s);
        return r < 0 ? 1e9f : camwrite::Len(s.st[0][r].Mean());
    }

    // The live slots, the nearest to the reference head first (the roots last); slots at the same place in
    // the world as one already listed (2 mm: one body's draws, or one matrix in several passes) are counted
    // into it (`shared`, parallel to the result).
    std::vector<int> Top(size_t most, std::vector<int>* shared = nullptr) const {
        std::vector<int> order;
        for (size_t i = 0; i < slots_.size(); ++i)
            if (Live(slots_[i])) order.push_back(static_cast<int>(i));
        std::stable_sort(order.begin(), order.end(), [this](int a, int b) {
            const Slot &x = slots_[static_cast<size_t>(a)], &y = slots_[static_cast<size_t>(b)];
            if ((x.interp == kRoot) != (y.interp == kRoot)) return y.interp == kRoot;
            return Off(x) < Off(y);
        });
        std::vector<int> out;
        if (shared) shared->clear();
        for (int i : order) {
            const Slot& s = slots_[static_cast<size_t>(i)];
            bool merged = false;
            for (size_t k = 0; k < out.size(); ++k) {
                const Slot& o = slots_[static_cast<size_t>(out[k])];
                if (o.interp == s.interp && camwrite::Len(o.last.t - s.last.t) <= 0.002f) {
                    if (shared) ++(*shared)[k];
                    merged = true;
                    break;
                }
            }
            if (merged || out.size() >= most) continue;
            out.push_back(i);
            if (shared) shared->push_back(1);
        }
        return out;
    }

    // The keys the detours look at every frame: those of the live slots, the nearest first (the roots last).
    std::vector<uint64_t> Keys(size_t most) const {
        std::vector<int> order;
        for (size_t i = 0; i < slots_.size(); ++i)
            if (Live(slots_[i])) order.push_back(static_cast<int>(i));
        std::stable_sort(order.begin(), order.end(), [this](int a, int b) {
            const Slot &x = slots_[static_cast<size_t>(a)], &y = slots_[static_cast<size_t>(b)];
            if ((x.interp == kRoot) != (y.interp == kRoot)) return y.interp == kRoot;
            return Off(x) < Off(y);
        });
        std::vector<uint64_t> keys;
        for (int i : order) {
            const uint64_t k = slots_[static_cast<size_t>(i)].key;
            if (std::find(keys.begin(), keys.end(), k) == keys.end()) keys.push_back(k);
            if (keys.size() >= most) break;
        }
        return keys;
    }

    // The model's own matrix applied to the rest head: the rest pose's head on the drawn root, not the animated
    // head (it sits on rest(chr) and does not move against it).
    static bool IsRestHead(const Slot& s) {
        if (s.interp != kSkin) return false;
        for (int lag = 0; lag < kLags; ++lag) {  // under either pairing (the frame it was drawn from is not known)
            const StepStat& r = s.st[lag][1];
            if (r.n >= 20 && camwrite::Len(r.Mean()) < 0.05f && r.Spread() < 0.03f) return true;
        }
        return false;
    }

    // The drawn head for the camera: a live slot that is not the root, seen in 20 frames of the last second
    // (or of this one), within kBestWithin of the reference head on average, and, when there is a moving pose
    // to tell by, not just the rest head on the root's matrix; the nearest wins, and the one chosen before is
    // kept while it stays within 10 cm of the nearest. -1: none.
    int Best() {
        int best = -1, kept = -1;
        float bestOff = kBestWithin;
        for (size_t i = 0; i < slots_.size(); ++i) {
            const Slot& s = slots_[i];
            if (s.interp == kRoot || !Live(s) || !s.hasLocal || std::max(s.recent, s.lastSecond) < 20) continue;
            if (RefOf(s) == 0 && IsRestHead(s)) continue;
            const float off = Off(s);
            if (off >= kBestWithin) continue;
            if (s.key == bestKey_ && s.place == bestPlace_ && s.interp == bestInterp_) kept = static_cast<int>(i);
            if (off < bestOff) {
                bestOff = off;
                best = static_cast<int>(i);
            }
        }
        if (kept >= 0 && Off(slots_[static_cast<size_t>(kept)]) <= bestOff + 0.10f) best = kept;
        if (best >= 0) {
            const Slot& s = slots_[static_cast<size_t>(best)];
            bestKey_ = s.key;
            bestPlace_ = s.place;
            bestInterp_ = s.interp;
        }
        return best;
    }
    DrawHead Head(int slot) const {
        DrawHead d;
        if (slot < 0 || static_cast<size_t>(slot) >= slots_.size()) return d;
        const Slot& s = slots_[static_cast<size_t>(slot)];
        d.ok = s.hasLocal;
        d.local = s.local;
        d.qpc = s.qpc;
        d.key = s.key;
        d.place = s.place;
        d.interp = s.interp;
        return d;
    }

private:
    Slot* Find(uint64_t key, uint32_t place, uint8_t interp) {
        for (Slot& s : slots_)
            if (s.key == key && s.place == place && s.interp == interp) return &s;
        return nullptr;
    }
    // A new slot; when full, the one unseen the longest is given up.
    Slot* Make() {
        if (slots_.size() < kMostSlots) {
            slots_.emplace_back();
            return &slots_.back();
        }
        size_t oldest = 0;
        for (size_t i = 1; i < slots_.size(); ++i)
            if (slots_[i].lastFrame < slots_[oldest].lastFrame) oldest = i;
        slots_[oldest] = Slot{};
        return &slots_[oldest];
    }

    std::vector<ReadRec> reads_;
    std::vector<Slot> slots_;
    uint32_t newestFrame_ = 0;
    uint64_t bestKey_ = 0;
    uint32_t bestPlace_ = 0;
    uint8_t bestInterp_ = 0;
};

// ---- Which draws the detours look at ----------------------------------------------------------------------

// A tracked key is looked at in every frame; any other draw once in kEvery frames (so every draw is seen
// within a second or two), both inside the frame's budget.
inline constexpr uint32_t kEvery = 128;
inline constexpr int kLooksPerFrame = 64;
inline constexpr size_t kMostTracked = 32;
inline bool WantsLook(bool tracked, uint32_t drawNo, uint32_t frame) { return tracked || ((drawNo + frame * 13u) % kEvery) == 0; }

// ---- The running module (body/HeadXf.cpp) -------------------------------------------------------------------

inline constexpr const wchar_t* kProbeFile = L"rubiconvr_head_xf.txt";
inline constexpr const wchar_t* kProbeLog = L"rubiconvr_head_xf.log";

// What the anchor thread hands over once per game frame (AcEyes.cpp).
struct FrameRead {
    ReadRec rec;
    uint64_t player = 0;    // the PlayerIns (a new one starts the tracker again)
    // For the probe's line only.
    bool valid = false;     // the AC was read
    int source = 0;         // the head file's word
    int used = 0;           // Used
    V3 acPos;               // PlayerIns +0x5F0
    bool hasPhys = false;
    V3 physPos;             // the physics module's position (the character's origin, at the feet)
    bool hasRig = false;
    V3 rigPos;              // the camera rig's latched copy of it (follow +0x160): the matrix's place when read
    float physYaw = 0;
    bool offsetOn = false;  // the physics position's height offset is on
    V3 restToday, poseToday;
    bool hasPoseToday = false;
    Xf restModel;           // the rest pose's bone in model space
    Xf restChr, poseChr;
    bool poseChrOk = false;
    V3 poseModel;           // the pose's bone in model space
    int poseHow = 0;        // body::PoseHow
    int poseComposed = 0, poseDirty = 0;
    bool poseFlags = false;
    uint32_t poseFlag = 0;
    const char* poseWhy = "";  // why there is no moving pose
    bool hasBox = false;
    V3 boxMin, boxMax;      // the head part's box (its CSModelDispEntity's +0x40, +0x50)
    char bone[32] = {};
};

// From the loader's thread: starts the module's own thread (the switch file, the tracker, the log).
void Start();
// The head file's `source` word, from the camera write (an atomic store).
void SetSource(int source);
int CurrentSource();
// Whether the anchor thread should read every candidate (the probe is on) / the detours should look.
bool ProbeOn();
bool WantDraws();
// The anchor thread, once per game frame. Never blocks.
void PushRead(const FrameRead& r);
// The head part's entity for the anchor thread's box read (0: not found, or the probe is off).
uint64_t HeadEntity();
// The detours' side (render/DrawHide.cpp), on the threads that record the game's lists; never block.
bool DrawRefs(Refs* out);
bool Tracked(uint64_t key);
uint32_t Frame();
bool TakeLook();
void PushDraws(uint64_t ib, uint32_t count, uint32_t first, const Hit* hits, size_t n);
// From the Present hook, at each real Present.
void OnPresent();
// The drawn head for `source draw` (the anchor thread): false when none is tracked or it is over 250 ms old.
bool LatestDraw(DrawHead* out);

}  // namespace rv::headxf
