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
#include "launcher/HomePage.h"
#include "launcher/SettingsPages.h"
#include "xr/XrBindings.h"

using namespace rv::ui;
namespace set = rv::settings;
namespace pic = rv::buttonart;  // rv::ui has an art of its own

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
    int writes = 0, scale = 100, stops = 0;
    UpscalerNow pc;                         // what the PC has
    std::vector<std::function<void()>> gets;  // DLSS was asked for; run one: its files are in
    std::string log;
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
                },
                [this](const std::wstring&) { return log; }};
    }
    UpscalerDesk Upscalers() {
        pc.looked = true, pc.card = {rv::card::kNvidia, L"NVIDIA GeForce RTX 3090"}, pc.asked = {2688, 2880};
        return {[this] { return pc; }, [this](std::function<void()> then) { gets.push_back(std::move(then)); }, [this] { ++stops; }, [] { return false; }, [](bool) {}, [] { return std::wstring(L"Terms."); }};
    }
    void Jobs() {
        const auto todo = std::move(host.jobs), done = std::move(host.dones);
        host.jobs.clear(), host.dones.clear();
        for (size_t i = 0; i < todo.size(); ++i) todo[i](), done[i]();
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
    Check(b.Press(L"Default") && b.ini == kMine && !b.Press(L"Shape"), "Default; without a vignette its shape rests");
    Check(b.Press(L"Light") && b.ini == kMine + "comfort.preset=preset light\r\n", "the card Light: one line");
    b.Tidy("Comfort with Light");
    Check(b.Press(L"Strong") && b.ini == kMine + "comfort.preset=preset strong\r\n", "Strong in its place");
    Check(!b.Press(L"Speed"), "... which turns in steps: the stick's speed rests");
    Check(b.Press(L"Steady") && b.ini == kMine + "comfort.preset=preset strong\r\ncomfort.steady=steady off\r\n", "one choice over it: a line after the card's");
    b.Tidy("Comfort, a mix");
    Check(b.Press(L"Strong") && b.ini == kMine + "comfort.preset=preset strong\r\n", "and the card again: only its own");
    Check(b.Press(L"Off") && b.ini == kMine, "Off: nothing of it stays");
    b.parts[L"rubiconvr_comfort.txt"] = {{false, true}, ""};
    b.page->Open();
    Check(!b.Press(L"Light") && !b.Press(L"Vignette") && b.Press(L"Follow"), "switched off by a .off name: not to be pressed, the rest is");
    b.Tidy("Comfort, switched off by hand");
}

void Graphics() {
    Bench b;
    std::wstring restored;
    int saves = 0;
    b.page = std::make_unique<GraphicsPage>(b.host, b.Desk(), b.Upscalers(), GraphicsPage::Parts{[&](int v) { b.scale = v, ++saves; }, [&] { return restored = L"They are back."; }});
    b.page->Open();
    b.Tidy("Graphics");
    Check(!saves && !b.writes, "looking writes nothing");
    Check(b.Press(L"Quality") && set::PresetFrom(b.ini) == set::Preset::Quality, "the card Quality");
    Check(b.Press(L"Speed") && set::PresetFrom(b.ini) == set::Preset::Speed, "the card Speed");
    // The scale by the keyboard: the row pressed, then left.
    b.Press(L"Scale");
    Input down;
    down.kind = Input::KeyDown;
    b.kit.DropFocus();
    for (int i = 0; i < 16 && b.scale == 100; ++i) {
        down.key = Key::Tab;
        b.kit.Run(b.canvas, {804, 600}, Kit::Pass::Event, down, b.Show(804));
        down.key = Key::Left;
        b.kit.Run(b.canvas, {804, 600}, Kit::Pass::Event, down, b.Show(804));
        if (set::PresetFrom(b.ini) != set::Preset::Speed) break;
    }
    Check(b.scale == 90 && saves == 1 && set::Unset(b.ini, set::kPresetKey) == kMine + "scale=90\r\n", "the scale, a step down: saved once");
    Check(b.Press(L"Restore") && b.host.asked.size() == 1 && restored.empty(), "Restore asks first");
    b.host.asked[0].then();
    Check(b.host.said == L"They are back.", "... then does it, and says what happened");
    Check(b.Press(L"Upscaling") && b.Press(L"FSR") && b.Press(L"Resolution") && b.Press(L"Index") && b.ini.find("upscale.out=out 1296x1440") != std::string::npos, "FSR, and an Index's resolution at 90 %");
    Check(b.Press(L"Default") && b.ini == kMine && b.scale == 100 && b.stops > 0, "Default: the card, the upscaler, the sharpness, the resolution and the scale");
}

