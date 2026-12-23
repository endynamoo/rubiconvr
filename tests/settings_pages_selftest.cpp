// The player's pages without a window (src/launcher/SettingsPages.h, ControlsPage.h): each setting is pressed by its name and lands in
// launcher.ini, Default takes it out again, nothing is cut off in a small, a normal or a wide window, one word stands on each button, and
// the Controls page says for each button what the mod's own mapping gives the game. Run:
//   build\bin\settings_pages_selftest.exe
#include <cstdio>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "launcher/ControlsPage.h"
#include "launcher/SettingsPages.h"

using namespace rv::ui;
namespace set = rv::settings;
namespace art = rv::buttonart;

namespace {
int g_failures = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}
std::string Narrow(std::wstring_view w) {
    std::string s;
    for (const wchar_t c : w) s += c < 128 ? static_cast<char>(c) : '?';
    return s;
}

struct FakeHost : Host {
    std::vector<std::function<void()>> jobs, dones;
    std::wstring said, went;
    std::vector<Question> asked;
    Places places{L"C:\\mod\\", L"C:\\game\\", L"C:\\data\\"};
    bool picture = false, running = false;
    void Redraw() override {}
    void Work(std::function<void()> job, std::function<void()> done) override { jobs.push_back(std::move(job)), dones.push_back(std::move(done)); }
    void Ask(Question q) override { asked.push_back(std::move(q)); }
    void Say(std::wstring line) override { said = std::move(line); }
    void Go(std::wstring_view page) override { went = page; }
    void Close() override {}
    void KeepOpen(std::wstring) override {}
    const Places& Where() const override { return places; }
    void FindAgain() override {}
    bool GameRunning() override { return running; }
    bool Open(const std::wstring&) override { return true; }
    bool Copy(const std::wstring&) override { return true; }
    std::wstring PickFolder(const std::wstring&) override { return {}; }
    void Log(const std::string&) override {}
    bool Picture() const override { return picture; }
};

struct Bench {
    FakeHost host;
    std::string ini = "; mine\r\nupdate_check=on\r\n";
    set::Parts parts;
    bool writable = true;
    int writes = 0, scale = 100;
    Kit kit;
    PlainCanvas canvas;
    std::unique_ptr<Page> page;

    SettingsDesk Desk() {
        return {[this](set::Parts* p, std::string* i) { *p = parts, *i = ini; },
                [this](const std::function<std::string(std::string)>& f) {
                    if (!writable) return false;
                    ini = f(ini);
                    ++writes;
                    return true;
                }};
    }
    Kit::Show Show(float w) {
        return [this, w](Kit& k) {
            k.Begin(L"page", {0, 0, w, 600}, true, 40, 34, 760);
            page->Show(k);
            k.End();
        };
    }
    bool Press(std::wstring_view name) { return kit.Press(canvas, {804, 600}, name, Show(804)); }
    void Tidy(const std::string& what) {
        for (const float w : {524.0f, 804.0f, 1600.0f}) {  // the window without its side bar: the least, the first, a wide one
            kit.Run(canvas, {w, 600}, Kit::Pass::Draw, {}, Show(w));
            Check(kit.cut().empty(), what + ", " + std::to_string(static_cast<int>(w)) + " wide: nothing is cut off" + (kit.cut().empty() ? "" : ": " + Narrow(kit.cut()[0])));
            for (const std::wstring& b : kit.buttons()) Check(b.find(L' ') == std::wstring::npos, what + ": one word: " + Narrow(b));
        }
    }
};
const std::string kMine = "; mine\r\nupdate_check=on\r\n";

