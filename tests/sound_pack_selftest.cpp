// The recorded sounds' file (src/sound/Pack.h) with made-up sounds: read whole, and refused with one thing wrong, cut off
// anywhere, or lying about its sizes. No real pack is needed: it may not be in the repository.
// Run: build\bin\sound_pack_selftest.exe; with --read <pack>: what is in a real one;
// with --read alone: the one beside this program, found as the mod finds its own.
#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

#include "sound/Pack.h"

using namespace rv::sound;

namespace {
int g_failures = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

using Bytes = std::vector<uint8_t>;
template <class T>
void Put(Bytes* b, size_t at, T v) {
    if (b->size() < at + sizeof(T)) b->resize(at + sizeof(T));
    std::memcpy(b->data() + at, &v, sizeof(T));
}
struct One {
    int clip, take, samples;
    float level;
};
// As tools/make_sound_pack.py writes it. Sample k of a sound is 100 * (clip + 1) + k % 50.
Bytes Write(const std::vector<One>& all) {
    Bytes b;
    std::memcpy((b.resize(32), b.data()), "RVSOUNDS", 8);
    Put<uint32_t>(&b, 8, 1);
    Put<uint32_t>(&b, 12, 48000);
    Put<uint32_t>(&b, 16, static_cast<uint32_t>(all.size()));
    Put<uint32_t>(&b, 20, 32);
    size_t at = 32 + 32 * all.size();
    for (size_t i = 0; i < all.size(); ++i) {
        const One& s = all[i];
        for (int k = 0; k < s.samples; ++k) Put<int16_t>(&b, at + 2 * k, static_cast<int16_t>(100 * (s.clip + 1) + k % 50));
        const size_t e = 32 + 32 * i;
        Put<uint16_t>(&b, e, static_cast<uint16_t>(s.clip));
        Put<uint16_t>(&b, e + 2, static_cast<uint16_t>(s.take));
        Put<uint32_t>(&b, e + 4, static_cast<uint32_t>(s.samples));
        Put<uint64_t>(&b, e + 8, at);
        Put<float>(&b, e + 16, s.level);
        Put<uint32_t>(&b, e + 20, pak::Crc32(b.data() + at, 2 * static_cast<size_t>(s.samples)));
        Put<uint64_t>(&b, e + 24, 0);
        at += 2 * static_cast<size_t>(s.samples);
    }
    Put<uint64_t>(&b, 24, b.size());
    return b;
}
const std::vector<One> kAll = {{0, 0, 100, 0.5f}, {0, 1, 200, 0.25f}, {0, 2, 48, 1.0f}, {3, 0, 1000, 0.5f}, {7, 0, 96000, 0.125f}};

std::string Read(const Bytes& b, Pack* p = nullptr) {
    Pack own;
    // Exactly as long as it is: a read past the end is a read past the heap block.
    std::vector<uint8_t> tight(b);
    tight.shrink_to_fit();
    return ReadPack(tight.data(), tight.size(), p ? p : &own);
}

void TestGood() {
    Pack p;
    const std::string wrong = Read(Write(kAll), &p);
    Check(wrong.empty() && p.Count() == 5 && p.takes[0] == 3 && p.Has(Clip::Home) && p.Has(Clip::Draw), "a good one is read: " + wrong);
    Check(!p.Has(Clip::Take) && !p.Has(kNoClip) && p.Samples() == 97348, "... what it has not got, it has not got");
    Check(p.pcm[0][1].size() == 200 && std::fabs(p.pcm[0][1][7] - 107.0f / 32768 * 0.25f) < 1e-9f && std::fabs(p.pcm[3][0][60] - 410.0f / 32768 * 0.5f) < 1e-9f,
          "... each sample at its sound's level");
    // The pack of the day before the rack: its eight moments are read, the two new ones are silent.
    std::vector<One> eight;
    for (int c = 0; c < 8; ++c) eight.push_back({c, 0, 100, 0.5f}), eight.push_back({c, 1, 100, 0.5f});
    Pack old;
    Check(Read(Write(eight), &old).empty() && old.Count() == 16 && old.Has(Clip::Draw) && !old.Has(Clip::RackBack) && !old.Has(Clip::RackHome),
          "an old pack, from before the rack, is read as ever");
    eight.push_back({static_cast<int>(Clip::RackBack), 0, 100, 0.5f});
    eight.push_back({static_cast<int>(Clip::RackHome), 0, 100, 0.5f});
    Check(static_cast<int>(Clip::RackBack) == 8 && static_cast<int>(Clip::RackHome) == 9 && Read(Write(eight), &old).empty() && old.Has(Clip::RackBack) &&
              old.Has(Clip::RackHome),
          "... and one with it; the numbers in the file stay what they were");
    Check(pak::Crc32(reinterpret_cast<const uint8_t*>("123456789"), 9) == 0xCBF43926u, "the checksum is the usual CRC-32 (Python's zlib.crc32)");
}

void TestWrong() {
    const Bytes good = Write(kAll);
    // Each field a lie, its neighbours true.
    struct Lie {
        const char* what;
        const char* says;
        void (*tell)(Bytes*);
    };
    const Lie lies[] = {
        {"another file", "not a pack", [](Bytes* b) { (*b)[0] = 'X'; }},
        {"a later version", "version 2", [](Bytes* b) { Put<uint32_t>(b, 8, 2); }},
        {"44100 a second", "48000", [](Bytes* b) { Put<uint32_t>(b, 12, 44100); }},
        {"no entries", "table", [](Bytes* b) { Put<uint32_t>(b, 16, 0); }},
        {"four thousand million entries", "table", [](Bytes* b) { Put<uint32_t>(b, 16, 0xFFFFFFFFu); }},
        {"one entry too many", "table", [](Bytes* b) { Put<uint32_t>(b, 16, pak::kMostEntries + 1); }},
        {"entries of another size", "table", [](Bytes* b) { Put<uint32_t>(b, 20, 0); }},
        {"longer than it is", "cut off", [](Bytes* b) { Put<uint64_t>(b, 24, b->size() + 1); }},
        {"something attached", "cut off", [](Bytes* b) { b->push_back(0); }},
        {"a clip there is not", "moment", [](Bytes* b) { Put<uint16_t>(b, 32, static_cast<uint16_t>(kClips)); }},
        {"a take there is not", "moment", [](Bytes* b) { Put<uint16_t>(b, 34, 4); }},
        {"0xFFFF as a clip", "moment", [](Bytes* b) { Put<uint16_t>(b, 32, 0xFFFF); }},
        {"no samples", "too short", [](Bytes* b) { Put<uint32_t>(b, 36, 0); }},
        {"0x80000001 samples (twice that is 2)", "too long", [](Bytes* b) { Put<uint32_t>(b, 36, 0x80000001u); }},
        {"0xFFFFFFFF samples", "too long", [](Bytes* b) { Put<uint32_t>(b, 36, 0xFFFFFFFFu); }},
        {"more samples than the file has", "not inside", [](Bytes* b) { Put<uint32_t>(b, 32 + 4 * 32 + 4, 96000), Put<uint64_t>(b, 32 + 4 * 32 + 8, b->size() - 100); }},
        {"samples in the header", "not inside", [](Bytes* b) { Put<uint64_t>(b, 40, 0); }},
        {"samples in the table", "not inside", [](Bytes* b) { Put<uint64_t>(b, 40, 190); }},
        {"samples past the end", "not inside", [](Bytes* b) { Put<uint64_t>(b, 40, b->size()); }},
        {"an offset that runs over", "not inside", [](Bytes* b) { Put<uint64_t>(b, 40, ~uint64_t{0} - 100); }},
        {"no level", "level", [](Bytes* b) { Put<float>(b, 48, 0.0f); }},
        {"a level of 40", "level", [](Bytes* b) { Put<float>(b, 48, 40.0f); }},
        {"a level below nothing", "level", [](Bytes* b) { Put<float>(b, 48, -0.5f); }},
        {"a level that is no number", "level", [](Bytes* b) { Put<float>(b, 48, std::numeric_limits<float>::quiet_NaN()); }},
        {"a level without end", "level", [](Bytes* b) { Put<float>(b, 48, std::numeric_limits<float>::infinity()); }},
        {"one changed sample", "damaged", [](Bytes* b) { b->back() ^= 1; }},
        {"a field from the future", "does not know", [](Bytes* b) { Put<uint64_t>(b, 56, 1); }},
        {"the same take twice", "twice", [](Bytes* b) { Put<uint16_t>(b, 32 + 32 + 2, 0); }},
        {"a take missing between", "missing", [](Bytes* b) { Put<uint16_t>(b, 32 + 32 + 2, 3); }},
    };
    for (const Lie& l : lies) {
        Bytes b = good;
        l.tell(&b);
        Pack p;
        p.takes[1] = 1;  // whatever was there goes
        const std::string wrong = Read(b, &p);
        Check(wrong.find(l.says) != std::string::npos && p.Count() == 0 && p.Samples() == 0, std::string(l.what) + ": \"" + wrong + "\"");
    }
    Pack p;
    Check(!ReadPack(nullptr, 0, &p).empty() && !ReadPack(nullptr, 100, &p).empty(), "no bytes at all");
    Check(!Read(Bytes(static_cast<size_t>(pak::kMostBytes) + 1, 0)).empty(), "bigger than the biggest pack there can be");

    // Cut off anywhere, also with a header that says so.
    int taken = 0;
    const Bytes small = Write({{0, 0, 60, 0.5f}, {1, 0, 60, 0.5f}});
    for (size_t n = 0; n < small.size(); ++n) {
        Bytes b(small.begin(), small.begin() + n);
        taken += Read(b).empty();
        if (n >= 32) {
            Put<uint64_t>(&b, 24, n);
            taken += Read(b).empty();
        }
    }
    Check(taken == 0, "cut off after any byte: refused, also when the header owns up to it");

    // Noise in the header and the table: never read wrongly, never taken unless it is what it says.
    uint32_t seed = 2463534242u;
    int wild = 0;
    for (int i = 0; i < 200000; ++i) {
        Bytes b = small;
        for (int k = 0; k < 1 + i % 4; ++k) {
            seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
            b[8 + seed % 88] = static_cast<uint8_t>(seed >> 24);
        }
        Pack got;
        if (!Read(b, &got).empty()) continue;
        for (const auto& clip : got.pcm) {
            for (const Pcm& one : clip) {
                for (const float v : one) wild += !(std::fabs(v) <= 1.0f);
            }
        }
        wild += got.Count() != static_cast<int>(pak::At<uint32_t>(b.data(), 16));
    }
    Check(wild == 0, "200000 with noise in the header and the table: refused, or as good as they say");
}

void TestFile() {
    wchar_t folder[MAX_PATH]{}, path[MAX_PATH]{};
    GetTempPathW(MAX_PATH, folder);
    if (!GetTempFileNameW(folder, L"pak", 0, path)) return Check(false, "a file to try with");
    auto write = [&](const Bytes& b) {
        FILE* f = nullptr;
        if (_wfopen_s(&f, path, L"wb") || !f) return false;
        const bool ok = b.empty() || std::fwrite(b.data(), 1, b.size(), f) == b.size();
        return std::fclose(f) == 0 && ok;
    };
    Pack p;
    Check(write(Write(kAll)) && ReadPackFile(path, &p).empty() && p.Count() == 5, "from the disk");
    Check(write({}) && !ReadPackFile(path, &p).empty() && p.Count() == 0, "an empty file");
    Bytes half = Write(kAll);
    half.resize(half.size() / 2);
    Check(write(half) && ReadPackFile(path, &p).find("cut off") != std::string::npos, "half a file");
    Check(write(Bytes(static_cast<size_t>(pak::kMostBytes) + 1, 0)) && ReadPackFile(path, &p).find("too big") != std::string::npos, "a huge file is not even read");
    DeleteFileW(path);
    Check(ReadPackFile(path, &p) == "it is not there" && p.Count() == 0, "no file");
    Check(ReadPackFile(std::wstring(folder) + L"no such folder\\x.pak", &p) == "it is not there", "... no folder");
    Check(!ReadPackFile(folder, &p).empty(), "a folder is no pack");
}

void TestTakes() {
    ClipTakes t;
    int last = -1, same = 0, seen[3] = {};
    for (int i = 0; i < 300; ++i) {
        const int n = t.Next(Clip::Empty, 3);
        if (n < 0 || n > 2) return Check(false, "a take there is");
        same += n == last;
        ++seen[n];
        last = n;
    }
    Check(same == 0 && seen[0] > 50 && seen[1] > 50 && seen[2] > 50, "click, click, click: never the same one twice running");
    int swaps = 0;
    for (int i = 0, was = t.Next(Clip::Shut, 2); i < 10; ++i) {
        const int n = t.Next(Clip::Shut, 2);
        swaps += n != was;
        was = n;
    }
    Check(swaps == 10 && t.Next(Clip::Home, 1) == 0 && t.Next(Clip::Home, 0) == 0 && t.Next(kNoClip, 3) == 0, "... two go by turns, one is always itself");
    bool close = true;
    for (int i = 0; i < 300; ++i) close = close && std::fabs(t.Rate() - 1) <= 0.0201f;
    Check(close, "... and each a little faster or slower");
}

int ReadReal(const char* path) {
    wchar_t wide[MAX_PATH]{};
    MultiByteToWideChar(CP_ACP, 0, path, -1, wide, MAX_PATH);
    Pack p;
    const std::string wrong = ReadPackFile(wide, &p);
    if (!wrong.empty()) return std::printf("FAIL: %s: %s\n", path, wrong.c_str()), 1;
    for (int c = 0; c < kClips; ++c) {
        std::printf("%-7s", NameOf(static_cast<Clip>(c)));
        for (int t = 0; t < p.takes[c]; ++t) {
            float peak = 0;
            for (const float v : p.pcm[c][t]) peak = std::max(peak, std::fabs(v));
            std::printf("  %3.0f ms, peak %.3f", static_cast<double>(p.pcm[c][t].size()) / 48, peak);
        }
        std::printf("\n");
    }
    return std::printf("%d sounds, %.1f MB in memory\n", p.Count(), static_cast<double>(p.Samples()) * 4 / 1e6), 0;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "--read") == 0) return ReadReal(argv[2]);
    if (argc == 2 && std::strcmp(argv[1], "--read") == 0) return std::printf("beside this program: %d sounds\n", Recorded().Count()), 0;
    TestGood();
    TestWrong();
    TestFile();
    TestTakes();
    std::printf("sound_pack_selftest: %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
