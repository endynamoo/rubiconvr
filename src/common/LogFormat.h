#pragma once

// Adapted from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author),
// src/common/Log.cpp at commit 088f0ed6b: the log line's time stamp and the rotated logs' names,
// moved into a header with no Windows code so a self-test covers them (tests/log_format_selftest.cpp).

#include <cstddef>
#include <cstdio>
#include <string>

namespace rv::logformat {

// How many earlier logs are kept (rubiconvr.1.log ... rubiconvr.10.log). Steam may start the game
// twice, so a single truncated log would lose the session before, crashes included.
constexpr int kHistory = 10;

// "[hh:mm:ss.mmm] <line>\n" into `out`. Returns the length written (never more than size - 1),
// 0 when nothing fits.
inline size_t Stamp(char* out, size_t size, unsigned hour, unsigned minute, unsigned second, unsigned ms,
                    const char* line) {
    if (!out || size == 0) return 0;
    const int length = std::snprintf(out, size, "[%02u:%02u:%02u.%03u] %s\n", hour, minute, second, ms,
                                     line ? line : "");
    if (length <= 0) {
        out[0] = '\0';
        return 0;
    }
    return static_cast<size_t>(length) < size ? static_cast<size_t>(length) : size - 1;
}

// The log's path in `dir` (ends in a slash): rubiconvr.log for index 0, rubiconvr.<index>.log after.
inline std::wstring Path(const std::wstring& dir, int index) {
    if (index <= 0) return dir + L"rubiconvr.log";
    return dir + L"rubiconvr." + std::to_wstring(index) + L".log";
}

// A file's version numbers (VS_FIXEDFILEINFO's dwFileVersionMS/LS) as "a.b.c.d".
inline std::string FileVersion(unsigned long ms, unsigned long ls) {
    char text[64];
    std::snprintf(text, sizeof(text), "%lu.%lu.%lu.%lu", (ms >> 16) & 0xFFFFul, ms & 0xFFFFul,
                  (ls >> 16) & 0xFFFFul, ls & 0xFFFFul);
    return text;
}

}  // namespace rv::logformat