void Combat() {
    Bench b;
    b.page = std::make_unique<CombatPage>(b.host, b.Desk());
    b.page->Open();
    b.Tidy("Combat");
    Check(b.writes == 0, "looking at a page writes nothing");
    Check(b.Press(L"Reload") && b.ini == kMine + "reload.mode=off\r\n", "Reload to Auto: one line in launcher.ini");
    Check(!b.Press(L"Volume"), "... and the reload's loudness cannot be moved");
    b.Tidy("Combat with Auto");
    Check(b.Press(L"Reload") && b.ini == kMine, "back to Hands: no line stays");
    Check(b.Press(L"Sword") && b.Press(L"Holsters") && b.Press(L"Line") && b.ini == kMine + "sword.mode=off\r\nholsters.mode=off\r\naim_dots.mode=off\r\n",
          "the sword by the button, no holsters, no line");
    Check(b.Press(L"Default") && b.ini == kMine && !b.host.said.empty(), "Default: all of this page's lines are gone, and it says so");
    b.writable = false;
    b.host.said.clear();
    Check(b.Press(L"Reload") && b.ini == kMine && b.host.said.find(L"could not") != std::wstring::npos, "a folder that takes no file: it says so");
    b.host.said.clear();
    b.kit.Run(b.canvas, {804, 600}, Kit::Pass::Draw, {}, b.Show(804));
    Check(b.Press(L"Volume") && b.host.said.empty(), "... and the page still shows Hands: that is what is so");
    b.writable = true;
    b.parts[L"rubiconvr_reload.txt"] = {{false, true}, ""};
    b.parts[L"rubiconvr_sword.txt"] = {{true, false}, "hits on\n"};
    b.page->Open();
    Check(!b.Press(L"Reload") && b.Press(L"Sword") && b.ini == kMine + "sword.mode=off\r\n", "switched off by a .off name: not to be pressed; a file by hand: chosen over it");
    b.Tidy("Combat with files by hand");
}

void Comfort() {
    Bench b;
    b.page = std::make_unique<ComfortPage>(b.host, b.Desk());
    b.page->Open();
    b.Tidy("Comfort");
    Check(b.Press(L"Follow") && b.ini == kMine + "body_lock.mode=off\r\n" && !b.Press(L"Angle"), "Follow off: its angle rests");
    Check(b.Press(L"Follow") && b.Press(L"Steer") && b.ini == kMine + "boost_steer.mode=off\r\n", "Follow on again, Steer off");
}

void Graphics() {
    Bench b;
    std::wstring restored;
    int saves = 0;
    bool saves_ok = true;
    b.page = std::make_unique<GraphicsPage>(b.host, b.Desk(), GraphicsPage::Parts{[&] { return b.scale; },
                                                                                 [&](int v) {
                                                                                     b.scale = v;
                                                                                     ++saves;
                                                                                     return saves_ok;
                                                                                 },
                                                                                 [&] { return restored = L"They are back."; }});
    b.page->Open();
    b.Tidy("Graphics");
    Check(!saves && !b.writes, "looking writes nothing");
    Check(b.Press(L"Quality") && set::PresetFrom(b.ini) == set::Preset::Quality, "the card Quality");
    Check(b.Press(L"Speed") && set::PresetFrom(b.ini) == set::Preset::Speed, "the card Speed");
    // The scale by the keyboard: the row pressed, then left.
    b.Press(L"Scale");
    Input down;
    down.kind = Input::KeyDown;
    for (int i = 0; i < 12 && b.scale == 100; ++i) {
        down.key = Key::Tab;
        b.kit.Run(b.canvas, {804, 600}, Kit::Pass::Event, down, b.Show(804));
        down.key = Key::Left;
        b.kit.Run(b.canvas, {804, 600}, Kit::Pass::Event, down, b.Show(804));
        if (set::PresetFrom(b.ini) != set::Preset::Speed) break;
    }
    Check(b.scale == 90 && saves == 1, "the scale, a step down: saved once");
    Check(b.Press(L"Restore") && b.host.asked.size() == 1 && restored.empty(), "Restore asks first");
    b.host.asked[0].then();
    Check(b.host.said == L"They are back.", "... then does it, and says what happened");
    Check(b.Press(L"Default") && b.ini == kMine && b.scale == 100, "Default: the card, the sharpness and the scale");
}

