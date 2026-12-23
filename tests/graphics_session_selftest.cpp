// The player's own graphics settings back after a session (src/launcher/GraphicsSession.h).
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "launcher/GraphicsSession.h"

using namespace rv::gfx;

namespace {

int g_failed = 0, g_checks = 0;
void Check(bool ok, const char* what) {
    ++g_checks;
    if (ok) return;
    ++g_failed;
    std::printf("FAIL: %s\n", what);
}

using Values = std::vector<std::pair<std::wstring, std::wstring>>;

// The game's file as it is on this PC: UTF-16 LE without a BOM, CRLF lines.
std::string File(const Values& values) {
    XmlText x;
    x.encoding = Encoding::Utf16Le;
    x.text = L"<?xml version=\"1.0\" encoding=\"UTF-16\" ?>\r\n<config>\r\n";
    for (const auto& [n, v] : values) x.text += L"<" + n + L">" + v + L"</" + n + L">\r\n";
    x.text += L"</config>\r\n";
    return Encode(x);
}
std::wstring Value(const std::string& file, const wchar_t* name) { return ElementValue(Decode(file).text, name).value_or(L"(none)"); }

const Values kPlayer = {
    {L"ScreenMode", L"FULLSCREEN"}, {L"FpsType", L"Type1"}, {L"VSync", L"ON"},
    {L"Resolution-WindowScreenWidth", L"1920"}, {L"Resolution-WindowScreenHeight", L"1080"},
    {L"Resolution-FullScreenWidth", L"1920"}, {L"Resolution-FullScreenHeight", L"1080"},
    {L"Resolution-BorderlessScreenWidth", L"1920"}, {L"Resolution-BorderlessScreenHeight", L"1080"},
    {L"Auto-detectBestRenderingSettings", L"OFF"}, {L"QualitySetting", L"HIGH"}, {L"TextureQuality", L"HIGH"},
    {L"Antialiasing", L"HIGH"}, {L"SSAO", L"LOW"}, {L"MotionBlur", L"HIGH"}, {L"DepthOfField", L"HIGH"},
};
const Values kOurs = {{L"QualitySetting", L"CUSTOM"}, {L"Antialiasing", L"DISABLE"}, {L"MotionBlur", L"DISABLE"},
                      {L"SSAO", L"LOW"}, {L"VSync", L"OFF"}, {L"FpsType", L"Type3"}};

// A start as the launcher does it: the resolution first, then the values, the ledger before each write.
void Start(std::string& file, std::string& ledger, const Values& ours, rv::res::Size size) {
    const Edit r = SetResolution(file, size);
    Check(r.ok, "the resolution can be set");
    ledger = Record(ledger, file, r.bytes);
    file = r.bytes;
    const ValuesEdit v = SetValues(file, ours);
    Check(v.ok && v.missing.empty(), "the values can be set");
    ledger = Record(ledger, file, v.bytes);
    file = v.bytes;
}

}  // namespace

