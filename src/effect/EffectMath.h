#pragma once
// The game's own sword effect (docs/SWORD-EFFECT.md): the parts without Windows, Direct3D or the game. sword_effect_selftest.
//
//   Words       rubiconvr_sword_effect.txt
//   Presence    in how many of the last frames a pipeline drew: what draws only during an attack stands out by itself
//   Field       what one number of an object did over its life: a clock, a countdown, a switch
//   Nearest     where in a buffer a place near the forearm stands
//   AttackWatch the moment of the game's cut: a melee weapon's heat goes to full at once [live, run64 and run65]
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "camwrite/CamMath.h"

namespace rv::effect {

using camwrite::V3;

inline constexpr const wchar_t* kFile = L"rubiconvr_sword_effect.txt";

// ---- The words ---------------------------------------------------------------------------------------------------------

enum class Way : uint8_t { Draws, Memory };

// A number of an effect that way A holds: in which of its objects (the game's own, the effect library's instance, and that one's nodes:
// the first, the first below it, the one beside that, the first below that), and where in it.
enum class Part : uint8_t { Effect, Library, Node, Child, Second, Third };
inline constexpr int kParts = 6;
inline constexpr uint32_t PartBytes(Part p) { return p == Part::Effect ? 0xC0 : p == Part::Library ? 0x100 : 0x180; }
inline const char* PartText(Part p) {
    static constexpr const char* kText[] = {"effect", "library", "node", "child", "second", "third"};
    return kText[static_cast<int>(p)];
}
struct Keep {
    Part part = Part::Effect;
    uint32_t off = 0;
    bool given = false;  // the value stands in the file; else as it is when the hold begins
    float value = 0;
};
inline constexpr int kMostKeep = 8, kMostIds = 6;

struct Words {
    bool probe = false;
    bool on = false;
    bool log = false;
    Way way = Way::Draws;
    float move[3] = {};      // metres: ahead along the forearm, up, right
    float turn[3] = {};      // degrees: roll about the forearm, pitch, yaw
    float size = 1;
    // way memory
    float at = 0.15f;        // s after its birth: the hold begins
    float hold = 3;          // s it lasts when the sword of rubiconvr_sword.txt is off (else: as long as that sword is out)
    int id[kMostIds] = {};   // only these effects; none: those that were at the wrist in the attacks before
    int ids = 0;
    Keep keep[kMostKeep];    // only these numbers; none: those that were clocks in every life seen before
    int keeps = 0;
    std::string unknown;     // the first word not understood, for the log
};

inline Words ParseWords(const std::string& text) {
    Words w;
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        if (const size_t c = line.find('#'); c != std::string::npos) line.resize(c);
        std::vector<std::string> word;
        for (size_t i = 0; i < line.size();) {
            while (i < line.size() && (static_cast<unsigned char>(line[i]) <= ' ' || static_cast<unsigned char>(line[i]) >= 0x80)) ++i;
            size_t j = i;
            while (j < line.size() && static_cast<unsigned char>(line[j]) > ' ' && static_cast<unsigned char>(line[j]) < 0x80) ++j;
            if (j > i) {
                std::string t = line.substr(i, j - i);
                for (char& ch : t)
                    if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
                word.push_back(t);
            }
            i = j;
        }
        if (word.empty()) continue;
        auto number = [&](size_t i, float lo, float hi, float* out) {
            if (i >= word.size()) return;
            char* stop = nullptr;
            const float v = std::strtof(word[i].c_str(), &stop);
            if (stop && !*stop && std::isfinite(v)) *out = v < lo ? lo : v > hi ? hi : v;
        };
        const std::string& k = word[0];
        const bool off = word.size() > 1 && word[1] == "off";
        if (k == "probe") w.probe = !off;
        else if (k == "on") w.on = true;
        else if (k == "off") w.on = w.probe = false;
        else if (k == "log") w.log = !off;
        else if (k == "way") w.way = word.size() > 1 && word[1] == "memory" ? Way::Memory : Way::Draws;
        else if (k == "move") for (int i = 0; i < 3; ++i) number(i + 1, -20, 20, &w.move[i]);
        else if (k == "turn") for (int i = 0; i < 3; ++i) number(i + 1, -360, 360, &w.turn[i]);
        else if (k == "size") number(1, 0.05f, 10, &w.size);
        else if (k == "at") number(1, 0, 3, &w.at);
        else if (k == "hold") number(1, 0, 60, &w.hold);
        else if (k == "id") {
            for (size_t i = 1; i < word.size() && w.ids < kMostIds; ++i)
                if (const int v = std::atoi(word[i].c_str()); v > 0) w.id[w.ids++] = v;
        } else if (k == "keep") {  // keep library+0x34 [value]
            Keep q;
            const std::string what = word.size() > 1 ? word[1] : "";
            const size_t plus = what.find('+');
            char* stop = nullptr;
            int part = -1;
            if (plus != std::string::npos) {
                q.off = static_cast<uint32_t>(std::strtoul(what.c_str() + plus + 1, &stop, 16));
                for (int i = 0; i < kParts; ++i)
                    if (what.substr(0, plus) == PartText(static_cast<Part>(i))) part = i;
            }
            q.part = static_cast<Part>(part < 0 ? 0 : part);
            if (word.size() > 2) {
                q.value = std::nanf("");
                number(2, -1e6f, 1e6f, &q.value);
                q.given = true;
            }
            const bool good = part >= 0 && stop && stop != what.c_str() + plus + 1 && !*stop && !(q.off & 3) && q.off < PartBytes(q.part) && !std::isnan(q.value);
            if (good && w.keeps < kMostKeep) w.keep[w.keeps++] = q;
            else if (w.unknown.empty()) w.unknown = "keep " + what;
        }
        else if (w.unknown.empty()) w.unknown = k;
    }
    return w;
}