// Home's settings: the same as on the other pages, and in step with them.
void Front() {
    Bench b;
    b.log = "xr input: the left hand is bound as /interaction_profiles/valve/index_controller\n";
    HomePage::Parts parts;
    parts.stand = [](Host&) { return ExampleStand(Stage::Ready); };
    parts.name = L"Name", parts.version = L"1";
    parts.front = {b.Desk(), b.Upscalers(), [&](int v) { b.scale = v; }};
    b.page = std::make_unique<HomePage>(b.host, parts);
    GraphicsPage graphics(b.host, b.Desk(), b.Upscalers(), {[&](int v) { b.scale = v; }, nullptr});
    ControlsPage controls(b.host, b.Desk());
    const auto on = [&](Page& page, std::wstring_view name) { return b.kit.Press(b.canvas, {804, 600}, name, [&](Kit& k) { page.Show(k); }); };
    b.page->Open(), b.Jobs();
    b.Tidy("Home");
    Check(b.writes == 0 && b.ini == kMine, "looking at Home writes nothing");
    Check(b.Press(L"Upscaling") && b.Press(L"FSR") && b.ini == kMine + "upscale.mode=fsr\r\nupscale.fsr_mode=fsr_mode quality\r\n" && b.gets.empty(), "Upscaling to FSR: on, with a mode, nothing is fetched");
    b.Tidy("Home with FSR");
    graphics.Open(), b.Jobs();
    Check(on(graphics, L"Upscaling") && b.kit.ListAt() == set::kFsr, "the Graphics page shows the same one");
    Check(on(graphics, L"Standard") && b.ini == kMine, "... and changes the same one");
    b.page->Open(), b.Jobs();
    Check(b.Press(L"Upscaling") && b.kit.ListAt() == set::kStandard && b.Press(L"DLSS"), "back on Home it is Standard; DLSS");
    Check(b.gets.size() == 1 && b.ini == kMine, "DLSS that is not here is asked for, and until it is what was on stays on");
    b.gets[0]();
    Check(b.ini.find("upscale.mode=dlss\r\nupscale.dlss_mode=dlss_mode quality") != std::string::npos && b.host.said.find(L"DLSS is on") == 0, "its files are in: on, and it says so");
    b.pc.dlss.state = rv::addon::State::Whole;
    b.Tidy("Home with DLSS");
    b.Press(L"Upscaling"), b.Press(L"Standard"), b.Press(L"Upscaling");
    Check(b.Press(L"DLSS") && b.gets.size() == 1, "again: nothing is asked for twice");
    b.ini = kMine;
    b.page->Open(), b.Jobs();

    Check(b.Press(L"Resolution") && b.Press(L"Quest 3") && b.ini == kMine + "resolution=quest3\r\nupscale.out=out 2064x2208\r\n" && b.scale == 100, "Resolution: a Quest 3's");
    Input key;
    key.kind = Input::KeyDown;
    const auto type = [&](Key k) { key.key = k, b.kit.Run(b.canvas, {804, 600}, Kit::Pass::Event, key, b.Show(804)); };
    b.kit.DropFocus();
    for (int i = 0; i < 9 && b.scale == 100; ++i) type(Key::Tab), type(Key::Left);  // the drop-downs before it take no notice of Left
    type(Key::Left);
    Check(b.scale == 80 && b.ini == kMine + "resolution=quest3\r\nupscale.out=out 1648x1768\r\nscale=80\r\n", "Scale: two steps down, and the pixels go with it");
    b.Tidy("Home with a resolution");
    graphics.Open(), b.Jobs();
    Check(on(graphics, L"Resolution") && b.kit.ListAt() == 1 && on(graphics, L"Auto") && b.ini == kMine + "scale=80\r\n", "the Graphics page has the same resolution; Auto: only the scale is left");
    b.ini = kMine;
    b.page->Open(), b.Jobs();

    Check(b.Press(L"Controllers") && b.Press(L"Frame") && b.ini == kMine + "icons.buttons=buttons frame\r\n", "Controllers: the Frame's");
    b.Tidy("Home with a Frame's controllers");
    Check(b.Press(L"Buttons") && b.host.went == L"Controls", "... and on to the Controls page");
    controls.Open(), b.Jobs();
    Check(on(controls, L"Controllers") && b.kit.ListAt() == 3 && on(controls, L"Auto") && b.ini == kMine, "which shows the same; Auto again: no line stays");
    b.page->Open(), b.Jobs();
    Check(b.Press(L"Controllers") && b.Press(L"Index") && b.Press(L"Play mode") && b.Press(L"Hybrid") && b.ini == kMine + "icons.buttons=buttons index\r\nmotion.mode=off\r\nmotion.with=gamepad\r\n",
          "Play mode: Hybrid, with a gamepad, and what was chosen before stays");
    b.Tidy("Home in Hybrid");
    Check(b.Press(L"Controllers") && !b.Press(L"Touch") && b.Press(L"Keyboard") && b.ini == kMine + "icons.buttons=buttons index\r\nmotion.mode=off\r\nmotion.with=keyboard\r\n", "... Controllers: only Hybrid's, the keyboard");
    Check(b.Press(L"Play mode") && b.Press(L"Motion") && b.ini == kMine + "icons.buttons=buttons index\r\n", "Motion: the controllers chosen before are back");
    b.Press(L"Play mode"), b.Press(L"Hybrid");
    controls.Open(), b.Jobs();
    Check(on(controls, L"Play mode") && b.kit.ListAt() == 1 && on(controls, L"Motion") && on(controls, L"Controllers") && b.kit.ListAt() == 2 && on(controls, L"Auto") && b.ini == kMine,
          "the Controls page shows it too; Motion and Auto: no line stays");
    b.writable = false, b.host.said.clear();
    b.page->Open(), b.Jobs();
    Check(b.Press(L"Upscaling") && b.Press(L"FSR") && b.ini == kMine && b.host.said.find(L"could not") != std::wstring::npos, "a folder that takes no file: it says so");
    b.writable = true;
    b.parts[L"rubiconvr_upscale.txt"] = {{false, true}, ""}, b.parts[L"rubiconvr_icons.txt"] = {{false, true}, ""};
    b.page->Open(), b.Jobs();
    Check(!b.Press(L"Upscaling") && !b.Press(L"Controllers") && b.Press(L"Resolution"), "switched off by a .off name: not to be pressed");
    b.kit.DropFocus();
    b.Tidy("Home with files by hand");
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
    for (const wchar_t* who : {L"Index", L"Frame"}) {
        b.Press(L"Controllers"), b.Press(who);
        for (const wchar_t* tab : {L"Buttons", L"Reload"}) {
            b.Press(tab);
            b.Tidy("Controls of " + Narrow(who) + ", " + Narrow(tab));
        }
    }
    b.Press(L"Play mode"), b.Press(L"Hybrid");
    b.Tidy("Controls with a gamepad");
    Check(!b.Press(L"Hands") && !b.Press(L"Reload"), "with a gamepad: one page, no hands and no reload to learn");
    b.Press(L"Controllers"), b.Press(L"Keyboard");
    b.Tidy("Controls with keyboard and mouse");
    {   // flight sticks: found, set by moving, and back
        namespace st = rv::sticks;
        std::vector<st::Live> here;
        SettingsDesk desk = b.Desk();
        desk.sticks = [&] { return here; };
        b.ini = kMine;
        ControlsPage* page = new ControlsPage(b.host, desk);
        b.page.reset(page);
        b.page->Open();
        Check(!b.page->Tick(), "with motion controls nobody looks for sticks");
        b.Press(L"Play mode"), b.Press(L"Hybrid"), b.Press(L"Controllers"), b.Press(L"Sticks");
        Check(b.ini == kMine + "motion.mode=off\r\nmotion.with=sticks\r\n", "Controllers: flight sticks");
        b.Tidy("Controls with sticks, none there");
        Check(!b.Press(L"Set") && !b.Press(L"Swap"), "... nothing to set without one");
        const st::Device left{{0x231D, 0x0201, 1}, "VKBsim Gladiator EVO OT L", 0x3F, 32, 1}, right{{0x231D, 0x0200, 1}, "VKBsim Gladiator EVO R", 0x3F, 32, 1};
        here = {{left, {}}, {right, {}}};
        Check(b.page->Tick() && !b.page->Tick(), "two are plugged in: the page shows them, once");
        b.Tidy("Controls with two sticks");
        const std::string none = b.ini;
        Check(b.Press(L"Set") && b.ini == none, "Set, the first one: Forward");
        b.Tidy("Controls, waiting for a movement");
        here[0].now.button[0] = 1;
        b.page->Tick();
        Check(b.ini == none, "... a button is no way to walk");
        here[0].now.button[0] = 0, here[1].now.axis[1] = -0.9f;
        Check(b.page->Tick() && b.ini == none + "sticks.forward=231d-0200-1 y-\r\n", "... pushed forward: that is it, one line");
        here[1].now = {};
        Check(b.Press(L"Swap") && b.ini == none + "sticks.forward=231d-0200-1 y-\r\nsticks.swap=on\r\n", "Swap");
        Check(b.Press(L"Set") && b.Press(L"Stop"), "Set and Stop");
        here[1].now.axis[1] = -0.9f;
        b.page->Tick();
        Check(b.ini.find("sticks.forward=231d-0200-1 y-\r\nsticks.swap") != std::string::npos, "... nothing is set any more");
        Check(b.Press(L"Default") && b.ini == none, "Default: the layout it came with, and nothing else is lost");
        b.Press(L"Set");
        for (int i = 0; i < 160; ++i) b.page->Tick();
        here[1].now = {};
        b.page->Tick();
        here[1].now.axis[0] = 1;
        b.page->Tick();
        Check(b.ini == none, "nobody moved anything for a while: it no longer waits");
        b.Press(L"Play mode"), b.Press(L"Motion");
        Check(b.ini == kMine, "motion controls again: no line stays");
        b.page = std::make_unique<ControlsPage>(b.host, b.Desk());
        b.page->Open();
    }
    LastGame none, index;
    index.controllers = true, index.family = pic::Family::Index;
    Check(ShownFamily(0, none) == pic::Family::Touch && ShownFamily(0, index) == pic::Family::Index && ShownFamily(1, index) == pic::Family::Touch && ShownFamily(3, index) == pic::Family::Frame,
          "whose words: Auto's are the last game's, else what was picked");
    // The page and the bindings cannot name different buttons: each name has the hand and the button of every path of its action.
    using rv::padmap::Source;
    namespace xb = rv::xrbindings;
    const struct {
        pic::Family family;
        Source source;
        xb::Act act;
        const char* paths[2];
        const wchar_t* says;
    } bound[] = {{pic::Family::Index, Source::A, xb::Act::A, {"/user/hand/right/input/a/click"}, L"A, on the right controller"},
                 {pic::Family::Index, Source::B, xb::Act::B, {"/user/hand/right/input/b/click"}, L"B, on the right controller"},
                 {pic::Family::Index, Source::X, xb::Act::X, {"/user/hand/left/input/a/click"}, L"A, on the left controller"},
                 {pic::Family::Index, Source::Y, xb::Act::Y, {"/user/hand/left/input/b/click"}, L"B, on the left controller"},
                 {pic::Family::Index, Source::Menu, xb::Act::Menu, {"/user/hand/left/input/trackpad/force"}, L"Press the left trackpad firmly"},
                 {pic::Family::Frame, Source::A, xb::Act::A, {"/user/hand/right/input/a/click"}, L"A"},
                 {pic::Family::Frame, Source::B, xb::Act::B, {"/user/hand/right/input/b/click"}, L"B"},
                 {pic::Family::Frame, Source::X, xb::Act::X, {"/user/hand/right/input/x/click", "/user/hand/left/input/dpad_down/click"}, L"X, or down on the left D-pad"},
                 {pic::Family::Frame, Source::Y, xb::Act::Y, {"/user/hand/right/input/y/click", "/user/hand/left/input/dpad_up/click"}, L"Y, or up on the left D-pad"},
                 {pic::Family::Frame, Source::Menu, xb::Act::Menu, {"/user/hand/left/input/view/click"}, L"View, on the left controller"}};
    bool agree = true;
    for (const auto& w : bound) {
        std::vector<std::string> have, want;
        for (const xb::Profile& p : xb::kProfiles) {
            if (pic::FamilyOf(p.path) != w.family) continue;
            for (size_t i = 0; i < p.count; ++i)
                if (p.bindings[i].act == w.act) have.push_back(p.bindings[i].path);
        }
        for (const char* path : w.paths)
            if (path) want.push_back(path);
        agree = agree && have == want && PressText({true, w.source}, false, w.family) == w.says;
    }
    Check(agree, "an Index's and a Frame's buttons are called what xr/XrBindings.h binds");
    Check(ForThumbs(kWays[1].text, pic::Family::Index).find(L"trackpad") != std::wstring::npos && ForThumbs(kWays[1].text, pic::Family::Frame).find(L"Hold the bumper and roll") == 0 && ForThumbs(kWays[1].text, pic::Family::Touch) == kWays[1].text,
          "a thumbrest where there is one");
    const std::wstring places = ForPlaces(kChangePlaces, pic::Family::Index);
    Check(places.find(L"you press the right B, and") != std::wstring::npos && places.find(L"you press the left A. ") != std::wstring::npos && ForPlaces(kChangePlaces, pic::Family::Frame) == kChangePlaces,
          "the two that change places, by an Index's names");

    const std::pair<pic::Button, const wchar_t*> says[] = {{pic::Button::X, L"B"},                       // the two change places in a mission
                                                           {pic::Button::B, L"X"},
                                                           {pic::Button::A, L"A"},
                                                           {pic::Button::Y, L"Y"},
                                                           {pic::Button::LT, L"Left trigger"},
                                                           {pic::Button::RB, L"Right grip"},
                                                           {pic::Button::L3, L"Click the left stick"},
                                                           {pic::Button::RLeftRight, L"Right stick, sideways"},
                                                           {pic::Button::DUp, L"Right stick up"},
                                                           {pic::Button::DDown, L"Right stick down"},
                                                           {pic::Button::DLeft, L"Nothing yet"}};
    for (const auto& [button, text] : says)
        Check(PressText(pic::PressFor(button, pic::Context::Play)) == text, std::string("the game's ") + pic::Name(button) + " is " + Narrow(text));
    bool all = true;
    for (const ControlLine& c : kControls) all &= pic::PressFor(c.button, pic::Context::Play).bound;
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
    for (size_t at; (at = s.find(kFlask)) != std::string::npos;) {
        const bool blank = at > 0 && s[at - 1] == ' ';  // "Valve Index <flask> | ..."
        s.erase(blank ? at - 1 : at, blank ? 5 : 4), *test = true;
    }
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
    same(words({kPad}, {std::size(kPad)}), section("With a gamepad").lines, "With a gamepad");
    same(words({kFly}, {std::size(kFly)}), section("With flight sticks").lines, "With flight sticks");
    same(words({kKeys}, {std::size(kKeys)}), section("With keyboard and mouse").lines, "With keyboard and mouse");

    // "On other controllers": a row for each button that is called something else there.
    using rv::padmap::Source;
    std::vector<GuideLine> names = {{"Touch", "Valve Index | Steam Frame", true}};
    for (const Source s : {Source::A, Source::B, Source::X, Source::Y, Source::Menu, Source::LeftThumbRest}) {
        const auto called = [&](pic::Family f) {
            const std::string name = Utf8(PressText({true, s}, false, f));
            return s == Source::LeftThumbRest && f == pic::Family::Touch ? std::string("Thumbrest") : name;
        };
        names.push_back({called(pic::Family::Touch), called(pic::Family::Index) + " | " + called(pic::Family::Frame)});
    }
    same(names, section("On other controllers").lines, "On other controllers");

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
    pages.push_back(std::make_unique<GraphicsPage>(host, none, UpscalerDesk{}, GraphicsPage::Parts{}));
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
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // a crash still tells how far it came
    Combat();
    Comfort();
    Graphics();
    Front();
    Headset();
    Controls();
    SameAsTheGuide();
    Pictures();
    std::printf("%d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
