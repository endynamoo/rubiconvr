#pragma once

// M3, the AC's eyes (docs/AC-EYES.md): finding the player AC's bones in the game's memory, read-only,
// through the bridge (bridge/Memory.h). The steps (docs/VRIK-BODIES.md 6, V1 steps 1-4):
// 1. The player: [WorldChrMan] + 0xA5A0, checked by PlayerIns' vtable; failing that, the first pointer
//    in WorldChrMan's 0xAF00 bytes whose object has that vtable (the offset is logged).
// 2. The walk: pointers out of the player, breadth first (6 levels, 20000 objects at most), not into the
//    exe's image, not through another PlayerIns or WorldChrMan, not into Havok's resources (a skeleton,
//    a mapper, physics scene data: run12 spent its 6000 objects in them). Each object is
//    remembered with the offsets that lead to it from the player (its path).
// 3. The skeletons: walked objects whose vtable is hkaSkeleton's (Havok.h); the AC's own has `Neck` and
//    `Pelvis`; the nearest to the player wins.
// 4. The placement: where the AC is in the world, found by watching it move (BodyPlace.h).
// 5. The pose (optional): a buffer the walked objects point at, holding as many bone transforms as an
//    AC skeleton has bones (an hkArray {pointer, count} or a {begin, end} pair), that fits it (BodyPose.h
//    FitPose), is not a skeleton's reference pose or a copy of one, sits at the placement (world space)
//    or at the origin (model space), and MOVES. Without one, the eyes use the skeleton's rest pose.
// The result is a Layout: paths from the player, re-followed every frame (ReadAnchor), each step
// re-read and checked, so a moved or freed object is refused, never read as something else.
// Pure (no Windows code): body_find_selftest.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "body/BodyPlace.h"
#include "body/BodyPose.h"
#include "body/BodyTurn.h"
#include "body/Havok.h"
#include "bridge/Addresses.h"
#include "bridge/Memory.h"
#include "bridge/Objects.h"

