#pragma once

// What the launcher finds out about the PC, for the System page and for a report a player can paste into an issue: the
// graphics card and its driver, Windows, programs that draw over games. Finding it is SystemInfoWin.cpp's; no
// Windows code here (tests/preflight_selftest.cpp).
//
// The card, driver and program parts are adapted from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author),
// src/launcher/SystemInfo.h at commit b6a942f47.

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rv::sysinfo {

struct Gpu {
    std::wstring name;    // "AMD Radeon RX 9070 XT"
    std::wstring driver;  // "32.0.21025.1024"
    uint64_t memory = 0;
};

// NVIDIA's own number out of Windows' one: 32.0.15.6614 is 566.14. Empty when it does not read as one.
inline std::wstring NvidiaNumber(const std::wstring& driver) {
    std::wstring part[4];
    size_t at = 0;
    for (wchar_t c : driver) {
        if (c == L'.') {
            if (++at > 3) return {};
        } else if (c < L'0' || c > L'9') {
            return {};
        } else {
            part[at] += c;
        }
    }
    if (at != 3 || part[2].empty() || part[3].empty() || part[3].size() > 4) return {};
    const std::wstring digits = part[2].substr(part[2].size() - 1) + std::wstring(4 - part[3].size(), L'0') + part[3];
    return digits.substr(0, 3) + L"." + digits.substr(3);
}

inline std::wstring GpuLine(const Gpu& g) {
    std::wstring line = g.name.empty() ? L"unknown" : g.name;
    if (g.memory) line += L", " + std::to_wstring((g.memory + (1ull << 29)) >> 30) + L" GB";
    if (!g.driver.empty()) {
        line += L", driver " + g.driver;
        const std::wstring n = NvidiaNumber(g.driver);
        if (g.name.find(L"NVIDIA") != std::wstring::npos && !n.empty()) line += L" (" + n + L")";
    }
    return line;
}

// "Windows 11 25H2 (build 26200)". Windows 11 still calls itself 10 inside; the build tells.
inline std::wstring WindowsLine(unsigned build, const std::wstring& display) {
    return std::wstring(build >= 22000 ? L"Windows 11" : L"Windows 10") + (display.empty() ? L"" : L" " + display) + L" (build " + std::to_wstring(build) + L")";
}

// --- Programs that draw over games ---------------------------------------------------------------------

struct Known {
    const wchar_t* exe;   // lower case
    const wchar_t* name;  // for the player
};
inline constexpr Known kOverlays[] = {
    {L"rtss.exe", L"RivaTuner Statistics Server"}, {L"msiafterburner.exe", L"MSI Afterburner"}, {L"precisionx_x64.exe", L"EVGA Precision X1"},
    {L"precisionx1.exe", L"EVGA Precision X1"},    {L"razercortex.exe", L"Razer Cortex"},       {L"fpsmonitor.exe", L"FPS Monitor"},
    {L"overwolf.exe", L"Overwolf"},                {L"frameview.exe", L"NVIDIA FrameView"},     {L"capframex.exe", L"CapFrameX"},
    {L"medal.exe", L"Medal"},                      {L"bandicam.exe", L"Bandicam"},              {L"dxtory.exe", L"Dxtory"},
    {L"action_x64.exe", L"Mirillis Action!"},      {L"playclaw.exe", L"PlayClaw"},              {L"xsplit.core.exe", L"XSplit"},
};

inline std::wstring LowerPath(std::wstring s) {
    for (wchar_t& c : s) c = c == L'/' ? L'\\' : c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c - L'A' + L'a') : c;
    return s;
}

// The names of the known ones among the running programs, each once, in the table's order.
inline std::vector<std::wstring> Overlays(const std::vector<std::wstring>& running) {
    std::vector<std::wstring> found;
    for (const Known& k : kOverlays) {
        bool there = false, listed = false;
        for (const std::wstring& exe : running) there = there || LowerPath(exe) == k.exe;
        for (const std::wstring& f : found) listed = listed || f == k.name;
        if (there && !listed) found.push_back(k.name);
    }
    return found;
}

// --- The report ---------------------------------------------------------------------------------------------

// `text` without the player's name in a path: "C:\Users\name\x" -> "%USERPROFILE%\x". `profile` has no slash at its end.
inline std::wstring WithoutName(std::wstring text, const std::wstring& profile) {
    if (profile.size() < 4) return text;
    const std::wstring find = LowerPath(profile);
    constexpr std::wstring_view put = L"%USERPROFILE%";
    for (size_t at = LowerPath(text).find(find); at != std::wstring::npos; at = LowerPath(text).find(find, at)) {
        const size_t end = at + find.size();
        const bool longer = end < text.size() && std::wstring_view(L"\\/\"' \r\n\t,;)").find(text[end]) == std::wstring_view::npos;
        if (longer) {  // another name that begins the same
            at = end;
            continue;
        }
        text.replace(at, find.size(), put);
        at += put.size();
    }
    return text;
}

using Lines = std::vector<std::pair<std::wstring, std::wstring>>;  // "Graphics card" and its line

inline std::wstring Report(const Lines& lines, const std::wstring& profile) {
    std::wstring out;
    for (const auto& [name, text] : lines) out += name + L": " + text + L"\r\n";
    return WithoutName(std::move(out), profile);
}

}  // namespace rv::sysinfo
