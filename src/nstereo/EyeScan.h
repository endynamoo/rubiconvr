#pragma once

// Native stereo step 3, made cheap (docs/NATIVE-STEREO-RESEARCH.md 8t): finding the frame's camera matrices in
// its constants. Pure (no Windows or D3D code): tests/ns_scan_selftest.cpp.
//
// Run44: the right eye was right, at 21 pairs a second. The patch read 1.1 MB of constants and took 29 ms a
// frame, with the GPU's queue waiting on it. The time went to two loops over every 16-byte step:
//   1. Classify (EyePatch.h) for each of up to 6 cameras, about ten matrix shapes each;
//   2. for the inverses of the view-projections found, SameMatrix against up to 16 of them.
// Nearly every step is nothing: 250 matches in 70 000 steps.
//
// What is here:
// - PlanFrame: the scan, as a PLAN (the bytes to write and what they replace). Nothing is written to the game's
//   memory while it runs, so it can run while the GPU still draws the left eye; applying the plan afterwards is
//   a few hundred small writes.
// - The same loop body with and without a prefilter. Without (`fast` false) it is the scan as it was before:
//   the reference. With it, a step is looked at only when the prefilter says it could matter.
// - The prefilter (BuildRowFlags, SSE2, four rows at a time): for each 16-byte row, a few bits that are
//   NECESSARY for the exact tests, with wider tolerances (so it never drops a step the exact tests would take):
//   the row starts like a camera's right or forward axis or its position, its last value is the forward's, it
//   is the last row of an inverse view-projection or of a projection, and so on. A step's exact tests run only
//   when its rows' bits allow one of them. The exact tests themselves are unchanged, so the plan is the same,
//   bit for bit (the self-test and the live word `verifyfast` compare both).
// - The inverses' second pass: a step is a candidate only where the largest value of one of the inverses sits
//   (within SameMatrix's own tolerance), found the same way.

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

#include <emmintrin.h>
#include <xmmintrin.h>

#include "nstereo/CamGuard.h"
#include "nstereo/Crew.h"
#include "nstereo/EyePatch.h"
#include "nstereo/ReplayPlan.h"

