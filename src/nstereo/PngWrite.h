#pragma once

// Native stereo's bisect kit (`snap`): one frame's eye images written as PNG files. A minimal encoder: RGBA, 8
// bits, no filtering, deflate "stored" blocks (no compression; a 2560 x 1440 image is about 14.7 MB). Pure:
// tests/nstereo_selftest.cpp.

#include <cstdint>
#include <string>

namespace rv::nstereo {

inline uint32_t Crc32(const uint8_t* p, size_t n, uint32_t crc = 0) {
    static uint32_t table[256];
    static bool made = false;
    if (!made) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        made = true;
    }
    crc = ~crc;
    for (size_t i = 0; i < n; ++i) crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

// `rows(y)` gives row y's w*4 bytes (RGBA). `swapRB`: the source is BGRA.
template <class Rows>
std::string EncodePng(uint32_t w, uint32_t h, Rows rows, bool swapRB = false) {
    auto be32 = [](std::string& s, uint32_t v) {
        s += static_cast<char>(v >> 24);
        s += static_cast<char>(v >> 16);
        s += static_cast<char>(v >> 8);
        s += static_cast<char>(v);
    };
    auto chunk = [&](std::string& out, const char* type, const std::string& data) {
        be32(out, static_cast<uint32_t>(data.size()));
        std::string td = std::string(type, 4) + data;
        out += td;
        be32(out, Crc32(reinterpret_cast<const uint8_t*>(td.data()), td.size()));
    };
    std::string out("\x89PNG\r\n\x1a\n", 8);
    std::string ihdr;
    be32(ihdr, w);
    be32(ihdr, h);
    ihdr += static_cast<char>(8);  // bit depth
    ihdr += static_cast<char>(6);  // RGBA
    ihdr += std::string(3, '\0');  // deflate, adaptive filtering, no interlace
    chunk(out, "IHDR", ihdr);
    // The raw scanlines (filter byte 0 each), then zlib with stored blocks.
    std::string raw;
    raw.reserve(static_cast<size_t>(h) * (w * 4 + 1));
    for (uint32_t y = 0; y < h; ++y) {
        raw += '\0';
        const uint8_t* r = rows(y);
        for (uint32_t x = 0; x < w; ++x) {
            const uint8_t* p = r + x * 4;
            raw += static_cast<char>(swapRB ? p[2] : p[0]);
            raw += static_cast<char>(p[1]);
            raw += static_cast<char>(swapRB ? p[0] : p[2]);
            raw += static_cast<char>(255);  // opaque
        }
    }
    std::string z("\x78\x01", 2);
    uint32_t a = 1, b = 0;
    for (unsigned char c : raw) {
        a = (a + c) % 65521;
        b = (b + a) % 65521;
    }
    for (size_t at = 0; at < raw.size() || at == 0; at += 65535) {
        const size_t n = std::min<size_t>(65535, raw.size() - at);
        const bool last = at + n >= raw.size();
        z += static_cast<char>(last ? 1 : 0);
        z += static_cast<char>(n & 0xFF);
        z += static_cast<char>(n >> 8);
        z += static_cast<char>(~n & 0xFF);
        z += static_cast<char>((~n >> 8) & 0xFF);
        z.append(raw, at, n);
        if (last) break;
    }
    be32(z, (b << 16) | a);
    chunk(out, "IDAT", z);
    chunk(out, "IEND", "");
    return out;
}

}  // namespace rv::nstereo
