// The pure half of the button icons (src/ui/IconFind.h, src/ui/BlockCode.h, docs/BUTTON-ICONS.md): the words of rubiconvr_icons.txt, the
// places' whole blocks and numbers, our pictures as BC7, BC3 and BC1 blocks (read back here by the formats' own rules), and which state a
// texture of the game's is in. Run: build\bin\icon_find_selftest.exe
//   --sheet <texture.dds of the probe> <out.dds> menu|play     the table tried on the game's own sheet
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "ui/IconFind.h"
#include "ui/IconTable.h"

using namespace rv::icons;
namespace art = rv::buttonart;

namespace {
int g_failures = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

// ---- The formats, read ---------------------------------------------------------------------------------------------------------------------
// Microsoft's documentation, "BC7 Format Mode Reference", "Texture Block Compression in Direct3D 11".

uint32_t Take(const uint8_t* p, int* at, int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; ++i, ++*at) v |= static_cast<uint32_t>(p[*at >> 3] >> (*at & 7) & 1) << i;
    return v;
}
int Mix(int a, int b, int w) { return ((64 - w) * a + w * b + 32) >> 6; }

bool ReadBc7(const uint8_t* p, uint8_t (&t)[16][4], int* mode) {
    int at = 0;
    *mode = 0;
    while (*mode < 8 && !Take(p, &at, 1)) ++*mode;
    if (*mode == 6) {
        const int kW[16] = {0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64};
        int e[2][4];
        for (int c = 0; c < 4; ++c)
            for (auto& end : e) end[c] = static_cast<int>(Take(p, &at, 7)) << 1;
        for (auto& end : e) {
            const int low = static_cast<int>(Take(p, &at, 1));
            for (int& c : end) c |= low;
        }
        for (int i = 0; i < 16; ++i) {
            const int w = kW[Take(p, &at, i ? 4 : 3)];
            for (int c = 0; c < 4; ++c) t[i][c] = static_cast<uint8_t>(Mix(e[0][c], e[1][c], w));
        }
        return at == 128;
    }
    if (*mode == 4) {
        const int kW2[4] = {0, 21, 43, 64}, kW3[8] = {0, 9, 18, 27, 37, 46, 55, 64};
        if (Take(p, &at, 2)) return false;  // we never change channels
        const bool fine = Take(p, &at, 1) != 0;
        int e[2][4], two[16], three[16];
        for (int c = 0; c < 3; ++c)
            for (auto& end : e) {
                const int v = static_cast<int>(Take(p, &at, 5));
                end[c] = v << 3 | v >> 2;
            }
        for (auto& end : e) {
            const int v = static_cast<int>(Take(p, &at, 6));
            end[3] = v << 2 | v >> 4;
        }
        for (int i = 0; i < 16; ++i) two[i] = kW2[Take(p, &at, i ? 2 : 1)];
        for (int i = 0; i < 16; ++i) three[i] = kW3[Take(p, &at, i ? 3 : 2)];
        for (int i = 0; i < 16; ++i)
            for (int c = 0; c < 4; ++c) t[i][c] = static_cast<uint8_t>(Mix(e[0][c], e[1][c], (c == 3) == fine ? two[i] : three[i]));
        return at == 128;
    }
    if (*mode == 5) {
        const int kW[4] = {0, 21, 43, 64};
        if (Take(p, &at, 2)) return false;  // we never change channels
        int e[2][4];
        for (int c = 0; c < 3; ++c)
            for (auto& end : e) {
                const int v = static_cast<int>(Take(p, &at, 7));
                end[c] = v << 1 | v >> 6;
            }
        for (auto& end : e) end[3] = static_cast<int>(Take(p, &at, 8));
        for (int i = 0; i < 16; ++i) {
            const int w = kW[Take(p, &at, i ? 2 : 1)];
            for (int c = 0; c < 3; ++c) t[i][c] = static_cast<uint8_t>(Mix(e[0][c], e[1][c], w));
        }
        for (auto& x : t) x[3] = static_cast<uint8_t>(Mix(e[0][3], e[1][3], kW[Take(p, &at, &x == &t[0] ? 1 : 2)]));
        return at == 128;
    }
    return false;
}