namespace rv::nstereo {

// What one frame's constants said (the log's question: which camera and which lens were drawn).
struct ScanDiag {
    uint64_t bySource[5] = {};          // matrices matched to: ours, the game's slot 0..3
    uint64_t byKind[kRangeKinds] = {};  // by where the range came from
    struct Lens {
        float p00, p11;
        uint32_t n;
        float a, b;  // its depth: d = a + b / z (the third row's last two)
    } lens[8];
    int lensCount = 0;
    // The projections' sub-pixel offsets ([0][2], [1][2]: a jitter), and how many had each (docs/EYE-TEMPORAL.md).
    struct Off {
        float x, y;
        uint32_t n;
    } offsets[6];
    int offsetCount = 0;
    bool haveView = false;
    float viewPos[3] = {}, viewFwd[3] = {};  // the first view matrix found that matched no camera
    bool haveMatchedView = false;
    float matchedPos[3] = {}, matchedFwd[3] = {};
    float txBefore = 0, txAfter = 0;  // the first view patched: its translation x before and after
    bool havePatch = false;
    uint64_t offByWord = 0;              // matched but not patched (`nopatch`, `noprevvp`, `vpfrom`)
    uint64_t vpCurrent = 0, vpPrev = 0;  // view-projections matched: of this frame's camera, of an earlier one
    struct VpRange {
        uint64_t va;
        uint32_t kinds, n;
    } vpRange[8];
    int vpRangeCount = 0;
    struct PosRange {
        uint64_t va;
        uint32_t kinds, off, n;
        float around[12];  // the 16 bytes before the first position patched, the position's 16, the 16 after
    } posRange[8];
    int posRangeCount = 0;
    // Rows of this frame's camera left OUTSIDE every matrix matched: a view's or view-projection's last row
    // (F | tz) or a view's first (R | tx) in a layout the matcher does not know. Each is a copy the right eye
    // reads with the left eye's value.
    uint64_t orphans = 0;
    uint64_t orphanVa = 0;
    char orphanRow = 0;
    float orphan[16] = {};  // the three rows before it and the row itself
    int overCap = 0;        // a kind over its per-frame cap: the frame is refused (nothing of it is written)
    uint64_t insane = 0;    // patched values that were not finite or sane: not written
    // Every 10 s: the 512 bytes around the first view-projection matched (as the game wrote them).
    bool haveDump = false;
    uint64_t dumpVa = 0;
    uint32_t dumpLen = 0;
    uint8_t dump[512];
    // The camera guard (nstereo/CamGuard.h): views that matched no camera exactly, by whose place they sit at: one of
    // this frame's within the guard's own tolerance, or one of ScanParams::gameCams (`viewsAt`; the first one kept:
    // where, and which; and where in the constants the first few are).
    // `guardExactViews`: the views in the same form (rows, last row 0 0 0 1) the exact matcher took for this frame's.
    // `exactOf`: every matrix and position the exact matcher took, by the frame its camera was written in (guard::When).
    uint32_t guardGameViews = 0, guardOursViews = 0, guardExactViews = 0;
    float gameViewPos[3] = {}, gameViewFwd[3] = {};
    uint32_t gameViewCam = 0;
    static constexpr uint32_t kMostGameCams = 24, kMostStrays = 32;
    uint32_t viewsAt[kMostGameCams] = {};
    uint64_t strayVa[kMostStrays] = {};
    uint32_t exactOf[guard::kWhens] = {};
    // `exactAt`: of those, the ones of another frame's camera, by camera (an index into ScanParams::cams).
    static constexpr uint32_t kMostCams = 16;
    uint32_t exactAt[kMostCams] = {};
    // Bare camera positions matched, by which of our slots' values they equal (ScanParams::slotMasks: bit = slot;
    // a position is matched to 1e-6, so slots written a few centimetres apart are told apart: which slot the
    // renderer reads).
    uint32_t posBySlots[16] = {};
};

inline void NoteLens(ScanDiag* d, float p00, float p11, float a = 0, float b = 0) {
    for (int i = 0; i < d->lensCount; ++i) {
        if (std::fabs(d->lens[i].p00 - p00) < 1e-4f && std::fabs(d->lens[i].p11 - p11) < 1e-4f) {
            ++d->lens[i].n;
            return;
        }
    }
    if (d->lensCount < 8) d->lens[d->lensCount++] = {p00, p11, 1, a, b};
}

inline void NoteOffset(ScanDiag* d, float x, float y) {
    for (int i = 0; i < d->offsetCount; ++i) {
        if (std::fabs(d->offsets[i].x - x) > 5e-6f || std::fabs(d->offsets[i].y - y) > 5e-6f) continue;
        ++d->offsets[i].n;
        return;
    }
    if (d->offsetCount < 6) d->offsets[d->offsetCount++] = {x, y, 1};
}

// The frame's cameras and the switch file's words, as one job sees them.
struct ScanParams {
    const EyeCamera* cams = nullptr;
    const uint8_t* sources = nullptr;  // each camera's source (0: ours, 1..4: the game's slots)
    size_t camCount = 0;
    int current = -1;  // the camera this image was drawn with
    float shift = 0;
    bool patchPos = true;
    uint32_t noPatch = 0;  // kinds left alone (bit = PatchKind)
    bool noPrevVp = false;
    uint32_t vpFrom = 0;
    int vpMode = 0;
    bool dumpWanted = false;
    // Fetches a region's bytes (`cpu`) into our copy (`data`), a piece at a time, just before they are looked at; false: they cannot be
    // read, and the region is left out. nullptr: they are there already.
    bool (*read)(void* dst, const uint8_t* src, size_t n) = nullptr;
    Crew* crew = nullptr;  // helpers for the parts that can be shared out; nullptr: all on this thread. The plan is the same.
    // The camera guard: every camera value of another frame, and the game's own (never patched; only compared with
    // the views that matched none of `cams`), what each is (nullptr: the game's), what each of `cams` is (nullptr:
    // this frame's), and each of `cams`' slots (bit = slot; nullptr: not counted).
    const guard::Cam* gameCams = nullptr;
    size_t gameCamCount = 0;
    const guard::When* gameWhen = nullptr;
    const guard::When* camWhen = nullptr;
    const uint8_t* slotMasks = nullptr;
    guard::When WhenOfCam(size_t i) const { return camWhen ? camWhen[i] : guard::When::This; }
};

// One value the exact matcher took: of camera `which`, written `when`.
inline void NoteExact(ScanDiag* d, size_t which, guard::When when) {
    ++d->exactOf[static_cast<int>(when)];
    if (when != guard::When::This && which < ScanDiag::kMostCams) ++d->exactAt[which];
}

inline guard::Cam GuardCamOf(const EyeCamera& c) {
    guard::Cam g;
    std::memcpy(g.pos, c.p, sizeof(g.pos));
    std::memcpy(g.fwd, c.f, sizeof(g.fwd));
    return g;
}

// One view that the exact matcher did not take (its camera position and forward, at GPU address `va`): at this
// frame's camera, else at the nearest of the others, or at none.
inline void GuardView(const ScanParams& p, const float pos[3], const float fwd[3], uint64_t va, ScanDiag* diag) {
    for (size_t i = 0; i < p.camCount; ++i) {
        if ((p.sources && p.sources[i] != 0) || p.WhenOfCam(i) != guard::When::This) continue;
        if (!guard::SameView(pos, fwd, GuardCamOf(p.cams[i]))) continue;
        ++diag->guardOursViews;
        return;
    }
    size_t best = p.gameCamCount;
    float bestOff = 0;
    for (size_t i = 0; i < p.gameCamCount && i < ScanDiag::kMostGameCams; ++i) {
        if (!guard::SameView(pos, fwd, p.gameCams[i])) continue;
        const float off = guard::Distance(pos, p.gameCams[i].pos) + 0.05f * guard::AngleDeg(fwd, p.gameCams[i].fwd);
        if (best < p.gameCamCount && off >= bestOff) continue;
        best = i;
        bestOff = off;
    }
    if (best >= p.gameCamCount) return;
    ++diag->viewsAt[best];
    if (diag->guardGameViews < ScanDiag::kMostStrays) diag->strayVa[diag->guardGameViews] = va;
    if (!diag->guardGameViews++) {
        std::memcpy(diag->gameViewPos, pos, sizeof(diag->gameViewPos));
        std::memcpy(diag->gameViewFwd, fwd, sizeof(diag->gameViewFwd));
        diag->gameViewCam = static_cast<uint32_t>(best);
    }
}

// The frame a value the matcher took belongs to: `which` is the first of `cams` it fits, newest first; at a slow
// walk two frames' cameras both fit (the matcher's tolerance is centimetres far from the origin), and then it is
// this frame's. `position`: a bare one, else a matrix.
inline guard::When WhenMatched(const ScanParams& p, size_t which, const float m[16], bool position) {
    const guard::When w = p.WhenOfCam(which);
    if (w == guard::When::This) return w;
    for (size_t i = 0; i < p.camCount; ++i) {
        bool tr = false;
        if (i == which || p.WhenOfCam(i) != guard::When::This) continue;
        if (position ? Close3(m, p.cams[i].p, 1e-6f) : Classify(m, p.cams[i], &tr) != kNone) return guard::When::This;
    }
    return w;
}

// One range of constants, read into our own memory.
struct ScanRegion {
    uint8_t* data = nullptr;  // our copy, `len` bytes (a multiple of 16); PlanFrame writes pass 1's patches into it
    size_t len = 0;
    uint64_t cpu = 0;  // where the game's bytes are
    uint64_t va = 0;   // the range's GPU address (the log's)
    uint32_t kinds = 0;
    bool any = false;  // out: something in it is patched
    size_t row = 0;    // PlanFrame's: where its rows are in the plan's work memory
};

// One write of the plan: `size` bytes at `at`, expected to hold `original`.
struct PatchRec {
    uint64_t at = 0;
    uint32_t size = 0;
    uint8_t kind = 0;
    uint32_t from = 0;  // how its range is bound (RangeKind bits), and its GPU address: the log's
    uint64_t va = 0;
    uint8_t original[64] = {};
    uint8_t patched[64] = {};
};

struct ScanPlan {
    std::vector<PatchRec> recs;  // in the order they are written (put back in reverse)
    uint64_t counts[kPatchKinds] = {};
    ScanDiag diag;
    uint64_t bytes = 0;       // constants looked at
    uint64_t steps = 0;       // 16-byte steps in them
    uint64_t candidates = 0;  // steps the exact tests ran on
    double siftMs = 0;        // of the plan's time: the fetching and the prefilter (what the helpers share)
    double pass1Ms = 0;       // the ordered pass over the matrices and positions (one thread)
    double invBitsMs = 0;     // where the inverses could be (shared)
    double pass2Ms = 0;       // the ordered pass over them (one thread)
    size_t inverses = 0;      // view-projections whose inverse was looked for
    // Work memory, kept between frames.
    struct Piece {
        uint32_t region = 0;
        size_t from = 0, to = 0;  // rows of it
    };
    std::vector<Piece> pieces;
    std::vector<uint8_t> lost;  // regions that could not be read
    std::vector<uint16_t> flags;
    std::vector<uint8_t> win;
    std::vector<uint16_t> says;  // per step that asks for it (kWhyClassify): what Classify says (Say below)
    std::vector<uint32_t> invBits;
    std::vector<uint32_t> invCand;
};

// ---- The prefilter ---------------------------------------------------------------------------------------

// Per 16-byte row (a0 a1 a2 a3), for any of the frame's cameras. Each is necessary for one of Classify's
// shapes, the bare position, or the log's own looks (EyePatch.h); the tolerances are wider than the exact ones.
enum RowFlag : uint16_t {
    kRowR = 1,     // a0, a1 = R.x, R.y: a view's or a camera world's first row (rows form)
    kRowF = 2,     // a0, a1 = F.x, F.y: a view-projection's last row
    kRowP = 4,     // a0, a1 = P.x, P.y: a bare position
    kColR0 = 8,    // a0 = R.x: the first row of a transposed view or a column-form camera world
    kColR1 = 16,   // a0 = R.y: its second row
    kA3F0 = 32,    // a3 = F.x: a transposed view-projection's first row
    kA3F1 = 64,    // a3 = F.y: its second row
    kZ7 = 128,     // (0, 0, w > 1e-4, 0..w/2): an inverse view-projection's last row; a projection's (0, 0, 1, 0)
    kZD = 256,     // (0, 0, 0, 1): a view's last row
    kZ3 = 512,     // a3 = 0: a transposed inverse view-projection's first and second rows
    kPW = 1024,    // a3 > 1e-4 and a0 = P.x * a3: its third row
};

// Why a step's exact tests run.
enum WhyBit : uint8_t {
    kWhyClassify = 1,  // Classify could say something
    kWhyDiag = 2,      // a projection, a view of another camera or a camera row outside every matrix (the log)
    kWhyPos = 4,       // a bare position
    kWhyAll = 7,
};

inline constexpr float kPreRel4 = 1.1e-4f;  // for the exact 1e-4 tests
inline constexpr float kPreRel6 = 1.1e-6f;  // for the exact 1e-6 test (positions)

// Each row's flags. `rows` 16-byte rows at `data` (any alignment).
inline void BuildRowFlags(const uint8_t* data, size_t rows, const EyeCamera* cams, size_t camCount, uint16_t* flags) {
    struct Keys {
        __m128 rx, ry, fx, fy, px, py, tRx, tRy, tFx, tFy, tPx, tPy, tPw;
    };
    constexpr size_t kMostCams = 16;
    Keys keys[kMostCams];
    const size_t n = std::min(camCount, kMostCams);
    auto tol = [](float rel, float b) { return rel * (1.0f + std::fabs(b)); };
    for (size_t i = 0; i < n; ++i) {
        const EyeCamera& c = cams[i];
        Keys& k = keys[i];
        k.rx = _mm_set1_ps(c.r[0]);
        k.ry = _mm_set1_ps(c.r[1]);
        k.fx = _mm_set1_ps(c.f[0]);
        k.fy = _mm_set1_ps(c.f[1]);
        k.px = _mm_set1_ps(c.p[0]);
        k.py = _mm_set1_ps(c.p[1]);
        k.tRx = _mm_set1_ps(tol(kPreRel4, c.r[0]));
        k.tRy = _mm_set1_ps(tol(kPreRel4, c.r[1]));
        k.tFx = _mm_set1_ps(tol(kPreRel4, c.f[0]));
        k.tFy = _mm_set1_ps(tol(kPreRel4, c.f[1]));
        k.tPx = _mm_set1_ps(tol(kPreRel6, c.p[0]));
        k.tPy = _mm_set1_ps(tol(kPreRel6, c.p[1]));
        k.tPw = _mm_set1_ps(tol(1.2e-4f, c.p[0]));  // a0 / a3 = P.x to 1e-4, times a3
    }
    const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF));
    const __m128 zero = _mm_setzero_ps(), one = _mm_set1_ps(1.0f), half = _mm_set1_ps(0.5f), tiny = _mm_set1_ps(1e-4f);
    auto nearTo = [&](__m128 v, __m128 key, __m128 t) { return _mm_cmple_ps(_mm_and_ps(_mm_sub_ps(v, key), absMask), t); };
    auto bit = [](__m128 mask, int flag) { return _mm_and_si128(_mm_castps_si128(mask), _mm_set1_epi32(flag)); };
    auto four = [&](const uint8_t* p, uint16_t* out) {
        __m128 c0 = _mm_loadu_ps(reinterpret_cast<const float*>(p));
        __m128 c1 = _mm_loadu_ps(reinterpret_cast<const float*>(p + 16));
        __m128 c2 = _mm_loadu_ps(reinterpret_cast<const float*>(p + 32));
        __m128 c3 = _mm_loadu_ps(reinterpret_cast<const float*>(p + 48));
        _MM_TRANSPOSE4_PS(c0, c1, c2, c3);  // c0: the four rows' a0, ... c3: their a3
        __m128 rowR = zero, rowF = zero, rowP = zero, colR0 = zero, colR1 = zero, a3F0 = zero, a3F1 = zero, pw = zero;
        for (size_t i = 0; i < n; ++i) {
            const Keys& k = keys[i];
            const __m128 r0 = nearTo(c0, k.rx, k.tRx);
            colR0 = _mm_or_ps(colR0, r0);
            colR1 = _mm_or_ps(colR1, nearTo(c0, k.ry, k.tRy));
            rowR = _mm_or_ps(rowR, _mm_and_ps(r0, nearTo(c1, k.ry, k.tRy)));
            rowF = _mm_or_ps(rowF, _mm_and_ps(nearTo(c0, k.fx, k.tFx), nearTo(c1, k.fy, k.tFy)));
            rowP = _mm_or_ps(rowP, _mm_and_ps(nearTo(c0, k.px, k.tPx), nearTo(c1, k.py, k.tPy)));
            a3F0 = _mm_or_ps(a3F0, nearTo(c3, k.fx, k.tFx));
            a3F1 = _mm_or_ps(a3F1, nearTo(c3, k.fy, k.tFy));
            pw = _mm_or_ps(pw, _mm_cmple_ps(_mm_and_ps(_mm_sub_ps(c0, _mm_mul_ps(k.px, c3)), absMask),
                                            _mm_mul_ps(k.tPw, c3)));
        }
        const __m128 z01 = _mm_and_ps(_mm_cmpeq_ps(c0, zero), _mm_cmpeq_ps(c1, zero));
        const __m128 z7 = _mm_and_ps(_mm_and_ps(z01, _mm_cmpgt_ps(c2, tiny)),
                                     _mm_and_ps(_mm_cmpge_ps(c3, zero), _mm_cmple_ps(c3, _mm_mul_ps(half, c2))));
        const __m128 zd = _mm_and_ps(z01, _mm_and_ps(_mm_cmpeq_ps(c2, zero), _mm_cmpeq_ps(c3, one)));
        const __m128 z3 = _mm_cmpeq_ps(c3, zero);
        pw = _mm_and_ps(pw, _mm_cmpgt_ps(c3, tiny));
        __m128i bits = bit(rowR, kRowR);
        bits = _mm_or_si128(bits, bit(rowF, kRowF));
        bits = _mm_or_si128(bits, bit(rowP, kRowP));
        bits = _mm_or_si128(bits, bit(colR0, kColR0));
        bits = _mm_or_si128(bits, bit(colR1, kColR1));
        bits = _mm_or_si128(bits, bit(a3F0, kA3F0));
        bits = _mm_or_si128(bits, bit(a3F1, kA3F1));
        bits = _mm_or_si128(bits, bit(z7, kZ7));
        bits = _mm_or_si128(bits, bit(zd, kZD));
        bits = _mm_or_si128(bits, bit(z3, kZ3));
        bits = _mm_or_si128(bits, bit(pw, kPW));
        _mm_storel_epi64(reinterpret_cast<__m128i*>(out), _mm_packs_epi32(bits, bits));  // all flags < 0x8000
    };
    size_t r = 0;
    for (; r + 4 <= rows; r += 4) four(data + r * 16, flags + r);
    if (r < rows) {
        uint8_t tail[64] = {};
        uint16_t out[4];
        std::memcpy(tail, data + r * 16, (rows - r) * 16);
        four(tail, out);
        for (size_t i = 0; r + i < rows; ++i) flags[r + i] = out[i];
    }
}

