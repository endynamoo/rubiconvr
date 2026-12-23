#pragma once

// Native stereo: the right eye's values written over the left eye's in the game's constants, and put back
// (docs/NATIVE-STEREO-SPEED.md). No D3D code: tests/ns_apply_selftest.cpp.
//
// The GPU stands still for both: its queue waits on our fence from the left eye's last list to the last write, and
// from the right eye's last list to the last place put back. Run61, while boosting: 410 places, 0.33 + 0.34 ms a
// frame, 0.8 us a place. Nearly all of that is the READ before each write (is the value we planned against still
// there?): upload memory is write-combined, and an ordinary load from it goes to memory by itself, one after the
// other. The scan reads the same memory with streaming loads (MOVNTDQA) at 20 ns for a whole 64-byte line.
//
// So here the places are taken eight at a time: all their rows are read with streaming loads (they run side by
// side in the processor), then each is compared and written. The rule is the one it always was: a place is only
// written while it holds exactly what the plan was made from, and only put back while our value is still there.
// What the game has written since stays. The gap between a place's read and its write is one batch, no longer
// than the old way's read and write of one place (the self-test prints both).

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include <emmintrin.h>
#include <excpt.h>
#include <smmintrin.h>

#include "nstereo/EyePatch.h"
#include "nstereo/EyeScan.h"

namespace rv::nstereo {

inline constexpr size_t kPlacesAtOnce = 8;

namespace applydetail {

// One place, the way it was done before: compare, then write. False: it held something else, or cannot be reached.
inline bool SwapOne(uint64_t at, const uint8_t* was, const uint8_t* to, uint32_t size) {
    __try {
        if (std::memcmp(reinterpret_cast<const void*>(at), was, size) != 0) return false;
        std::memcpy(reinterpret_cast<void*>(at), to, size);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

inline bool ReadRows(const PatchRec* const* recs, size_t n, __m128i (*rows)[4]) {
    __try {
        for (size_t i = 0; i < n; ++i) {
            auto* s = reinterpret_cast<__m128i*>(recs[i]->at);
            rows[i][0] = _mm_stream_load_si128(s);
            if (recs[i]->size != 64) continue;
            rows[i][1] = _mm_stream_load_si128(s + 1);
            rows[i][2] = _mm_stream_load_si128(s + 2);
            rows[i][3] = _mm_stream_load_si128(s + 3);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

inline bool Holds(const __m128i rows[4], const uint8_t* want, uint32_t size) {
    const auto* w = reinterpret_cast<const __m128i*>(want);
    __m128i diff = _mm_xor_si128(rows[0], _mm_loadu_si128(w));
    if (size == 64) {
        diff = _mm_or_si128(diff, _mm_xor_si128(rows[1], _mm_loadu_si128(w + 1)));
        diff = _mm_or_si128(diff, _mm_xor_si128(rows[2], _mm_loadu_si128(w + 2)));
        diff = _mm_or_si128(diff, _mm_xor_si128(rows[3], _mm_loadu_si128(w + 3)));
    }
    return _mm_testz_si128(diff, diff) != 0;
}

inline bool WriteRows(uint64_t at, const uint8_t* bytes, uint32_t size) {
    __try {
        auto* d = reinterpret_cast<__m128i*>(at);
        const auto* s = reinterpret_cast<const __m128i*>(bytes);
        for (uint32_t i = 0; i < size / 16; ++i) _mm_store_si128(d + i, _mm_loadu_si128(s + i));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

inline bool Touches(const PatchRec& a, const PatchRec& b) { return a.at < b.at + b.size && b.at < a.at + a.size; }

// Places 0..n-1 (`rec(k)`: the k-th, in order) from what they should hold to the other value: `back` false, from
// the game's to ours; true, from ours to the game's. done(k, written).
template <typename Rec, typename Done>
void SwapPlaces(size_t n, bool back, Rec&& rec, Done&& done) {
    const PatchRec* batch[kPlacesAtOnce];
    __m128i rows[kPlacesAtOnce][4];
    auto was = [&](const PatchRec& r) { return back ? r.patched : r.original; };
    auto to = [&](const PatchRec& r) { return back ? r.original : r.patched; };
    _mm_mfence();  // a streaming load may be answered from a line fetched earlier: not across this
    for (size_t k = 0; k < n;) {
        size_t m = 0;
        bool cut = false;
        while (m < kPlacesAtOnce && k + m < n && !cut) {
            const PatchRec& r = rec(k + m);
            // Not 16-aligned (a copy's source can start anywhere), or on a place of this batch (an inverse found over
            // a matrix already patched: it is planned against what that write leaves): after what came before it.
            cut = (r.at & 15) != 0 || (r.size != 64 && r.size != 16) ||
                  (m && (r.kind == kInvViewProj) != (batch[m - 1]->kind == kInvViewProj));
            for (size_t i = 0; i < m && !cut; ++i) cut = Touches(*batch[i], r);
            if (!cut) batch[m++] = &r;
        }
        if (!m) {
            const PatchRec& r = rec(k);
            done(k++, SwapOne(r.at, was(r), to(r), r.size));
            _mm_mfence();
            continue;
        }
        const bool read = ReadRows(batch, m, rows);  // false: one of them cannot be reached; each by itself then
        for (size_t i = 0; i < m; ++i) {
            const PatchRec& r = *batch[i];
            done(k + i, read ? Holds(rows[i], was(r), r.size) && WriteRows(r.at, to(r), r.size)
                             : SwapOne(r.at, was(r), to(r), r.size));
        }
        k += m;
        if (cut) _mm_mfence();
    }
    _mm_sfence();  // all of it in memory before the fence is signalled
}

}  // namespace applydetail

// What became of a plan's records: their indices, in order.
struct Applied {
    std::vector<uint32_t> written;
    std::vector<uint32_t> skipped;  // the game had changed the place (or it is gone)
};

// `fast` false: one place after the other, ordinary loads (`fastpatch off`).
inline void ApplyPlan(const std::vector<PatchRec>& recs, bool fast, Applied* out) {
    out->written.clear();
    out->skipped.clear();
    auto done = [&](size_t k, bool ok) { (ok ? out->written : out->skipped).push_back(static_cast<uint32_t>(k)); };
    if (fast) {
        applydetail::SwapPlaces(recs.size(), false, [&](size_t k) -> const PatchRec& { return recs[k]; }, done);
        return;
    }
    for (size_t k = 0; k < recs.size(); ++k)
        done(k, applydetail::SwapOne(recs[k].at, recs[k].original, recs[k].patched, recs[k].size));
}

// Everything written put back, last first, where our value is still there. Returns the places where it was not (the
// game wrote them while the right eye's lists ran).
inline uint64_t RestorePlan(const std::vector<PatchRec>& recs, const std::vector<uint32_t>& written, bool fast) {
    uint64_t lost = 0;
    const size_t n = written.size();
    auto rec = [&](size_t k) -> const PatchRec& { return recs[written[n - 1 - k]]; };
    if (fast) {
        applydetail::SwapPlaces(n, true, rec, [&](size_t, bool ok) { lost += ok ? 0 : 1; });
        return lost;
    }
    for (size_t k = 0; k < n; ++k)
        if (!applydetail::SwapOne(rec(k).at, rec(k).patched, rec(k).original, rec(k).size)) ++lost;
    return lost;
}

}  // namespace rv::nstereo
