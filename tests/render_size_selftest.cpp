// The render size above the monitor's (src/render/RenderSizeMath.h): the switch's words, the sizes
// read from GraphicsConfig.xml, the display modes, desktop and screen metrics the game is told. Run:
//   build\bin\render_size_selftest.exe
#include <cstdio>
#include <string>
#include <vector>

#include "render/RenderSizeMath.h"

using namespace rv;
using namespace rv::rendersize;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

bool Is(res::Size s, int w, int h) { return s.width == w && s.height == h; }

std::string Utf16Bytes(std::wstring_view text) {
    std::string out;
    for (wchar_t c : text) {
        out += static_cast<char>(c & 0xFF);
        out += static_cast<char>((c >> 8) & 0xFF);
    }
    return out;
}

// This PC's GraphicsConfig.xml after a launcher start with the switch (2026-12-21's shape).
std::wstring Graphics(const wchar_t* w, const wchar_t* h) {
    return std::wstring(L"<?xml version=\"1.0\" encoding=\"UTF-16\" ?>\r\n<config>\r\n<ScreenMode>WINDOW</ScreenMode>\r\n") +
           L"<Resolution-WindowScreenWidth>" + w + L"</Resolution-WindowScreenWidth>\r\n" +
           L"<Resolution-WindowScreenHeight>" + h + L"</Resolution-WindowScreenHeight>\r\n" +
           L"<Resolution-FullScreenWidth>" + w + L"</Resolution-FullScreenWidth>\r\n" +
           L"<Resolution-FullScreenHeight>" + h + L"</Resolution-FullScreenHeight>\r\n" +
           L"<Resolution-BorderlessScreenWidth>" + w + L"</Resolution-BorderlessScreenWidth>\r\n" +
           L"<Resolution-BorderlessScreenHeight>" + h + L"</Resolution-BorderlessScreenHeight>\r\n</config>\r\n";
}

Mode M(uint32_t w, uint32_t h, uint32_t num, uint32_t den) {
    Mode m;
    m.width = w;
    m.height = h;
    m.refreshNum = num;
    m.refreshDen = den;
    m.format = 28;
    m.scanline = 1;
    m.scaling = 0;
    return m;
}
}  // namespace