// Each step's reasons (a step is the 4x4 starting at a row; there are rows - 3 of them).
inline void BuildWindowMask(const uint16_t* flags, size_t rows, uint8_t* win, size_t from = 0, size_t to = ~size_t{0}) {
    if (rows < 4) return;
    const size_t steps = std::min(rows - 3, to);
    for (size_t w = from; w < steps; ++w) {
        const unsigned f0 = flags[w], f1 = flags[w + 1], f2 = flags[w + 2], f3 = flags[w + 3];
        const unsigned cls = (f0 & kRowR) | (f0 & (f1 >> 1) & (kColR0 | kA3F0)) | (f3 & (kRowF | kZ7)) |
                             (f0 & f1 & (f2 >> 1) & kZ3);
        const unsigned diag = (f3 & (kZ7 | kZD)) | (f0 & (kRowF | kRowR));
        const unsigned pos = f0 & kRowP;
        win[w] = static_cast<uint8_t>((cls ? kWhyClassify : 0) | (diag ? kWhyDiag : 0) | (pos ? kWhyPos : 0));
    }
}

// ---- Pass 1: the matrices and the bare positions ---------------------------------------------------------

struct InvPair {
    float invOld[16], invNew[16];  // a view-projection's inverse before and after the patch
};

// What a step's 64 bytes are, for the first of the cameras they fit: 0 = nothing. It depends on those bytes and the cameras alone, so
// the helpers find it out for all steps before the ordered pass below, which only reads it.
inline uint16_t Say(const float m[16], const EyeCamera* cams, size_t camCount) {
    for (size_t ci = 0; ci < camCount; ++ci) {
        bool tr = false;
        const PatchKind kind = Classify(m, cams[ci], &tr);
        if (kind != kNone) return static_cast<uint16_t>(static_cast<unsigned>(kind) | (tr ? 0x80u : 0u) | static_cast<unsigned>(ci) << 8);
    }
    return static_cast<uint16_t>(kNone);
}

