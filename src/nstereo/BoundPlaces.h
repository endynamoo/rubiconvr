#pragma once

// Native stereo: which constants the right eye's lists really read (docs/NATIVE-STEREO-RESEARCH.md 8u). Pure (no
// Windows or D3D code): tests/bound_places_selftest.cpp.
//
// Run53/run54: at 120 frames a second the game had already written 15 to 30 of a frame's places again when the
// right eye's values were due. The scan read more than the frame's lists bind: every constant buffer made in the
// frame, 64 "learned" pages, and 16 descriptors of every table whatever its size. The game hands out the pages of
// its upload buffer lowest first, so a page of the frame before is free (its fence has passed) and is written for
// the NEXT frame right after the Present: the scan found the old camera in it, and the game wrote over it. No list
// of this frame reads such a page, but patching it raced with the game's own write.
//
// What is here:
// - TableLayout / RootLayout: which descriptors of a root descriptor table are constant buffers, from the root
//   signature (render/RootSignatures.cpp fills it), so a table is read at its own size;
// - Overlaps / Inside: whether a place is in the ranges the lists bind;
// - WhoseValue: whose camera a place holds: this frame's, a newer one (the game's next frame) or an older one;
// - SkipBook: the skipped places of one second, for the log: how they are bound, whose they were and what they
//   hold now, where, whether they are the same as the frame before, and when they changed.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "nstereo/EyePatch.h"
#include "nstereo/ReplayPlan.h"

