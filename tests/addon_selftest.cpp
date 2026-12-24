// DLSS on demand (src/launcher/Addon.h, Card.h, InstallFlow.h, PictureRows.h; docs/INSTALL.md): which card gets what, what a download must be before a
// byte of it is written, how the files are moved in and back out, and then the player's whole way on Home, pressed as they press it, with files in
// memory and a made-up GitHub. Nothing real is asked, fetched or written. Run:
//   build\bin\addon_selftest.exe
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "launcher_flow_fakes.h"

using namespace rv;
using namespace rv::ui;
using namespace rv::flowfakes;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Has(const std::wstring& text, const wchar_t* part) { return text.find(part) != std::wstring::npos; }

const std::string kV = "0.1.0-rc1", kNext = "0.1.0-rc2";
const std::wstring kModPart = kMod + install::kDlssModFile, kTheirs = kMod + install::kDlssFile, kRecord = kMod + install::kDlssRecord;

// --- The card --------------------------------------------------------------------------------------------------------------

void Cards() {
    const auto on = [](const wchar_t* name) { return card::DlssOn({card::kNvidia, name}); };
    bool yes = true, no = true, unsure = true;
    for (const wchar_t* n : {L"NVIDIA GeForce RTX 3090", L"NVIDIA GeForce RTX 2060 SUPER", L"NVIDIA GeForce RTX 5070 Ti Laptop GPU", L"NVIDIA RTX A4000", L"Quadro RTX 5000", L"NVIDIA TITAN RTX"})
        yes = yes && on(n) == card::Dlss::Yes;
    for (const wchar_t* n : {L"NVIDIA GeForce GTX 1660 Ti", L"NVIDIA GeForce GTX 1080", L"NVIDIA GeForce GT 1030", L"NVIDIA GeForce MX450"}) no = no && on(n) == card::Dlss::No;
    for (const wchar_t* n : {L"Quadro P2000", L"NVIDIA TITAN V", L"NVIDIA Graphics Device", L"", L"NVIDIA VIRTXYZ 1"}) unsure = unsure && on(n) == card::Dlss::Unsure;
    Check(yes && no, "RTX cards can do DLSS, GTX, GT and MX cannot");
    Check(unsure && card::DlssOn({}) == card::Dlss::Unsure, "any other name, or no card at all: offered, the mod's own check decides");
    Check(card::DlssOn({card::kAmd, L"AMD Radeon RX 9070 XT"}) == card::Dlss::No && card::DlssOn({card::kIntel, L"Intel(R) Arc(TM) B580 Graphics"}) == card::Dlss::No, "never on AMD's or Intel's");
    const auto four = [](const wchar_t* name) { return card::Fsr4On({card::kAmd, name}); };
    Check(four(L"AMD Radeon RX 9070 XT") && four(L"AMD Radeon RX 9060") && !four(L"AMD Radeon RX 7900 XTX") && !four(L"AMD Radeon(TM) Graphics") && !four(L"AMD Radeon RX 580") &&
              !four(L"ATI Radeon RX 970") && !card::Fsr4On({card::kNvidia, L"RX 9070"}),
          "FSR 4 on the RX 9000 cards, FSR 3.1 on all others");
    const card::Card pick = card::Pick({{0x1414, L"Microsoft Basic Render Driver", 0, true}, {card::kAmd, L"AMD Radeon(TM) Graphics", 512ull << 20}, {card::kNvidia, L"NVIDIA GeForce RTX 4060 Laptop GPU", 8ull << 30}});
    Check(pick.name == L"NVIDIA GeForce RTX 4060 Laptop GPU" && !card::Pick({}).vendor, "a laptop with two: the one with memory of its own; Windows' own is none");
    Check(Has(card::FsrLine(pick), L"GeForce RTX 4060 Laptop GPU gets FSR 3.1") && Has(card::FsrLine({}), L"FSR 3.1 on all others") && Has(card::NoDlssLine({card::kAmd, L"AMD Radeon RX 7800 XT"}), L"Yours is a Radeon RX 7800 XT"),
          "it is said for this card");
}

// --- What a download must be ----------------------------------------------------------------------------------------------------

struct Silent : fakes::TextLog {};

update::Release ReleaseOf(FakeWeb& web, const std::string& version) {
    Silent log;
    const update::Found f = update::Look(web, log, version);
    return f.hasSame ? f.same : update::Release{};
}

