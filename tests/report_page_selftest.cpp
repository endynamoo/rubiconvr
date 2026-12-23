// The Report page without a window (src/launcher/ReportPage.h). Run:
//   build\bin\report_page_selftest.exe
#include <cstdio>
#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "launcher/ReportPage.h"

using namespace rv;
using namespace rv::ui;

namespace rv::report {  // ReportMake.cpp's, which needs Windows
const wchar_t* FormAddress(bool crashed) { return crashed ? L"https://crash" : L"https://no-crash"; }
}  // namespace rv::report

namespace {
int g_failures = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what.c_str());
    if (!ok) ++g_failures;
}

struct FakeHost : Host {
    std::vector<std::pair<std::function<void()>, std::function<void()>>> jobs;
    std::vector<std::wstring> opened;
    std::vector<std::string> log;
    Places places{L"C:\\mod\\", L"C:\\game\\", L"C:\\data\\"};
    bool picture = false;
    void Redraw() override {}
    void Work(std::function<void()> job, std::function<void()> done) override { jobs.emplace_back(std::move(job), std::move(done)); }
    void Ask(Question) override {}
    void Say(std::wstring) override {}
    void Go(std::wstring_view) override {}
    void Close() override {}
    void KeepOpen(std::wstring) override {}
    const Places& Where() const override { return places; }
    void FindAgain() override {}
    bool GameRunning() override { return false; }
    bool Open(const std::wstring& what) override {
        opened.push_back(what);
        return true;
    }
    bool Copy(const std::wstring&) override { return true; }
    std::wstring PickFolder(const std::wstring&) override { return {}; }
    void Log(const std::string& line) override { log.push_back(line); }
    bool Picture() const override { return picture; }
};

struct Bench {
    FakeHost host;
    report::LastRun last{true, false, true, false, L"The game crashed after 12 minutes.", L"2026-12-24 20:15:03"};
    report::Made made{true, L"C:\\data\\reports\\r.zip", L"C:\\data\\reports\\", L"", {{L"run.txt", L"how the last run ended", 900}}, L"last run: crashed\r\n"};
    int makes = 0;
    Kit kit;
    PlainCanvas canvas;
    ReportPage page;
    explicit Bench(bool picture = false)
        : host{}, page((host.picture = picture, host), {[this] { return last; }, [this] {
                                                            ++makes;
                                                            if (made.ok) last.reported = true;
                                                            return made;
                                                        }}) {
        page.Open();
    }
    Kit::Show Show(float w) {
        return [this, w](Kit& k) {
            k.Begin(L"page", {0, 0, w, 600}, true, 40, 34, 760);
            page.Show(k);
            k.End();
        };
    }
    bool Press(std::wstring_view name) { return kit.Press(canvas, {804, 600}, name, Show(804)); }
    void RunJobs() {
        auto todo = std::move(host.jobs);
        host.jobs.clear();
        for (auto& [job, done] : todo) job(), done();
    }
    void Tidy(const std::string& what) {
        for (const float w : {524.0f, 804.0f, 1600.0f}) {
            kit.Run(canvas, {w, 600}, Kit::Pass::Draw, {}, Show(w));
            std::string cut;
            if (!kit.cut().empty()) for (const wchar_t c : kit.cut()[0]) cut += c < 128 ? static_cast<char>(c) : '?';
            Check(cut.empty(), what + ", " + std::to_string(static_cast<int>(w)) + " wide: nothing is cut off " + cut);
            for (const std::wstring& b : kit.buttons()) Check(b.find(L' ') == std::wstring::npos, what + ": one word on each button");
        }
    }
};
}  // namespace

int main() {
    {
        Bench b;
        Check(b.page.Calls(), "a bad run without a report: the page calls");
        Check(b.host.opened.empty() && b.host.jobs.empty() && b.makes == 0, "opening the page makes and opens nothing");
        b.Tidy("a bad run");
        Check(b.Press(L"Report") && b.host.jobs.size() == 1, "Report starts the work");
        b.Tidy("while it works");
        Check(b.makes == 0 && b.host.opened.empty(), "nothing is opened before it is made");
        b.Press(L"Report"), b.Press(L"Tell");
        Check(b.host.jobs.size() == 1, "pressed again meanwhile: not made twice");
        b.RunJobs();
        Check(b.host.opened == std::vector<std::wstring>{L"C:\\data\\reports\\", L"https://crash"}, "then its folder and the crash page open, and nothing else");
        Check(!b.page.Calls(), "and it does not call any more");
        b.Tidy("made");
        b.host.opened.clear();
        Check(b.Press(L"Open") && b.Press(L"Page") && b.host.opened == std::vector<std::wstring>{L"C:\\data\\reports\\r.zip", L"https://crash"}, "the zip and the page can be opened again");
        b.host.opened.clear();
        b.Press(L"Tell"), b.RunJobs();
        Check(b.makes == 2 && b.host.opened.size() == 2 && b.host.opened[1] == L"https://no-crash", "Tell opens the other page");
    }
    {
        Bench b;
        b.made = {false, L"", L"", L"The report could not be written to C:\\data\\reports\\ (Windows error 5).", {}, L""};
        b.Press(L"Report"), b.RunJobs();
        Check(b.host.opened.empty(), "not made: nothing opens");
        b.Tidy("not made");
    }
    {
        Bench b;
        b.last = {};
        b.page.Open();
        Check(!b.page.Calls(), "a new player: it does not call");
        b.Tidy("a new player");
        b.last = {true, false, true, false, L"The game froze after 3 minutes.", L"now"};
        bool again = false;
        for (int i = 0; i < 25; ++i) again = b.page.Tick() || again;
        Check(again && b.page.Calls(), "the game ends badly while the page is open: it is seen");
    }
    {
        Bench b(true);
        b.Tidy("the picture");
        b.Press(L"Report");
        Check(b.host.jobs.empty() && b.host.opened.empty() && b.makes == 0 && b.page.Calls(), "in a picture: a bad run as an example, and nothing is done");
    }
    std::printf("report_page_selftest: %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
}
