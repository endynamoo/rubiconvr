#pragma once

// M3, the AC's eyes (docs/AC-EYES.md): finding the player AC's bones in the game's memory, read-only,
// through the bridge (bridge/Memory.h). The steps (docs/VRIK-BODIES.md 6, V1 steps 1-4):
// 1. The player: [WorldChrMan] + 0xA5A0, checked by PlayerIns' vtable; failing that, the first pointer
//    in WorldChrMan's 0xAF00 bytes whose object has that vtable (the offset is logged).
// 2. The walk: pointers out of the player, breadth first (5 levels, 6000 objects at most), not into the
//    exe's image, not through another PlayerIns or WorldChrMan, not past a skeleton. Each object is
//    remembered with the offsets that lead to it from the player (its path).
// 3. The skeletons: walked objects whose vtable is hkaSkeleton's (Havok.h); the AC's own has `Neck` and
//    `Pelvis`; the nearest to the player wins.
// 4. The pose: a buffer the walked objects point at, holding as many bone transforms as the skeleton
//    has bones (an hkArray {pointer, count} or a {begin, end} pair), that fits the skeleton
//    (BodyPose.h FitPose) and is not its reference pose. In model space it needs the model's placement:
//    a rigid world matrix, in the pose's object or one of its parents first, that puts the anchor bone
//    near the game camera.
// The result is a Layout: paths from the player, re-followed every frame (ReadBoneWorld), each step
// re-read and checked, so a moved or freed object is refused, never read as something else.
// Pure (no Windows code): body_find_selftest.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "body/BodyPose.h"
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
                f.byScan = true;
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
    int maxNodes = 6000;
    int maxDepth = 5;
    int plainDepth = 2;          // an object without a vtable is followed only this deep
    uint32_t rootScan = 0x2000;  // the player's bytes looked at (VRIK-BODIES.md 6, step 2)
    uint32_t vtScan = 0x800;
    uint32_t plainScan = 0x200;
};

struct WalkResult {
    std::vector<WalkNode> nodes;  // nodes[0] is the root
    bool full = false;            // stopped at maxNodes
};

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

