#pragma once
// rubiconvr_sounds.pak: the mod's recorded sounds, one file next to rubiconvr.asi (docs/RELOAD.md "The recorded sounds").
// tools/make_sound_pack.py writes it. The licence of the recordings keeps them out of here: neither they nor the pack may be in the
// repository, so nothing here may need them. No pack, or one that is not right in every number: those moments are silent.
//
// All numbers little-endian.
//   header, 32 bytes   "RVSOUNDS", u32 version (1), u32 samples a second (48000), u32 entries, u32 bytes of an entry (32),
//                      u64 bytes of the whole file
//   entries, 32 each   u16 clip, u16 take, u32 samples, u64 where they begin in the file, f32 level (over 0, at most 1),
//                      u32 CRC-32 of its samples, u64 0
//   samples            16 bit, mono
//
// Anybody can put a file there: every size and every offset is checked before it is used. One wrong thing and none of it
// is taken. Pure: sound_pack_selftest.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "sound/Mixer.h"
#include "sound/Synth.h"

namespace rv::sound {

inline constexpr const wchar_t* kPackFile = L"rubiconvr_sounds.pak";

// The moments, by the numbers in the file: new ones at the end.
enum class Clip : uint8_t { Empty, Take, Magnet, Home, Slam, Shut, Stow, Draw, RackBack, RackHome, Count };
inline constexpr int kClips = static_cast<int>(Clip::Count);
inline constexpr Clip kNoClip = Clip::Count;
inline constexpr int kMostTakes = 4;
// How loud, unless a word says otherwise. The levels in the file are set for it (docs/RELOAD.md): the whole set at 1 is 6 dB over.
inline constexpr float kPackVolume = 0.5f;

inline const char* NameOf(Clip c) {
    static constexpr const char* kNames[kClips] = {"empty", "take", "magnet", "home", "slam", "shut", "stow", "draw", "rackback", "rackhome"};
    return c < Clip::Count ? kNames[static_cast<int>(c)] : "none";
}

struct Pack {
    Pcm pcm[kClips][kMostTakes];  // at its level
    int takes[kClips] = {};

    bool Has(Clip c) const { return c < Clip::Count && takes[static_cast<int>(c)] > 0; }
    int Count() const {
        int n = 0;
        for (const int t : takes) n += t;
        return n;
    }
    size_t Samples() const {
        size_t n = 0;
        for (const auto& clip : pcm) {
            for (const Pcm& one : clip) n += one.size();
        }
        return n;
    }
};

namespace pak {
inline constexpr char kMagic[8] = {'R', 'V', 'S', 'O', 'U', 'N', 'D', 'S'};
inline constexpr uint32_t kVersion = 1, kHeader = 32, kEntry = 32;
inline constexpr uint32_t kMostEntries = kClips * kMostTakes;
inline constexpr uint32_t kFewest = 48, kMost = 2 * synth::kRate;  // samples of one: 1 ms to 2 s
inline constexpr uint64_t kMostBytes = kHeader + kMostEntries * (kEntry + uint64_t{2} * kMost);

template <class T>
T At(const uint8_t* b, uint64_t at) {
    T v;
    std::memcpy(&v, b + at, sizeof(T));
    return v;
}
inline uint32_t Crc32(const uint8_t* b, size_t n) {
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        c ^= b[i];
        for (int k = 0; k < 8; ++k) c = c >> 1 ^ (c & 1 ? 0xEDB88320u : 0u);
    }
    return ~c;
}
}  // namespace pak

// The whole file. "": `out` has it. Else what is wrong with it, and `out` is empty.
inline std::string ReadPack(const uint8_t* bytes, size_t size, Pack* out) {
    using namespace pak;
    *out = Pack{};
    if (!bytes || size < kHeader) return "it is too short for a pack";
    if (size > kMostBytes) return "it is too big for a pack";
    if (std::memcmp(bytes, kMagic, sizeof(kMagic)) != 0) return "it is not a pack of ours";
    if (const uint32_t v = At<uint32_t>(bytes, 8); v != kVersion) return "it is version " + std::to_string(v) + ", this mod reads " + std::to_string(kVersion);
    if (At<uint32_t>(bytes, 12) != static_cast<uint32_t>(synth::kRate)) return "its sounds are not at 48000 samples a second";
    const uint32_t entries = At<uint32_t>(bytes, 16);
    if (At<uint32_t>(bytes, 20) != kEntry || entries == 0 || entries > kMostEntries) return "its table is not right";
    if (At<uint64_t>(bytes, 24) != size) return "it is cut off, or something is attached";
    const uint64_t begin = kHeader + uint64_t{entries} * kEntry;  // where the samples may begin
    if (begin > size) return "its table is longer than the file";

    Pack p;
    for (uint32_t i = 0; i < entries; ++i) {
        const uint64_t e = kHeader + uint64_t{i} * kEntry;
        const std::string who = "its sound " + std::to_string(i + 1);
        const uint32_t clip = At<uint16_t>(bytes, e), take = At<uint16_t>(bytes, e + 2), samples = At<uint32_t>(bytes, e + 4);
        const uint64_t at = At<uint64_t>(bytes, e + 8);
        const float level = At<float>(bytes, e + 16);
        if (clip >= static_cast<uint32_t>(kClips) || take >= static_cast<uint32_t>(kMostTakes)) return who + " is for a moment there is not";
        if (samples < kFewest || samples > kMost) return who + " is too short or too long";
        // `samples` is small by now, so nothing here can run over.
        if (at < begin || at > size || uint64_t{samples} * 2 > size - at) return who + " is not inside the file";
        if (!(level > 0.0f && level <= 1.0f)) return who + " has no level";  // not a number: no
        if (At<uint64_t>(bytes, e + 24) != 0) return who + " has something this mod does not know";
        if (Crc32(bytes + at, size_t{samples} * 2) != At<uint32_t>(bytes, e + 20)) return who + " is damaged";
        Pcm& pcm = p.pcm[clip][take];
        if (!pcm.empty()) return who + " is there twice";
        pcm.resize(samples);
        for (uint32_t k = 0; k < samples; ++k) pcm[k] = static_cast<float>(At<int16_t>(bytes, at + uint64_t{k} * 2)) / 32768.0f * level;
    }
    for (int c = 0; c < kClips; ++c) {
        while (p.takes[c] < kMostTakes && !p.pcm[c][p.takes[c]].empty()) ++p.takes[c];
        for (int t = p.takes[c]; t < kMostTakes; ++t) {
            if (!p.pcm[c][t].empty()) return std::string("a take of `") + NameOf(static_cast<Clip>(c)) + "` is missing before another";
        }
    }
    *out = std::move(p);
    return "";
}

// Never the take just played, where there are more.
class ClipTakes {
public:
    int Next(Clip c, int takes) {
        if (c >= Clip::Count || takes < 2) return 0;
        uint8_t& last = last_[static_cast<int>(c)];
        const int step = takes == 2 || noise_.Next() < 0 ? 1 : takes - 1;
        last = static_cast<uint8_t>((last + step) % takes);
        return last;
    }
    float Rate() { return 1.0f + 0.02f * static_cast<float>(noise_.Next()); }

private:
    uint8_t last_[kClips] = {};
    synth::Noise noise_;
};

// The pack next to rubiconvr.asi (sound/PackFile.cpp), read the first time it is asked for; what it has, or why it is
// silent, is said in the log then. Never null. The player's thread only.
const Pack& Recorded();
// One file. "" or what is wrong; `out` is empty then. Throws nothing.
std::string ReadPackFile(const std::wstring& path, Pack* out);

}  // namespace rv::sound