void ReadBc1(const uint8_t* p, uint8_t (&t)[16][4], bool alone) {
    uint16_t e[2];
    uint32_t bits;
    std::memcpy(e, p, 4), std::memcpy(&bits, p + 4, 4);
    int c[4][4];
    for (int k = 0; k < 2; ++k) {
        const int r = e[k] >> 11, g = e[k] >> 5 & 63, b = e[k] & 31;
        c[k][0] = r << 3 | r >> 2, c[k][1] = g << 2 | g >> 4, c[k][2] = b << 3 | b >> 2, c[k][3] = 255;
    }
    const bool four = !alone || e[0] > e[1];
    for (int i = 0; i < 3; ++i) {
        c[2][i] = four ? (2 * c[0][i] + c[1][i]) / 3 : (c[0][i] + c[1][i]) / 2;
        c[3][i] = four ? (c[0][i] + 2 * c[1][i]) / 3 : 0;
    }
    c[2][3] = 255, c[3][3] = four ? 255 : 0;
    for (int i = 0; i < 16; ++i)
        for (int k = 0; k < 4; ++k) t[i][k] = static_cast<uint8_t>(c[bits >> (2 * i) & 3][k]);
}
void ReadBc3(const uint8_t* p, uint8_t (&t)[16][4]) {
    ReadBc1(p + 8, t, false);
    uint64_t bits = 0;
    for (int i = 0; i < 6; ++i) bits |= static_cast<uint64_t>(p[2 + i]) << (8 * i);
    for (int i = 0; i < 16; ++i) {
        const int k = static_cast<int>(bits >> (3 * i) & 7), a = p[0], b = p[1];
        t[i][3] = static_cast<uint8_t>(k == 0 ? a : k == 1 ? b : a > b ? ((8 - k) * a + (k - 1) * b) / 7 : k == 6 ? 0 : k == 7 ? 255 : ((6 - k) * a + (k - 1) * b) / 5);
    }
}

std::vector<uint8_t> Decode(Code code, const std::vector<uint8_t>& in, uint32_t w, uint32_t h, bool* good, int (*modes)[8] = nullptr) {
    *good = true;
    if (code == Code::Rgba8) return in;
    std::vector<uint8_t> out(static_cast<size_t>(w) * h * 4);
    if (code == Code::Bgra8) {
        for (size_t i = 0; i < out.size(); i += 4) out[i] = in[i + 2], out[i + 1] = in[i + 1], out[i + 2] = in[i], out[i + 3] = in[i + 3];
        return out;
    }
    const uint8_t* p = in.data();
    for (uint32_t y = 0; y < h; y += 4)
        for (uint32_t x = 0; x < w; x += 4) {
            uint8_t t[16][4] = {};
            int mode = 0;
            if (code == Code::Bc7) {
                *good = ReadBc7(p, t, &mode) && *good;
                if (modes) ++(*modes)[mode & 7];
            } else if (code == Code::Bc3) {
                ReadBc3(p, t);
            } else {
                ReadBc1(p, t, true);
            }
            p += code == Code::Bc1 ? 8 : 16;
            for (uint32_t k = 0; k < 16; ++k) std::memcpy(&out[((y + k / 4) * static_cast<size_t>(w) + x + k % 4) * 4], t[k], 4);
        }
    return out;
}

// What the eye gets: the colour times its alpha, and the alpha; the root of the mean square, in steps of 255.
double Off(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, int* most) {
    double sum = 0;
    *most = 0;
    for (size_t i = 0; i < a.size(); i += 4)
        for (int c = 0; c < 4; ++c) {
            const double x = c == 3 ? a[i + 3] : a[i + c] * a[i + 3] / 255.0, y = c == 3 ? b[i + 3] : b[i + c] * b[i + 3] / 255.0;
            sum += (x - y) * (x - y);
            *most = std::max(*most, static_cast<int>(std::lround(std::fabs(x - y))));
        }
    return std::sqrt(sum / static_cast<double>(a.size()));
}