// ---- Presence ----------------------------------------------------------------------------------------------------------

inline constexpr int kFrames = 512;           // the frames each pipeline's draws are counted over: 4.2 s at 120 a second
inline constexpr float kPresenceFrames = 360; // how slowly the presence follows
// An attack is looked at from this long before its cut, the time before it included, and written this long after it: all of
// it must fit in the frames above.
inline constexpr float kLookFrom = 2.0f, kAttackFrom = 1.1f, kAttackTo = 0.9f, kWriteAfter = 1.4f, kMostFps = 144;
static_assert((kLookFrom + kWriteAfter) * kMostFps < kFrames);
inline constexpr float kRare = 0.35f;         // under it: not one of the frame's usual pipelines

// One pipeline's draws, by frame. The game's recording threads write it together, without a lock.
struct Presence {
    std::atomic<uint64_t> key{0};
    std::atomic<uint32_t> last{0};      // the last frame it drew in (0: none yet)
    std::atomic<float> share{0};        // of the last frames, how many it drew in: 0..1
    std::atomic<uint32_t> ring[kFrames] = {};  // frame << 12 | its draws

    // A draw in `frame`. True: this is one of a rare pipeline. `since`: the counting began again there; frames before it do not
    // count as frames without a draw.
    bool Draw(uint32_t frame, uint32_t since = 0) {
        std::atomic<uint32_t>& r = ring[frame % kFrames];
        const uint32_t tag = (frame & 0xFFFFF) << 12;
        uint32_t v = r.load(std::memory_order_relaxed);
        for (;;) {
            if ((v & 0xFFFFF000u) == tag) {
                if ((v & 0xFFF) < 0xFF0) r.fetch_add(1, std::memory_order_relaxed);  // room for the threads that saw the same count
                break;
            }
            if (r.compare_exchange_weak(v, tag | 1, std::memory_order_relaxed)) {
                const uint32_t before = last.exchange(frame, std::memory_order_relaxed);
                const uint32_t from = before && before < since ? since - 1 : before;
                const float gap = before && frame > from ? static_cast<float>(frame - from) : kPresenceFrames * 10;
                float s = share.load(std::memory_order_relaxed);
                s = s * std::exp(-gap / kPresenceFrames) + (1 - std::exp(-1.0f / kPresenceFrames));
                share.store(s > 1 ? 1 : s, std::memory_order_relaxed);
                break;
            }
        }
        return share.load(std::memory_order_relaxed) < kRare;
    }
    int In(uint32_t frame) const {
        const uint32_t v = ring[frame % kFrames].load(std::memory_order_relaxed);
        return (v & 0xFFFFF000u) == ((frame & 0xFFFFF) << 12) ? static_cast<int>(v & 0xFFF) : 0;
    }
};

// What a pipeline did around an attack: `cut` the frame of the cut, `fps` the frames a second.
struct Around {
    int first = 0, last = 0;   // frames from the cut, of the draws that belong to the attack
    int frames = 0;            // of them
    int most = 0;              // draws in one frame
    int gaps = 0;
    float before = 0, during = 0;  // draws a frame
    bool only = false;         // it drew in the attack and not before it
    bool more = false;         // it drew more in the attack than before
};
inline Around Look(const Presence& p, uint32_t cut, float fps) {
    Around a;
    if (!(fps < kMostFps)) fps = kMostFps;
    const int from = -static_cast<int>(kAttackFrom * fps), until = static_cast<int>(kAttackTo * fps);
    const int base = -static_cast<int>(kLookFrom * fps);
    int n = 0, sum = 0;
    for (int i = base; i < from; ++i, ++n) sum += p.In(cut + i);
    a.before = n ? static_cast<float>(sum) / n : 0;
    const int quiet = sum;
    sum = 0;
    int previous = 0;
    float most = 0;
    for (int i = from; i <= until; ++i) {
        const int d = p.In(cut + i);
        if (!d) continue;
        if (!a.frames) a.first = i;
        else if (i != previous + 1) ++a.gaps;
        previous = i;
        a.last = i;
        ++a.frames;
        sum += d;
        if (d > a.most) a.most = d;
        if (d > most) most = static_cast<float>(d);
    }
    a.during = a.frames ? static_cast<float>(sum) / a.frames : 0;
    a.only = quiet == 0 && a.frames > 0;
    a.more = !a.only && most >= a.before * 1.5f + 2;
    return a;
}