void Downloads() {
    Silent log;
    FakeWeb web;
    web.Publish({kV}, {kV});
    const update::Release release = ReleaseOf(web, kV);
    const std::string zip = FakeWeb::Folder(kV) + "RubiconVR-v0.1.0-rc1-DLSS.zip", sums = FakeWeb::Folder(kV) + update::kSumsFile, whole = web.pages[zip];
    Check(release.dlss == "RubiconVR-v0.1.0-rc1-DLSS.zip" && release.zip == "RubiconVR-v0.1.0-rc1.zip", "the release has both zips, and they are told apart");
    const addon::Package good = addon::Fetch(web, log, release);
    Check(good.ok && good.version == kV && good.bytes.size() == 5 && good.bytes.at(install::kDlssFile) == "NVIDIA's part", "a good one: its hash is right, and its five files are there");
    bool ours = true;
    for (const std::string& p : web.paths) ours = ours && (p.starts_with("api.github.com/repos/endynamoo/rubiconvr/") || p.starts_with("github.com/endynamoo/rubiconvr/releases/download/v0.1.0-rc1/"));
    Check(ours, "only our own repository was asked");

    const auto refused = [&](const char* what, const std::vector<std::pair<std::string, std::string>>& files) {
        // As the release would have it: with the right hash and size. Only the contents are wrong.
        FakeWeb w;
        w.Publish({kV}, {kV});
        const std::string bad = fakes::MakeZip(files);
        w.pages[zip] = bad;
        w.pages[sums] = archive::Sha256Hex(bad) + "  RubiconVR-v0.1.0-rc1-DLSS.zip\n";
        update::Release r = ReleaseOf(w, kV);
        r.dlssSize = static_cast<long long>(bad.size());
        const addon::Package p = addon::Fetch(w, log, r);
        Check(!p.ok && p.bytes.empty() && !p.error.empty(), what);
    };
    auto files = FakeWeb::DlssFiles(kV);
    files.push_back({"dxgi.dll", "x"});
    refused("a file more: refused", files);
    files.pop_back(), files.pop_back();
    refused("a file less: refused", files);
    files = FakeWeb::DlssFiles(kV), files[1].first = "nvngx_dlssg.dll";
    refused("a wrong name: refused", files);
    files = FakeWeb::DlssFiles(kV), files[0].first = "..\\rubiconvr_dlss.dll";
    refused("a name that leaves the folder: refused", files);
    files = FakeWeb::DlssFiles(kV), files[0].first = "bin\\rubiconvr_dlss.dll";
    refused("a right name in another folder: refused", files);
    files = FakeWeb::DlssFiles(kV), files[4] = files[3];
    refused("one twice: refused", files);
    files = FakeWeb::DlssFiles(kV), files[1].second.clear();
    refused("an empty one: refused", files);

    web.pages[zip][60] ^= 1;
    Check(!addon::Fetch(web, log, release).ok, "one bit changed on the way: refused");
    web.pages[zip] = whole + "x";
    Check(!addon::Fetch(web, log, release).ok, "longer than GitHub said: refused");
    web.pages[zip] = whole;
    update::Release r = release;
    r.dlssDigest = std::string(64, 'a');
    Check(!addon::Fetch(web, log, r).ok, "GitHub's own hash says otherwise: refused");
    r = release, r.dlssSize = static_cast<long long>(addon::kMaxZip) + 1;
    web.paths.clear();
    Check(!addon::Fetch(web, log, r).ok && web.paths.empty(), "larger than allowed: not even asked for");
    web.pages[sums] = "nothing";
    Check(!addon::Fetch(web, log, release).ok, "no hash for it in the release's list: refused");
    r = release, r.dlss.clear();
    Check(!addon::Fetch(web, log, r).ok, "a release without it: said");
    Check(59ll * 1000 * 1000 < static_cast<long long>(addon::kLimits.maxEntry) && addon::kLimits.maxEntry <= addon::kLimits.maxTotal, "NVIDIA's DLL of 59 MB fits the limits");
}

// --- The files --------------------------------------------------------------------------------------------------------------------

addon::Package Made(const std::string& version) {
    const std::string zip = fakes::MakeZip(FakeWeb::DlssFiles(version));
    return addon::Open(zip, archive::Sha256Hex(zip), version);
}
size_t At(const std::vector<std::wstring>& all, const std::wstring& what, bool last = false) {
    size_t found = all.size();
    for (size_t i = 0; i < all.size(); ++i)
        if (all[i] == what && (last || found == all.size())) found = i;
    return found;
}

