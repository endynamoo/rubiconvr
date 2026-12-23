#pragma once

// A zip of a few text files, written in memory: DEFLATE (RFC 1951) with the fixed code, the ZIP format's local headers
// and directory. Small rather than clever: a log shrinks to about an eighth. Written for Rubicon Eyes.
//
// Pure (no Windows code): zip_write_selftest, which unpacks with a reader of its own.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace rv::zipwrite {

inline uint32_t Crc32(std::string_view data) {
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    uint32_t crc = 0xFFFFFFFFu;
    for (const char ch : data) crc = table[(crc ^ static_cast<uint8_t>(ch)) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

namespace detail {

struct Bits {
    std::string out;
    uint64_t hold = 0;
    int count = 0;
    void Put(uint32_t value, int bits) {  // the lowest bit first
        hold |= static_cast<uint64_t>(value) << count;
        count += bits;
        while (count >= 8) {
            out += static_cast<char>(hold & 0xFF);
            hold >>= 8;
            count -= 8;
        }
    }
    void PutCode(uint32_t code, int bits) {  // a Huffman code: its highest bit first
        uint32_t turned = 0;
        for (int i = 0; i < bits; ++i) turned |= (code >> i & 1u) << (bits - 1 - i);
        Put(turned, bits);
    }
    void Symbol(uint32_t s) {  // the fixed literal and length code
        if (s < 144) PutCode(0x30 + s, 8);
        else if (s < 256) PutCode(0x190 + s - 144, 9);
        else if (s < 280) PutCode(s - 256, 7);
        else PutCode(0xC0 + s - 280, 8);
    }
    void Flush() {
        if (count > 0) out += static_cast<char>(hold & 0xFF);
        hold = 0, count = 0;
    }
};

inline constexpr uint16_t kLengthBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
inline constexpr uint8_t kLengthExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
inline constexpr uint16_t kDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
inline constexpr uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

}  // namespace detail

inline std::string Deflate(std::string_view in) {
    constexpr size_t kWindow = 32768, kMost = 258, kLeast = 4;
    constexpr int kTries = 48;
    detail::Bits bits;
    bits.out.reserve(in.size() / 6 + 64);
    bits.Put(1, 1);  // the only block
    bits.Put(1, 2);  // the fixed code
    const auto* p = reinterpret_cast<const uint8_t*>(in.data());
    std::vector<int64_t> head(1u << 16, -1), before(kWindow, -1);
    auto hash = [&](size_t i) {
        const uint32_t v = p[i] | p[i + 1] << 8 | p[i + 2] << 16 | static_cast<uint32_t>(p[i + 3]) << 24;
        return (v * 2654435761u) >> 16;
    };
    auto note = [&](size_t i) {
        if (i + kLeast > in.size()) return;
        const uint32_t h = hash(i);
        before[i % kWindow] = head[h];
        head[h] = static_cast<int64_t>(i);
    };
    for (size_t i = 0; i < in.size();) {
        size_t best = 0, from = 0;
        if (i + kLeast <= in.size()) {
            const size_t most = (std::min)(kMost, in.size() - i);
            int64_t at = head[hash(i)];
            for (int t = 0; t < kTries && at >= 0 && i - static_cast<size_t>(at) <= kWindow - 1; ++t) {
                const auto* q = p + at;
                size_t n = 0;
                while (n < most && q[n] == p[i + n]) ++n;
                if (n > best) best = n, from = i - static_cast<size_t>(at);
                if (best == most) break;
                const int64_t next = before[static_cast<size_t>(at) % kWindow];
                if (next >= at) break;  // overwritten by a newer place
                at = next;
            }
        }
        if (best >= kLeast) {
            int l = 28;
            while (detail::kLengthBase[l] > best) --l;
            bits.Symbol(257 + static_cast<uint32_t>(l));
            bits.Put(static_cast<uint32_t>(best - detail::kLengthBase[l]), detail::kLengthExtra[l]);
            int d = 29;
            while (detail::kDistBase[d] > from) --d;
            bits.PutCode(static_cast<uint32_t>(d), 5);
            bits.Put(static_cast<uint32_t>(from - detail::kDistBase[d]), detail::kDistExtra[d]);
            for (size_t k = 0; k < best; ++k) note(i + k);
            i += best;
        } else {
            bits.Symbol(p[i]);
            note(i);
            ++i;
        }
    }
    bits.Symbol(256);
    bits.Flush();
    return std::move(bits.out);
}

struct When {
    unsigned year = 2026, month = 1, day = 1, hour = 0, minute = 0, second = 0;
};

class Zip {
public:
    explicit Zip(const When& w)
        : time_(static_cast<uint16_t>(w.hour << 11 | w.minute << 5 | w.second / 2)),
          date_(static_cast<uint16_t>((w.year < 1980 ? 0 : w.year - 1980) << 9 | w.month << 5 | w.day)) {}

    // `name`: plain ASCII, forward slashes. `data` under 4 GB.
    void Add(const std::string& name, std::string_view data) {
        const std::string packed = Deflate(data);
        const uint32_t crc = Crc32(data);
        const auto at = static_cast<uint32_t>(out_.size());
        auto common = [&](std::string& to) {
            U16(to, 20), U16(to, 0), U16(to, 8), U16(to, time_), U16(to, date_), U32(to, crc);
            U32(to, static_cast<uint32_t>(packed.size())), U32(to, static_cast<uint32_t>(data.size()));
            U16(to, static_cast<uint16_t>(name.size())), U16(to, 0);
        };
        U32(out_, 0x04034B50);
        common(out_);
        out_ += name;
        out_ += packed;
        U32(list_, 0x02014B50);
        U16(list_, 20);
        common(list_);
        U16(list_, 0), U16(list_, 0), U16(list_, 0), U32(list_, 0), U32(list_, at);
        list_ += name;
        ++count_;
    }

    std::string Finish() {
        const auto at = static_cast<uint32_t>(out_.size());
        out_ += list_;
        U32(out_, 0x06054B50);
        U16(out_, 0), U16(out_, 0), U16(out_, count_), U16(out_, count_);
        U32(out_, static_cast<uint32_t>(list_.size())), U32(out_, at), U16(out_, 0);
        return std::move(out_);
    }

private:
    static void U16(std::string& to, uint32_t v) { to += static_cast<char>(v & 0xFF), to += static_cast<char>(v >> 8 & 0xFF); }
    static void U32(std::string& to, uint32_t v) { U16(to, v & 0xFFFF), U16(to, v >> 16); }
    std::string out_, list_;
    uint16_t time_, date_, count_ = 0;
};

}  // namespace rv::zipwrite