namespace rv::nstereo {

// ---- Root signatures: a table's constant buffers ----------------------------------------------------------

// Descriptors [first, first + count) of a table are constant buffers.
struct CbvSpan {
    uint32_t first = 0, count = 0;
};

struct TableLayout {
    std::vector<CbvSpan> cbvs;
    uint32_t size = 0;  // its descriptors, of every kind (kToTheEnd: unbounded)
};

// By root parameter index; a parameter that is not a table, or a table without constant buffers, has no spans.
struct RootLayout {
    std::vector<TableLayout> params;
};

inline constexpr uint32_t kToTheEnd = 0xFFFFFFFFu;     // an unbounded range's size; an "append" offset
inline constexpr uint32_t kMostTableCbvs = 64;         // of one range (an unbounded one is cut here)
inline constexpr uint32_t kUnknownTableSlots = 16;     // a table whose root signature is not known: this many are read

// A table's ranges in the root signature's order. `offset` kToTheEnd: right after the range before it.
class TableBuilder {
public:
    explicit TableBuilder(TableLayout* out) : out_(out) {}
    void Range(bool constantBuffers, uint32_t count, uint32_t offset) {
        const uint32_t first = offset == kToTheEnd ? next_ : offset;
        next_ = count == kToTheEnd || first > kToTheEnd - count ? kToTheEnd : first + count;
        out_->size = std::max(out_->size, next_);
        if (!constantBuffers || !count || first == kToTheEnd) return;
        const uint32_t n = std::min(count, kMostTableCbvs);
        if (!out_->cbvs.empty() && out_->cbvs.back().first + out_->cbvs.back().count == first)
            out_->cbvs.back().count += n;  // the range before goes on
        else
            out_->cbvs.push_back({first, n});
    }

private:
    TableLayout* out_;
    uint32_t next_ = 0;
};

// fn(descriptor index) for each constant buffer of a table; `layout` nullptr: not known, the first
// kUnknownTableSlots of it.
template <typename Fn>
void ForEachTableCbv(const TableLayout* layout, Fn&& fn) {
    if (!layout) {
        for (uint32_t k = 0; k < kUnknownTableSlots; ++k) fn(k);
        return;
    }
    for (const CbvSpan& s : layout->cbvs)
        for (uint32_t k = 0; k < s.count; ++k) fn(s.first + k);
}

// ---- Places and ranges (`merged`: MergeRanges' result: sorted, no two touching) -----------------------------

// The range at or before `va`, or nullptr.
inline const Range* RangeBefore(const std::vector<Range>& merged, uint64_t va) {
    const auto it = std::upper_bound(merged.begin(), merged.end(), va, [](uint64_t v, const Range& r) { return v < r.va; });
    return it == merged.begin() ? nullptr : &*(it - 1);
}

inline bool Overlaps(const std::vector<Range>& merged, uint64_t va, uint64_t size) {
    const Range* r = RangeBefore(merged, va);
    if (r && va < r->va + r->size) return true;
    const size_t next = r ? static_cast<size_t>(r - merged.data()) + 1 : 0;
    return next < merged.size() && merged[next].va < va + size;
}

inline bool Inside(const std::vector<Range>& merged, uint64_t va, uint64_t size) {
    const Range* r = RangeBefore(merged, va);
    return r && va + size <= r->va + r->size;
}

// ---- Whose camera a place holds ----------------------------------------------------------------------------

enum class Whose : uint8_t { This = 0, Newer, Older, None, kCount };

inline const char* WhoseName(Whose w) {
    switch (w) {
        case Whose::This: return "this frame's camera";
        case Whose::Newer: return "a newer camera (the game's next frames)";
        case Whose::Older: return "an older camera";
        default: return "no camera";
    }
}

// `cams`: newest first (camwrite::CameraCandidates' order), `current` the one this frame was drawn with.
inline Whose WhoseCamera(int cam, int current) {
    if (cam < 0 || current < 0) return Whose::None;
    return cam == current ? Whose::This : (cam < current ? Whose::Newer : Whose::Older);
}

// The bytes at a place (64: a matrix; 16: a position).
inline Whose WhoseValue(const uint8_t* bytes, uint32_t size, const EyeCamera* cams, size_t n, int current) {
    float m[16];
    if (size < 16) return Whose::None;
    std::memcpy(m, bytes, size >= 64 ? 64 : 16);
    // This frame's first: with a still head the cameras differ by less than the tolerances.
    auto is = [&](size_t i) {
        bool tr = false;
        return size >= 64 ? Classify(m, cams[i], &tr) != kNone : Close3(m, cams[i].p, 1e-6f);
    };
    if (current >= 0 && static_cast<size_t>(current) < n && is(static_cast<size_t>(current))) return Whose::This;
    for (size_t i = 0; i < n; ++i)
        if (static_cast<int>(i) != current && is(i)) return WhoseCamera(static_cast<int>(i), current);
    return Whose::None;
}

// ---- The skipped places of a second -------------------------------------------------------------------------

struct SkipNote {
    uint64_t va = 0;
    uint32_t from = 0;              // how the place's range is bound (RangeKind bits)
    uint8_t kind = 0;               // PatchKind
    Whose was = Whose::None;        // what the plan found there
    Whose now = Whose::None;        // what it holds now
    int32_t descriptorAge = -1;     // frames since the descriptor that names it was written (-1: not a table's)
};

class SkipBook {
public:
    // One frame's skipped places (none: the frame still counts, so "the same as the frame before" is about
    // frames in a row). The change happened between `fromMs` and `toMs` after the frame's Present.
    void Frame(const std::vector<SkipNote>& notes, double fromMs, double toMs) {
        std::vector<uint64_t> now;
        now.reserve(notes.size());
        for (const SkipNote& n : notes) {
            now.push_back(n.va);
            if (std::binary_search(last_.begin(), last_.end(), n.va)) ++s_.same;
            for (int b = 0; b < kRangeKinds; ++b)
                if (n.from & (1u << b)) ++s_.from[b];
            if (n.kind < kPatchKinds) ++s_.kind[n.kind];
            ++s_.was[static_cast<int>(n.was)];
            ++s_.now[static_cast<int>(n.now)];
            if (n.descriptorAge > 1) ++s_.oldDescriptor;
            Page(n.va);
        }
        if (!notes.empty()) {
            ++s_.frames;
            s_.count += notes.size();
            s_.fromMs += fromMs;
            s_.toMs += toMs;
        }
        std::sort(now.begin(), now.end());
        last_.swap(now);
    }

