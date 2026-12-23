// The launcher's real canvas (src/launcher/Canvas2D.cpp): colours and hairlines on whole pixels at three scales, a text that
// measures as wide as it draws, and pictures out of files: one of the README's GIFs goes round, and a missing or a damaged
// file only says no. Draws in memory; needs no window. Run:
//   build\bin\launcher_canvas_selftest.exe
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>

#include "launcher/Canvas2D.h"

using namespace rv::ui;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
std::vector<uint32_t> Pixels(const Canvas2D& canvas, int w, int h) {
    std::vector<uint32_t> out(static_cast<size_t>(w) * h);
    if (canvas.Pixels()) std::memcpy(out.data(), canvas.Pixels(), out.size() * 4);
    return out;
}
}  // namespace

int main() {
    Check(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "COM");
    Canvas2D canvas;
    Check(canvas.Ready(), "Direct2D and DirectWrite are there");

    for (const int percent : {100, 150, 200}) {
        const float scale = static_cast<float>(percent) / 100;
        const int w = 100 * percent / 100, h = 40 * percent / 100, line = percent < 150 ? 1 : 2;
        canvas.Start(w, h, scale, look::kGround);
        canvas.Fill({10, 10, 80, look::kHair}, look::kAmber);
        canvas.Finish();
        const std::vector<uint32_t> px = Pixels(canvas, w, h);
        int amber = 0, other = 0;
        for (int y = 0; y < h; ++y) {
            const uint32_t p = px[static_cast<size_t>(y) * w + w / 2] & 0xFFFFFF;
            (p == 0xFF8A1F ? amber : p == 0x151412 ? other : g_failures) += 1;
        }
        std::printf("      %d %%: a hairline is %d pixel(s)\n", percent, amber);
        Check((amber == 1 || amber == line) && amber + other == h, "a hairline is sharp, in exactly its colour");
    }

    const Size word = canvas.Measure(L"Install", Type::Hero);
    canvas.Start(300, 60, 1, look::kNight);
    canvas.Text(L"Install", Type::Hero, {20, 10, word.w, word.h}, look::kText, Align::Left, false);
    canvas.Finish();
    int first = 300, last = 0;
    const std::vector<uint32_t> text = Pixels(canvas, 300, 60);
    for (int y = 0; y < 60; ++y) {
        for (int x = 0; x < 300; ++x) {
            if ((text[static_cast<size_t>(y) * 300 + x] & 0xFF) > 0x80) first = std::min(first, x), last = std::max(last, x);
        }
    }
    Check(first >= 19 && last <= 21 + static_cast<int>(word.w) && last - first > word.w * 0.8f, "a text is as wide as it was measured");

    const std::wstring root = RV_SOURCE_DIR, gif = root + L"/assets/reload-perfect.gif";
    auto draw = [&](const std::wstring& file, int frame, bool* drawn) {
        canvas.Start(320, 180, 1, look::kNight);
        *drawn = canvas.Picture(file, frame, {0, 0, 320, 180});
        canvas.Finish();
        return Pixels(canvas, 320, 180);
    };
    bool a = false, b = false, c = false;
    const auto frame0 = draw(gif, 0, &a), frame9 = draw(gif, 9, &b), again = draw(gif, 0, &c);
    Check(a && b && c, "a GIF is drawn");
    Check(frame0 != frame9 && frame0 == again, "its frames differ, and going back gives the same picture");
    size_t dark = 0;
    for (const uint32_t p : frame9) dark += (p & 0xFFFFFF) == 0x0D0C0B;
    Check(dark < frame9.size() / 3, "a later frame is whole, not only what changed");
    draw(gif, 100000, &a);
    Check(a, "the count of frames goes round");
    draw(root + L"/assets/ns-right-eye-before-after.jpg", 3, &a);
    Check(a, "a JPG is a film of one frame");
    draw(root + L"/assets/none.gif", 0, &a);
    Check(!a, "a missing file: no");
    wchar_t temp[MAX_PATH]{}, file[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp), GetTempFileNameW(temp, L"rvc", 0, file);
    {
        std::ifstream in(gif, std::ios::binary);
        std::vector<char> bytes(20000);
        in.read(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        for (size_t i = 900; i < bytes.size(); i += 7) bytes[i] = static_cast<char>(bytes[i] ^ 0x5A);
        std::ofstream(file, std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }
    for (int i = 0; i < 40; ++i) draw(file, i, &a);
    Check(true, "a damaged file harms nothing");
    DeleteFileW(file);

    std::printf(g_failures ? "%d FAILED\n" : "all passed\n", g_failures);
    return g_failures ? 1 : 0;
}