// One region. `win`: each step's reasons from the prefilter, or nullptr (every step gets every test: the
// reference); `says`: what Say found for the steps that ask (nullptr: asked here). The body is the scan as it was
// written before this file (render/NsReplay.cpp's PatchOne), with the write turned into a record.
inline void ScanPass1(const ScanParams& p, ScanRegion* region, const uint8_t* win, const uint16_t* says, ScanPlan* plan,
                      std::vector<InvPair>* vps) {
    const uint8_t* base = region->data;
    const size_t len = region->len;
    if (len < 64) return;
    const size_t steps = len / 16 - 3;
    ScanDiag* diag = &plan->diag;
    uint64_t* counts = plan->counts;
    const uint32_t kinds = region->kinds;
    const uint64_t regionVa = region->va;
    for (size_t w = 0; w < steps; ++w) {
        unsigned why = kWhyAll;
        if (win) {
            while (w + 8 <= steps) {  // nothing in the next eight steps
                uint64_t eight;
                std::memcpy(&eight, win + w, 8);
                if (eight) break;
                w += 8;
            }
            if (w >= steps) break;
            why = win[w];
            if (!why) continue;
        }
        ++plan->candidates;
        const size_t off = w * 16;
        float m[16];
        std::memcpy(m, base + off, 64);
        PatchKind kind = kNone;
        bool tr = false;
        const EyeCamera* cam = nullptr;
        size_t which = 0;
        if (why & kWhyClassify) {
            const uint16_t say = says ? says[w] : Say(m, p.cams, p.camCount);
            kind = static_cast<PatchKind>(say & 0x7F);
            if (kind != kNone) {
                tr = (say & 0x80) != 0;
                which = say >> 8;
                cam = &p.cams[which];
            }
        }
        if (kind == kNone && (why & kWhyDiag)) {
            float p00, p11, pos[3], fwd[3];
            if (MainProjection(m, &p00, &p11)) {
                NoteLens(diag, p00, p11, m[10], m[11]);
                NoteOffset(diag, m[2], m[6]);
            } else if ((!diag->haveView || p.gameCamCount) && ViewLike(m, pos, fwd)) {
                if (!diag->haveView) {
                    diag->haveView = true;
                    std::memcpy(diag->viewPos, pos, sizeof(pos));
                    std::memcpy(diag->viewFwd, fwd, sizeof(fwd));
                }
                if (p.gameCamCount) GuardView(p, pos, fwd, regionVa + off, diag);  // the camera guard: whose is it?
            }
            // A row of this frame's camera that no matched matrix holds (matched ones are stepped over whole).
            if (p.current >= 0) {
                const EyeCamera& cc = p.cams[static_cast<size_t>(p.current)];
                const bool fRow = Close3(m, cc.f, 1e-4f) && Close(m[3], cc.t[2], 1e-4f);
                const bool rRow = !fRow && Close3(m, cc.r, 1e-4f) && Close(m[3], cc.t[0], 1e-4f);
                if (fRow || rRow) {
                    if (!diag->orphans++) {
                        diag->orphanVa = regionVa + off;
                        diag->orphanRow = fRow ? 'F' : 'R';
                        const size_t from = off >= 48 ? off - 48 : 0;
                        std::memcpy(diag->orphan, base + from, std::min<size_t>(64, len - from));
                    }
                }
            }
        }
        if (kind == kViewProj && !diag->haveDump && p.dumpWanted) {
            const size_t from = off >= 192 ? off - 192 : 0;
            const size_t n = std::min<size_t>(512, len - from) & ~size_t{15};
            std::memcpy(diag->dump, base + from, n);
            diag->dumpLen = static_cast<uint32_t>(n);
            diag->dumpVa = region->cpu + from;
            diag->haveDump = true;
        }
        guard::When when = guard::When::This;
        if (kind != kNone) {
            when = WhenMatched(p, which, m, false);
            NoteExact(diag, which, when);
        }
        if (kind == kViewProj) {
            // Current frame's camera or a previous one (motion vectors, reprojection)?
            const bool previous = static_cast<int>(which) != p.current;
            (previous ? diag->vpPrev : diag->vpCurrent)++;
            if ((previous && p.noPrevVp) || (p.vpFrom && !(kinds & p.vpFrom)) || p.vpMode == 2 ||
                (p.vpMode == 1 && !(kinds & kFromScene))) {
                ++diag->offByWord;
                w += 3;
                continue;
            }
            bool known = false;
            for (int i = 0; i < diag->vpRangeCount; ++i)
                if (diag->vpRange[i].va == regionVa) {
                    ++diag->vpRange[i].n;
                    known = true;
                }
            if (!known && diag->vpRangeCount < 8) diag->vpRange[diag->vpRangeCount++] = {regionVa, kinds, 1};
        }
        if (kind != kNone && (p.noPatch & (1u << kind))) {
            ++diag->offByWord;  // `nopatch` this kind: left as the left eye's
            w += 3;
            continue;
        }
        if (kind != kNone) {
            ++diag->bySource[std::min<size_t>(p.sources ? p.sources[which] : 0, 4)];
            for (int k = 0; k < kRangeKinds; ++k)
                if (kinds & (1u << k)) ++diag->byKind[k];
            if (kind == kView && !tr && (!p.sources || p.sources[which] == 0) && when == guard::When::This)
                ++diag->guardExactViews;
            if ((kind == kView || kind == kView3) && !diag->havePatch) {
                diag->havePatch = true;
                diag->txBefore = tr ? m[12] : m[3];
                float pos[3], fwd[3];
                if (!tr && ViewLike(m, pos, fwd)) {
                    diag->haveMatchedView = true;
                    std::memcpy(diag->matchedPos, pos, sizeof(pos));
                    std::memcpy(diag->matchedFwd, fwd, sizeof(fwd));
                }
            }
            PatchRec s;
            s.at = region->cpu + off;
            s.size = 64;
            s.kind = static_cast<uint8_t>(kind);
            s.from = kinds;
            s.va = regionVa + off;
            std::memcpy(s.original, m, 64);
            Patch(m, kind, tr, *cam, p.shift);
            if ((kind == kView || kind == kView3) && diag->havePatch && diag->txAfter == 0)
                diag->txAfter = tr ? m[12] : m[3];
            std::memcpy(s.patched, m, 64);
            if (counts[kind] >= kMostPerFrame[kind]) {
                diag->overCap = static_cast<int>(kind);  // far too many: the frame is refused
                return;
            }
            if (!Sane(m, 16)) {
                ++diag->insane;
                w += 3;
                continue;
            }
            plan->recs.push_back(s);
            ++counts[kind];
            region->any = true;
            // (With a distance of 0 nothing may change: a freshly computed inverse differs in its last bits.)
            if (kind == kViewProj && vps->size() < 16 && p.shift != 0) {
                InvPair v;
                float old16[16];
                std::memcpy(old16, s.original, 64);
                // A mission frame holds one view-projection a hundred times over: once is enough to know its inverse by.
                auto known = [&] {
                    for (const InvPair& k : *vps)
                        if (!std::memcmp(k.invOld, v.invOld, 64) && !std::memcmp(k.invNew, v.invNew, 64)) return true;
                    return false;
                };
                if (Invert(old16, v.invOld) && Invert(m, v.invNew) && !known()) vps->push_back(v);
            }
            w += 3;  // past this matrix
            continue;
        }
        if (!(why & kWhyPos)) continue;
        if (!p.patchPos || (p.noPatch & (1u << kPosition))) continue;
        for (size_t ci = 0; ci < p.camCount; ++ci) {
            const EyeCamera& c = p.cams[ci];
            if (!Close3(m, c.p, 1e-6f)) continue;
            PatchRec s;
            s.at = region->cpu + off;
            s.size = 16;
            s.kind = kPosition;
            s.from = kinds;
            s.va = regionVa + off;
            std::memcpy(s.original, m, 16);
            float q[4];
            std::memcpy(q, m, 16);
            for (int i = 0; i < 3; ++i) q[i] += p.shift * c.r[i];
            std::memcpy(s.patched, q, 16);
            if (counts[kPosition] >= kMostPerFrame[kPosition]) {
                diag->overCap = kPosition;
                return;
            }
            if (!Sane(q, 4)) {
                ++diag->insane;
                break;
            }
            plan->recs.push_back(s);
            ++counts[kPosition];
            if (p.slotMasks) ++diag->posBySlots[p.slotMasks[ci] & 15];
            NoteExact(diag, ci, WhenMatched(p, ci, m, true));
            region->any = true;
            // Which ranges hold them (run24: 3721 a second; light or probe positions equal to the camera's?).
            bool known = false;
            for (int i = 0; i < diag->posRangeCount; ++i)
                if (diag->posRange[i].va == regionVa) {
                    ++diag->posRange[i].n;
                    known = true;
                }
            if (!known && diag->posRangeCount < 8) {
                ScanDiag::PosRange& pr = diag->posRange[diag->posRangeCount++];
                pr.va = regionVa;
                pr.kinds = kinds;
                pr.off = static_cast<uint32_t>(off);
                pr.n = 1;
                const size_t from = off >= 16 ? off - 16 : off;
                std::memcpy(pr.around, base + from, std::min<size_t>(48, len - from));
            }
            break;
        }
    }
}