void Files() {
    using addon::State;
    Silent log;
    fakes::FakeFiles fs;
    PutRelease(fs, kMod, kV);
    const auto before = fs.files;
    Check(addon::Look(fs, kMod, kV).state == State::Absent, "not there");
    Check(addon::Place(fs, log, Made(kV), kMod).ok && addon::Look(fs, kMod, kV).state == State::Whole && addon::Look(fs, kMod, kV).version == kV, "put in: whole");
    Check(fs.files.size() == before.size() + 6 && !fs.Exists(kMod + install::kDlssStaging) && !fs.Exists(kMod + install::kDlssAside), "five files and their list, nothing else; the folders it came through are gone");
    Check(install::Verify(fs, kMod).Bad().empty(), "the mod's own files are as they were");
    Check(At(fs.touched, kRecord) < At(fs.touched, kTheirs) && At(fs.touched, kTheirs) < At(fs.touched, kModPart) && At(fs.touched, kModPart, true) == fs.touched.size() - 1,
          "the list goes in first, and what the mod looks for last");
    Check(addon::Look(fs, kMod, kNext).state == State::Other, "the next version sees that it is not its own");
    fs.Put(kTheirs, "changed");
    Check(addon::Look(fs, kMod, kV).state == State::Damaged && addon::Look(fs, kMod, kV).bad == std::vector<std::wstring>{install::kDlssFile}, "a changed file is seen");
    fs.files.erase(fakes::FakeFiles::Key(kModPart));
    Check(addon::Look(fs, kMod, kV).bad.size() == 2, "a missing one too");
    fs.Put(kRecord, "rubbish");
    Check(addon::Look(fs, kMod, kV).state == State::Damaged, "a list that does not read");

    // Over an old one, with one move failing at each place in turn: the old one is back, whole.
    bool back = true, clean = true;
    int stops = 0;
    for (int n = 0; n < 40; ++n) {
        fakes::FakeFiles f;
        PutRelease(f, kMod, kV);
        addon::Place(f, log, Made(kV), kMod);
        const auto was = f.files;
        f.movesUntilFailure = n;
        const addon::Placed p = addon::Place(f, log, Made(kNext), kMod);
        if (p.ok) break;
        ++stops;
        back = back && f.files == was;
        clean = clean && !f.Exists(kMod + install::kDlssStaging) && !f.Exists(kMod + install::kDlssAside);
    }
    Check(stops == 12 && back && clean, "a move that fails, at each of the twelve: everything is as it was, and nothing is left lying");
    const auto fails = [&](const char* what, const std::function<void(fakes::FakeFiles&)>& spoil, const char* why) {
        fakes::FakeFiles f;
        PutRelease(f, kMod, kV);
        addon::Place(f, log, Made(kV), kMod);
        const auto was = f.files;
        spoil(f);
        const addon::Placed p = addon::Place(f, log, Made(kNext), kMod);
        Check(!p.ok && f.files == was && p.error.find(why) != std::string::npos, what);
    };
    fails("a file in use: said, and nothing changed", [](fakes::FakeFiles& f) { f.locked.insert(f.Key(kTheirs)); }, "in use");
    fails("a folder that takes no file: said, and nothing changed", [](fakes::FakeFiles& f) { f.unwritable.insert(f.Key(kMod + install::kDlssStaging)); }, "cannot be written");
    fails("no room for the largest: said, and nothing changed", [](fakes::FakeFiles& f) { f.unwritable.insert(f.Key(kMod + install::kDlssStaging + install::kDlssFile)); }, "disk full");
    {  // The scanner takes our part away each time it is moved there, also the old one on its way back.
        fakes::FakeFiles f;
        PutRelease(f, kMod, kV);
        addon::Place(f, log, Made(kV), kMod);
        auto was = f.files;
        was.erase(f.Key(kModPart));
        f.eaten.insert(f.Key(kModPart));
        const addon::Placed p = addon::Place(f, log, Made(kNext), kMod);
        Check(!p.ok && f.files == was && p.error.find("virus scanner") != std::string::npos, "a virus scanner that takes one away: said, and the rest is as it was");
    }
    {
        fakes::FakeFiles f;
        PutRelease(f, kMod, kV);
        f.Put(kMod + install::kDlssStaging + L"planted.dll", "somebody's");
        f.Put(kMod + install::kDlssAside + L"old.dll", "of a crash");
        Check(addon::Place(f, log, Made(kV), kMod).ok && !f.Exists(kMod + L"planted.dll") && !f.Exists(kMod + install::kDlssStaging) && !f.Exists(kMod + install::kDlssAside), "what lay in its folders before is not used, and goes");
        Check(install::SafeRelative("rubiconvr-update-dlss/x.dll").empty(), "and no download can write there");
        Check(addon::Remove(f, log, kMod) && addon::Look(f, kMod, kV).state == State::Absent && install::Verify(f, kMod).Bad().empty() && f.files.size() == before.size(), "taken off: only its own files");
    }
    {  // The private tester's folder.
        fakes::FakeFiles f;
        PutRelease(f, kMod, kV);
        f.Put(kTheirs, "NVIDIA's part");
        Check(addon::Look(f, kMod, kV).state == State::Absent, "NVIDIA's DLL alone, without our part: not an add-on");
        f.Put(kModPart, "our part");
        Check(addon::Look(f, kMod, kV).state == State::Whole && addon::Look(f, kMod, kV).byHand, "both put there by hand: used as they are");
        fakes::FakeFiles g;
        for (const auto& [name, data] : fakes::Release(kV, {{"nvngx_dlss.dll", "NVIDIA's part"}})) g.Put(kMod + install::WidenAscii(name), data);
        Check(addon::Look(g, kMod, kV).state == State::Whole && addon::Look(g, kMod, kV).byHand, "a test build that has it in its own list: used too");
    }
}

