#pragma once

// Byte signatures for the game bridge (docs/GAME-BRIDGE.md): a pattern like "48 8B 0D ?? ?? ?? ?? 48 8D"
// found in the exe's plain code, and the RIP-relative operand it holds resolved to the address it
// names. Read-only: the bridge scans the code as data and never changes it. Pure: bridge_signature_selftest.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>

namespace rv::bridge {

inline constexpr int kMostPatternBytes = 64;

struct Pattern {
    uint8_t bytes[kMostPatternBytes] = {};
    bool fixed[kMostPatternBytes] = {};  // false: a wildcard ("??")
    int length = 0;
};

// "48 8B 0D ?? ?? ?? ??" (also "?" for one wildcard byte). False on anything else, or none at all.
inline bool ParsePattern(const char* text, Pattern* out) {
    *out = Pattern{};
    if (!text) return false;
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    const char* p = text;
    while (*p) {
        if (*p == ' ') {
            ++p;
            continue;
        }
        if (out->length >= kMostPatternBytes) return false;
        if (*p == '?') {
            ++p;
            if (*p == '?') ++p;
            out->fixed[out->length++] = false;
        } else {
            const int hi = hex(p[0]), lo = p[0] ? hex(p[1]) : -1;
            if (hi < 0 || lo < 0) return false;
            out->bytes[out->length] = static_cast<uint8_t>(hi * 16 + lo);
            out->fixed[out->length++] = true;
            p += 2;
        }
        if (*p && *p != ' ') return false;
    }
    return out->length > 0 && std::any_of(out->fixed, out->fixed + out->length, [](bool f) { return f; });
}

inline bool MatchAt(const uint8_t* data, size_t size, size_t at, const Pattern& pat) {
    if (at > size || size - at < static_cast<size_t>(pat.length)) return false;
    for (int i = 0; i < pat.length; ++i) {
        if (pat.fixed[i] && data[at + i] != pat.bytes[i]) return false;
    }
    return true;
}

struct ScanResult {
    int hits = 0;        // counted up to `most`
    size_t first = 0;    // the first hit's offset (when hits > 0)
};

// Every place the pattern matches in [data, data+size), counted up to `most`. The longest run of fixed
// bytes is searched first (Boyer-Moore-Horspool), then the rest is checked: a 55 MB section in tens of ms.
inline ScanResult Scan(const uint8_t* data, size_t size, const Pattern& pat, int most = 2) {
    ScanResult r;
    if (!data || pat.length <= 0 || size < static_cast<size_t>(pat.length)) return r;
    int a0 = 0, a1 = 0;
    for (int i = 0; i < pat.length;) {
        if (!pat.fixed[i]) {
            ++i;
            continue;
        }
        int j = i;
        while (j < pat.length && pat.fixed[j]) ++j;
        if (j - i > a1 - a0) {
            a0 = i;
            a1 = j;
        }
        i = j;
    }
    const std::boyer_moore_horspool_searcher searcher(pat.bytes + a0, pat.bytes + a1);
    const uint8_t* end = data + size;
    for (const uint8_t* it = data + a0; it < end;) {
        const auto found = std::search(it, end, searcher);
        if (found == end) break;
        const size_t at = static_cast<size_t>(found - data) - a0;
        if (MatchAt(data, size, at, pat)) {
            if (r.hits == 0) r.first = at;
            if (++r.hits >= most) break;
        }
        it = found + 1;
    }
    return r;
}

// How a match leads to the address: a 32-bit displacement at match + dispOffset, relative to the end of
// its instruction at match + instrEnd (x64 RIP-relative: target = next instruction + disp).
struct RipOperand {
    int dispOffset = 3;  // "48 8B 0D <disp32>": after REX, opcode, ModRM
    int instrEnd = 7;
};

// The RVA the operand names, for a match at `matchRva` whose bytes start at `match`.
inline bool ResolveRip(const uint8_t* match, size_t available, uint32_t matchRva, const RipOperand& op,
                       uint32_t* targetRva) {
    if (op.dispOffset < 0 || op.instrEnd < op.dispOffset + 4 || available < static_cast<size_t>(op.dispOffset) + 4)
        return false;
    const uint8_t* d = match + op.dispOffset;
    const int32_t disp = static_cast<int32_t>(d[0] | (d[1] << 8) | (d[2] << 16) | (static_cast<uint32_t>(d[3]) << 24));
    const int64_t target = static_cast<int64_t>(matchRva) + op.instrEnd + disp;
    if (target < 0 || target > 0xFFFFFFFFll) return false;
    *targetRva = static_cast<uint32_t>(target);
    return true;
}

}  // namespace rv::bridge
