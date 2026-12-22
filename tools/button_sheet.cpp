// The contact sheet of the VR controllers' buttons (src/ui/ButtonArt.h, docs/BUTTONS.md): contact.html and its PNGs into the folder named
// on the command line, which must exist. Not part of the mod; build\bin\button_sheet.exe <folder>.
#include <cstdio>
#include <string>
#include <vector>

#include "nstereo/PngWrite.h"
#include "ui/ButtonArt.h"

using namespace rv::buttonart;

namespace {
struct Said {
    Button button;
    const char* name;
    const char* play;  // what it does in play; "": not used there
    const char* menu;
};
constexpr Said kSaid[] = {
    {Button::A, "A", "Jump, rise", "OK"},
    {Button::B, "B", "Boost on or off", "Back"},
    {Button::X, "X", "Quick boost: the dodge", "as the menu says"},
    {Button::Y, "Y", "Access; shift control", "as the menu says"},
    {Button::LB, "LB", "Left shoulder weapon", "Tab to the left"},
    {Button::RB, "RB", "Right shoulder weapon", "Tab to the right"},
    {Button::LT, "LT", "Left arm weapon", "as the menu says"},
    {Button::RT, "RT", "Right arm weapon", "as the menu says"},
    {Button::L3, "L3", "Assault boost", "as the menu says"},
    {Button::R3, "R3", "Target assist", "as the menu says"},
    {Button::LStick, "Left stick", "Move", "Choose"},
    {Button::LUp, "Left stick up", "Move", "Choose"},
    {Button::LDown, "Left stick down", "Move", "Choose"},
    {Button::LLeft, "Left stick left", "Move", "Choose"},
    {Button::LRight, "Left stick right", "Move", "Choose"},
    {Button::LUpDown, "Left stick up, down", "Move", "Choose"},
    {Button::LLeftRight, "Left stick left, right", "Move", "Choose"},
    {Button::RStick, "Right stick", "Turn, look", "Turn the AC"},
    {Button::RUp, "Right stick up", "Look", "Scroll"},
    {Button::RDown, "Right stick down", "Look", "Scroll"},
    {Button::RLeft, "Right stick left", "Turn", ""},
    {Button::RRight, "Right stick right", "Turn", ""},
    {Button::RUpDown, "Right stick up, down", "Look", "Scroll"},
    {Button::RLeftRight, "Right stick left, right", "Turn", ""},
    {Button::DPad, "D-pad", "", "Choose"},
    {Button::DUp, "D-pad up", "Repair kit", "Choose"},
    {Button::DDown, "D-pad down", "Scan", "Choose"},
    {Button::DLeft, "D-pad left", "Drop a weapon (with a trigger or shoulder button)", "Choose"},
    {Button::DRight, "D-pad right", "", "Choose"},
    {Button::DUpDown, "D-pad up, down", "", "Choose"},
    {Button::DLeftRight, "D-pad left, right", "", "Choose"},
    {Button::Menu, "Menu", "Menu", "Menu"},
    {Button::View, "View", "", "as the menu says"},
};
constexpr int kSizes[] = {24, 32, 48, 96};

bool Write(const std::string& path, const std::string& bytes) {
    std::FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "wb") || !f) return false;
    const bool ok = std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
    return std::fclose(f) == 0 && ok;
}

// One strip: every picture of one context and family at one size over a ground, each in a cell with a few pixels of ground around.
bool Strip(const std::string& path, Context c, Family f, int size, int scale, bool bright) {
    constexpr int kGap = 6, kAcross = 11;
    std::vector<Button> all;
    for (const Said& s : kSaid)
        if (PressFor(s.button, c).bound) all.push_back(s.button);
    const int cell = size + kGap, down = (static_cast<int>(all.size()) + kAcross - 1) / kAcross;
    const int w = kAcross * cell + kGap, h = down * cell + kGap;
    std::vector<uint8_t> out(static_cast<size_t>(w * h) * 4);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            // Not one even tone: the sky is brighter at the top, the dark ground has a little in it.
            const float t = static_cast<float>(y) / static_cast<float>(h);
            const float g[3] = {bright ? 236 - 40 * t : 22 + 14 * t, bright ? 230 - 52 * t : 26 + 16 * t, bright ? 214 - 60 * t : 32 + 18 * t};
            for (int k = 0; k < 3; ++k) out[static_cast<size_t>(y * w + x) * 4 + static_cast<size_t>(k)] = static_cast<uint8_t>(g[k]);
        }
    std::vector<uint8_t> one(static_cast<size_t>(size * size) * 4);
    for (size_t i = 0; i < all.size(); ++i) {
        if (!Render(all[i], c, f, size, size, one.data(), static_cast<size_t>(size) * 4)) return false;
        const int x0 = kGap + static_cast<int>(i) % kAcross * cell, y0 = kGap + static_cast<int>(i) / kAcross * cell;
        for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x) {
                const uint8_t* p = &one[static_cast<size_t>(y * size + x) * 4];
                uint8_t* q = &out[static_cast<size_t>((y0 + y) * w + x0 + x) * 4];
                for (int k = 0; k < 3; ++k) q[k] = static_cast<uint8_t>((p[k] * p[3] + q[k] * (255 - p[3])) / 255);
            }
    }
    const auto W = static_cast<uint32_t>(w * scale), H = static_cast<uint32_t>(h * scale);
    std::vector<uint8_t> row(static_cast<size_t>(W) * 4);
    return Write(path, rv::nstereo::EncodePng(W, H, [&](uint32_t y) {
        for (uint32_t x = 0; x < W; ++x) std::memcpy(&row[x * 4], &out[(static_cast<size_t>(y) / static_cast<size_t>(scale) * static_cast<size_t>(w) + x / static_cast<uint32_t>(scale)) * 4], 4);
        return row.data();
    }));
}