// --- The whole way, on Home ----------------------------------------------------------------------------------------------------------

FakePc Installed(const std::string& version = kV) {
    FakePc pc;
    pc.version = version;
    PutRelease(pc.files, kMod, version);
    pc.files.Put(kMod + install::kUpscalerFile, "AMD's");
    pc.files.Put(kGame + L"armoredcore6.exe", "the game");
    return pc;
}
bool IsDlss(const FakePc& pc) { return pc.ini.find("upscale.mode=dlss") != std::string::npos; }
bool Pick(Player& p, const wchar_t* what) { return p.Press(L"Upscaling") && p.Press(what); }

void OnePress() {
    FakePc pc = Installed();
    pc.web.Publish({kV}, {kV});
    Player p(pc, kMod);
    Check(pc.web.asked == 0 && pc.ini.empty(), "looking at Home asks and writes nothing");
    Check(Pick(p, L"DLSS") && p.host.asked.size() == 1 && p.host.asked[0].paper == pc.terms && Has(p.host.asked[0].text, L"1 MB"), "DLSS picked: the terms are shown, with the size");
    Check(!addon::Look(pc.files, kMod, kV).byHand && addon::Look(pc.files, kMod, kV).state == addon::State::Absent && !IsDlss(pc) && pc.web.paths.size() == 1, "before the yes only the list of releases was asked for");
    p.host.asked.clear();  // Cancel
    Check(pc.ini.empty(), "Cancel: nothing is remembered, nothing changed");
    p.presses = 0;
    Pick(p, L"DLSS");
    Check(p.Yes(L"Accept") && addon::Look(pc.files, kMod, kV).state == addon::State::Whole && IsDlss(pc) && pc.ini.find("upscale.dlss_mode=dlss_mode quality") != std::string::npos,
          "accepted: fetched, checked, put in and turned on, with a mode");
    Check(Has(p.host.said, L"DLSS is on") && p.host.kept.empty() && p.presses == 3, "it says so; three presses in all, with the terms");
    Check(install::Verify(pc.files, kMod).Bad().empty() && pc.files.Names(kGame).size() == 1, "the mod's other files and the game's folder are as they were");
    Check(!Has(SayUpscaler(p.installer.UpscalersNow(), settings::Look(settings::Of(settings::Id::Upscaling), {}, pc.ini), {}).text, L"files"), "and the page has nothing to complain of");

    const size_t asked = pc.web.asked;
    Check(Pick(p, L"Standard") && !IsDlss(pc) && addon::Look(pc.files, kMod, kV).state == addon::State::Whole, "Standard: off, and its files stay");
    Check(Pick(p, L"DLSS") && IsDlss(pc) && pc.web.asked == asked && p.host.asked.empty(), "DLSS again: on at once, nothing is fetched twice, no terms");
    addon::Remove(pc.files, *std::make_unique<Silent>(), kMod);
    p.installer.Look(true), p.host.Run();
    Check(Has(SayUpscaler(p.installer.UpscalersNow(), settings::Look(settings::Of(settings::Id::Upscaling), {}, pc.ini), {}).text, L"files are not here"), "its files gone: said, and what the player gets meanwhile");
    Check(p.Press(L"Fetch") && p.host.asked.empty() && addon::Look(pc.files, kMod, kV).state == addon::State::Whole, "Fetch brings them back, and the terms are not shown again");
    pc.terms = L"Other terms.";
    addon::Remove(pc.files, *std::make_unique<Silent>(), kMod);
    p.installer.Look(true), p.host.Run();
    Check(p.Press(L"Fetch") && p.host.asked.size() == 1, "other terms are shown again");
}