void Words() {
    Check(!ParseSettings("").on && !ParseSettings("").probe && ParseSettings("").atlases.empty(), "an empty file: nothing is on");
    Settings s = ParseSettings("\xEF\xBB\xBFon\r\n# a line of words\r\nprobe dump   # here too\r\nfolder D:\\Some folder\\icons  \r\n");
    Check(s.on && s.probe && s.dump && s.unknown.empty(), "on, probe and dump, with a BOM, comments and Windows' line ends");
    Check(s.folder == "D:\\Some folder\\icons", "a folder with a blank in its name");
    Check(ParseSettings("dump").probe, "dump is a probe");
    Check(!ParseSettings("on probe off").on && !ParseSettings("on probe off").probe, "off, last, is off");
    Check(ParseSettings("on").family == -1 && ParseSettings("on\nbuttons auto").family == -1 && ParseSettings("on\nbuttons touch").family == static_cast<int>(art::Family::Touch) &&
              ParseSettings("buttons index\non").family == static_cast<int>(art::Family::Index) && ParseSettings("buttons index\nbuttons frame").family == static_cast<int>(art::Family::Frame) && ParseSettings("on\nbuttons index").on,
          "buttons: whose pictures; without the word, or with auto, OpenXR's");
    Check(ParseSettings("buttons").unknown.size() == 1 && ParseSettings("buttons wand").unknown.size() == 1 && ParseSettings("buttons index\nbuttons wand").family == static_cast<int>(art::Family::Index), "... another one is named, and changes nothing");
    Check(ParseSettings("on menu").side == Side::Menu && ParseSettings("play").side == Side::Play, "menu and play: one meaning always");
    s = ParseSettings("on\natlas 2048 1024 98\nplace A 10 20 48 48 0123456789abcdef\nplace LUpDown 64 20 48 48 ffffffffffffffff play bare\natlas 512 512 28\nplace View 0 0 32 32 00000000000000ff menu\n");
    Check(s.unknown.empty() && s.atlases.size() == 2 && s.atlases[0].places.size() == 2 && s.atlases[1].places.size() == 1, "two textures with their places");
    const Place &a = s.atlases[0].places[0], &b = s.atlases[0].places[1], &c = s.atlases[1].places[0];
    Check(a.button == Button::A && a.at.x == 10 && a.at.y == 20 && a.at.w == 48 && a.at.h == 48 && a.hash == 0x0123456789abcdefull && a.side == Side::Auto && !a.bare, "a place's words");
    Check(b.button == Button::LUpDown && b.hash == ~0ull && b.side == Side::Play && b.bare && c.button == Button::View && c.side == Side::Menu && c.hash == 255, "a place's side and bare");
    const char* wrong[] = {"place A 0 0 48 48 0123456789abcdef", "atlas 2048 98", "atlas 2048 1024 2", "atlas 0 1024 98", "atlas 2048 1024 98\nplace Q 0 0 48 48 0123456789abcdef",
                           "atlas 2048 1024 98\nplace A 0 0 48 48 0123", "atlas 2048 1024 98\nplace A 2040 0 48 48 0123456789abcdef", "atlas 2048 1024 98\nplace A 0 0 48 48 0123456789abcdef left",
                           "atlas 2048 1024 98\nplace A -4 0 48 48 0123456789abcdef", "atlas 2048 1024 98\nplace A 0 0 48 48 0123456789abcdeg", "atlas 64 64 98\nplace A 0 0 0 48 0123456789abcdef", "yes"};
    bool all = true;
    for (const char* w : wrong) {
        s = ParseSettings(w);
        size_t places = 0;
        for (const Atlas& x : s.atlases) places += x.places.size();
        all = all && s.unknown.size() == 1 && !places;
    }
    Check(all, "a line that says nothing is named, and gives no place");
    s = ParseSettings(kPlaces);
    Check(s.unknown.empty() && !s.on && !s.probe, "the table in the code (ui/IconTable.h) reads well");
    all = true;
    for (int i = 0; i < art::kButtons; ++i) {
        Button x = Button::Count;
        all = all && ButtonOf(art::Name(static_cast<Button>(i)), &x) && x == static_cast<Button>(i);
    }
    Check(all, "every button has a name that reads back");
}

