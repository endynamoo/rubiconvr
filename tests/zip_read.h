#pragma once

// A small unzipper for the tests of our own zips (src/launcher/ZipWrite.h): the fixed code only. Not for a stranger's zip.

#include <cstdint>
#include <map>
#include <string>

#include "launcher/ZipWrite.h"

namespace ziptest {

// Straight from RFC 1951. False on anything else.
inline bool Inflate(const std::string& in, std::string* out) {
    size_t at = 0;
    auto bit = [&]() -> int {
        if (at / 8 >= in.size()) return -1;
        const int b = static_cast<unsigned char>(in[at / 8]) >> (at % 8) & 1;
        ++at;
        return b;
    };
    auto bits = [&](int n) {
        int v = 0;
        for (int i = 0; i < n; ++i) v |= bit() << i;
        return v;
    };
    auto code = [&](int n, int v = 0) {
        for (int i = 0; i < n; ++i) v = v << 1 | bit();
        return v;
    };
    if (bits(1) != 1 || bits(2) != 1) return false;
    using namespace rv::zipwrite::detail;
    for (;;) {
        if (at / 8 >= in.size()) return false;
        int c = code(7), s;
        if (c < 24) s = 256 + c;
        else if (c = code(1, c); c >= 0x30 && c <= 0xBF) s = c - 0x30;
        else if (c >= 0xC0 && c <= 0xC7) s = 280 + c - 0xC0;
        else c = code(1, c), s = 144 + c - 0x190;
        if (s < 256) {
            *out += static_cast<char>(s);
        } else if (s == 256) {
            return (at + 7) / 8 == in.size();
        } else {
            if (s > 285) return false;
            const int n = kLengthBase[s - 257] + bits(kLengthExtra[s - 257]);
            const int d = code(5);
            if (d > 29) return false;
            const size_t from = static_cast<size_t>(kDistBase[d] + bits(kDistExtra[d]));
            if (from > out->size()) return false;
            for (int i = 0; i < n; ++i) *out += (*out)[out->size() - from];
        }
    }
}
// Every file by its name; empty when anything is not as it must be.
inline std::map<std::string, std::string> Unzip(const std::string& z) {
    std::map<std::string, std::string> files;
    auto number = [&z](size_t at, int bytes) {
        uint32_t v = 0;
        for (int i = 0; i < bytes; ++i) v |= static_cast<uint32_t>(static_cast<unsigned char>(z.at(at + static_cast<size_t>(i)))) << (8 * i);
        return v;
    };
    if (z.size() < 22 || number(z.size() - 22, 4) != 0x06054B50) return {};
    size_t at = number(z.size() - 6, 4);
    for (uint32_t n = number(z.size() - 12, 2); n; --n) {
        const uint32_t crc = number(at + 16, 4), packed = number(at + 20, 4), size = number(at + 24, 4), name = number(at + 28, 2), local = number(at + 42, 4);
        const std::string file = z.substr(at + 46, name);
        if (number(at, 4) != 0x02014B50 || number(local, 4) != 0x04034B50 || z.substr(local + 30, name) != file) return {};
        std::string text;
        if (!Inflate(z.substr(local + 30 + name, packed), &text) || text.size() != size || rv::zipwrite::Crc32(text) != crc) return {};
        files[file] = text;
        at += 46 + name;
    }
    return files;
}

}  // namespace ziptest