// ---- Pass 2: the inverses of the view-projections found ----------------------------------------------------

// One inverse, written over the step at `off` of `region` if it equals one of `vps`' old inverses. Returns 1 when
// the scan steps past the matrix (it matched), 0 when not, -1 when the frame is refused.
inline int InverseAt(ScanRegion* region, size_t off, const std::vector<InvPair>& vps, ScanPlan* plan) {
    float m[16];
    std::memcpy(m, region->data + off, 64);
    for (const InvPair& v : vps) {
        if (!SameMatrix(m, v.invOld)) continue;
        PatchRec s;
        s.at = region->cpu + off;
        s.size = 64;
        s.kind = kInvViewProj;
        s.from = region->kinds;
        s.va = region->va + off;
        std::memcpy(s.original, m, 64);
        std::memcpy(s.patched, v.invNew, 64);
        if (plan->counts[kInvViewProj] >= kMostPerFrame[kInvViewProj]) {
            plan->diag.overCap = kInvViewProj;
            return -1;
        }
        if (!Sane(v.invNew, 16)) return 0;
        plan->recs.push_back(s);
        ++plan->counts[kInvViewProj];
        return 1;
    }
    return 0;
}

// The reference: every step against every inverse. False: the frame is refused.
inline bool ScanPass2Reference(ScanRegion* region, const std::vector<InvPair>& vps, ScanPlan* plan) {
    for (size_t off = 0; off + 64 <= region->len; off += 16) {
        const int r = InverseAt(region, off, vps, plan);
        if (r < 0) return false;
        if (r > 0) off += 48;
    }
    return true;
}