void Places() {
    Rect r = Whole({10, 21, 48, 47}, 4);
    Check(r.x == 8 && r.y == 20 && r.w == 52 && r.h == 48, "a rectangle grows to whole blocks");
    r = Whole({8, 20, 48, 48}, 4);
    Check(r.x == 8 && r.y == 20 && r.w == 48 && r.h == 48, "one of whole blocks stays");
    r = Whole({7, 3, 5, 9}, 1);
    Check(r.x == 7 && r.y == 3 && r.w == 5 && r.h == 9, "without blocks nothing grows");
    const uint8_t abc[] = {'a', 'b', 'c', 0, 'd', 'e', 'f', 0};
    // FNV-1a's published values (draft-eastlake-fnv): "", "a", "foobar".
    Check(Hash(abc, 0) == 0xcbf29ce484222325ull && Hash(abc, 1) == 0xaf63dc4c8601ec8cull && Hash(reinterpret_cast<const uint8_t*>("foobar"), 6) == 0x85944171f73967e8ull, "the number is FNV-1a's");
    Check(HashRows(abc, 4, 3, 2) == Hash(reinterpret_cast<const uint8_t*>("abcdef"), 6), "what stands between the rows does not count");
    Atlas a{2048, 1024, 98, {}};
    Check(Fits(a, 2048, 1024, 97) && Fits(a, 2048, 1024, 99) && !Fits(a, 2048, 1024, 77) && !Fits(a, 1024, 2048, 98) && !Fits({8, 8, 200, {}}, 8, 8, 200), "a texture fits by size and by the format's family");
}

void Blocks() {
    using Texel4 = uint8_t[4];
    // Plain blocks come back as they went in.
    for (const Code code : {Code::Bc7, Code::Bc3, Code::Bc1}) {
        bool same = true;
        for (const auto& c : {std::vector<uint8_t>{0, 0, 0, 255}, {255, 255, 255, 255}, {0, 0, 0, 0}}) {
            Texel4 in[16];
            for (auto& x : in) std::memcpy(x, c.data(), 4);
            uint8_t block[16] = {}, out[16][4] = {};
            int mode = 0;
            if (code == Code::Bc7) rv::blockcode::Bc7(in, block), same = same && ReadBc7(block, out, &mode);
            else if (code == Code::Bc3) rv::blockcode::Bc3(in, block), ReadBc3(block, out);
            else rv::blockcode::Bc1(in, block, true), ReadBc1(block, out, true);
            for (const auto& x : out) same = same && std::abs(x[0] - c[0]) <= 1 && std::abs(x[3] - c[3]) <= 1;
        }
        Check(same, std::string("plain white, black and clear blocks, ") + (code == Code::Bc7 ? "BC7" : code == Code::Bc3 ? "BC3" : "BC1"));
    }
    // White, a dark hem at 0.8 and clear in one block: what our pictures are made of.
    Texel4 in[16];
    for (int i = 0; i < 16; ++i) {
        const int x = i % 4;
        const uint8_t v = x < 2 ? 255 : 0, a = x < 2 ? 255 : x == 2 ? 204 : 0;
        in[i][0] = in[i][1] = in[i][2] = v, in[i][3] = a;
    }
    uint8_t block[16], out[16][4];
    int mode = 0, most = 0;
    rv::blockcode::Bc7(in, block);
    const bool read = ReadBc7(block, out, &mode);
    for (int i = 0; i < 16; ++i)
        for (int c = 0; c < 4; ++c) most = std::max(most, std::abs(out[i][c] * (c == 3 ? 255 : out[i][3]) - in[i][c] * (c == 3 ? 255 : in[i][3])) / 255);
    Check(read && mode == 4 && most <= 15, "white, hem and clear in one BC7 block, mode " + std::to_string(mode) + ", at most " + std::to_string(most) + " of 255 off");

    // A thousand blocks of noise, not clear: always a block the format's rules can read, never worse than one plain colour would be.
    uint32_t seed = 12345;
    bool fine = true;
    for (int n = 0; n < 1000; ++n) {
        double mean[4] = {}, plain = 0, ours = 0;
        for (auto& x : in)
            for (int c = 0; c < 4; ++c) {
                seed = seed * 1664525 + 1013904223;
                x[c] = static_cast<uint8_t>(c == 3 ? 200 + (seed >> 24) % 56 : seed >> 24);
                mean[c] += x[c] / 16.0;
            }
        rv::blockcode::Bc7(in, block);
        fine = fine && ReadBc7(block, out, &mode);
        for (int i = 0; i < 16; ++i)
            for (int c = 0; c < 4; ++c) plain += (in[i][c] - mean[c]) * (in[i][c] - mean[c]), ours += (in[i][c] - out[i][c]) * static_cast<double>(in[i][c] - out[i][c]);
        fine = fine && ours <= plain;
    }
    Check(fine, "a thousand blocks of noise");
}