namespace rv::body {

// ---- 1. The player ------------------------------------------------------------------------------------

inline constexpr uint32_t kWorldChrManSize = 0xAF00;  // its creator's allocation (VRIK-BODIES.md 2.3)

struct PlayerFind {
    uint64_t wcm = 0;
    uint32_t offset = 0;     // where in WorldChrMan the player's pointer was
    uint64_t player = 0;
    bool byScan = false;     // not at +0xA5A0: found by the scan
    const char* why = "";    // when not found
    bool ok() const { return player != 0; }
};

inline PlayerFind FindPlayer(Memory& m, const bridge::AddressTable& t) {
    using bridge::Addr;
    PlayerFind f;
    const uintptr_t slot = t.Get(Addr::WorldChrMan);
    const uint64_t wcmVt = t.Get(Addr::WorldChrManVtable), playerVt = t.Get(Addr::PlayerInsVtable);
    if (!slot || !wcmVt || !playerVt) {
        f.why = "the bridge has no WorldChrMan or PlayerIns address";
        return f;
    }
    if (!m.Read(slot, &f.wcm) || !f.wcm) {
        f.why = "WorldChrMan is null (loading or the title?)";
        return f;
    }
    if (!m.HasVtable(f.wcm, wcmVt)) {
        f.why = "WorldChrMan's object has another vtable";
        return f;
    }
    uint64_t p = 0;
    const uint32_t known = bridge::layout::kWorldChrManPlayer;
    if (m.Read(static_cast<uintptr_t>(f.wcm + known), &p) && m.HasVtable(p, playerVt)) {
        f.offset = known;
        f.player = p;
        return f;
    }
    // The scan: WorldChrMan's whole object, in pieces (a piece that cannot be read is skipped).
    constexpr uint32_t kPiece = 0x800;
    std::vector<uint64_t> q(kPiece / 8);
    for (uint32_t at = 0; at < kWorldChrManSize; at += kPiece) {
        const uint32_t n = std::min(kPiece, kWorldChrManSize - at);
        if (!m.ReadBytes(static_cast<uintptr_t>(f.wcm + at), q.data(), n)) continue;
        for (uint32_t i = 0; i < n / 8; ++i) {
            if (PlausiblePointer(q[i]) && m.HasVtable(q[i], playerVt)) {
                f.offset = at + i * 8;
                f.player = q[i];
                f.byScan = f.offset != known;  // at the known offset after all (it was being set: a load)
                return f;
            }
        }
    }
    f.why = "no PlayerIns in WorldChrMan (not in a sortie?)";
    return f;
}

// ---- 2. The walk ------------------------------------------------------------------------------------------

struct WalkNode {
    uint64_t addr = 0;
    uint64_t vtable = 0;  // 0: no vtable in the exe's read-only data
    int parent = -1;
    uint32_t off = 0;     // where in the parent the pointer to this was
    uint8_t depth = 0;
    bool stopped = false; // another character or the manager: walked into, not out of, not searched
};

struct WalkLimits {
    int maxNodes = 20000;
    int maxDepth = 6;
    int plainDepth = 2;          // an object without a vtable is followed only this deep
    uint32_t rootScan = 0x2000;  // the player's bytes looked at (VRIK-BODIES.md 6, step 2)
    uint32_t vtScan = 0x800;
    uint32_t plainScan = 0x200;
};

struct WalkResult {
    std::vector<WalkNode> nodes;  // nodes[0] is the root
    bool full = false;            // stopped at maxNodes
    bool satisfied = false;       // stopped because `enough` said so
};

// Where the walk goes first from the root (BFS keeps the order at every level below): the player's
// rig and skeleton resources (+0x10, +0x28: run12, run17, run19) and its modules (+0x320).
inline const std::vector<uint32_t>& KnownFirst() {
    static const std::vector<uint32_t> k = {0x10, 0x28, 0x320};
    return k;
}

// A vtable: in the exe's image, in a section that is neither code nor writable.
inline bool IsVtable(const bridge::ImageLayout& img, uint64_t v) {
    const bridge::Section* s = img.At(static_cast<uintptr_t>(v));
    return s && !(s->flags & bridge::kSecCode) && !(s->flags & bridge::kSecWrite) && (v & 7) == 0;
}

inline uint32_t ScanSize(const WalkNode& n, const WalkLimits& l) {
    if (n.depth == 0) return l.rootScan;
    return n.vtable ? l.vtScan : l.plainScan;
}

// Up to `want` bytes of the object (fewer at the end of its memory: halved down to 0x40). Returns the
// count read.
inline size_t ReadNode(Memory& m, uint64_t addr, uint32_t want, std::vector<uint8_t>* buf) {
    buf->resize(want);
    for (uint32_t n = want; n >= 0x40; n /= 2) {
        if (m.ReadBytes(static_cast<uintptr_t>(addr), buf->data(), n)) {
            buf->resize(n);
            return n;
        }
    }
    buf->clear();
    return 0;
}

inline bool Contains(const std::vector<uint64_t>& v, uint64_t x) { return std::find(v.begin(), v.end(), x) != v.end(); }

// `stop`: vtables walked into but not out of, nor searched (other characters, the manager); `leaf`:
// vtables walked into but not out of (a skeleton, Havok's resources).
// `first`: the root's offsets walked before its others. `enough(addr, vtable)`: checked on every object
// added; once it says yes, the walk ends after the object being expanded (its siblings are all in).
inline WalkResult Walk(Memory& m, uint64_t root, const WalkLimits& l, const std::vector<uint64_t>& stop,
                       const std::function<bool(uint64_t)>& leaf, const std::vector<uint32_t>& first = {},
                       const std::function<bool(uint64_t, uint64_t)>& enough = {}) {
    WalkResult r;
    const bridge::ImageLayout& img = m.Image();
    uint64_t rootVt = 0;
    m.Read(static_cast<uintptr_t>(root), &rootVt);
    r.nodes.push_back({root, IsVtable(img, rootVt) ? rootVt : 0, -1, 0, 0});
    std::unordered_set<uint64_t> seen{root};
    std::vector<uint8_t> buf;
    for (size_t i = 0; i < r.nodes.size(); ++i) {
        const WalkNode node = r.nodes[i];
        if (node.depth >= l.maxDepth) continue;
        if (i > 0 && node.vtable && Contains(stop, node.vtable)) {
            r.nodes[i].stopped = true;
            continue;
        }
        if (i > 0 && node.vtable && leaf && leaf(node.vtable)) continue;
        if (!node.vtable && node.depth > l.plainDepth) continue;
        const size_t n = ReadNode(m, node.addr, ScanSize(node, l), &buf);
        // The offsets in order: at the root, the `first` ones before the rest.
        std::vector<size_t> order;
        if (i == 0)
            for (uint32_t f : first)
                if (f + 8 <= n) order.push_back(f);
        for (size_t off = node.vtable ? 8 : 0; off + 8 <= n; off += 8)
            if (i != 0 || std::find(first.begin(), first.end(), static_cast<uint32_t>(off)) == first.end()) order.push_back(off);
        for (size_t off : order) {
            uint64_t q = 0;
            std::memcpy(&q, buf.data() + off, 8);
            if (!PlausiblePointer(q) || img.Inside(static_cast<uintptr_t>(q)) || seen.count(q)) continue;
            uint64_t vt = 0;
            if (!m.Read(static_cast<uintptr_t>(q), &vt)) continue;
            seen.insert(q);
            if (static_cast<int>(r.nodes.size()) >= l.maxNodes) {
                r.full = true;
                return r;
            }
            const uint64_t v = IsVtable(img, vt) ? vt : 0;
            r.nodes.push_back({q, v, static_cast<int>(i), static_cast<uint32_t>(off), static_cast<uint8_t>(node.depth + 1)});
            if (enough && enough(q, v)) r.satisfied = true;
        }
        if (r.satisfied) return r;
    }
    return r;
}

// The offsets from the root to node `i`, and the vtable it must have.
struct NodePath {
    uint32_t off[bridge::kMostSteps] = {};
    int steps = 0;
    uint64_t vtable = 0;
};

inline NodePath PathTo(const WalkResult& w, int i) {
    NodePath p;
    if (i < 0 || static_cast<size_t>(i) >= w.nodes.size()) return p;
    p.vtable = w.nodes[i].vtable;
    uint32_t rev[bridge::kMostSteps] = {};
    int n = 0;
    for (int k = i; k > 0 && n < bridge::kMostSteps; k = w.nodes[k].parent) rev[n++] = w.nodes[k].off;
    for (int s = 0; s < n; ++s) p.off[s] = rev[n - 1 - s];
    p.steps = n;
    return p;
}

// "+0x190 +0x68 +0x10" (the player is the start).
inline std::string PathText(const NodePath& p) {
    if (p.steps == 0) return "the player itself";
    std::string s;
    char part[16];
    for (int i = 0; i < p.steps; ++i) {
        std::snprintf(part, sizeof(part), "%s+0x%X", i ? " " : "", p.off[i]);
        s += part;
    }
    return s;
}

// `a` then `b` (b starts where a ends); false when longer than a chain can be.
inline bool ConcatPath(const NodePath& a, const NodePath& b, NodePath* out) {
    if (a.steps + b.steps > bridge::kMostSteps) return false;
    NodePath p = a;
    for (int i = 0; i < b.steps; ++i) p.off[p.steps++] = b.off[i];
    p.vtable = b.steps ? b.vtable : a.vtable;
    *out = p;
    return true;
}

// Follows a path from `root` now: each step re-read, a plausible pointer; the end's vtable checked.
inline bool FollowPath(Memory& m, uint64_t root, const NodePath& p, uint64_t* out) {
    uint64_t a = root;
    for (int i = 0; i < p.steps; ++i) {
        uint64_t next = 0;
        if (!m.Read(static_cast<uintptr_t>(a + p.off[i]), &next) || !PlausiblePointer(next)) return false;
        a = next;
    }
    if (p.vtable && !m.HasVtable(a, p.vtable)) return false;
    *out = a;
    return true;
}

// The nodes from `i` up to the root, `i` first.
inline std::vector<int> Ancestry(const WalkResult& w, int i) {
    std::vector<int> out;
    for (int k = i; k >= 0 && static_cast<size_t>(k) < w.nodes.size(); k = w.nodes[k].parent) out.push_back(k);
    return out;
}

// ---- 3. The skeletons -----------------------------------------------------------------------------------

struct FoundSkeleton {
    int node = -1;
    Skeleton skeleton;
};

// Every walked hkaSkeleton that parses, in walk order (nearest to the player first); `failed` counts the
// ones that did not, with the last reason in `why`.
inline std::vector<FoundSkeleton> FindSkeletons(Memory& m, const WalkResult& w, uint64_t skeletonVt, int* failed,
                                                std::string* why) {
    std::vector<FoundSkeleton> out;
    *failed = 0;
    for (size_t i = 0; i < w.nodes.size(); ++i) {
        if (w.nodes[i].vtable != skeletonVt) continue;
        FoundSkeleton f;
        f.node = static_cast<int>(i);
        std::string reason;
        if (ParseSkeleton(m, w.nodes[i].addr, &f.skeleton, &reason)) {
            out.push_back(std::move(f));
        } else {
            ++*failed;
            *why = reason;
        }
    }
    return out;
}

// The AC's body skeleton: the first (nearest) with Neck and Pelvis; -1 when none.
inline int ChooseBodySkeleton(const std::vector<FoundSkeleton>& s) {
    for (size_t i = 0; i < s.size(); ++i)
        if (s[i].skeleton.IsAcBody()) return static_cast<int>(i);
    return -1;
}

// ---- 4. The placement's candidates -------------------------------------------------------------------------

// The objects the placement search watches, nearest the player first: objects with a vtable up to four
// steps from it, plain ones up to two (run19: nothing two steps in moved with the AC), never another
// character's; `most` at most.
inline std::vector<int> PlaceObjects(const WalkResult& w, size_t most = 3000) {
    std::vector<int> out;
    for (size_t i = 0; i < w.nodes.size() && out.size() < most; ++i) {
        const WalkNode& n = w.nodes[i];
        if (n.stopped) continue;
        if (n.depth <= 2 || (n.vtable && n.depth <= 4)) out.push_back(static_cast<int>(i));
    }
    return out;
}

// Havok's character objects (RTTI hknpCharacterProxy, hknpCharacterRigidBody): the AC's body in the
// physics world, a direct source of its position. The walk reaches the world's signal slots that hold
// them (MemberSlot<hknpCharacterProxy>, run19, six steps in) but not the characters themselves: they
// are added here, one step past any node whose class names a Havok character. `className` gives a
// vtable's RTTI name. Returns the added (or already walked) character nodes.
inline bool HavokCharacterClass(const std::string& c) { return c == "hknpCharacterProxy" || c == "hknpCharacterRigidBody"; }

inline std::vector<int> AddHavokCharacters(Memory& m, WalkResult* w, const std::function<std::string(uint64_t)>& className,
                                           size_t most = 64) {
    std::vector<int> out;
    std::unordered_set<uint64_t> have;
    for (const WalkNode& n : w->nodes) have.insert(n.addr);
    const size_t walked = w->nodes.size();
    for (size_t i = 0; i < walked && out.size() < most; ++i) {
        const WalkNode n = w->nodes[i];
        if (!n.vtable || n.stopped) continue;
        const std::string c = className(n.vtable);
        if (HavokCharacterClass(c)) {
            out.push_back(static_cast<int>(i));
            continue;
        }
        if (c.find("hknpCharacter") == std::string::npos) continue;  // a slot or signal naming one
        uint64_t q[8] = {};
        if (!m.ReadBytes(static_cast<uintptr_t>(n.addr), q, sizeof(q))) continue;
        for (int k = 1; k < 8 && out.size() < most; ++k) {
            uint64_t vt = 0;
            if (!PlausiblePointer(q[k]) || have.count(q[k]) || !m.Read(static_cast<uintptr_t>(q[k]), &vt) ||
                !IsVtable(m.Image(), vt) || !HavokCharacterClass(className(vt)))
                continue;
            have.insert(q[k]);
            w->nodes.push_back({q[k], vt, static_cast<int>(i), static_cast<uint32_t>(k * 8), static_cast<uint8_t>(n.depth + 1)});
            out.push_back(static_cast<int>(w->nodes.size() - 1));
        }
    }
    return out;
}

// ---- 5. The pose --------------------------------------------------------------------------------------------

struct PoseCandidate {
    int skel = -1;           // index into the skeletons it fits
    int node = -1;
    uint32_t off = 0;        // the buffer's pointer, in the node
    bool countIsEnd = false; // {begin, end} rather than {pointer, int32 count}
    uint64_t data = 0;
    BoneRep rep = BoneRep::Qs;
    PoseFit fit;
    Frame frame = Frame::Unknown;
    V3 pelvis;               // its pelvis (or root) in the buffer's frame
    bool moved = false;      // changed between two looks (set by the caller)
    uint8_t depth = 0;       // its object's depth in the walk
    int walkId = 0;          // which walk it came from (set by the caller)

