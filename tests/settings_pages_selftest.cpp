// The player's pages without a window (src/launcher/SettingsPages.h, ControlsPage.h): each setting is pressed by its name and lands in
// launcher.ini, Default takes it out again, nothing is cut off in a small, a normal or a wide window, one word stands on each button, and
// the Controls page says for each button what the mod's own mapping gives the game, and all of it in the words of CONTROLS.md. Run:
//   build\bin\settings_pages_selftest.exe
#include <cstdio>
#include <fstream>
#include <functional>
#include <iterator>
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
    for (const wchar_t* tab : {L"Buttons", L"Hands", L"Menus", L"Reload"}) {
        Check(b.Press(tab), "the tab " + Narrow(tab));
        b.Tidy("Controls, " + Narrow(tab));
    }
    Check(b.Press(L"Combat") && b.host.went == L"Combat", "from the reload to its setting");
    b.ini = kMine + "reload.mode=off\r\nsword.mode=off\r\nholsters.mode=off\r\nbody_lock.mode=off\r\nboost_steer.mode=off\r\n";
    b.page->Open();
    for (const wchar_t* tab : {L"Buttons", L"Hands", L"Reload"}) {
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
                                                           {art::Button::L3, L"Click the left stick"},
                                                           {art::Button::RLeftRight, L"Right stick, sideways"},
                                                           {art::Button::DUp, L"Right stick up"},
                                                           {art::Button::DDown, L"Right stick down"},
                                                           {art::Button::DLeft, L"Nothing yet"}};
    for (const auto& [button, text] : says)
        Check(PressText(art::PressFor(button, art::Context::Play)) == text, std::string("the game's ") + art::Name(button) + " is " + Narrow(text));
    bool all = true;
    for (const ControlLine& c : kControls) all &= art::PressFor(c.button, art::Context::Play).bound;
    Check(all, "every line of the table has a button");
}

// ---- The page and CONTROLS.md -------------------------------------------------------------------------------------------------------------

// One line of the guide: what you do, what it does, and whether it has the flask.
struct GuideLine {
    std::string name, text;
    bool test = false;
    bool operator==(const GuideLine&) const = default;
};
std::string Utf8(std::wstring_view w) {
    std::string s;
    for (const wchar_t c : w) {  // the page's words need nothing above U+FFFF
        if (c < 0x80) s += static_cast<char>(c);
        else if (c < 0x800) s += static_cast<char>(0xC0 | c >> 6), s += static_cast<char>(0x80 | (c & 0x3F));
        else s += static_cast<char>(0xE0 | c >> 12), s += static_cast<char>(0x80 | (c >> 6 & 0x3F)), s += static_cast<char>(0x80 | (c & 0x3F));
    }
    return s;
}
std::string Trim(std::string s) {
    s.erase(0, s.find_first_not_of(" \r\n"));
    s.erase(s.find_last_not_of(" \r\n") + 1);
    return s;
}
// Without bold and without the flask, which is remembered.
std::string Plain(std::string s, bool* test) {
    constexpr const char* kFlask = "\xF0\x9F\xA7\xAA";
    for (size_t at; (at = s.find("**")) != std::string::npos;) s.erase(at, 2);
    for (size_t at; (at = s.find(kFlask)) != std::string::npos;) s.erase(at, 4), *test = true;
    return Trim(s);
}
std::string Capital(std::string s) {
    if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') s[0] = static_cast<char>(s[0] - 0x20);
    return s;
}
struct Section {
    std::string words;              // its paragraphs, each on a line
    std::vector<GuideLine> lines;   // its table, its numbered steps and its points
};
std::vector<std::pair<std::string, Section>> Guide(const std::string& text) {
    std::vector<std::pair<std::string, Section>> all(1);
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find('\n', at), text.size());
        const std::string line = Trim(text.substr(at, end - at));
        at = end + 1;
        Section& s = all.back().second;
        if (line.starts_with("## ")) {
            all.push_back({line.substr(3), {}});
        } else if (line.starts_with("|")) {
            const size_t mid = line.find('|', 1), last = line.rfind('|');
            GuideLine g;
            g.name = Trim(line.substr(1, mid - 1));
            g.text = Plain(line.substr(mid + 1, last - mid - 1), &g.test);
            if (g.text != "It does" && !g.name.starts_with("---")) s.lines.push_back(g);
        } else if (line.starts_with("- **") || (line.size() > 5 && line.substr(1, 4) == ". **")) {
            const size_t from = line.find("**") + 2, to = line.find("**", from);
            GuideLine g;
            g.name = line.substr(from, to - from);
            if (g.name.ends_with(":")) g.name.pop_back();
            g.text = Capital(Plain(line.substr(to + 2), &g.test));
            s.lines.push_back(g);
        } else if (!line.empty()) {
            bool none = false;
            s.words += Plain(line, &none) + "\n";
        }
    }
    return all;
}

