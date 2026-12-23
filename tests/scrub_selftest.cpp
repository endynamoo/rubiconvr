// What is private is taken out of a report (src/launcher/Scrub.h): planted values, and what must stay. Run:
//   build\bin\scrub_selftest.exe
#include <cstdio>
#include <string>

#include "launcher/Scrub.h"

namespace {
int g_failures = 0;
const rv::scrub::Scrubber* g_scrubber = nullptr;

void Is(const char* in, const char* want) {
    const std::string got = g_scrubber->Clean(in);
    const bool ok = got == want;
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", want);
    if (!ok) {
        std::printf("      in:  %s\n      got: %s\n", in, got.c_str());
        ++g_failures;
    }
}
void Gone(const char* in, const char* secret) {
    const std::string got = g_scrubber->Clean(in);
    const bool ok = got.find(secret) == std::string::npos;
    std::printf("%s: \"%s\" is gone: %s\n", ok ? "ok  " : "FAIL", secret, got.c_str());
    if (!ok) ++g_failures;
}
}  // namespace

int main() {
    rv::scrub::Scrubber s;
    g_scrubber = &s;
    s.Folder("C:\\Users\\annka", "<profile>");
    s.Folder("C:\\Users\\annka\\AppData\\Local\\RubiconVR\\", "<data>");
    s.Folder("E:\\Anna Karin's Spiele\\Steam\\steamapps\\common\\AC6\\Game\\", "<game>");
    s.Folder("E:\\Anna Karin's Spiele\\Steam", "<steam>");
    s.Name("annka", "<user>");
    s.Name("KELLER-PC", "<pc>");
    s.Name("Bo", "<user>");
    s.Name("J\xC3\xB6rg", "<user>");  // UTF-8
    s.Name("J\xF6rg", "<user>");      // the same in code page 1252
    s.Name("steam", "<user>");       // a word of ours
    s.Name("RavenFan77", "<steam name>");
    s.Keep("1.9.0.0");

    Is("find: C:\\Users\\annka\\AppData\\Local\\RubiconVR\\launcher.ini", "find: <data>\\launcher.ini");
    Is("c:/users/ANNKA/Desktop/x.txt", "<profile>/Desktop/x.txt");
    Is("json \"C:\\\\Users\\\\annka\\\\x\"", "json \"<profile>\\\\x\"");
    Is("game \"E:\\Anna Karin's Spiele\\Steam\\steamapps\\common\\AC6\\Game\\armoredcore6.exe\" found", "game \"<game>\\armoredcore6.exe\" found");
    Is("find: Steam at e:/anna karin's spiele/steam/, 900 bytes", "find: Steam at <steam>/, 900 bytes");
    Gone("find: library D:\\Annas Kram\\More Games\\Steam has app 1888160", "Kram");
    Gone("find: library D:\\Annas Kram has app 1888160", "Kram");
    Gone("load \\\\NAS-KELLER\\anna\\mods\\x.dll", "anna");
    Is("load F:\\Privat\\tools\\RTSSHooks64.dll (hook)", "load F:\\...\\RTSSHooks64.dll (hook)");
    Is("C:\\Windows\\System32\\dxgi.dll and C:\\Program Files (x86)\\Steam\\steam.exe", "C:\\Windows\\System32\\dxgi.dll and C:\\Program Files (x86)\\Steam\\steam.exe");
    Is("from E:\\Data\\x to D:\\Anna\\VR\\y", "from E:\\...D:\\...");  // two unknown paths in one line
    Gone("from E:\\Data\\x to D:\\Anna\\VR\\y", "Anna");
    Is("Users\\someone\\x", "Users\\<user>\\x");
    Is("D:\\ is full", "D:\\ is full");
    Is("on keller-pc, by annka", "on <pc>, by <user>");
    Is("annkas Quest 3", "<user>s Quest 3");
    Is("Bo's headset, about the body", "<user>'s headset, about the body");
    Is("J\xC3\xB6rg and J\xF6rg", "<user> and <user>");
    Is("xr: Steam is running", "xr: Steam is running");
    Is("persona RavenFan77", "persona <steam name>");
    Is("save 76561198012345678/AC60000.sl2", "save <steam id>/AC60000.sl2");
    Is("id [U:1:52079950] STEAM_0:0:26039975 0x011000010310AB4E", "id <steam id> <steam id> 0x<steam id>");
    Is("S-1-5-21-761119914-3301289188-1906839943-1001 x", "<account id> x");
    Is("server 192.168.1.20:9943, 10.0.0.7.", "server <address>:9943, <address>.");
    Is("fe80::1c2d:3e4f%12 and 2001:0db8:85a3:0000:0000:8a2e:0370:7334", "<address> and <address>");
    Is("mac 0A:1b:2C:3d:4E:5f or 0A-1B-2C-3D-4E-5F", "mac <address> or <address>");
    Is("mail raven.fan+vr@example.co.uk now", "mail <e-mail> now");
    // What must stay readable.
    Is("[18:58:17.499] loader: host armoredcore6.exe, file version 1.9.0.0, process 69700", "[18:58:17.499] loader: host armoredcore6.exe, file version 1.9.0.0, process 69700");
    Is("game 1.9.0.0, driver 32.0.13031.3015, other version 1.55.0.0", "game 1.9.0.0, driver 32.0.13031.3015, other version 1.55.0.0");
    Is("bridge: CSCamera OK at +0x4E09E80; fence 00000000629AC020: 0.0/s; pos=(1012.585,40.784,-1062.010)", "bridge: CSCamera OK at +0x4E09E80; fence 00000000629AC020: 0.0/s; pos=(1012.585,40.784,-1062.010)");
    Is("adapter LUID 0000000000012345; https://github.com/endynamoo/rubiconvr", "adapter LUID 0000000000012345; https://github.com/endynamoo/rubiconvr");
    Is("rv::xrscreen::Start 2688x2880", "rv::xrscreen::Start 2688x2880");
    Is("", "");

    std::printf("scrub_selftest: %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