// Where an inverse's largest value sits, and SameMatrix's own tolerance for it (a little wider).
struct InvKey {
    float key = 0, tol = 0;
    uint32_t row = 0, lane = 0;
};
inline InvKey MakeInvKey(const float want[16], float rel = 2e-4f) {
    float big = 0;
    int at = 0;
    for (int i = 0; i < 16; ++i) {
        const float a = std::fabs(want[i]);
        if (a > big) {
            big = a;
            at = i;
        }
    }
    InvKey k;
    k.key = want[at];
    k.tol = rel * (1.0f + big) * 1.01f;
    k.row = static_cast<uint32_t>(at / 4);
    k.lane = static_cast<uint32_t>(at % 4);
    return k;
}

// The same result as the reference: only the steps where some inverse's largest value is in its place get the
// exact test (against every inverse, in order, as the reference does).
struct InvKeys {
    size_t n = 0;
    InvKey keys[32];
    __m128 key[32], tol[32];
    explicit InvKeys(const std::vector<InvPair>& vps) : n(std::min<size_t>(vps.size(), 32)) {
        for (size_t i = 0; i < n; ++i) {
            keys[i] = MakeInvKey(vps[i].invOld);
            key[i] = _mm_set1_ps(keys[i].key);
            tol[i] = _mm_set1_ps(keys[i].tol);
        }
    }
};
// Which inverses' largest value each of `rows` rows at `data` holds: a bit each.
inline void BuildInvBits(const uint8_t* data, size_t rows, const InvKeys& k, uint32_t* bits) {
    const size_t n = k.n;
    const InvKey* const keys = k.keys;
    const __m128 *const key = k.key, *const tol = k.tol;
    const __m128 absMask = _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF));
    auto four = [&](const uint8_t* p, uint32_t* out) {
        __m128 c[4];
        c[0] = _mm_loadu_ps(reinterpret_cast<const float*>(p));
        c[1] = _mm_loadu_ps(reinterpret_cast<const float*>(p + 16));
        c[2] = _mm_loadu_ps(reinterpret_cast<const float*>(p + 32));
        c[3] = _mm_loadu_ps(reinterpret_cast<const float*>(p + 48));
        _MM_TRANSPOSE4_PS(c[0], c[1], c[2], c[3]);
        __m128i acc = _mm_setzero_si128();
        for (size_t i = 0; i < n; ++i) {
            const __m128 hit = _mm_cmple_ps(_mm_and_ps(_mm_sub_ps(c[keys[i].lane], key[i]), absMask), tol[i]);
            acc = _mm_or_si128(acc, _mm_and_si128(_mm_castps_si128(hit), _mm_set1_epi32(static_cast<int>(1u << i))));
        }
        _mm_storeu_si128(reinterpret_cast<__m128i*>(out), acc);
    };
    size_t r = 0;
    for (; r + 4 <= rows; r += 4) four(data + r * 16, bits + r);
    if (r < rows) {
        uint8_t tail[64] = {};
        uint32_t out[4];
        std::memcpy(tail, data + r * 16, (rows - r) * 16);
        four(tail, out);
        for (size_t i = 0; r + i < rows; ++i) bits[r + i] = out[i];
    }
}
inline bool ScanPass2Fast(ScanRegion* region, const std::vector<InvPair>& vps, const InvKeys& k, const uint32_t* bits, ScanPlan* plan) {
    const size_t len = region->len;
    if (len < 64) return true;
    const size_t rows = len / 16, steps = rows - 3, n = k.n;
    const InvKey* const keys = k.keys;
    std::vector<uint32_t>& cand = plan->invCand;
    cand.clear();
    for (size_t row = 0; row < rows; ++row) {
        while (row + 2 <= rows && row % 2 == 0) {  // two rows at a time while nothing is set
            uint64_t two;
            std::memcpy(&two, bits + row, 8);
            if (two) break;
            row += 2;
        }
        if (row >= rows) break;
        uint32_t b = bits[row];
        for (size_t i = 0; b && i < n; ++i, b >>= 1) {
            if (!(b & 1) || row < keys[i].row) continue;
            const size_t w = row - keys[i].row;
            if (w < steps) cand.push_back(static_cast<uint32_t>(w));
        }
    }
    std::sort(cand.begin(), cand.end());
    cand.erase(std::unique(cand.begin(), cand.end()), cand.end());
    size_t next = 0;  // the first step the reference would look at again
    for (const uint32_t w : cand) {
        if (w < next) continue;
        ++plan->candidates;
        const int res = InverseAt(region, static_cast<size_t>(w) * 16, vps, plan);
        if (res < 0) return false;
        if (res > 0) next = static_cast<size_t>(w) + 4;
    }
    return true;
}

// ---- The frame -------------------------------------------------------------------------------------------