// ---- One number over an object's life ----------------------------------------------------------------------------------

enum class Field : uint8_t { Still, Clock, Countdown, Rises, Falls, Switch, Moves };
inline const char* FieldText(Field f) {
    static constexpr const char* kText[] = {"still", "a clock", "a countdown", "rises", "falls", "switches", "moves"};
    return kText[static_cast<int>(f)];
}
struct FieldLife {
    Field what = Field::Still;
    bool real = false;         // read as a float (else as an integer)
    double from = 0, to = 0;
    double rate = 0;           // a second
    int changes = 0;
    float at = 0;              // s from the first sample to the first change
};

inline bool PlainFloat(uint32_t v) {
    float f;
    std::memcpy(&f, &v, 4);
    const float a = std::fabs(f);
    return v == 0 || (std::isfinite(f) && a > 1e-6f && a < 1e6f);
}
// `v`: the same 4 bytes at each sample, `t` the samples' seconds.
inline FieldLife FieldOver(const uint32_t* v, const float* t, int n) {
    FieldLife l;
    if (n < 2) return l;
    int plain = 0, up = 0, down = 0;
    for (int i = 0; i < n; ++i) plain += PlainFloat(v[i]);
    l.real = plain == n;
    auto value = [&](int i) {
        if (!l.real) return static_cast<double>(static_cast<int32_t>(v[i]));
        float f;
        std::memcpy(&f, &v[i], 4);
        return static_cast<double>(f);
    };
    l.from = value(0);
    l.to = value(n - 1);
    for (int i = 1; i < n; ++i) {
        if (v[i] == v[i - 1]) continue;
        if (!l.changes++) l.at = t[i] - t[0];
        (value(i) > value(i - 1) ? up : down)++;
    }
    if (!l.changes) return l;
    const double over = t[n - 1] - t[0];
    l.rate = over > 0 ? (l.to - l.from) / over : 0;
    const bool steady = l.changes >= (n - 1) * 6 / 10 && n >= 6;
    if (l.changes <= 2) l.what = Field::Switch;
    else if (!down) l.what = steady && l.real && std::fabs(l.rate - 1) < 0.12 ? Field::Clock : Field::Rises;
    else if (!up) l.what = steady && l.real && std::fabs(l.rate + 1) < 0.12 ? Field::Countdown : Field::Falls;
    else l.what = Field::Moves;
    return l;
}

// ---- A place in a buffer -----------------------------------------------------------------------------------------------

struct Hit {
    float off = 1e9f;    // m, from the place looked for
    int at = -1;         // bytes into the buffer
    bool matrix = false; // the last column of three rows (a 3x4 or a 4x4, row by row); else three numbers in a row
};
inline Hit Nearest(const float* f, int n, V3 p) {
    Hit h;
    auto look = [&](float x, float y, float z, int at, bool matrix) {
        // A place on the map has no zeros in it; the AC may stand near an axis, so one may be small.
        if (!(std::fabs(x) + std::fabs(y) + std::fabs(z) > 0.5f)) return;
        const float dx = x - p.x, dy = y - p.y, dz = z - p.z, d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (d < h.off) h = {d, at * 4, matrix};
    };
    for (int i = 0; i + 2 < n; ++i) look(f[i], f[i + 1], f[i + 2], i, false);
    for (int i = 0; i + 11 < n; i += 4) look(f[i + 3], f[i + 7], f[i + 11], i, true);
    return h;
}

// ---- The attack --------------------------------------------------------------------------------------------------------

// One arm's heat, each look. True once at the cut: the heat went to full in one step.
class AttackWatch {
public:
    bool Step(bool read, bool melee, bool overheated, float heat) {
        if (!read) return false;
        const bool cut = known_ && melee && heat >= 900 && (heat > heat_ + 1 || (overheated && !hot_));
        known_ = true;
        heat_ = heat;
        hot_ = overheated;
        return cut;
    }
    void Reset() { *this = AttackWatch{}; }

private:
    bool known_ = false, hot_ = false;
    float heat_ = 0;
};

}  // namespace rv::effect