void Failures() {
    const auto after = [](FakePc& pc, Player& p) { return SayUpscaler(p.installer.UpscalersNow(), settings::Look(settings::Of(settings::Id::Upscaling), {}, pc.ini), {}); };
    {
        FakePc pc = Installed();
        Player p(pc, kMod);
        Pick(p, L"FSR");
        const std::string was = pc.ini;
        Pick(p, L"DLSS");
        UpscalerSays s = after(pc, p);
        Check(Has(s.text, L"Are you online?") && Has(s.text, L"FSR stays on.") && pc.ini == was && std::wstring(s.word) == L"Retry", "offline: said, what was on stays on, and there is a Retry");
        pc.web.Publish({kV});
        p.Press(L"Retry");
        Check(Has(after(pc, p).text, L"DLSS is not out yet: we wait for NVIDIA's approval. FSR stays on.") && pc.ini == was,
              "a release without the add-on: a plain sentence, and the choice as it was");
        pc.web.Publish({kV}, {kV});
        p.Press(L"Retry"), p.Yes(L"Accept");
        Check(IsDlss(pc) && after(pc, p).word == nullptr, "and once it is there (added to the same release later), Retry does it all");
    }
    const auto bad = [&](const char* what, const std::function<void(FakePc&)>& spoil, const wchar_t* says) {
        FakePc pc = Installed();
        pc.web.Publish({kV}, {kV});
        spoil(pc);
        const auto was = pc.files.files;
        Player p(pc, kMod);
        Pick(p, L"DLSS"), p.Yes(L"Accept");
        Check(!IsDlss(pc) && pc.files.files == was && Has(after(pc, p).text, says) && Has(after(pc, p).text, L"Standard stays on.") && p.host.kept.empty(), what);
    };
    const std::string zip = FakeWeb::Folder(kV) + "RubiconVR-v0.1.0-rc1-DLSS.zip";
    bad("a wrong hash: not used, said", [&](FakePc& pc) { pc.web.pages[zip][70] ^= 4; }, L"not the file we published");
    bad("no room: said before anything is fetched", [](FakePc& pc) { pc.freeBytes = 1 << 20; }, L"not enough room on C:");
    bad("no right to write: said", [](FakePc& pc) { pc.files.unwritable.insert(install::Lower(kMod + install::kDlssStaging)); }, L"does not let Rubicon Eyes write");
    bad("a scanner takes a file: said", [](FakePc& pc) { pc.files.eaten.insert(install::Lower(kTheirs)); }, L"virus scanner");
    {
        FakePc pc = Installed();
        pc.web.Publish({kV}, {kV});
        Player p(pc, kMod);
        pc.web.during = [&](const std::string& path) {
            if (path.find("DLSS") != std::string::npos) p.installer.StopDlss();
        };
        Pick(p, L"DLSS"), p.Yes(L"Accept");
        Check(!IsDlss(pc) && !pc.files.Exists(kTheirs) && Has(p.host.said, L"Stopped") && p.installer.UpscalersNow().fetch == Fetch::No, "Stop while it is on its way: nothing was changed");
    }
    {
        FakePc pc;
        pc.files.Put(L"C:\\dev\\bin\\RubiconVR.exe", "x");
        pc.files.Put(L"C:\\dev\\bin\\rubiconvr.asi", "x");
        pc.web.Publish({kV}, {kV});
        Player p(pc, L"C:\\dev\\bin\\");
        Pick(p, L"DLSS");
        Check(pc.web.asked == 0 && Has(after(pc, p).text, L"development build"), "a development build fetches nothing");
    }
}