// The frame's plan from its regions (each read into our memory already). `fast`: with the prefilter; false: the
// reference. A refused frame (a kind over its cap) has no records and diag.overCap set.
inline void PlanFrame(const ScanParams& p, ScanRegion* regions, size_t regionCount, bool fast, ScanPlan* plan) {
    plan->recs.clear();
    for (uint64_t& c : plan->counts) c = 0;
    plan->diag = ScanDiag{};
    plan->bytes = plan->steps = plan->candidates = 0;
    std::vector<InvPair> vps;
    auto refuse = [&] {
        plan->recs.clear();
        for (uint64_t& c : plan->counts) c = 0;
    };
    // The fetching and the prefilter: a piece at a time, by whoever has time. A row's flags are its own; a step's mask wants the three
    // rows after it, so it is made when all flags are there.
    auto each = [&](size_t n, auto&& f) {
        if (p.crew) p.crew->Each(n, f);
        else
            for (size_t i = 0; i < n; ++i) f(i);
    };
    auto began = std::chrono::steady_clock::now();
    auto lap = [&] {
        const auto now = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(now - began).count();
        began = now;
        return ms;
    };
    plan->pass1Ms = plan->invBitsMs = plan->pass2Ms = 0;
    plan->inverses = 0;
    constexpr size_t kPieceRows = 2048;  // 32 KB
    size_t allRows = 0;
    plan->pieces.clear();
    for (size_t i = 0; i < regionCount; ++i) {
        ScanRegion& r = regions[i];
        r.any = false;
        r.row = allRows;
        const size_t rows = r.len / 16;
        for (size_t a = 0; a < rows; a += kPieceRows) plan->pieces.push_back({static_cast<uint32_t>(i), a, std::min(rows, a + kPieceRows)});
        allRows += rows;
    }
    if (fast) {
        if (plan->flags.size() < allRows) plan->flags.resize(allRows);
        if (plan->win.size() < allRows + 8) plan->win.resize(allRows + 8);
        if (plan->says.size() < allRows) plan->says.resize(allRows);
    }
    if (fast || p.read) {
        plan->lost.assign(regionCount, 0);
        each(plan->pieces.size(), [&](size_t i) {
            const ScanPlan::Piece& q = plan->pieces[i];
            const ScanRegion& r = regions[q.region];
            uint8_t* const data = r.data + q.from * 16;
            if (p.read && !p.read(data, reinterpret_cast<const uint8_t*>(r.cpu) + q.from * 16, (q.to - q.from) * 16)) {
                std::atomic_ref<uint8_t>(plan->lost[q.region]).store(1, std::memory_order_relaxed);
                return;
            }
            if (fast) BuildRowFlags(data, q.to - q.from, p.cams, p.camCount, plan->flags.data() + r.row + q.from);
        });
        for (size_t i = 0; i < regionCount; ++i)
            if (plan->lost[i]) regions[i].len = 0;
    }
    if (fast) {
        each(plan->pieces.size(), [&](size_t i) {
            const ScanPlan::Piece& q = plan->pieces[i];
            const ScanRegion& r = regions[q.region];
            if (!r.len) return;
            const size_t rows = r.len / 16;
            const uint8_t* const win = plan->win.data() + r.row;
            BuildWindowMask(plan->flags.data() + r.row, rows, plan->win.data() + r.row, q.from, q.to);
            for (size_t w = q.from, to = std::min(q.to, rows < 3 ? 0 : rows - 3); w < to; ++w) {
                if (!(win[w] & kWhyClassify)) continue;
                float m[16];
                std::memcpy(m, r.data + w * 16, 64);
                plan->says[r.row + w] = Say(m, p.cams, p.camCount);
            }
        });
    }
    plan->siftMs = lap();
    for (size_t i = 0; i < regionCount; ++i) {
        ScanRegion& r = regions[i];
        if (r.len < 64) continue;
        plan->bytes += r.len;
        plan->steps += r.len / 16 - 3;
        const uint8_t* win = fast ? plan->win.data() + r.row : nullptr;
        ScanPass1(p, &r, win, fast ? plan->says.data() + r.row : nullptr, plan, &vps);
        if (plan->diag.overCap) {
            r.any = false;
            refuse();
            return;
        }
    }
    if (!fast) plan->candidates = plan->steps;
    plan->pass1Ms = lap();
    plan->inverses = vps.size();
    if (vps.empty()) return;
    // Pass 2 reads the constants as they will be once pass 1's patches are written (as the scan did when it
    // wrote as it went and read the memory again): the patches go into our copy first.
    {
        size_t ri = 0;
        for (const PatchRec& rec : plan->recs) {  // in region order
            while (ri < regionCount && !(rec.at >= regions[ri].cpu && rec.at + rec.size <= regions[ri].cpu + regions[ri].len)) ++ri;
            if (ri >= regionCount) break;
            std::memcpy(regions[ri].data + (rec.at - regions[ri].cpu), rec.patched, rec.size);
        }
    }
    const InvKeys keys(vps);
    if (fast) {
        if (plan->invBits.size() < allRows) plan->invBits.resize(allRows);
        each(plan->pieces.size(), [&](size_t i) {
            const ScanPlan::Piece& q = plan->pieces[i];
            const ScanRegion& r = regions[q.region];
            if (r.len) BuildInvBits(r.data + q.from * 16, q.to - q.from, keys, plan->invBits.data() + r.row + q.from);
        });
    }
    plan->invBitsMs = lap();
    for (size_t i = 0; i < regionCount; ++i) {
        ScanRegion& r = regions[i];
        if (r.len < 64) continue;
        if (!(fast ? ScanPass2Fast(&r, vps, keys, plan->invBits.data() + r.row, plan) : ScanPass2Reference(&r, vps, plan))) {
            refuse();
            return;
        }
    }
    plan->pass2Ms = lap();
    if (!fast) plan->candidates += plan->steps;
}

// Everything of one camera in the regions: matrices of any kind and bare positions, as the scan would take them
// (with its prefilter). For the guard: another camera's values are only counted when its whole views outnumber this
// frame's, so an ordinary frame pays nothing for it.
inline uint32_t CountCamera(const EyeCamera& cam, const ScanRegion* regions, size_t regionCount, ScanPlan* scratch) {
    uint32_t n = 0;
    for (size_t i = 0; i < regionCount; ++i) {
        const ScanRegion& r = regions[i];
        if (r.len < 64) continue;
        const size_t rows = r.len / 16, steps = rows - 3;
        if (scratch->flags.size() < rows) scratch->flags.resize(rows);
        if (scratch->win.size() < rows + 8) scratch->win.resize(rows + 8);
        BuildRowFlags(r.data, rows, &cam, 1, scratch->flags.data());
        BuildWindowMask(scratch->flags.data(), rows, scratch->win.data());
        for (size_t w = 0; w < steps; ++w) {
            const uint8_t why = scratch->win[w];
            if (!(why & (kWhyClassify | kWhyPos))) continue;
            float m[16];
            std::memcpy(m, r.data + w * 16, 64);
            bool tr = false;
            if ((why & kWhyClassify) && Classify(m, cam, &tr) != kNone) {
                ++n;
                w += 3;
            } else if ((why & kWhyPos) && Close3(m, cam.p, 1e-6f)) {
                ++n;
            }
        }
    }
    return n;
}

// The camera guard's evidence from a frame's plan (nstereo/CamGuard.h): `oursP11` and `gameP11` are the two
// lenses as a projection's vertical scale (0: not known); `p` the plan's own parameters (nullptr: every camera
// patched is this frame's, every other the game's). A refused frame's counts stop where it was refused: no
// evidence (unknown).
inline guard::Evidence GuardEvidence(const ScanPlan& plan, float oursP11, float gameP11, const ScanParams* p = nullptr) {
    guard::Evidence e;
    const ScanDiag& d = plan.diag;
    if (d.overCap) return e;
    const uint32_t exact = d.guardExactViews, all = d.exactOf[static_cast<int>(guard::When::This)];
    e.oursViews = exact + d.guardOursViews;
    e.oursOther = all > exact ? all - exact : 0;
    e.newer = d.exactOf[static_cast<int>(guard::When::Newer)];
    e.older = d.exactOf[static_cast<int>(guard::When::Older)];
    e.gameViews = d.exactOf[static_cast<int>(guard::When::Games)];
    const size_t others = p ? std::min<size_t>(p->gameCamCount, ScanDiag::kMostGameCams) : 0;
    if (!p || !p->gameWhen) e.gameViews += d.guardGameViews;
    else
        for (size_t i = 0; i < others; ++i)
            (p->gameWhen[i] == guard::When::Games ? e.gameViews : p->gameWhen[i] == guard::When::Older ? e.older : e.newer) +=
                d.viewsAt[i];
    for (int i = 0; i < d.lensCount; ++i) {
        const guard::Whose w = guard::WhoseLens(d.lens[i].p11, oursP11, gameP11);
        if (w == guard::Whose::Ours) e.oursLens += d.lens[i].n;
        else if (w == guard::Whose::Games) e.gameLens += d.lens[i].n;
    }
    return e;
}