int main() {
    // --- The switch -------------------------------------------------------------------------
    {
        ParseResult r = Parse("");
        Check(r.errors.empty() && r.config.aspect == Aspect::SixteenNineHeight && r.config.lies == kLieAll &&
                  !r.config.swapchain && !r.config.anyCaller && !r.config.size.Valid(),
              "an empty file: 16:9 at the eye's height, every lie, swap chain as the game asks");
        r = Parse("\xEF\xBB\xBF# Notepad's BOM and a comment\r\naspect eye\r\nsize 2688 2880  # fixed\r\n");
        Check(r.errors.empty() && r.config.aspect == Aspect::Eye && Is(r.config.size, 2688, 2880),
              "BOM, CRLF, comments: aspect eye and a fixed size");
        r = Parse("aspect WIDTH\nlies modes metrics\nswapchain\nanycaller\n");
        Check(r.errors.empty() && r.config.aspect == Aspect::Width && r.config.lies == (kLieModes | kLieMetrics) &&
                  r.config.swapchain && r.config.anyCaller,
              "aspect width, two lies, swapchain, anycaller");
        r = Parse("lies none");
        Check(r.errors.empty() && r.config.lies == 0, "lies none");
        r = Parse("aspect 4:3\nsize 100 100\nlies modes none\nzoom 2\nswapchain please\n");
        Check(r.errors.size() == 5 && r.config.aspect == Aspect::SixteenNineHeight && !r.config.size.Valid() &&
                  r.config.lies == kLieAll && !r.config.swapchain,
              "bad words are errors and change nothing");
        Check(r.errors[0].rfind("line 1:", 0) == 0 && r.errors[4].rfind("line 5:", 0) == 0, "errors name their line");
        r = Parse("size 20000 2880\n");
        Check(!r.config.size.Valid() && r.errors.size() == 1, "a size past 16384 is refused");
    }

    // --- The launcher's size ------------------------------------------------------------------
    {
        Config c;
        Check(Is(LauncherSize(c, 2688, 2880, 100), 5120, 2880), "default: 16:9 at the eye's height (5120 x 2880)");
        c.aspect = Aspect::Eye;
        Check(Is(LauncherSize(c, 2688, 2880, 100), 2688, 2880), "aspect eye: the eye's size");
        Check(Is(LauncherSize(c, 2688, 2880, 70), 1880, 2016), "aspect eye at 70%");
        c.aspect = Aspect::Width;
        Check(Is(LauncherSize(c, 2688, 2880, 100), 2688, 1512), "aspect width: as without the switch");
        c.size = {3840, 2160};
        Check(Is(LauncherSize(c, 2688, 2880, 100), 3840, 2160), "a fixed size wins");
    }

    // --- The sizes the mod advertises ---------------------------------------------------------------
    {
        const std::vector<res::Size> sizes = ConfiguredSizes(Utf16Bytes(Graphics(L"5120", L"2880")));
        Check(sizes.size() == 1 && Is(sizes[0], 5120, 2880), "GraphicsConfig.xml: one size (all six the same)");
        std::wstring mixed = Graphics(L"2688", L"2880");
        mixed.replace(mixed.find(L">2688<"), 6, L">1280<");
        const std::vector<res::Size> two = ConfiguredSizes(Utf16Bytes(mixed));
        Check(two.size() == 2 && Is(two[0], 1280, 2880) && Is(two[1], 2688, 2880), "two different sizes, in order");
        Check(ConfiguredSizes(Utf16Bytes(Graphics(L"abc", L"2880"))).empty(), "a value that is not a number: skipped");
        Check(ConfiguredSizes("").empty() && ConfiguredSizes("\x3C").empty(), "no file, or half a UTF-16 unit: nothing");

        Config c;
        Check(Targets(c, sizes).size() == 1 && Is(Targets(c, sizes)[0], 5120, 2880), "targets: the file's");
        c.size = {2688, 2880};
        Check(Targets(c, sizes).size() == 1 && Is(Targets(c, sizes)[0], 2688, 2880), "targets: the switch's size wins");
        Config d;
        Check(Targets(d, {{320, 2880}, {2560, 1440}}).size() == 1, "targets: under 640 wide is dropped");
        Check(Is(Bounds({{2688, 2880}, {5120, 1440}}), 5120, 2880), "bounds: each side's largest");
        Check(!Bounds({}).Valid(), "bounds of nothing: invalid");
        Check(ReadyEventName(1234) == L"Local\\RubiconVR_ready_1234", "the ready event's name");
    }

    // --- Display modes ------------------------------------------------------------------------
    {
        // A 2560 x 1440 monitor at 60/120/144 Hz, plus two smaller sizes (DXGI's order).
        const std::vector<Mode> real = {M(1280, 720, 60, 1),       M(1920, 1080, 60, 1),       M(2560, 1440, 60000, 1001),
                                        M(2560, 1440, 120000, 1000), M(2560, 1440, 143912, 1000)};
        const std::vector<Mode> out = AddModes(real, {{5120, 2880}, {2688, 2880}});
        Check(out.size() == real.size() + 6, "two sizes x the largest size's three refresh rates added");
        bool sorted = true;
        for (size_t i = 1; i < out.size(); ++i) sorted = sorted && !ModeLess(out[i], out[i - 1]);
        Check(sorted, "the list stays sorted by width, height, refresh");
        Check(out[5].width == 2688 && out[5].height == 2880 && out.back().width == 5120 && out.back().height == 2880,
              "2688 x 2880 after 2560 x 1440, 5120 x 2880 last");
        Check(out.back().refreshNum == 143912 && out.back().refreshDen == 1000 && out.back().format == 28 &&
                  out.back().scanline == 1,
              "the added modes copy the native modes' refresh rate, format and scan-line order");
        bool realKept = true;
        for (size_t i = 0; i < 5; ++i) realKept = realKept && out[i].width == real[i].width && Hz(out[i]) == Hz(real[i]);
        Check(realKept, "the real modes are kept, in DXGI's order");
        Check(AddModes(real, {{1920, 1080}}).size() == real.size(), "a size the monitor already has: nothing added");
        Check(AddModes({}, {{5120, 2880}}).empty(), "a format with no modes stays empty");
        const std::vector<Mode> narrow = AddModes(real, {{1440, 2560}});
        Check(narrow.size() == 8 && narrow[1].width == 1440, "a portrait size sorts by width");

        Mode answer = M(2560, 1440, 120000, 1000);
        Check(FixClosest(5120, 2880, {{5120, 2880}}, &answer) && answer.width == 5120 && answer.height == 2880 &&
                  answer.refreshNum == 120000,
              "FindClosestMatchingMode for a target: the target, at DXGI's refresh rate");
        answer = M(2560, 1440, 60, 1);
        Check(!FixClosest(3840, 2160, {{5120, 2880}}, &answer) && answer.width == 2560,
              "for a size we don't advertise: DXGI's answer stands");
        Check(!FixClosest(2560, 1440, {{2560, 1440}}, &answer), "already the size: nothing to fix");
    }

    // --- Desktop and metrics ------------------------------------------------------------------
    {
        const Rect desk{0, 0, 2560, 1440};
        const Rect grown = GrowDesktop(desk, {5120, 2880});
        Check(grown.left == 0 && grown.top == 0 && grown.right == 5120 && grown.bottom == 2880,
              "the desktop grows from its top-left");
        const Rect second = GrowDesktop({2560, -200, 4480, 880}, {2688, 2880});
        Check(second.left == 2560 && second.right == 2560 + 2688 && second.bottom == -200 + 2880,
              "a second monitor's rectangle keeps its origin");
        const Rect bigger = GrowDesktop({0, 0, 7680, 4320}, {5120, 2880});
        Check(bigger.right == 7680 && bigger.bottom == 4320, "never shrunk");

        const res::Size b{5120, 2880};
        Check(GrowMetric(kCxScreen, 2560, 2560, b) == 5120 && GrowMetric(kCyScreen, 1440, 1440, b) == 2880,
              "SM_CXSCREEN / SM_CYSCREEN: the target");
        Check(GrowMetric(kCxMaxTrack, 2576, 2560, b) == 5136 && GrowMetric(kCyFullScreen, 1377, 1440, b) == 2817,
              "frame and work-area metrics keep their margin over the screen");
        Check(GrowMetric(kCxVirtualScreen, 4480, 2560, b) == 5120, "the virtual screen: the target, if larger");
        Check(GrowMetric(kCxVirtualScreen, 7680, 2560, b) == 7680, "never smaller");
        Check(GrowMetric(32 /* SM_CXFRAME */, 8, 2560, b) == 8 && GrowMetric(5 /* SM_CXBORDER */, 1, 2560, b) == 1,
              "other metrics pass through");
        bool w = false;
        Check(ScreenMetric(kCxMaximized, &w) && w && ScreenMetric(kCyVirtualScreen, &w) && !w && !ScreenMetric(2, &w),
              "which metrics are screen sizes, and which side");

        Check(Is(SwapchainSize({{2688, 2880}, {5120, 2880}, {3840, 2160}}), 5120, 2880), "swap chain: the largest by area");
        Check(!SwapchainSize({}).Valid(), "swap chain: none, leave it");
    }

    std::printf("render_size_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