void WhileTheGameRuns() {
    FakePc pc = Installed();
    pc.web.Publish({kV}, {kV});
    Player p(pc, kMod);
    p.host.running = true;
    Pick(p, L"DLSS"), p.Yes(L"Accept");
    Check(p.installer.UpscalersNow().fetch == Fetch::Waiting && !pc.files.Exists(kTheirs) && !IsDlss(pc), "the game runs: it is fetched and waits, and no file is changed");
    const auto ticks = [&](int n) {
        for (int i = 0; i < n; ++i) p.home.Tick(), p.host.Run();
    };
    ticks(60);
    Check(p.installer.UpscalersNow().fetch == Fetch::Waiting, "... as long as it runs");
    Check(p.home.Background(), "... also while another page is in view");
    p.installer.Update();
    p.host.running = false;
    p.host.said.clear();
    p.installer.Repair();
    Check(Has(p.host.said, L"still on its way"), "nothing else is done to the files meanwhile");
    ticks(30);
    Check(p.installer.UpscalersNow().fetch == Fetch::No && pc.files.Exists(kModPart) && IsDlss(pc), "closed: it goes in and is on");

    FakePc other = Installed();
    other.web.Publish({kV}, {kV});
    Player q(other, kMod);
    q.installer.Upscalers().hold(true);  // Play was pressed: the game is being started
    Pick(q, L"DLSS"), q.Yes(L"Accept");
    Check(!other.files.Exists(kTheirs) && q.installer.UpscalersNow().fetch == Fetch::Waiting, "while the game is being started nothing goes in either");
    Check(Pick(q, L"FSR") && q.installer.UpscalersNow().fetch == Fetch::No && other.ini.find("upscale.mode=fsr") != std::string::npos, "another choice meanwhile: DLSS is let go");
}

void OtherCards() {
    FakePc pc = Installed();
    pc.cards = {{card::kAmd, L"AMD Radeon RX 7800 XT", 16ull << 30}};
    pc.web.Publish({kV}, {kV});
    Player p(pc, kMod);
    p.Press(L"Upscaling");
    Check(!p.Press(L"DLSS") && pc.web.asked == 0, "on another card DLSS is there, but cannot be picked");
    Check(p.Press(L"FSR") && pc.ini.find("upscale.mode=fsr") != std::string::npos && pc.ini.find("upscale.fsr_mode=fsr_mode quality") != std::string::npos && pc.web.asked == 0, "FSR: on at once, nothing is fetched");
    Check(p.Press(L"Performance") == false, "a mode is a part of a strip, not a name of its own");
    pc.cards = {{card::kNvidia, L"NVIDIA GeForce GTX 1080", 8ull << 30}};
    Player old(pc, kMod);
    old.Press(L"Upscaling");
    Check(!old.Press(L"DLSS"), "nor on a GTX");
    pc.cards.clear();
    Player none(pc, kMod);
    none.Press(L"Upscaling");
    Check(none.Press(L"DLSS"), "a card nobody knows: offered");
}

void ByHand() {
    FakePc pc = Installed();
    pc.files.Put(kTheirs, "NVIDIA's part");
    pc.files.Put(kModPart, "our part");
    Player p(pc, kMod);
    Check(Pick(p, L"DLSS") && IsDlss(pc) && pc.web.asked == 0 && p.host.asked.empty(), "the tester's folder has it: on at once, nothing is fetched or asked");
}