// The other camera with the most whole views in the constants (an index into p.gameCams; p.gameCamCount: none).
// When they outnumber this frame's whole views, everything of that camera is counted into the evidence (`*counted`),
// to set like against like (run58: 5 whole views a frame beside 145 other values). `eyes`: p.gameCams, whole.
inline size_t CountOther(const ScanParams& p, const EyeCamera* eyes, const ScanPlan& plan, const ScanRegion* regions,
                         size_t regionCount, ScanPlan* scratch, guard::Evidence* e, bool* counted, uint32_t* countedAll = nullptr) {
    *counted = false;
    if (countedAll) *countedAll = 0;
    const ScanDiag& d = plan.diag;
    const size_t others = std::min<size_t>(p.gameCamCount, ScanDiag::kMostGameCams);
    size_t best = p.gameCamCount;
    for (size_t i = 0; i < others; ++i)
        if (d.viewsAt[i] && (best == p.gameCamCount || d.viewsAt[i] > d.viewsAt[best])) best = i;
    if (best == p.gameCamCount || d.overCap || d.viewsAt[best] <= e->oursViews) return best;
    *counted = true;
    const uint32_t all = CountCamera(eyes[best], regions, regionCount, scratch);
    if (countedAll) *countedAll = all;
    const guard::When when = p.gameWhen ? p.gameWhen[best] : guard::When::Games;
    uint32_t& to = when == guard::When::Games ? e->gameViews : when == guard::When::Older ? e->older : e->newer;
    to = std::max(to, all);
    return best;
}

// Which of the other cameras (an index into p.gameCams; p.gameCamCount: none) the constants hold the most values of, among those that are
// `when`: the frame first (`back[i]`: how many frames before this one's camera i was written; the slots of one frame are one camera), then its
// camera with the most. Until 2026-12-23 it was the camera with the most whole views the exact matcher had left over, which in a frame of the
// camera just before is some left-over view of any age: "more than one frame old", and a picture kept back for nothing.
// `counted`: CountOther's (its camera counted in full, `countedAll` values), or p.gameCamCount.
inline size_t MostValuesAt(const ScanParams& p, const int* back, const ScanDiag& d, guard::When when, size_t counted, uint32_t countedAll) {
    constexpr size_t kMost = ScanDiag::kMostGameCams;
    const size_t others = std::min<size_t>(p.gameCamCount, kMost);
    uint32_t n[kMost] = {};
    bool taken[ScanDiag::kMostCams] = {};
    size_t best = p.gameCamCount;
    uint64_t bestFrame = 0;
    for (size_t i = 0; i < others; ++i) {
        if ((p.gameWhen ? p.gameWhen[i] : guard::When::Games) != when) continue;
        n[i] = d.viewsAt[i];
        for (size_t c = 0; c < p.camCount && c < ScanDiag::kMostCams; ++c) {
            if (taken[c] || std::memcmp(p.cams[c].p, p.gameCams[i].pos, 12) != 0 || std::memcmp(p.cams[c].f, p.gameCams[i].fwd, 12) != 0) continue;
            taken[c] = true;
            n[i] += d.exactAt[c];
        }
        if (i == counted) n[i] = std::max(n[i], countedAll);
    }
    for (size_t i = 0; i < others; ++i) {
        if (!n[i]) continue;
        uint64_t frame = 0;
        for (size_t k = 0; k < others; ++k)
            if (n[k] && back[k] == back[i]) frame += n[k];
        if (best < p.gameCamCount && (frame < bestFrame || (frame == bestFrame && n[i] <= n[best]))) continue;
        best = i;
        bestFrame = frame;
    }
    return best;
}

// Whether two plans are the same, bit for bit: the records in order, the counts, and what the log reads. -1: the
// same; else the index of the first record that differs (or the record count when only the numbers differ).
inline int PlanDiff(const ScanPlan& a, const ScanPlan& b) {
    const size_t n = std::min(a.recs.size(), b.recs.size());
    for (size_t i = 0; i < n; ++i) {
        const PatchRec& x = a.recs[i];
        const PatchRec& y = b.recs[i];
        if (x.at != y.at || x.size != y.size || x.kind != y.kind || x.from != y.from || x.va != y.va || std::memcmp(x.original, y.original, x.size) != 0 ||
            std::memcmp(x.patched, y.patched, x.size) != 0)
            return static_cast<int>(i);
    }
    if (a.recs.size() != b.recs.size()) return static_cast<int>(n);
    bool same = std::memcmp(a.counts, b.counts, sizeof(a.counts)) == 0;
    const ScanDiag& d = a.diag;
    const ScanDiag& e = b.diag;
    same = same && std::memcmp(d.bySource, e.bySource, sizeof(d.bySource)) == 0 &&
           std::memcmp(d.byKind, e.byKind, sizeof(d.byKind)) == 0 && d.offByWord == e.offByWord &&
           d.vpCurrent == e.vpCurrent && d.vpPrev == e.vpPrev && d.orphans == e.orphans && d.orphanVa == e.orphanVa &&
           d.overCap == e.overCap && d.insane == e.insane && d.lensCount == e.lensCount && d.haveView == e.haveView &&
           d.havePatch == e.havePatch && d.haveDump == e.haveDump && d.dumpVa == e.dumpVa &&
           d.guardGameViews == e.guardGameViews && d.guardOursViews == e.guardOursViews &&
           d.guardExactViews == e.guardExactViews && std::memcmp(d.viewsAt, e.viewsAt, sizeof(d.viewsAt)) == 0 &&
           std::memcmp(d.exactOf, e.exactOf, sizeof(d.exactOf)) == 0 && std::memcmp(d.exactAt, e.exactAt, sizeof(d.exactAt)) == 0 &&
           std::memcmp(d.posBySlots, e.posBySlots, sizeof(d.posBySlots)) == 0;
    for (int i = 0; same && i < d.lensCount; ++i)
        same = d.lens[i].p00 == e.lens[i].p00 && d.lens[i].p11 == e.lens[i].p11 && d.lens[i].n == e.lens[i].n;
    return same ? -1 : static_cast<int>(n);
}

}  // namespace rv::nstereo
