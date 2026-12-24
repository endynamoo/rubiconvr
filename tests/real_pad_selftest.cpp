// A real gamepad for those who play without motion controls (src/input/RealPad.cpp), with a made-up one: only while launcher.ini says so, found in any
// slot, and never a button that stays down. Run: build\bin\real_pad_selftest.exe
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <fstream>
#include <string>

#include "input/RealPad.h"

using namespace rv;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

std::atomic<int> g_slot{-1};  // where the made-up pad is; -1: unplugged
std::atomic<int> g_asked{0};
std::atomic<bool> g_still{false};  // another pad in slot 0 that lies still, as headset software has one
bool Read(unsigned slot, padmap::XPad* out) {
    ++g_asked;
    if (slot == 0 && g_still) return *out = {}, true;
    if (static_cast<int>(slot) != g_slot.load()) return false;
    out->buttons = padmap::kA;
    out->rightTrigger = 255;
    out->lx = 20000;
    return true;
}

template <class F>
bool Soon(F&& f, int ms) {
    for (int t = 0; t < ms; t += 10) {
        if (f()) return true;
        Sleep(10);
    }
    return f();
}
bool Down() { return realpad::Now().buttons == padmap::kA && realpad::Now().rightTrigger == 255 && realpad::Now().lx == 20000; }
bool Rests() { return padmap::IsNeutral(realpad::Now()); }

void Write(const std::wstring& path, const std::string& text) { std::ofstream(path, std::ios::binary | std::ios::trunc) << text; }
}  // namespace

int main() {
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::wstring root = std::wstring(temp) + L"rv pad " + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()), dir = root + L"\\RubiconVR",
                       ini = dir + L"\\launcher.ini";
    if (!CreateDirectoryW(root.c_str(), nullptr) || !CreateDirectoryW(dir.c_str(), nullptr)) return std::printf("FAIL: the made-up folder\n"), 1;
    SetEnvironmentVariableW(L"LOCALAPPDATA", root.c_str());  // before the first look at launcher.ini

    g_slot = 0;
    realpad::Start(&Read);
    Sleep(700);
    Check(!realpad::Off() && Rests() && g_asked == 0, "with motion controls no pad is even asked for");
    Write(ini, "scale=100\r\nmotion.mode=off\r\n");
    Check(Soon([] { return realpad::Off() && Down(); }, 3000), "motion controls off while it runs: the pad is there");
    const int before = g_asked;
    Sleep(500);
    Check(g_asked - before >= 25, "... and read often");
    g_slot = -1;
    Check(Soon(Rests, 1000), "unplugged with a button down: at rest");
    g_slot = 2;
    Check(Soon(Down, 3000), "plugged in again, in another slot: found");
    g_still = true;
    Sleep(1300);
    Check(Down(), "another pad in the first slot that lies still: the player's goes on");
    g_slot = -1;
    Check(Soon(Rests, 1000), "... the player's unplugged: at rest");
    g_slot = 1;
    Check(Soon(Down, 3000), "... and found again behind the still one");
    g_still = false;
    Write(ini, "scale=100\r\n");
    Check(Soon([] { return !realpad::Off() && Rests(); }, 3000), "motion controls again with a button down: at rest");
    Write(ini, "motion.mode=off\r\n");
    Check(Soon(Down, 3000), "and back");
    realpad::Stop();
    Check(Rests(), "stopped: at rest");
    DeleteFileW(ini.c_str());
    Check(RemoveDirectoryW(dir.c_str()) && RemoveDirectoryW(root.c_str()), "nothing is left behind");
    std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures ? 1 : 0;
}