void Pictures() {
    std::vector<uint8_t> px(5 * 3 * 4);
    px[(1 * 5 + 2) * 4] = 200, px[(1 * 5 + 2) * 4 + 3] = 255;
    Spread(&px, 5, 3);
    bool all = true;
    for (int i = 0; i < 15; ++i) all = all && px[static_cast<size_t>(i) * 4] == 200 && (px[static_cast<size_t>(i) * 4 + 3] != 0) == (i == 7);
    Check(all, "clear texels take the nearest colour and stay clear");

    struct {
        uint32_t dxgi;
        double most;  // the root of the mean square
    } const kinds[] = {{28, 0}, {87, 0}, {98, 5}, {77, 9}, {71, 40}};
    for (const auto& k : kinds) {
        const Format f = FormatOf(k.dxgi);
        double worst = 0;
        int peak = 0, drawn = 0, modes[8] = {};
        bool good = true, sizes = true;
        for (int b = 0; b < art::kButtons; ++b) {
            for (const auto context : {art::Context::Menu, art::Context::Play}) {
                Place p;
                p.button = static_cast<Button>(b);
                p.at = {10, 21, 48, 46};
                const auto bytes = Paint(p, k.dxgi, context, art::Family::Touch);
                const auto exact = Paint(p, 28, context, art::Family::Touch);
                if (bytes.empty() || exact.empty()) {
                    good = good && bytes.empty() && exact.empty();
                    continue;
                }
                ++drawn;
                const Rect w = Whole(p.at, f.block);
                sizes = sizes && bytes.size() == static_cast<size_t>(w.w / f.block) * (w.h / f.block) * f.bytes;
                bool read = false;
                const auto back = Decode(f.code, bytes, w.w, w.h, &read, &modes);
                good = good && read;
                // The exact one has no blocks: put it where it stands in the whole blocks.
                std::vector<uint8_t> want(back.size());
                for (uint32_t y = 0; y < p.at.h; ++y)
                    std::memcpy(&want[((y + p.at.y - w.y) * static_cast<size_t>(w.w) + p.at.x - w.x) * 4], &exact[static_cast<size_t>(y) * p.at.w * 4], static_cast<size_t>(p.at.w) * 4);
                int most = 0;
                worst = std::max(worst, Off(want, back, &most));
                peak = std::max(peak, most);
            }
        }
        char line[200];
        std::snprintf(line, sizeof(line), "%s: %d pictures, worst %.2f of 255 off (one texel %d)%s", f.name, drawn, worst, peak,
                      f.code == Code::Bc7 ? (", modes 4, 5 and 6: " + std::to_string(modes[4]) + ", " + std::to_string(modes[5]) + " and " + std::to_string(modes[6])).c_str() : "");
        Check(good && sizes && drawn >= 2 * (art::kButtons - 9) && worst <= k.most, line);
    }
    Place x;
    x.button = Button::B;
    x.at = {0, 0, 48, 48};
    Check(Paint(x, 98, art::Context::Menu, art::Family::Touch) != Paint(x, 98, art::Context::Play, art::Family::Touch), "B is another picture in play than in a menu");
    x.button = Button::A;
    Check(Paint(x, 98, art::Context::Menu, art::Family::Touch) == Paint(x, 98, art::Context::Play, art::Family::Touch), "A is the same in both");
    Check(Paint(x, 80, art::Context::Menu, art::Family::Touch).empty(), "a format we cannot write gives no picture");
    x.bare = true;
    const auto bare = Paint(x, 28, art::Context::Menu, art::Family::Touch);
    all = !bare.empty();
    for (size_t i = 0; i < bare.size(); i += 4) all = all && bare[i] == 255;
    Check(all, "bare: white everywhere, only the alpha draws");
}