void SameAsTheGuide() {
    std::ifstream in(RV_GUIDE, std::ios::binary);
    const std::string file((std::istreambuf_iterator<char>(in)), {});
    Check(!file.empty(), "CONTROLS.md is there");
    const auto guide = Guide(file);
    auto section = [&](const char* name) {
        for (const auto& [n, s] : guide)
            if (n == name) return s;
        Check(false, std::string("CONTROLS.md has a part \"") + name + "\"");
        return Section{};
    };
    auto same = [](const std::vector<GuideLine>& page, const std::vector<GuideLine>& there, const std::string& what) {
        Check(!page.empty() && page.size() == there.size(), what + ": as many lines on the page as in CONTROLS.md");
        for (size_t i = 0; i < std::min(page.size(), there.size()); ++i) {
            const bool ok = page[i] == there[i];
            Check(ok, what + ": " + page[i].name +
                          (ok ? "" : "\n      page:  " + page[i].name + " | " + page[i].text + (page[i].test ? " | test" : "") + "\n      guide: " + there[i].name + " | " + there[i].text + (there[i].test ? " | test" : "")));
        }
    };
    auto words = [](std::initializer_list<const WordLine*> from, std::initializer_list<size_t> count) {
        std::vector<GuideLine> v;
        auto n = count.begin();
        for (const WordLine* w : from) {
            for (size_t i = 0; i < *n; ++i) v.push_back({Utf8(w[i].name), Utf8(w[i].text), w[i].test});
            ++n;
        }
        return v;
    };

    const Section buttons = section("In a mission: the buttons");
    std::vector<GuideLine> mine;
    for (const ControlLine& c : kControls) mine.push_back({Utf8(PressText(c)), Utf8(c.what), c.test});
    same(mine, buttons.lines, "Buttons");
    Check(buttons.words.find(Utf8(kNoDrop)) != std::string::npos, "Buttons: dropping a weapon");

    same(words({kBody}, {std::size(kBody)}), section("In a mission: your body").lines, "Hands");

    Section reload = section("Reload with your hands");
    Check(!reload.lines.empty() && reload.lines.back().name == "Rather not?", "Reload: the guide's last point is Auto, which has a button on the page");
    if (!reload.lines.empty()) reload.lines.pop_back();
    same(words({kSteps, kWays, &kAlways}, {std::size(kSteps), std::size(kWays), 1}), reload.lines, "Reload");
    Check(reload.words.find(Utf8(kAnEmptyGun)) != std::string::npos && reload.words.find(Utf8(kAtHip)) != std::string::npos, "Reload: how it begins, and the grip at a hip");

    const Section menus = section("In menus, the garage and briefings");
    same(words({kMenus}, {std::size(kMenus)}), menus.lines, "Menus");
    std::string flat = menus.words;
    std::replace(flat.begin(), flat.end(), '\n', ' ');
    Check(flat.find(Utf8(kChangePlaces)) != std::string::npos, "Menus: the two buttons that change places");
    same(words({kGood}, {std::size(kGood)}), section("Good to know").lines, "Good to know");

    // The angle in the guide is the one that ships, and the page follows the one that is set.
    const set::Shown angle = set::Look(set::Of(set::Id::Angle), {}, "");
    Check(std::wstring(kBody[1].text).find(std::to_wstring(angle.normal) + L" degrees") != std::wstring::npos, "the guide's angle is the one that ships");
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
    SameAsTheGuide();
    Pictures();
    std::printf("%d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