// Update, Repair and Uninstall know the files.
void WithTheMod() {
    const auto dlss = [](FakePc& pc, const std::string& version) { return addon::Look(pc.files, kMod, version); };
    const auto ready = [](FakePc& pc) {
        Silent log;
        addon::Place(pc.files, log, Made(kV), kMod);
        pc.ini = "upscale.mode=dlss\r\nupscale.dlss_mode=dlss_mode dlaa\r\n";
    };
    const auto update = [](Player& p) {
        p.installer.CheckForUpdate(), p.host.Run();
        p.Press(L"Update");
        const std::wstring text = p.host.asked.empty() ? L"" : p.host.asked.back().text;
        p.Yes(L"Update");
        return text;
    };
    {
        FakePc pc = Installed();
        ready(pc);
        pc.web.Publish({kV, kNext}, {kV, kNext});
        Player p(pc, kMod);
        const std::wstring text = update(p);
        Check(Has(text, L"DLSS comes along") && install::Verify(pc.files, kMod).version == kNext && dlss(pc, kNext).state == addon::State::Whole && pc.files.Text(kModPart) == "our part " + kNext,
              "an update takes the add-on along: the new version's");
    }
    {
        FakePc pc = Installed();
        ready(pc);
        pc.web.Publish({kV, kNext}, {kV});
        Player p(pc, kMod);
        const std::wstring text = update(p);
        Check(Has(text, L"fetch it again") && install::Verify(pc.files, kMod).version == kNext && dlss(pc, kNext).state == addon::State::Absent && !pc.files.Exists(kModPart),
              "where the new version has none: said before, and the old one does not stay with a mod it was not made for");
        pc.version = kNext;
        Player next(pc, kMod);
        const UpscalerSays s = SayUpscaler(next.installer.UpscalersNow(), settings::Look(settings::Of(settings::Id::Upscaling), {}, pc.ini), {});
        Check(Has(s.text, L"files are not here") && std::wstring(s.word) == L"Fetch", "the new launcher says that it must be fetched again");
    }
    {
        FakePc pc = Installed();
        ready(pc);
        pc.web.Publish({kV, kNext}, {kV, kNext});
        pc.web.pages[FakeWeb::Folder(kNext) + "RubiconVR-v0.1.0-rc2-DLSS.zip"][50] ^= 1;
        Player p(pc, kMod);
        update(p);
        Check(install::Verify(pc.files, kMod).version == kNext && install::Verify(pc.files, kMod).Bad().empty() && dlss(pc, kNext).state == addon::State::Absent, "an add-on that is not right does not hold up the mod's update");
    }
    {  // The next version's own zip, opened and installed over this one.
        FakePc pc = Installed();
        ready(pc);
        PutRelease(pc.files, kZip, kNext);
        pc.version = kNext;
        Player p(pc, kZip);
        p.Press(L"Install");
        Check(install::Verify(pc.files, kMod).version == kNext && dlss(pc, kNext).state == addon::State::Absent && !pc.files.Exists(kModPart) && IsDlss(pc), "a newer zip installed over it: the old add-on goes, the choice stays and asks for the new one");
    }
    {
        FakePc pc = Installed();
        ready(pc);
        pc.files.Put(kTheirs, "damaged");
        pc.files.files.erase(fakes::FakeFiles::Key(kMod + L"rubiconvr.asi"));
        pc.web.Publish({kV}, {kV});
        Player p(pc, kMod);
        const auto checks = preflight::Checks(p.installer.Known().facts);
        const preflight::Check* c = preflight::Find(checks, preflight::Id::Dlss);
        Check(c && c->level == preflight::Level::Warn && Has(c->line, L"nvngx_dlss.dll"), "the System page names the damaged file");
        p.Press(L"Repair"), p.Yes(L"Repair");
        Check(dlss(pc, kV).state == addon::State::Whole && install::Verify(pc.files, kMod).Bad().empty(), "Repair mends the add-on with the mod");
        const size_t paths = pc.web.paths.size();
        pc.files.files.erase(fakes::FakeFiles::Key(kMod + L"rubiconvr.asi"));
        p.installer.Look(true), p.host.Run();
        p.Press(L"Repair"), p.Yes(L"Repair");
        bool again = false;
        for (size_t i = paths; i < pc.web.paths.size(); ++i) again = again || pc.web.paths[i].find("DLSS") != std::string::npos;
        Check(!again && dlss(pc, kV).state == addon::State::Whole, "one that is whole is not fetched again");
    }
    {
        FakePc pc = Installed();
        ready(pc);
        pc.files.Put(kMod + install::kDlssAside + L"nvngx_dlss.dll", "of a crash");
        pc.files.files.erase(fakes::FakeFiles::Key(kMod + install::kUpscalerFile));  // this made-up release does not list it
        const install::Places at = {kMod, kGame, kData, kSaves, {}};
        Silent log;
        const install::Removed r = install::Remove(pc.files, log, install::PlanRemoval(pc.files, at, {}), at);
        Check(r.ok && r.folderIsOurs && pc.files.Names(kMod) == std::vector<std::wstring>{L"RubiconVR.exe"} && pc.files.Folders(kMod).empty(), "Uninstall takes the add-on away too");
    }
}