int main() {
    const std::string player = File(kPlayer);
    const rv::res::Size size{2560, 1440};

    {
        std::string file = player, ledger;
        Start(file, ledger, kOurs, size);
        Check(Value(file, L"Antialiasing") == L"DISABLE" && Value(file, L"ScreenMode") == L"WINDOW" && Value(file, L"Resolution-FullScreenWidth") == L"2560",
              "our values are in");
        const auto lines = ReadLedger(ledger);
        Check(lines.size() == 12, "the ledger: the screen mode, six sizes, five values (SSAO was LOW already)");
        const Back b = PutBack(file, ledger);
        Check(b.ok && b.changed && b.bytes == player && b.put.size() == 12 && b.left.empty(), "after the game: the player's file, byte for byte");
        const Back again = PutBack(b.bytes, ledger);
        Check(again.ok && !again.changed && again.bytes == player, "put back twice: nothing more happens");
    }
    {
        // The launcher was closed before the game: two more starts without a put-back between them.
        std::string file = player, ledger;
        Start(file, ledger, kOurs, size);
        const std::string first = ledger;
        Start(file, ledger, kOurs, size);
        Check(ledger == first, "a second start keeps what the player had");
        Values other = kOurs;
        other[2].second = L"LOW";
        Start(file, ledger, other, {3200, 1800});
        Check(Value(file, L"MotionBlur") == L"LOW" && Value(file, L"Resolution-WindowScreenWidth") == L"3200", "a third with other values");
        Check(PutBack(file, ledger).bytes == player, "... and still the player's file comes back");
        // A value we no longer set stays in the ledger until it is put back.
        Start(file, ledger, {{L"QualitySetting", L"CUSTOM"}}, size);
        Check(PutBack(file, ledger).bytes == player, "a value left out of the next start goes back too");
    }
    {
        // The player changed two of them in the game's own menu, and one we never touched.
        std::string file = player, ledger;
        Start(file, ledger, kOurs, size);
        file = SetValues(file, {{L"Antialiasing", L"LOW"}, {L"VSync", L"ON"}, {L"TextureQuality", L"MAX"}}).bytes;
        const Back b = PutBack(file, ledger);
        Check(b.ok && Value(b.bytes, L"Antialiasing") == L"LOW" && Value(b.bytes, L"TextureQuality") == L"MAX" && b.left.size() == 2,
              "what the player changed stays");
        Check(Value(b.bytes, L"MotionBlur") == L"HIGH" && Value(b.bytes, L"ScreenMode") == L"FULLSCREEN" && Value(b.bytes, L"FpsType") == L"Type1",
              "the rest goes back");
        // The same, but the launcher missed the game's end: the next start takes the player's new values as theirs.
        std::string next = file, nextLedger = ledger;
        Start(next, nextLedger, kOurs, size);
        const Back n = PutBack(next, nextLedger);
        Check(Value(next, L"Antialiasing") == L"DISABLE" && Value(n.bytes, L"Antialiasing") == L"LOW" && Value(n.bytes, L"MotionBlur") == L"HIGH" &&
                  Value(n.bytes, L"TextureQuality") == L"MAX",
              "a change of the player's before the next start is what comes back");
    }
    {
        // Our word is what the player had: nothing to put back.
        const std::string same = SetValues(player, kOurs).bytes;
        Check(Record("", same, SetValues(same, kOurs).bytes).empty(), "nothing changed: no ledger");
        std::string file = player, ledger;
        Start(file, ledger, kOurs, size);
        Check(Record(ledger, file, player).empty(), "the player's own values written again: no ledger left");
    }
    {
        const Values odd = {{L"A", L"50% \u00e9\t"}, {L"B", L"1"}};
        const std::string a = File(odd), b = SetValues(a, {{L"A", L"x"}, {L"B", L"2"}}).bytes;
        const std::string ledger = Record("", a, b);
        bool ascii = true;
        for (const char c : ledger) ascii = ascii && static_cast<unsigned char>(c) < 0x80;
        Check(ascii && PutBack(b, ledger).bytes == a, "any character survives the ledger");
        Check(ReadLedger(ledger).size() == 2 && ReadLedger(ledger.substr(0, ledger.size() - 1)).size() == 1, "a line cut short is not used");
        std::string crlf;
        for (const char c : ledger) crlf += c == '\n' ? std::string("\r\n") : std::string(1, c);
        Check(PutBack(b, crlf).bytes == a, "Windows line ends");
        Check(ReadLedger("A\nA\tb\nA\tb\tc\td\n\tb\tc\nA\t%00G0\tc\nA\t%00\tc\n").empty(), "lines that are not whole are left out");
        const auto twice = ReadLedger("A\t1\t2\nA\t3\t2\n");
        Check(twice.size() == 1 && twice[0].was == L"1", "a name twice: the first counts");
        Check(PutBack(b, "A\t<x>\tx\n").bytes == b, "a value that would break the file is not written");
    }
    {
        const Back a = PutBack("", "A\t1\t2\n"), b = PutBack("not a settings file", "A\t1\t2\n"), c = PutBack(player + "x", "A\t1\t2\n");
        Check(!a.ok && !b.ok && !c.ok && !a.changed && !a.why.empty(), "not the game's file: nothing to write");
        const Back d = PutBack(player, "");
        Check(d.ok && !d.changed && d.put.empty(), "no ledger: nothing to do");
        Check(PutBack(player, "Gone\t1\t2\n").left.size() == 1, "an element the game no longer has is left out");
    }
    std::printf("%s: %d of %d checks passed\n", g_failed ? "FAILED" : "ok", g_checks - g_failed, g_checks);
    return g_failed ? 1 : 0;
}