void StatesTest() {
    States s(kCopyDest);
    Check(s.Resting() == 0 && s.Last() == kCopyDest, "made as a copy's target and never turned: common between the game's submissions");
    s.Set(0xFFFFFFFFu, 0x80);
    Check(s.Resting() == 0x80, "turned for the pixel shader: it stays so");
    s.Set(1, kCopyDest);
    Check(s.Resting(0) == 0x80 && s.Resting(1) == 0, "one mip alone");
    s.Set(0xFFFFFFFFu, 0x40 | 0x80 | kCopySource);
    Check(s.Resting() == (0x40u | 0x80 | kCopySource), "several read states at once");
    s.Set(0, 0x4);
    Check(s.Resting() == 0, "a render target's state is not one to turn from");
    s.Set(99, 0x80);
    Check(s.Last() == 0x4, "a slice we do not follow changes nothing");
}

// The table against a sheet as the probe wrote it: every number, and our pictures in its bytes, to look at with tools/icon_sheet.py. The files are
// pictures of the game: never in the repository.
int Sheet(const char* from, const char* to, bool play) {
    std::vector<uint8_t> f;
    FILE* in = nullptr;
    if (fopen_s(&in, from, "rb") == 0) {
        uint8_t buf[65536];
        for (size_t n; (n = std::fread(buf, 1, sizeof(buf), in)) > 0;) f.insert(f.end(), buf, buf + n);
        std::fclose(in);
    }
    constexpr size_t kHead = 148;  // a DDS file's with the newer header
    if (f.size() <= kHead) return std::printf("%s cannot be read\n", from), 2;
    uint32_t width = 0, height = 0, format = 0;
    std::memcpy(&height, &f[12], 4), std::memcpy(&width, &f[16], 4), std::memcpy(&format, &f[128], 4);
    size_t same = 0, places = 0, ours = 0;
    for (const Atlas& a : ParseSettings(kPlaces).atlases) {
        if (!Fits(a, width, height, format)) continue;
        const Format b = FormatOf(format);
        const size_t pitch = static_cast<size_t>(width / b.block) * b.bytes;
        for (const Place& p : a.places) {
            const Rect w = Whole(p.at, b.block);
            const size_t row = static_cast<size_t>(w.w / b.block) * b.bytes, rows = w.h / b.block;
            uint8_t* const at = &f[kHead] + w.y / b.block * pitch + static_cast<size_t>(w.x / b.block) * b.bytes;
            ++places;
            if (HashRows(at, static_cast<uint32_t>(pitch), static_cast<uint32_t>(row), static_cast<uint32_t>(rows)) != p.hash) {
                std::printf("%s at %u,%u: other bytes\n", art::Name(p.button), p.at.x, p.at.y);
                continue;
            }
            ++same;
            const std::vector<uint8_t> mine = Paint(p, format, play ? art::Context::Play : art::Context::Menu, art::Family::Touch);
            if (mine.size() != row * rows) {
                std::printf("%s at %u,%u: nothing on the controllers does it, the game's stays\n", art::Name(p.button), p.at.x, p.at.y);
                continue;
            }
            ++ours;
            for (size_t y = 0; y < rows; ++y) std::memcpy(at + y * pitch, &mine[y * row], row);
        }
    }
    std::printf("%s: %zu of %zu places hold the bytes expected, %zu get a picture of ours\n", play ? "play" : "menu", same, places, ours);
    FILE* out = nullptr;
    if (fopen_s(&out, to, "wb") == 0) {
        std::fwrite(f.data(), 1, f.size(), out);
        std::fclose(out);
    }
    return same == places && places ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 5 && std::string(argv[1]) == "--sheet") return Sheet(argv[2], argv[3], std::string(argv[4]) == "play");
    Words();
    Places();
    Blocks();
    Pictures();
    StatesTest();
    std::printf(g_failures ? "\n%d FAILED\n" : "\nall passed\n", g_failures);
    return g_failures ? 1 : 0;
}