// `stop`: vtables walked into but not out of (other characters, the manager); `leaf`: the same, for
// what the walk is looking for (the skeleton).
inline WalkResult Walk(Memory& m, uint64_t root, const WalkLimits& l, const std::vector<uint64_t>& stop,
                       const std::vector<uint64_t>& leaf) {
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
        if (i > 0 && node.vtable && Contains(leaf, node.vtable)) continue;
        if (!node.vtable && node.depth > l.plainDepth) continue;
        const size_t n = ReadNode(m, node.addr, ScanSize(node, l), &buf);
        for (size_t off = node.vtable ? 8 : 0; off + 8 <= n; off += 8) {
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
            r.nodes.push_back({q, IsVtable(img, vt) ? vt : 0, static_cast<int>(i), static_cast<uint32_t>(off),
                               static_cast<uint8_t>(node.depth + 1)});
        }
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

// ---- 4. The pose --------------------------------------------------------------------------------------------

struct PoseCandidate {
    int node = -1;
    uint32_t off = 0;        // the buffer's pointer, in the node
    bool countIsEnd = false; // {begin, end} rather than {pointer, int32 count}
    uint64_t data = 0;
    BoneRep rep = BoneRep::Qs;
    PoseFit fit;
    Frame frame = Frame::Unknown;
    Xf anchor;               // the anchor bone in the buffer's frame
    bool moved = false;      // changed between two looks (set by the caller)
    bool placed = false;     // model space with a placement found
    int placeNode = -1;
    uint32_t placeOff = 0;
    Xf placement;

    // Usable for the eyes: in the world, or in model space with its placement.
    bool Usable() const { return frame == Frame::World || (frame == Frame::Model && placed); }
};

// Reads `n` bones at `data` as `rep`; false when they are not plausible.
inline bool ReadBones(Memory& m, uint64_t data, size_t n, BoneRep rep, std::vector<Xf>* out) {
    std::vector<uint8_t> bytes(n * Stride(rep));
    return m.ReadBytes(static_cast<uintptr_t>(data), bytes.data(), bytes.size()) && LoadBones(bytes.data(), n, rep, out);
}

// The pose candidates in the walked objects for skeleton `s`: each buffer once; the skeleton's own
// reference pose left out. `cam`: the game camera's position (world or model space by it).
inline std::vector<PoseCandidate> FindPoses(Memory& m, const WalkResult& w, const WalkLimits& l, const Skeleton& s,
                                            int anchorBone, V3 cam, size_t most = 64) {
    std::vector<PoseCandidate> out;
    const size_t n = static_cast<size_t>(s.Count());
    if (!n || anchorBone < 0) return out;
    const bridge::ImageLayout& img = m.Image();
    // A buffer seen from two objects keeps the smaller offset: the walk reads past an object's end (its
    // size is not known), so a large offset may be a neighbour's field.
    std::unordered_map<uint64_t, size_t> tried;  // buffer and rep -> index in out (or SIZE_MAX: not a pose)
    std::vector<uint8_t> buf;
    std::vector<Xf> bones;
    for (size_t i = 0; i < w.nodes.size() && out.size() < most; ++i) {
        if (w.nodes[i].stopped) continue;
        const size_t got = ReadNode(m, w.nodes[i].addr, ScanSize(w.nodes[i], l), &buf);
        for (size_t off = 0; off + 16 <= got; off += 8) {
            uint64_t p = 0, next = 0;
            std::memcpy(&p, buf.data() + off, 8);
            std::memcpy(&next, buf.data() + off + 8, 8);
            if (!PlausiblePointer(p) || img.Inside(static_cast<uintptr_t>(p)) || p == s.refData) continue;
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
            for (int r = 0; r < count; ++r) {
                const uint64_t key = p ^ (static_cast<uint64_t>(reps[r]) << 63);
                const auto seen = tried.find(key);
                if (seen != tried.end()) {
                    if (seen->second != SIZE_MAX && off < out[seen->second].off) {
                        out[seen->second].node = static_cast<int>(i);
                        out[seen->second].off = static_cast<uint32_t>(off);
                        out[seen->second].countIsEnd = isEnd;
                    }
                    continue;
                }
                tried[key] = SIZE_MAX;
                if (!ReadBones(m, p, n, reps[r], &bones)) continue;
                PoseCandidate c;
                c.fit = FitPose(bones, s.parents, s.refT);
                if (c.fit.space == PoseSpace::Unknown) continue;
                if (!BoneInFrame(bones, s.parents, c.fit.space, anchorBone, &c.anchor)) continue;
                c.node = static_cast<int>(i);
                c.off = static_cast<uint32_t>(off);
                c.countIsEnd = isEnd;
                c.data = p;
                c.rep = reps[r];
                c.frame = FrameByCamera(c.anchor.t, cam);
                tried[key] = out.size();
                out.push_back(c);
                break;
            }
        }
    }
    return out;
}

// A placement (a rigid world matrix, 16-byte aligned) for a model-space candidate: in its own object
// and its parents first, then in any walked object up to depth 2; one that puts the anchor near `cam`.
inline bool FindPlacement(Memory& m, const WalkResult& w, const WalkLimits& l, PoseCandidate* c, V3 cam) {
    std::vector<int> order = Ancestry(w, c->node);
    for (size_t i = 0; i < w.nodes.size(); ++i)
        if (w.nodes[i].depth <= 2 && std::find(order.begin(), order.end(), static_cast<int>(i)) == order.end())
            order.push_back(static_cast<int>(i));
    std::vector<uint8_t> buf;
    for (int i : order) {
        if (w.nodes[i].stopped) continue;
        const size_t got = ReadNode(m, w.nodes[i].addr, ScanSize(w.nodes[i], l), &buf);
        for (size_t off = 0; off + 64 <= got; off += 16) {
            Xf x;
            if (!LoadPlacement(buf.data() + off, &x) || !PlacesNearCamera(x, c->anchor.t, cam)) continue;
            c->placed = true;
            c->placeNode = i;
            c->placeOff = static_cast<uint32_t>(off);
            c->placement = x;
            return true;
        }
    }
    return false;
}

// Better first: usable, then moving (the live pose, not a copy), then in the world (no placement to
// read), then hierarchical (one bone to read per frame), then nearer the player.
inline bool BetterPose(const PoseCandidate& a, const PoseCandidate& b, const WalkResult& w) {
    auto rank = [](const PoseCandidate& c) {
        return (c.Usable() ? 16 : 0) + (c.moved ? 8 : 0) + (c.frame == Frame::World ? 4 : 0) +
               (c.fit.space == PoseSpace::Hierarchical ? 1 : 0);
    };
    const int ra = rank(a), rb = rank(b);
    if (ra != rb) return ra > rb;
    return w.nodes[a.node].depth < w.nodes[b.node].depth;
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
    bool ok = false;
    uint64_t player = 0;
    uint64_t playerVt = 0;
    Skeleton skeleton;
    NodePath poseOwner;
    uint32_t arrayOff = 0;
    bool countIsEnd = false;
    BoneRep rep = BoneRep::Qs;
    PoseSpace space = PoseSpace::Unknown;
    Frame frame = Frame::Unknown;
    bool placed = false;
    NodePath placeOwner;
    uint32_t placeOff = 0;
};

inline Layout MakeLayout(const WalkResult& w, uint64_t player, uint64_t playerVt, const Skeleton& s,
                         const PoseCandidate& c) {
    Layout L;
    L.player = player;
    L.playerVt = playerVt;
    L.skeleton = s;
    L.poseOwner = PathTo(w, c.node);
    L.arrayOff = c.off;
    L.countIsEnd = c.countIsEnd;
    L.rep = c.rep;
    L.space = c.fit.space;
    L.frame = c.frame;
    L.placed = c.placed;
    if (c.placed) {
        L.placeOwner = PathTo(w, c.placeNode);
        L.placeOff = c.placeOff;
    }
    L.ok = c.Usable();
    return L;
}

// What failed in a frame's read, for the log.
enum class ReadFail : uint8_t { None, NoLayout, Player, PoseOwner, PoseArray, Bone, Placement };

inline const char* ReadFailText(ReadFail f) {
    switch (f) {
        case ReadFail::None: return "ok";
        case ReadFail::NoLayout: return "the AC's bones are not found yet";
        case ReadFail::Player: return "the player is gone or changed";
        case ReadFail::PoseOwner: return "the pose's object is gone or changed";
        case ReadFail::PoseArray: return "the pose buffer moved or changed size";
        case ReadFail::Bone: return "the bone's transform is not plausible";
        case ReadFail::Placement: return "the model's placement is gone or not rigid";
    }
    return "?";
}

// The model's placement now (only for a model-space layout with one).
inline bool ReadPlacement(Memory& m, const Layout& L, Xf* out) {
    uint64_t owner = 0;
    uint8_t bytes[64];
    return L.placed && FollowPath(m, L.player, L.placeOwner, &owner) &&
           m.ReadBytes(static_cast<uintptr_t>(owner + L.placeOff), bytes, sizeof(bytes)) && LoadPlacement(bytes, out);
}

// Bone `bone` in the world now; `placement` (optional) gets the model's placement when there is one.
inline ReadFail ReadBoneWorld(Memory& m, const Layout& L, int bone, Xf* out, Xf* placement = nullptr,
                              bool* placed = nullptr) {
    if (placed) *placed = false;
    const int n = L.skeleton.Count();
    if (!L.ok || bone < 0 || bone >= n) return ReadFail::NoLayout;
    if (!m.HasVtable(L.player, L.playerVt)) return ReadFail::Player;
    uint64_t owner = 0;
    if (!FollowPath(m, L.player, L.poseOwner, &owner)) return ReadFail::PoseOwner;
    uint64_t arr[2] = {};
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
    if (L.frame == Frame::Model) {
        Xf w;
        if (!ReadPlacement(m, L, &w)) return ReadFail::Placement;
        x = Compose(x, w);
        if (placement) *placement = w;
        if (placed) *placed = true;
    }
    if (!Finite(x.t)) return ReadFail::Bone;
    *out = x;
    return ReadFail::None;
}

}  // namespace rv::body