    uint64_t Count() const { return s_.count; }

    // The second so far, in a book of its own, and the next one begun: for a thread that writes the text while this one goes on.
    SkipBook Cut() {
        SkipBook b;
        std::swap(b.s_, s_);
        return b;
    }

    // The second's text; starts the next second.
    std::string Take() {
        char t[320];
        std::string out;
        if (s_.count) {
            const double f = static_cast<double>(s_.frames);
            std::snprintf(t, sizeof(t), "%llu places in %llu frames, changed between %.2f and %.2f ms after the Present; bound as",
                          U(s_.count), U(s_.frames), s_.fromMs / f, s_.toMs / f);
            out += t;
            bool first = true;
            for (int b = 0; b < kRangeKinds; ++b) {
                if (!s_.from[b]) continue;
                std::snprintf(t, sizeof(t), "%s %s %llu", first ? "" : ",", RangeKindName(b), U(s_.from[b]));
                out += t;
                first = false;
            }
            std::snprintf(t, sizeof(t), "; %llu through a descriptor written more than a frame ago; kinds:", U(s_.oldDescriptor));
            out += t;
            first = true;
            for (int k = 1; k < kPatchKinds; ++k) {
                if (!s_.kind[k]) continue;
                std::snprintf(t, sizeof(t), "%s %s %llu", first ? "" : ",", PatchKindName(static_cast<uint8_t>(k)), U(s_.kind[k]));
                out += t;
                first = false;
            }
            std::snprintf(t, sizeof(t),
                          "; they held this frame's camera %llu, a newer %llu, an older %llu; now they hold this frame's %llu, a "
                          "newer %llu, an older %llu, none %llu; %llu at the same address as in the frame before; pages:",
                          U(s_.was[0]), U(s_.was[1]), U(s_.was[2]), U(s_.now[0]), U(s_.now[1]), U(s_.now[2]), U(s_.now[3]),
                          U(s_.same));
            out += t;
            std::sort(s_.pages.begin(), s_.pages.end(), [](const PageSum& a, const PageSum& b) { return a.n != b.n ? a.n > b.n : a.va < b.va; });
            uint64_t shown = 0;
            for (size_t i = 0; i < s_.pages.size() && i < 4; ++i) {
                const PageSum& p = s_.pages[i];
                std::snprintf(t, sizeof(t), " 0x%llX (+0x%X..+0x%X) x%llu", U(p.va), p.low, p.high, U(p.n));
                out += t;
                shown += p.n;
            }
            if (shown < s_.count) {
                std::snprintf(t, sizeof(t), " and %llu elsewhere", U(s_.count - shown));
                out += t;
            }
        }
        s_ = Sums{};
        return out;
    }

private:
    static unsigned long long U(uint64_t v) { return static_cast<unsigned long long>(v); }
    struct PageSum {
        uint64_t va, n;
        uint32_t low, high;
    };
    struct Sums {
        uint64_t count = 0, frames = 0, same = 0, oldDescriptor = 0;
        uint64_t from[kRangeKinds] = {}, kind[kPatchKinds] = {}, was[static_cast<int>(Whose::kCount)] = {},
                 now[static_cast<int>(Whose::kCount)] = {};
        double fromMs = 0, toMs = 0;
        std::vector<PageSum> pages;  // 64 KB each
    } s_;
    void Page(uint64_t va) {
        const uint64_t page = va & ~uint64_t{0xFFFF};
        const uint32_t off = static_cast<uint32_t>(va & 0xFFFF);
        for (PageSum& p : s_.pages)
            if (p.va == page) {
                ++p.n;
                p.low = std::min(p.low, off);
                p.high = std::max(p.high, off);
                return;
            }
        if (s_.pages.size() < 64) s_.pages.push_back({page, 1, off, off});
    }
    std::vector<uint64_t> last_;  // the frame before's places, sorted
};

}  // namespace rv::nstereo
