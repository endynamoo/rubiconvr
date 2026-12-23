#pragma once
// Every weapon the game knows, with its type and its name: a read-only list for the log (the word `weapons` in
// rubiconvr_sword_push.txt), to tell which melee weapon is which. The two ways in are the game's own, read from the exe on
// disk (1.9.0.0) [static], and nothing of this has been seen in the running game yet:
//
//   a row   +0x15D3370: [exe +0x4E27300] the parameters; table 0, its first file, at +0x88 (their count at +0x80);
//           [+0x80] -> [+0x80] the data: how many rows at -0x0C, its size at -0x10; the sorted {id, index} pairs behind it,
//           at the next 16 bytes; a row's place at 0x48 + index * 24, from the data's start
//   a name  +0x157D8F0: [exe +0x4E256D8] the texts; [+0x08] -> [0] the language, its table 11 (of [+0x14]); there the
//           groups {first text, first id, last id} from +0x28, 16 bytes each, their count at +0x0C; [+0x18] the texts'
//           places, from the table's start; UTF-16
//
// Only on the exe that this was read from. Pure over the bridge's memory: blade_flow_selftest.

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "bridge/Addresses.h"
#include "bridge/AmmoObjects.h"
#include "bridge/Memory.h"

namespace rv::bridge::rows {

inline constexpr uint32_t kParams = 0x4E27300, kTexts = 0x4E256D8;
inline constexpr int kMostRows = 4000, kMostGroups = 20000, kWeaponNames = 11;
inline constexpr uint32_t kRowPlace = 0x48, kRowStep = 24, kFlags = 0x2D;

struct Weapon {
    int id = 0;
    ammo::Row row;
    std::string name;  // UTF-8; "": none, or not read
};

template <class T>
inline bool Get(Memory& m, uint64_t at, T* v) {
    return PlausiblePointer(at & ~7ull) && m.Read(static_cast<uintptr_t>(at), v);
}

// The game's name of a weapon. "": it has none.
inline std::string NameOf(Memory& m, const AddressTable& t, int id) {
    uint64_t texts = 0, languages = 0, tables = 0, table = 0, places = 0, place = 0;
    uint32_t most = 0, groups = 0;
    if (!t.knownBuild || !m.Read(static_cast<uintptr_t>(t.base + kTexts), &texts) || !Get(m, texts + 0x14, &most) || most <= kWeaponNames ||
        !Get(m, texts + 8, &languages) || !Get(m, languages, &tables) || !Get(m, tables + kWeaponNames * 8, &table) || !Get(m, table + 0x0C, &groups) ||
        !groups || groups > kMostGroups || !Get(m, table + 0x18, &places))
        return "";
    uint32_t low = 0, high = groups;
    while (low < high) {
        const uint32_t mid = (low + high) / 2;
        uint32_t g[3];  // the first text's number, the first id, the last id
        if (!Get(m, table + 0x28 + mid * 16ull, &g)) return "";
        const uint32_t want = static_cast<uint32_t>(id);
        if (want > g[2]) low = mid + 1;
        else if (want < g[1]) high = mid;
        else {
            if (!Get(m, places + (g[0] + (want - g[1])) * 8ull, &place) || !place) return "";
            std::string s;
            for (int i = 0; i < 64; ++i) {
                uint16_t c = 0;
                if (!m.Read(static_cast<uintptr_t>(table + place + i * 2ull), &c) || !c) break;
                if (c < 0x20) c = ' ';
                if (c < 0x80) s += static_cast<char>(c);
                else if (c < 0x800) s += static_cast<char>(0xC0 | c >> 6), s += static_cast<char>(0x80 | (c & 0x3F));
                else s += static_cast<char>(0xE0 | c >> 12), s += static_cast<char>(0x80 | (c >> 6 & 0x3F)), s += static_cast<char>(0x80 | (c & 0x3F));
            }
            return s;
        }
    }
    return "";
}

// All of them, by id. *why when there are none.
inline std::vector<Weapon> List(Memory& m, const AddressTable& t, const char** why) {
    std::vector<Weapon> all;
    *why = "";
    uint64_t params = 0, file = 0, inner = 0, data = 0;
    uint32_t files = 0, size = 0, count = 0;
    uint8_t flags[2] = {};
    if (!t.knownBuild) *why = "another build of the game";
    else if (!m.Read(static_cast<uintptr_t>(t.base + kParams), &params) || !Get(m, params + 0x80, &files) || !files || !Get(m, params + 0x88, &file) ||
             !Get(m, file + 0x80, &inner) || !Get(m, inner + 0x80, &data))
        *why = "the game has no parameters yet";
    else if (!Get(m, data - 0x10, &size) || !Get(m, data - 0x0C, &count) || !count || count > kMostRows || !Get(m, data + kFlags, &flags))
        *why = "its table makes no sense";
    // The one layout this reads (+0x15D34B5: 4 or 5 with the second mark: whole places).
    else if ((flags[0] & 0x7F) < 4 || (flags[0] & 0x7F) > 5 || !(flags[1] & 2))
        *why = "its table has another layout";
    if (**why) return all;
    const uint64_t pairs = data + ((size + 15ull) & ~15ull);
    int before = -1;
    for (uint32_t i = 0; i < count; ++i) {
        int32_t p[2];
        uint64_t place = 0;
        if (!Get(m, pairs + i * 8ull, &p) || p[0] <= before || p[1] < 0 || p[1] >= static_cast<int32_t>(count)) {
            *why = "its list of ids makes no sense";
            all.clear();
            return all;
        }
        before = p[0];
        if (!Get(m, data + kRowPlace + p[1] * static_cast<uint64_t>(kRowStep), &place) || !place) continue;
        Weapon w;
        w.id = p[0];
        w.row = ammo::ReadRowAt(m, data + place);
        if (!w.row.ok) continue;
        all.push_back(w);
    }
    return all;
}

}  // namespace rv::bridge::rows
