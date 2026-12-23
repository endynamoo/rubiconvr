#pragma once

// Adapted from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author), src/launcher/Archive.h at
// commit b6a942f47 (only the namespace and this head are changed).
//
// What the launcher's installer needs to read a release zip without a third-party library:
// SHA-256 (to check the zip and every file in it), CRC-32 (each entry's own check), raw
// DEFLATE (RFC 1951, after zlib's "puff": small and careful rather than fast) and a ZIP
// reader. No Windows code here, so install_selftest checks it offline with fixtures.
//
// Everything is in memory: a release zip is a few MB, and the reader refuses anything over
// its limits (size, entries, zip64, encryption, methods other than store and deflate).

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace rv::archive {

// --- SHA-256 (FIPS 180-4) ----------------------------------------------------------------

class Sha256 {
public:
    Sha256() { Reset(); }

    void Reset() {
        static constexpr uint32_t kInit[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                              0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
        std::memcpy(h_, kInit, sizeof(h_));
        length_ = 0;
        used_ = 0;
    }

    void Update(const void* data, size_t size) {
        const auto* p = static_cast<const uint8_t*>(data);
        length_ += static_cast<uint64_t>(size);
        while (size > 0) {
            const size_t take = std::min<size_t>(64 - used_, size);
            std::memcpy(block_ + used_, p, take);
            used_ += take;
            p += take;
            size -= take;
            if (used_ == 64) {
                Block(block_);
                used_ = 0;
            }
        }
    }

    // Lowercase hex, as `Get-FileHash ... .ToLower()` and the release's manifest write it.
    std::string HexDigest() {
        const uint64_t bits = length_ * 8;
        const uint8_t one = 0x80;
        Update(&one, 1);
        const uint8_t zero = 0;
        while (used_ != 56) Update(&zero, 1);
        uint8_t tail[8];
        for (int i = 0; i < 8; ++i) tail[i] = static_cast<uint8_t>(bits >> (56 - 8 * i));
        Update(tail, 8);
        static const char* const kHex = "0123456789abcdef";
        std::string hex;
        for (uint32_t word : h_) {
            for (int shift = 28; shift >= 0; shift -= 4) hex += kHex[(word >> shift) & 0xF];
        }
        Reset();
        return hex;
    }

private:
    static uint32_t Rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

    void Block(const uint8_t* b) {
        static constexpr uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(b[i * 4]) << 24) | (static_cast<uint32_t>(b[i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(b[i * 4 + 2]) << 8) | static_cast<uint32_t>(b[i * 4 + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = Rotr(w[i - 15], 7) ^ Rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = Rotr(w[i - 2], 17) ^ Rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h_[0], bb = h_[1], c = h_[2], d = h_[3], e = h_[4], f = h_[5], g = h_[6], h = h_[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t s1 = Rotr(e, 6) ^ Rotr(e, 11) ^ Rotr(e, 25);
            const uint32_t ch = (e & f) ^ (~e & g);
            const uint32_t t1 = h + s1 + ch + k[i] + w[i];
            const uint32_t s0 = Rotr(a, 2) ^ Rotr(a, 13) ^ Rotr(a, 22);
            const uint32_t maj = (a & bb) ^ (a & c) ^ (bb & c);
            const uint32_t t2 = s0 + maj;
            h = g;
            g = f;
            f = e;
            e = d + t1;
            d = c;
            c = bb;
            bb = a;
            a = t1 + t2;
        }
        h_[0] += a;
        h_[1] += bb;
        h_[2] += c;
        h_[3] += d;
        h_[4] += e;
        h_[5] += f;
        h_[6] += g;
        h_[7] += h;
    }

    uint32_t h_[8];
    uint8_t block_[64];
    size_t used_ = 0;
    uint64_t length_ = 0;
};

inline std::string Sha256Hex(const std::string& data) {
    Sha256 hash;
    hash.Update(data.data(), data.size());
    return hash.HexDigest();
}

// --- CRC-32 (the zip's, polynomial 0xEDB88320) ----------------------------------------------

inline uint32_t Crc32(const uint8_t* data, size_t size, uint32_t crc = 0) {
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    crc = ~crc;
    for (size_t i = 0; i < size; ++i) crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

inline uint32_t Crc32(const std::string& data) {
    return Crc32(reinterpret_cast<const uint8_t*>(data.data()), data.size());
}

// --- Raw DEFLATE (RFC 1951) ------------------------------------------------------------------

namespace detail {

constexpr int kMaxBits = 15;

struct Huffman {
    short count[kMaxBits + 1] = {};
    short symbol[288] = {};
};

struct Inflater {
    const uint8_t* in = nullptr;
    size_t inSize = 0;
    size_t inPos = 0;
    uint32_t bitBuf = 0;
    int bitCount = 0;
    bool error = false;
    std::string* out = nullptr;
    size_t maxOut = 0;

    int Bits(int need) {
        uint32_t value = bitBuf;
        while (bitCount < need) {
            if (inPos >= inSize) {
                error = true;
                return 0;
            }
            value |= static_cast<uint32_t>(in[inPos++]) << bitCount;
            bitCount += 8;
        }
        bitBuf = value >> need;
        bitCount -= need;
        return static_cast<int>(value & ((1u << need) - 1));
    }

    bool Stored() {
        bitBuf = 0;
        bitCount = 0;
        if (inPos + 4 > inSize) return false;
        const unsigned len = in[inPos] | (in[inPos + 1] << 8);
        const unsigned nlen = in[inPos + 2] | (in[inPos + 3] << 8);
        inPos += 4;
        if (len != (~nlen & 0xFFFFu)) return false;
        if (inPos + len > inSize) return false;
        if (out->size() + len > maxOut) return false;
        out->append(reinterpret_cast<const char*>(in + inPos), len);
        inPos += len;
        return true;
    }

    // > 0: incomplete, < 0: over-subscribed, 0: complete (zlib's puff).
    static int Construct(Huffman* h, const short* length, int n) {
        for (int len = 0; len <= kMaxBits; ++len) h->count[len] = 0;
        for (int s = 0; s < n; ++s) h->count[length[s]]++;
        if (h->count[0] == n) return 0;
        int left = 1;
        for (int len = 1; len <= kMaxBits; ++len) {
            left <<= 1;
            left -= h->count[len];
            if (left < 0) return left;
        }
        short offs[kMaxBits + 1];
        offs[1] = 0;
        for (int len = 1; len < kMaxBits; ++len) offs[len + 1] = static_cast<short>(offs[len] + h->count[len]);
        for (int s = 0; s < n; ++s) {
            if (length[s] != 0) h->symbol[offs[length[s]]++] = static_cast<short>(s);
        }
        return left;
    }

    int Decode(const Huffman& h) {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len <= kMaxBits; ++len) {
            code |= Bits(1);
            if (error) return -1;
            const int count = h.count[len];
            if (code - count < first) return h.symbol[index + (code - first)];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        return -1;
    }

    bool Codes(const Huffman& lencode, const Huffman& distcode) {
        static constexpr short kLenBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                               31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static constexpr short kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                                2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        static constexpr short kDistBase[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,
                                                33,  49,  65,  97,  129, 193,  257,  385,  513,  769,
                                                1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
        static constexpr short kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                                 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
        for (;;) {
            int symbol = Decode(lencode);
            if (symbol < 0 || error) return false;
            if (symbol < 256) {
                if (out->size() >= maxOut) return false;
                out->push_back(static_cast<char>(symbol));
            } else if (symbol == 256) {
                return true;
            } else {
                symbol -= 257;
                if (symbol >= 29) return false;
                const int len = kLenBase[symbol] + Bits(kLenExtra[symbol]);
                const int dsym = Decode(distcode);
                if (dsym < 0 || dsym >= 30 || error) return false;
                const size_t dist = static_cast<size_t>(kDistBase[dsym]) + static_cast<size_t>(Bits(kDistExtra[dsym]));
                if (error || dist > out->size()) return false;
                if (out->size() + static_cast<size_t>(len) > maxOut) return false;
                const size_t from = out->size() - dist;
                for (int i = 0; i < len; ++i) out->push_back((*out)[from + static_cast<size_t>(i)]);
            }
        }
    }

    bool Fixed() {
        static const auto tables = [] {
            std::pair<Huffman, Huffman> t;
            short lengths[288];
            int s = 0;
            for (; s < 144; ++s) lengths[s] = 8;
            for (; s < 256; ++s) lengths[s] = 9;
            for (; s < 280; ++s) lengths[s] = 7;
            for (; s < 288; ++s) lengths[s] = 8;
            Construct(&t.first, lengths, 288);
            for (s = 0; s < 30; ++s) lengths[s] = 5;
            Construct(&t.second, lengths, 30);
            return t;
        }();
        return Codes(tables.first, tables.second);
    }

    bool Dynamic() {
        static constexpr short kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        const int nlen = Bits(5) + 257;
        const int ndist = Bits(5) + 1;
        const int ncode = Bits(4) + 4;
        if (error || nlen > 286 || ndist > 30) return false;
        short lengths[320] = {};
        for (int i = 0; i < ncode; ++i) lengths[kOrder[i]] = static_cast<short>(Bits(3));
        if (error) return false;
        Huffman lencode, distcode;
        if (Construct(&lencode, lengths, 19) != 0) return false;
        int index = 0;
        while (index < nlen + ndist) {
            int symbol = Decode(lencode);
            if (symbol < 0 || error) return false;
            if (symbol < 16) {
                lengths[index++] = static_cast<short>(symbol);
            } else {
                short len = 0;
                if (symbol == 16) {
                    if (index == 0) return false;
                    len = lengths[index - 1];
                    symbol = 3 + Bits(2);
                } else if (symbol == 17) {
                    symbol = 3 + Bits(3);
                } else {
                    symbol = 11 + Bits(7);
                }
                if (error || index + symbol > nlen + ndist) return false;
                while (symbol--) lengths[index++] = len;
            }
        }
        if (lengths[256] == 0) return false;
        int err = Construct(&lencode, lengths, nlen);
        if (err && (err < 0 || nlen != lencode.count[0] + lencode.count[1])) return false;
        err = Construct(&distcode, lengths + nlen, ndist);
        if (err && (err < 0 || ndist != distcode.count[0] + distcode.count[1])) return false;
        return Codes(lencode, distcode);
    }
};

}  // namespace detail

// Inflates raw DEFLATE data into `out`, never past `maxOut` bytes. False on any error.
inline bool Inflate(const uint8_t* data, size_t size, size_t maxOut, std::string* out) {
    out->clear();
    detail::Inflater s;
    s.in = data;
    s.inSize = size;
    s.out = out;
    s.maxOut = maxOut;
    int last = 0;
    do {
        last = s.Bits(1);
        const int type = s.Bits(2);
        if (s.error) return false;
        bool ok = false;
        if (type == 0) ok = s.Stored();
        else if (type == 1) ok = s.Fixed();
        else if (type == 2) ok = s.Dynamic();
        if (!ok || s.error) return false;
    } while (!last);
    return true;
}

// --- ZIP ---------------------------------------------------------------------------------------

struct Limits {
    size_t maxZip = 64u << 20;           // the zip itself
    size_t maxEntries = 64;
    size_t maxEntry = 64u << 20;         // one file, uncompressed
    size_t maxTotal = 256u << 20;        // every file, uncompressed
};

struct Entry {
    std::string name;  // as in the zip: Windows PowerShell 5.1 writes backslashes
    uint16_t method = 0;
    uint32_t crc = 0;
    uint32_t compressed = 0;
    uint32_t size = 0;
    uint32_t localOffset = 0;
    bool directory = false;
};

struct Zip {
    std::vector<Entry> entries;
    std::string error;  // empty when it was read
};

namespace detail {
inline uint16_t U16(const std::string& d, size_t at) {
    return static_cast<uint16_t>(static_cast<uint8_t>(d[at]) | (static_cast<uint8_t>(d[at + 1]) << 8));
}
inline uint32_t U32(const std::string& d, size_t at) {
    return static_cast<uint32_t>(U16(d, at)) | (static_cast<uint32_t>(U16(d, at + 2)) << 16);
}
}  // namespace detail

// Reads the central directory. Refuses zip64, more than one disk, encryption, methods other
// than 0 (stored) and 8 (deflate), and anything over the limits.
inline Zip ReadZip(const std::string& data, const Limits& limits = {}) {
    using detail::U16;
    using detail::U32;
    Zip zip;
    const auto fail = [&](const char* why) {
        zip.entries.clear();
        zip.error = why;
        return zip;
    };
    if (data.size() > limits.maxZip) return fail("the zip is larger than allowed");
    if (data.size() < 22) return fail("not a zip");
    size_t eocd = std::string::npos;
    const size_t lowest = data.size() > 22 + 0xFFFF ? data.size() - 22 - 0xFFFF : 0;
    for (size_t at = data.size() - 22 + 1; at-- > lowest;) {
        if (U32(data, at) == 0x06054b50u) {
            eocd = at;
            break;
        }
    }
    if (eocd == std::string::npos) return fail("not a zip (no end of central directory)");
    if (U16(data, eocd + 4) != 0 || U16(data, eocd + 6) != 0) return fail("a zip on several disks");
    const size_t count = U16(data, eocd + 10);
    const uint32_t cdSize = U32(data, eocd + 12);
    const uint32_t cdOffset = U32(data, eocd + 16);
    if (count == 0xFFFF || cdSize == 0xFFFFFFFFu || cdOffset == 0xFFFFFFFFu) return fail("zip64 is not supported");
    if (count != U16(data, eocd + 8)) return fail("a zip on several disks");
    if (count > limits.maxEntries) return fail("too many files in the zip");
    if (static_cast<uint64_t>(cdOffset) + cdSize > eocd) return fail("a damaged zip (central directory)");
    size_t at = cdOffset;
    uint64_t total = 0;
    for (size_t i = 0; i < count; ++i) {
        if (at + 46 > eocd || U32(data, at) != 0x02014b50u) return fail("a damaged zip (entry)");
        Entry e;
        const uint16_t flags = U16(data, at + 8);
        e.method = U16(data, at + 10);
        e.crc = U32(data, at + 16);
        e.compressed = U32(data, at + 20);
        e.size = U32(data, at + 24);
        const size_t nameLen = U16(data, at + 28);
        const size_t extraLen = U16(data, at + 30);
        const size_t commentLen = U16(data, at + 32);
        e.localOffset = U32(data, at + 42);
        if (at + 46 + nameLen + extraLen + commentLen > eocd) return fail("a damaged zip (entry)");
        e.name = data.substr(at + 46, nameLen);
        at += 46 + nameLen + extraLen + commentLen;
        if (flags & 1) return fail("an encrypted zip");
        if (e.compressed == 0xFFFFFFFFu || e.size == 0xFFFFFFFFu || e.localOffset == 0xFFFFFFFFu) {
            return fail("zip64 is not supported");
        }
        e.directory = !e.name.empty() && (e.name.back() == '/' || e.name.back() == '\\');
        if (e.directory) {
            if (e.size != 0) return fail("a damaged zip (folder with data)");
            zip.entries.push_back(e);
            continue;
        }
        if (e.method != 0 && e.method != 8) return fail("a zip method other than store or deflate");
        if (e.method == 0 && e.compressed != e.size) return fail("a damaged zip (stored size)");
        if (e.size > limits.maxEntry) return fail("a file in the zip is larger than allowed");
        total += e.size;
        if (total > limits.maxTotal) return fail("the zip unpacks to more than allowed");
        zip.entries.push_back(e);
    }
    return zip;
}

// One entry's bytes, checked against its size and CRC. False (with `error`) if not.
inline bool ExtractEntry(const std::string& data, const Entry& e, std::string* out, std::string* error) {
    using detail::U16;
    using detail::U32;
    out->clear();
    const size_t at = e.localOffset;
    if (static_cast<uint64_t>(at) + 30 > data.size() || U32(data, at) != 0x04034b50u) {
        *error = "a damaged zip (local header of " + e.name + ")";
        return false;
    }
    const size_t start = at + 30 + U16(data, at + 26) + U16(data, at + 28);
    if (static_cast<uint64_t>(start) + e.compressed > data.size()) {
        *error = "a damaged zip (data of " + e.name + ")";
        return false;
    }
    const auto* bytes = reinterpret_cast<const uint8_t*>(data.data()) + start;
    if (e.method == 0) {
        out->assign(reinterpret_cast<const char*>(bytes), e.compressed);
    } else if (!Inflate(bytes, e.compressed, e.size, out)) {
        *error = "could not unpack " + e.name;
        return false;
    }
    if (out->size() != e.size || Crc32(*out) != e.crc) {
        *error = "the zip's check of " + e.name + " failed (size or CRC)";
        return false;
    }
    return true;
}

}  // namespace rv::archive