void Headset() {
    Bench b;
    int looks = 0;
    HeadsetSeen seen{true, L"Quest 3", L"VirtualDesktopXR 1.0.10", L"2064 x 2208 for each eye", L"72 Hz", L""};
    b.page = std::make_unique<HeadsetPage>(b.host, b.Desk(), [&] {
        ++looks;
        return seen;
    });
    b.page->Open();
    b.Tidy("Headset, looking");
    Check(b.host.jobs.size() == 1 && looks == 0, "it looks for the headset, on another thread");
    b.host.jobs[0](), b.host.dones[0]();
    b.Tidy("Headset, found");
    b.page->Open();
    Check(b.host.jobs.size() == 1, "once; again only when asked");
    seen = {};
    seen.why = L"No headset software answered. Start it, put the headset on, and look again.";
    Check(b.Press(L"Recheck") && b.host.jobs.size() == 2, "Recheck");
    b.host.jobs[1](), b.host.dones[1]();
    b.Tidy("Headset, not found");
    b.host.running = true;
    Check(b.Press(L"Recheck") && b.host.jobs.size() == 2, "the game runs: its headset is left alone");
    b.Tidy("Headset, the game runs");
    Check(RateFromLog("[1] xr: the headset runs at 120.0 Hz (x)\n[2] xr: the headset runs at 71.9 Hz (x)\n") == L"72 Hz" && RateFromLog("").empty() &&
              RateFromLog("the headset runs at ").empty() && RateFromLog("the headset runs at nan").empty(),
          "the rate out of the game's last log: the newest");
}

void Controls() {
    Bench b;
    b.page = std::make_unique<ControlsPage>(b.host, b.Desk());
    b.page->Open();
    for (const wchar_t* tab : {L"Buttons", L"Hands", L"Reload"}) {
        b.Press(tab);
        b.Tidy("Controls, " + Narrow(tab));
    }
    Check(b.Press(L"Combat") && b.host.went == L"Combat", "from the reload to its setting");
    b.ini = kMine + "reload.mode=off\r\nsword.mode=off\r\nholsters.mode=off\r\n";
    b.page->Open();
    for (const wchar_t* tab : {L"Hands", L"Reload"}) {
        b.Press(tab);
        b.Tidy("Controls with the game's own ways, " + Narrow(tab));
    }
    Check(b.writes == 0, "nothing is written there");

    const std::pair<art::Button, const wchar_t*> says[] = {{art::Button::X, L"B"},                       // the two change places in a mission
                                                           {art::Button::B, L"X"},
                                                           {art::Button::A, L"A"},
                                                           {art::Button::Y, L"Y"},
                                                           {art::Button::LT, L"Left trigger"},
                                                           {art::Button::RB, L"Right grip"},
                                                           {art::Button::L3, L"Click left stick"},
                                                           {art::Button::RLeftRight, L"Right stick sideways"},
                                                           {art::Button::DUp, L"Right stick up"},
                                                           {art::Button::DDown, L"Right stick down"},
                                                           {art::Button::DLeft, L"Nothing yet"}};
    for (const auto& [button, text] : says)
        Check(PressText(art::PressFor(button, art::Context::Play)) == text, std::string("the game's ") + art::Name(button) + " is " + Narrow(text));
    bool all = true;
    for (const ControlLine& c : kControls) all &= art::PressFor(c.button, art::Context::Play).bound;
    Check(all, "every line of the table has a button");
}

// `--shot` draws the pages with example values: no disk, no headset.
void Pictures() {
    FakeHost host;
    host.picture = true;
    SettingsDesk none{[](set::Parts*, std::string*) { Check(false, "a picture reads nothing"); },
                      [](const std::function<std::string(std::string)>&) { return Check(false, "a picture writes nothing"), false; }};
    std::vector<std::unique_ptr<Page>> pages;
    pages.push_back(std::make_unique<GraphicsPage>(host, none, GraphicsPage::Parts{}));
    pages.push_back(std::make_unique<HeadsetPage>(host, none, nullptr));
    pages.push_back(std::make_unique<ComfortPage>(host, none));
    pages.push_back(std::make_unique<CombatPage>(host, none));
    pages.push_back(std::make_unique<ControlsPage>(host, none));
    const wchar_t* const names[] = {L"Graphics", L"Headset", L"Comfort", L"Combat", L"Controls"};
    for (size_t i = 0; i < pages.size(); ++i) {
        Kit kit;
        PlainCanvas canvas;
        pages[i]->Open();
        const Kit::Show show = [&](Kit& k) { pages[i]->Show(k); };
        kit.Run(canvas, {760, 2000}, Kit::Pass::Draw, {}, show);
        Check(std::wstring(pages[i]->Name()) == names[i] && host.jobs.empty(), "a picture of " + Narrow(names[i]));
    }
}

}  // namespace

int main() {
    Combat();
    Comfort();
    Graphics();
    Headset();
    Controls();
    Pictures();
    std::printf("%d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