    bool Usable() const { return (frame == Frame::World || frame == Frame::Model) && moved; }
};

// Reads `n` bones at `data` as `rep`; false when they are not plausible.
inline bool ReadBones(Memory& m, uint64_t data, size_t n, BoneRep rep, std::vector<Xf>* out) {
    std::vector<uint8_t> bytes(n * Stride(rep));
    return m.ReadBytes(static_cast<uintptr_t>(data), bytes.data(), bytes.size()) && LoadBones(bytes.data(), n, rep, out);
}

// The skeleton's rest pose in model space (its reference pose composed up the parents).
inline std::vector<Xf> RestModel(const Skeleton& s) {
    std::vector<Xf> local(s.reference.size()), model(s.reference.size());
    for (size_t i = 0; i < local.size(); ++i) local[i] = FromQs(s.reference[i]);
    for (size_t i = 0; i < model.size(); ++i) ModelFromLocal(local, s.parents, static_cast<int>(i), &model[i]);
    return model;
}

// A copy of the rest pose (run12's first choice): 98 % of the bones where the rest pose has them, as
// local transforms, or as model-space positions relative to the first bone.
inline bool IsRestCopy(const std::vector<Xf>& bones, PoseSpace space, const Skeleton& s) {
    if (s.reference.size() != bones.size() || bones.empty()) return false;
    size_t same = 0;
    if (space == PoseSpace::Local) {
        // The whole transform: an animation mostly turns bones and keeps their offsets.
        for (size_t i = 0; i < bones.size(); ++i) {
            const Xf r = FromQs(s.reference[i]);
            if (camwrite::Len(bones[i].t - r.t) < 1e-3f && camwrite::Len(bones[i].r0 - r.r0) < 1e-3f &&
                camwrite::Len(bones[i].r1 - r.r1) < 1e-3f && camwrite::Len(bones[i].r2 - r.r2) < 1e-3f)
                ++same;
        }
    } else {
        const std::vector<Xf> rest = RestModel(s);
        for (size_t i = 0; i < bones.size(); ++i)
            if (camwrite::Len((bones[i].t - bones[0].t) - (rest[i].t - rest[0].t)) < 1e-3f) ++same;
    }
    return same * 100 >= bones.size() * 98;
}

// The buffer's frame by the AC's placement: its pelvis within 8 m of the AC is in the world; within 8 m of
// the origin, in model space (both near the origin: model space, the placement then changes little).
inline Frame FrameByPlacement(V3 pelvis, V3 acPos) {
    const bool nearOrigin = camwrite::Len(pelvis) < 8.0f;
    if (camwrite::Len(acPos) > 8.0f && camwrite::Len(pelvis - acPos) < 8.0f) return Frame::World;
    return nearOrigin ? Frame::Model : Frame::Unknown;
}

inline int PelvisOf(const Skeleton& s) {
    const int p = s.Find("Pelvis");
    return p >= 0 ? p : 0;
}

// The pose candidates in the walked objects for the AC skeletons `skels` (each buffer once, at the
// smallest offset seen: the walk reads past an object's end, so a large offset may be a neighbour's
// field). Left out: other characters' objects, the skeletons themselves, any skeleton's reference pose,
// and copies of a rest pose. `acPos`: the AC's placement (world or model space by it).
inline std::vector<PoseCandidate> FindPoses(Memory& m, const WalkResult& w, const WalkLimits& l,
                                            const std::vector<const Skeleton*>& skels, uint64_t skeletonVt, V3 acPos,
                                            size_t most = 64) {
    std::vector<PoseCandidate> out;
    const bridge::ImageLayout& img = m.Image();
    std::unordered_set<uint64_t> refs;
    for (const Skeleton* s : skels) refs.insert(s->refData);
    std::unordered_map<uint64_t, size_t> tried;  // buffer and rep -> index in out (or SIZE_MAX: not a pose)
    std::vector<uint8_t> buf;
    std::vector<Xf> bones;
    for (size_t i = 0; i < w.nodes.size() && out.size() < most; ++i) {
        if (w.nodes[i].stopped || (skeletonVt && w.nodes[i].vtable == skeletonVt)) continue;
        const size_t got = ReadNode(m, w.nodes[i].addr, ScanSize(w.nodes[i], l), &buf);
        for (size_t off = 0; off + 16 <= got; off += 8) {
            uint64_t p = 0, next = 0;
            std::memcpy(&p, buf.data() + off, 8);
            std::memcpy(&next, buf.data() + off + 8, 8);
            if (!PlausiblePointer(p) || img.Inside(static_cast<uintptr_t>(p)) || refs.count(p)) continue;
            for (size_t k = 0; k < skels.size(); ++k) {
                const Skeleton& s = *skels[k];
                const size_t n = static_cast<size_t>(s.Count());
                BoneRep reps[2];
                int count = 0;
                bool isEnd = false;
                if (static_cast<uint32_t>(next) == n) {
                    reps[count++] = BoneRep::Qs;
                    reps[count++] = BoneRep::Mat4;
                } else if (next == p + n * kQsSize) {
                    reps[count++] = BoneRep::Qs;
                    isEnd = true;
                } else if (next == p + n * kMat4Size) {
                    reps[count++] = BoneRep::Mat4;
                    isEnd = true;
                }
                bool found = false;
                for (int r = 0; r < count && !found; ++r) {
                    const uint64_t key = p ^ (static_cast<uint64_t>(reps[r]) << 63) ^ (static_cast<uint64_t>(n) << 48);
                    const auto seen = tried.find(key);
                    if (seen != tried.end()) {
                        if (seen->second != SIZE_MAX && off < out[seen->second].off) {
                            out[seen->second].node = static_cast<int>(i);
                            out[seen->second].off = static_cast<uint32_t>(off);
                            out[seen->second].countIsEnd = isEnd;
                        }
                        found = seen->second != SIZE_MAX;
                        continue;
                    }
                    tried[key] = SIZE_MAX;
                    if (!ReadBones(m, p, n, reps[r], &bones)) continue;
                    PoseCandidate c;
                    c.fit = FitPose(bones, s.parents, s.refT);
                    if (c.fit.space == PoseSpace::Unknown || IsRestCopy(bones, c.fit.space, s)) continue;
                    Xf pelvis;
                    if (!BoneInFrame(bones, s.parents, c.fit.space, PelvisOf(s), &pelvis)) continue;
                    c.skel = static_cast<int>(k);
                    c.node = static_cast<int>(i);
                    c.off = static_cast<uint32_t>(off);
                    c.countIsEnd = isEnd;
                    c.data = p;
                    c.depth = w.nodes[i].depth;
                    c.rep = reps[r];
                    c.pelvis = pelvis.t;
                    c.frame = FrameByPlacement(pelvis.t, acPos);
                    tried[key] = out.size();
                    out.push_back(c);
                    found = true;
                }
                if (found) break;
            }
        }
    }
    return out;
}

// Better first: usable (in a known frame and moving), then in the world (no placement needed), then
// hierarchical (one bone to read per frame), then nearer the player.
inline bool BetterPose(const PoseCandidate& a, const PoseCandidate& b) {
    auto rank = [](const PoseCandidate& c) {
        return (c.Usable() ? 8 : 0) + (c.moved ? 4 : 0) + (c.frame == Frame::World ? 2 : 0) +
               (c.fit.space == PoseSpace::Hierarchical ? 1 : 0);
    };
    const int ra = rank(a), rb = rank(b);
    if (ra != rb) return ra > rb;
    return a.depth < b.depth;
}

// Whether a buffer changed between two looks (any bone moved over 1 mm).
inline bool PoseMoved(const std::vector<Xf>& a, const std::vector<Xf>& b) {
    if (a.size() != b.size()) return true;
    for (size_t i = 0; i < a.size(); ++i)
        if (camwrite::Len(a[i].t - b[i].t) > 1e-3f) return true;
    return false;
}

// ---- The layout, followed every frame ------------------------------------------------------------------------

struct Layout {
    bool ok = false;          // a placement: the eyes can be placed
    uint64_t player = 0;
    uint64_t playerVt = 0;
    Skeleton skeleton;        // the AC skeleton used (the pose's, or the first AC skeleton)
    std::vector<Xf> restModel;  // its rest pose in model space (the eyes without a pose)
    // The placement (BodyPlace.h).
    NodePath placeOwner;
    uint32_t posOff = 0;
    RotKind rot = RotKind::None;
    uint32_t rotOff = 0;
    bool hasTurn = false;     // the facing found by the turn search (BodyTurn.h): wins over `rot`
    TurnSource turn;
    bool known = false;       // the placement from a known place (PlayerIns +0x5F0), not the search
    // The pose, when a moving one was found.
    bool hasPose = false;
    NodePath poseOwner;
    uint32_t arrayOff = 0;
    bool countIsEnd = false;
    BoneRep rep = BoneRep::Qs;
    PoseSpace space = PoseSpace::Unknown;
    Frame frame = Frame::Unknown;
};

inline void SetPose(Layout* L, const WalkResult& w, const Skeleton& s, const PoseCandidate& c) {
    L->skeleton = s;
    L->restModel = RestModel(s);
    L->hasPose = true;
    L->poseOwner = PathTo(w, c.node);
    L->arrayOff = c.off;
    L->countIsEnd = c.countIsEnd;
    L->rep = c.rep;
    L->space = c.fit.space;
    L->frame = c.frame;
}

// The AC's moving pose at its known place: an hkaPose at PlayerIns +0x58 +0x120 +0xA0 (its skeleton at +0x60,
// the model array at +0x78). Every search that found a pose found this one (runs 32, 48, 51, 53, 56), but the
// search missed it in others (runs 41, 47, 55, 57: the walk ended before it, and the arms and the animated head
// stayed off). A handful of reads, so it can be asked for until it is there. The skeleton is taken from the pose
// itself. `why` says what was missing.
inline const std::vector<uint32_t>& KnownPoseSteps() {
    static const std::vector<uint32_t> kSteps = {0x58, 0x120, 0xA0};
    return kSteps;
}
inline constexpr uint32_t kKnownPoseSkeleton = 0x60;
inline constexpr uint32_t kKnownPoseModel = 0x78;

// FitPose for the AC's own bones. Legs may slide in and out where an arm only turns (a tank's springs, four legs folding):
// when the whole body does not fit, everything from the chest up has to, which is what the arms and the head hang on.
inline PoseFit FitBody(const std::vector<Xf>& bones, const Skeleton& s) {
    const PoseFit whole = FitPose(bones, s.parents, s.refT);
    const int chest = s.Find("Spine1");
    if (whole.space == PoseSpace::Hierarchical || chest < 0 || s.refT.size() != s.parents.size()) return whole;
    std::vector<V3> up(s.refT.size());
    for (size_t i = 0; i < up.size(); ++i) {
        int b = s.parents[i];
        for (size_t guard = 0; b >= 0 && b != chest && guard < up.size(); ++guard) b = s.parents[static_cast<size_t>(b)];
        if (b >= 0 && b == chest) up[i] = s.refT[i];
    }
    const PoseFit upper = FitPose(bones, s.parents, up);
    return upper.checked >= 12 && upper.space == PoseSpace::Hierarchical ? upper : whole;
}

inline bool SetKnownPose(Memory& m, uint64_t skeletonVt, Layout* L, const char** why) {
    NodePath p;
    for (uint32_t off : KnownPoseSteps()) p.off[p.steps++] = off;
    uint64_t owner = 0, skel = 0, arr[2] = {};
    *why = "no object there";
    if (!FollowPath(m, L->player, p, &owner)) return false;
    *why = "no skeleton in it";
    if (!m.Read(static_cast<uintptr_t>(owner + kKnownPoseSkeleton), &skel) || !PlausiblePointer(skel) ||
        !m.HasVtable(skel, skeletonVt))
        return false;
    Skeleton s;
    std::string reason;
    *why = "its skeleton is not an AC's";
    if (!ParseSkeleton(m, skel, &s, &reason) || !s.IsAcBody() || s.refT.size() != static_cast<size_t>(s.Count())) return false;
    const size_t n = static_cast<size_t>(s.Count());
    *why = "no bones in it";
    std::vector<Xf> bones;
    if (!m.ReadBytes(static_cast<uintptr_t>(owner + kKnownPoseModel), arr, sizeof(arr)) || !PlausiblePointer(arr[0]) ||
        static_cast<uint32_t>(arr[1]) != static_cast<uint32_t>(n) || !ReadBones(m, arr[0], n, BoneRep::Qs, &bones))
        return false;
    *why = "its bones do not fit its skeleton";
    const PoseFit fit = FitBody(bones, s);
    Xf pelvis;
    if (fit.space != PoseSpace::Hierarchical || !BoneInFrame(bones, s.parents, fit.space, PelvisOf(s), &pelvis) ||
        camwrite::Len(pelvis.t) > 15.0f)
        return false;
    *why = "";
    L->skeleton = s;
    L->restModel = RestModel(s);
    L->hasPose = true;
    L->poseOwner = p;
    L->arrayOff = kKnownPoseModel;
    L->countIsEnd = false;
    L->rep = BoneRep::Qs;
    L->space = fit.space;
    L->frame = Frame::Model;
    return true;
}

// When to look again for an AC that had no skeleton at the last look. The game makes the player's object before the AC's model is loaded (a round begun
// again in the arena, a mission tried again), and a look in that moment finds nothing. Until 2026-12-28 the next one came two minutes later, and the
// round was played on the flat screen. `ready`: its known place has it now (SetKnownPose, a handful of reads, asked for each quarter of a second).
// Else the whole walk, which reads 80000 objects, comes again after 2, 4, 8 s and then every 15.
inline constexpr uint64_t kEmptyWaitMs[] = {2000, 4000, 8000, 15000};
inline bool LookAgainForAc(bool ready, int emptyLooks, uint64_t now, uint64_t lastLook) {
    if (emptyLooks <= 0) return false;
    constexpr int most = static_cast<int>(sizeof(kEmptyWaitMs) / sizeof(kEmptyWaitMs[0]));
    return ready || now - lastLook >= kEmptyWaitMs[(emptyLooks < most ? emptyLooks : most) - 1];
}

// What failed in a frame's read, for the log.
enum class ReadFail : uint8_t { None, NoLayout, Player, PoseOwner, PoseArray, Bone, Placement };

inline const char* ReadFailText(ReadFail f) {
    switch (f) {
        case ReadFail::None: return "ok";
        case ReadFail::NoLayout: return "the AC is not found yet (it is found once it moves: boost a little)";
        case ReadFail::Player: return "the player is gone or changed";
        case ReadFail::PoseOwner: return "the pose's object is gone or changed";
        case ReadFail::PoseArray: return "the pose buffer moved or changed size";
        case ReadFail::Bone: return "the bone's transform is not plausible";
        case ReadFail::Placement: return "the AC's position is gone or not plausible";
    }
    return "?";
}

// The AC's placement now.
inline ReadFail ReadPlace(Memory& m, const Layout& L, Placement* out) {
    uint64_t owner = 0;
    if (!FollowPath(m, L.player, L.placeOwner, &owner)) return ReadFail::Placement;
    uint32_t lo = L.rot != RotKind::None && L.rotOff < L.posOff ? L.rotOff : L.posOff;
    uint32_t hi = std::max(L.posOff + 12u, L.rot == RotKind::Matrix ? L.rotOff + 64u : L.rot == RotKind::Quat ? L.rotOff + 16u : 0u);
    if (L.hasTurn) {
        lo = std::min(lo, L.turn.off);
        hi = std::max(hi, L.turn.off + static_cast<uint32_t>(TurnBytes(L.turn.kind)));
    }
    uint8_t bytes[kPlaceScan + 64];
    if (hi - lo > sizeof(bytes) || !m.ReadBytes(static_cast<uintptr_t>(owner + lo), bytes, hi - lo)) return ReadFail::Placement;
    // The bytes as if read from the object's start (offsets kept).
    std::vector<uint8_t> obj(hi);
    std::memcpy(obj.data() + lo, bytes, hi - lo);
    if (!ReadPlacementBytes(obj.data(), obj.size(), L.posOff, L.hasTurn ? RotKind::None : L.rot, L.rotOff, out))
        return ReadFail::Placement;
    V3 fwd;
    if (L.hasTurn && TurnForward(obj.data(), obj.size(), L.turn, &fwd)) {
        out->hasRot = true;
        out->rot = YawRows(fwd);
    }
    return ReadFail::None;
}

struct AnchorRead {
    V3 bone;             // the anchor bone in the world
    V3 acPos;            // the AC's placement
    bool hasRot = false;
    V3 bodyFwd;          // the placement's +Z, when it has a turn
    bool fromPose = false;  // the animated pose (else the rest pose)
};

// Bone `bone` in the world now: the moving pose's, else the rest pose's, through the placement.
// `movingPose` false: always the rest pose (the camera: steady, no walk bob). The camera's anchor is now
// ReadHead's, below (docs/HEAD-TRANSFORM.md); this one is the body probe's line.
inline ReadFail ReadAnchor(Memory& m, const Layout& L, int bone, AnchorRead* out, bool movingPose = true) {
    const int n = L.skeleton.Count();
    if (!L.ok || bone < 0 || bone >= n) return ReadFail::NoLayout;
    if (!m.HasVtable(L.player, L.playerVt)) return ReadFail::Player;
    Placement place;
    const ReadFail pf = ReadPlace(m, L, &place);
    if (pf != ReadFail::None) return pf;
    out->acPos = place.pos;
    out->hasRot = place.hasRot;
    out->bodyFwd = place.hasRot ? ApplyDir(place.rot, V3{0, 0, 1}) : V3{0, 0, 1};
    out->fromPose = false;
    if (L.hasPose && movingPose) {
        uint64_t owner = 0, arr[2] = {};
        if (!FollowPath(m, L.player, L.poseOwner, &owner)) return ReadFail::PoseOwner;
        if (!m.ReadBytes(static_cast<uintptr_t>(owner + L.arrayOff), arr, sizeof(arr)) || !PlausiblePointer(arr[0]))
            return ReadFail::PoseArray;
        const size_t stride = Stride(L.rep);
        if (L.countIsEnd ? arr[1] != arr[0] + n * stride : static_cast<uint32_t>(arr[1]) != static_cast<uint32_t>(n))
            return ReadFail::PoseArray;
        Xf x;
        if (L.space == PoseSpace::Hierarchical) {
            uint8_t bytes[kMat4Size];
            if (!m.ReadBytes(static_cast<uintptr_t>(arr[0] + bone * stride), bytes, stride) || !LoadBone(bytes, L.rep, &x))
                return ReadFail::Bone;
        } else {
            std::vector<Xf> bones;
            if (!ReadBones(m, arr[0], static_cast<size_t>(n), L.rep, &bones) ||
                !ModelFromLocal(bones, L.skeleton.parents, bone, &x))
                return ReadFail::Bone;
        }
        out->bone = L.frame == Frame::World ? x.t : PlaceModelPoint(place, x.t);
        out->fromPose = true;
    } else {
        if (static_cast<size_t>(bone) >= L.restModel.size()) return ReadFail::Bone;
        out->bone = PlaceModelPoint(place, L.restModel[bone].t);
    }
    if (!Finite(out->bone)) return ReadFail::Bone;
    return ReadFail::None;
}

// ---- The head's own transform (docs/HEAD-TRANSFORM.md) -------------------------------------------------------

// How the moving pose's bone was taken.
enum class PoseHow : uint8_t { None, ModelEntry, ModelEntryNoFlags, ComposedFromSync, ComposedLocal };

inline const char* PoseHowText(PoseHow h) {
    switch (h) {
        case PoseHow::None: return "none";
        case PoseHow::ModelEntry: return "the model array's entry (in sync by its flag)";
        case PoseHow::ModelEntryNoFlags: return "the model array's entry (no flags to check it by)";
        case PoseHow::ComposedFromSync: return "composed from the local array (its model entry was stale)";
        case PoseHow::ComposedLocal: return "composed from a local buffer";
    }
    return "?";
}

struct PoseBone {
    Xf model;                 // the bone in MODEL space (the character's own frame)
    PoseHow how = PoseHow::None;
    int composed = 0;         // local transforms composed (0: the model array's own entry)
    bool hasFlags = false;
    uint32_t flag = 0;        // the bone's own hkaPose flags
    int dirty = 0;            // bones with F_BONE_MODEL_DIRTY in the whole pose
};

// Bone `bone` of the moving pose in model space, the way Havok's own hkaPose would hand it out: for a
// hierarchical hkQsTransform array ({pointer, count}), the flags array one hkArray after it says whether
// the bone's entry is in sync; when it is not, the bone is composed from the local array one hkArray
// before it (BodyPose.h PoseBoneModel). Either neighbour missing (another count, no pointer, words that
// are not flags): the model entry as stored, as before. A local buffer: composed up the parents.
inline ReadFail ReadPoseBone(Memory& m, const Layout& L, int bone, PoseBone* out) {
    const int n = L.skeleton.Count();
    if (!L.ok || !L.hasPose || bone < 0 || bone >= n) return ReadFail::NoLayout;
    uint64_t owner = 0;
    if (!FollowPath(m, L.player, L.poseOwner, &owner)) return ReadFail::PoseOwner;
    const size_t stride = Stride(L.rep);
    const bool hk = L.space == PoseSpace::Hierarchical && L.rep == BoneRep::Qs && !L.countIsEnd && L.arrayOff >= kPoseLocalBefore;
    uint64_t arr[6] = {};  // local {pointer, count}, model, flags (hk); else arr[2..3] only
    if (hk) {
        if (!m.ReadBytes(static_cast<uintptr_t>(owner + L.arrayOff - kPoseLocalBefore), arr, sizeof(arr))) return ReadFail::PoseArray;
    } else if (!m.ReadBytes(static_cast<uintptr_t>(owner + L.arrayOff), &arr[2], 16)) {
        return ReadFail::PoseArray;
    }
    if (!PlausiblePointer(arr[2])) return ReadFail::PoseArray;
    if (L.countIsEnd ? arr[3] != arr[2] + n * stride : static_cast<uint32_t>(arr[3]) != static_cast<uint32_t>(n))
        return ReadFail::PoseArray;
    PoseBone p;
    if (L.space == PoseSpace::Local) {
        std::vector<Xf> bones;
        if (!ReadBones(m, arr[2], static_cast<size_t>(n), L.rep, &bones) || !ModelFromLocal(bones, L.skeleton.parents, bone, &p.model))
            return ReadFail::Bone;
        p.how = PoseHow::ComposedLocal;
        *out = p;
        return ReadFail::None;
    }
    std::vector<uint32_t> flags;
    if (hk && PlausiblePointer(arr[4]) && static_cast<uint32_t>(arr[5]) == static_cast<uint32_t>(n)) {
        flags.resize(static_cast<size_t>(n));
        if (!m.ReadBytes(static_cast<uintptr_t>(arr[4]), flags.data(), flags.size() * 4) || !PlausibleBoneFlags(flags)) flags.clear();
    }
    if (!flags.empty()) {
        p.hasFlags = true;
        p.flag = flags[static_cast<size_t>(bone)];
        for (uint32_t f : flags) p.dirty += (f & kBoneModelDirty) ? 1 : 0;
        const bool localThere = PlausiblePointer(arr[0]) && static_cast<uint32_t>(arr[1]) == static_cast<uint32_t>(n);
        if ((p.flag & kBoneModelDirty) && localThere) {
            std::vector<Xf> local, model;
            if (ReadBones(m, arr[0], static_cast<size_t>(n), L.rep, &local) && ReadBones(m, arr[2], static_cast<size_t>(n), L.rep, &model) &&
                PoseBoneModel(local, model, flags, L.skeleton.parents, bone, &p.model, &p.composed)) {
                p.how = PoseHow::ComposedFromSync;
                *out = p;
                return ReadFail::None;
            }
        }
    }
    uint8_t bytes[kMat4Size];
    if (!m.ReadBytes(static_cast<uintptr_t>(arr[2] + bone * stride), bytes, stride) || !LoadBone(bytes, L.rep, &p.model))
        return ReadFail::Bone;
    p.how = p.hasFlags ? PoseHow::ModelEntry : PoseHow::ModelEntryNoFlags;
    *out = p;
    return ReadFail::None;
}

// The head (any bone) every way the mod can place it, for the camera's `source` word and the probe.
// "today": on PlayerIns +0x5F0 with the bone's height only, as the eyes were placed until now. "chr": on
// the character's own matrix (the physics module's position and quaternion), position and orientation.
struct HeadRead {
    V3 acPos;                 // PlayerIns +0x5F0 (the placement as found)
    bool hasRot = false;
    V3 bodyFwd{0, 0, 1};
    V3 restToday;             // the rest pose's bone, today's way
    Xf restModel;             // ... in model space
    bool hasPose = false;     // the moving pose read
    ReadFail poseFail = ReadFail::None;
    PoseBone pose;
    V3 poseToday;             // the moving pose's bone, today's way
    bool hasChr = false;      // `chr` was given
    Xf restChr, poseChr;      // on the character's matrix
    bool poseChrOk = false;   // poseChr is set (a moving pose, and a matrix to place it by)
};

// `chr`: the character's matrix (BodyPose.h PlaceXf), or null when it could not be read. `wantPose`: read
// the moving pose too (the rest pose costs no read beyond the placement's).
inline ReadFail ReadHead(Memory& m, const Layout& L, int bone, const Xf* chr, bool wantPose, HeadRead* out) {
    const int n = L.skeleton.Count();
    if (!L.ok || bone < 0 || bone >= n || static_cast<size_t>(bone) >= L.restModel.size()) return ReadFail::NoLayout;
    if (!m.HasVtable(L.player, L.playerVt)) return ReadFail::Player;
    Placement place;
    const ReadFail pf = ReadPlace(m, L, &place);
    if (pf != ReadFail::None) return pf;
    HeadRead h;
    h.acPos = place.pos;
    h.hasRot = place.hasRot;
    h.bodyFwd = place.hasRot ? ApplyDir(place.rot, V3{0, 0, 1}) : V3{0, 0, 1};
    h.restModel = L.restModel[static_cast<size_t>(bone)];
    h.restToday = PlaceModelPoint(place, h.restModel.t);
    if (!Finite(h.restToday)) return ReadFail::Bone;
    if (chr) {
        h.hasChr = true;
        h.restChr = Compose(h.restModel, *chr);
    }
    if (wantPose && L.hasPose) {
        h.poseFail = ReadPoseBone(m, L, bone, &h.pose);
        if (h.poseFail == ReadFail::None && Finite(h.pose.model.t)) {
            h.hasPose = true;
            h.poseToday = L.frame == Frame::World ? h.pose.model.t : PlaceModelPoint(place, h.pose.model.t);
            // A pose already in the world needs no placement; a model-space one goes through the character's.
            h.poseChrOk = L.frame == Frame::World || chr != nullptr;
            if (L.frame == Frame::World) h.poseChr = h.pose.model;
            else if (chr) h.poseChr = Compose(h.pose.model, *chr);
        }
    }
    *out = h;
    return ReadFail::None;
}

}  // namespace rv::body