// The pages with it at every step: one word on a button, nothing cut off, in small and large windows; and by the keyboard alone.
void Pages() {
    FakeHost host;
    host.picture = true;
    HomePage home(host, {});
    bool one = true, whole = true;
    for (const wchar_t* name : {L"Nvidia", L"Other", L"Fsr", L"Asking", L"Getting", L"Waiting", L"Failed", L"Dlss", L"Missing"}) {
        home.Example(name);
        for (const Size window : {Size{508, 480}, Size{724, 752}, Size{760, 1300}}) {
            Kit kit;
            PlainCanvas canvas;
            const Kit::Show show = [&](Kit& k) { home.Show(k); };
            for (const wchar_t* open : {L"", L"Play mode", L"Upscaling", L"Resolution", L"Controllers"}) {
                if (*open) kit.Press(canvas, window, open, show);
                kit.Run(canvas, window, Kit::Pass::Draw, {}, show);
                for (const std::wstring& w : kit.buttons()) one = one && !w.empty() && w.find(L' ') == std::wstring::npos;
                whole = whole && kit.cut().empty();
                kit.DropFocus();
            }
        }
    }
    Check(one, "one word on every button, however far DLSS is");
    Check(whole, "nothing is cut off, with each list open, in small and large windows");

    FakePc pc = Installed();
    pc.web.Publish({kV}, {kV});
    Player p(pc, kMod);
    const auto key = [&](Key k) {
        Input in;
        in.kind = Input::KeyDown, in.key = k;
        p.kit.Run(p.canvas, {1000, 752}, Kit::Pass::Event, in, [&](Kit& kit) { p.home.Show(kit); });
        p.host.Run();
    };
    for (int i = 0; i < 5; ++i) key(Key::Tab);  // Play, Play mode, Controllers, Buttons, then Upscaling
    key(Key::Enter);
    Check(p.kit.ListAt() == 0, "by the keyboard: Upscaling opens on what is chosen");
    key(Key::Down), key(Key::Down), key(Key::Enter);
    Check(p.host.asked.size() == 1, "down, down, Enter: DLSS, and its terms");
    p.Yes(L"Accept");
    Check(IsDlss(pc), "and it is on");
}

void LastTime() {
    LastGame g = ReadLastGame("[1] xr input: the left hand is bound as /interaction_profiles/oculus/touch_controller\n[2] xr input: the right hand is bound as /interaction_profiles/valve/index_controller\r\n"
                              "[3] xr input: the left hand is bound as none\n[4] dlss: not available: the graphics card is not NVIDIA's (vendor 0x1002)\r\n[5] x");
    Check(g.controllers && g.family == buttonart::Family::Index && g.dlss == L"the graphics card is not NVIDIA's (vendor 0x1002)", "the last game's log: the controllers, and why DLSS did not run");
    Check(ReadLastGame("dlss: not available: x\ndlss: available: nvngx_dlss.dll 310").dlss.empty() && ReadLastGame("dlss: not available: not started: `dlss` must be there").dlss.empty() && ReadLastGame("").dlss.empty() && !ReadLastGame("").controllers,
          "it ran, or nobody asked for it: nothing to say");
    FakePc pc = Installed();
    Silent log;
    addon::Place(pc.files, log, Made(kV), kMod);
    pc.ini = "upscale.mode=dlss\r\n";
    pc.modLog = "dlss: not available: NVIDIA's driver is too old: DLSS needs 512.15 or newer\n";
    Player p(pc, kMod);
    const UpscalerSays s = SayUpscaler(p.installer.UpscalersNow(), settings::Look(settings::Of(settings::Id::Upscaling), {}, pc.ini), ReadLastGame(pc.modLog));
    Check(Has(s.text, L"did not run when you last played: NVIDIA's driver is too old"), "the mod's own check is the last word, and the player hears it");
}

}  // namespace

int main() {
    Cards();
    Downloads();
    Files();
    OnePress();
    Failures();
    WhileTheGameRuns();
    OtherCards();
    ByHand();
    WithTheMod();
    Pages();
    LastTime();
    std::printf("%s (%d failed)\n", g_failures ? "FAILED" : "all passed", g_failures);
    return g_failures;
}