// One picture on the page's own dark ground, for the table.
bool Single(const std::string& path, Button b, Context c, Family f, int size) {
    std::vector<uint8_t> one(static_cast<size_t>(size * size) * 4);
    if (!Render(b, c, f, size, size, one.data(), static_cast<size_t>(size) * 4)) return false;
    constexpr int kGround[3] = {0x16, 0x1a, 0x20};
    for (size_t i = 0; i < one.size(); i += 4)
        for (size_t k = 0; k < 3; ++k) one[i + k] = static_cast<uint8_t>((one[i + k] * one[i + 3] + kGround[k] * (255 - one[i + 3])) / 255);
    const auto n = static_cast<uint32_t>(size);
    return Write(path, rv::nstereo::EncodePng(n, n, [&](uint32_t y) { return &one[static_cast<size_t>(y) * n * 4]; }));
}
}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::printf("button_sheet <folder>: contact.html and its pictures into it\n");
        return 2;
    }
    const std::string dir = std::string(argv[1]) + "/";
    std::string html =
        "<!doctype html><html lang=\"en\"><meta charset=\"utf-8\"><title>Rubicon Eyes: the VR buttons</title><style>"
        "body{background:#161a20;color:#e6e6e6;font:16px/1.45 'Segoe UI',sans-serif;margin:32px auto;max-width:1240px;padding:0 20px}"
        "h1{font-size:26px;margin:0 0 6px}h2{font-size:20px;margin:36px 0 8px}h3{font-size:15px;margin:18px 0 6px;color:#aab4c0;font-weight:600}"
        "table{border-collapse:collapse;width:100%}td,th{border-bottom:1px solid #303844;padding:6px 10px;text-align:left}th{color:#aab4c0;font-weight:600}"
        "td img{display:block}img{image-rendering:pixelated}.none{color:#ff9d5c}.strip{display:block;margin:0 0 10px;max-width:100%}p{max-width:900px}</style>"
        "<h1>The VR buttons in place of the Xbox ones</h1><p>Drawn by the mod itself. White lines; what you press is filled; L or R is the hand. The first "
        "table is what you see for each of the game's buttons. Below it, every picture at 24, 32, 48 and 96 pixels, on dark and on bright ground.</p>";
    bool ok = true;
    int files = 0;
    auto single = [&](Button b, Context c, Family f) -> std::string {
        if (!PressFor(b, c).bound) return "<span class=\"none\">no button for it yet</span>";
        const std::string name = "one_" + std::to_string(static_cast<int>(b)) + (c == Context::Play ? "_play_" : "_menu_") + FamilyName(f) + ".png";
        ok = Single(dir + name, b, c, f, 48) && ok;
        ++files;
        return "<img width=\"48\" height=\"48\" src=\"" + name + "\" alt=\"\">";
    };
    html += "<h2>What you see for each of the game's buttons</h2><table><tr><th>The game's button</th><th>In play it is</th><th>Quest (Touch)</th><th>Index</th><th>In a menu it is</th><th>Quest (Touch)</th><th>Index</th></tr>";
    for (const Said& s : kSaid) {
        html += std::string("<tr><td>") + s.name + "</td><td>" + s.play + "</td>";
        for (const Context c : {Context::Play, Context::Menu}) {
            if (c == Context::Menu) html += std::string("<td>") + s.menu + "</td>";
            for (const Family f : {Family::Touch, Family::Index}) html += "<td>" + single(s.button, c, f) + "</td>";
        }
        html += "</tr>\n";
    }
    html += "</table>";
    for (const Family f : {Family::Touch, Family::Index}) {
        for (const Context c : {Context::Play, Context::Menu}) {
            html += std::string("<h2>") + (f == Family::Index ? "Index" : "Quest (Touch)") + (c == Context::Play ? ", in play" : ", in a menu") + "</h2>";
            for (const int size : kSizes) {
                html += "<h3>" + std::to_string(size) + " pixels</h3>";
                for (const bool bright : {false, true}) {
                    const std::string name = std::string("all_") + FamilyName(f) + (c == Context::Play ? "_play_" : "_menu_") + std::to_string(size) + (bright ? "_bright.png" : "_dark.png");
                    ok = Strip(dir + name, c, f, size, 1, bright) && ok;
                    ++files;
                    html += "<img class=\"strip\" src=\"" + name + "\" alt=\"\">";
                }
            }
        }
    }
    html += "</html>\n";
    ok = Write(dir + "contact.html", html) && ok;
    std::printf("%s: %d pictures and contact.html in %s\n", ok ? "written" : "FAILED", files, argv[1]);
    return ok ? 0 : 1;
}
