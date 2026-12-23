#pragma once

// The Report page (docs/CRASH-REPORT.md): how the last run ended, one button that makes the zip and opens its folder and the page
// to fill in, and what is in the zip, before anyone sends it. No Windows code: report_page_selftest.

#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <utility>

#include "launcher/Page.h"
#include "launcher/Report.h"

namespace rv::ui {

class ReportPage : public Page {
public:
    struct Parts {
        std::function<report::LastRun()> last;  // quick
        std::function<report::Made()> make;     // about a second: on a thread of its own
    };
    ReportPage(Host& host, Parts parts) : host_(host), parts_(std::move(parts)), now_(std::make_shared<Now>()) {
        if (host_.Picture()) {
            now_->last = {true, false, true, false, L"The game crashed after 12 minutes.", L"2026-12-24 20:15:03"};
            now_->made = std::make_unique<report::Made>(report::Made{
                true, L"rubicon-report-20261224-203112.zip", L"", L"",
                {{L"report.txt", L"the summary: versions, headset, how it ended", 900}, {L"run.txt", L"how the last run ended", 5200}, {L"rubiconvr.log", L"what the mod wrote in the last run", 6100000}},
                L"last run: 2026-12-24 20:15:03: The game crashed after 12 minutes.\r\nheadset: Quest 3\r\n"});
        }
    }

    const wchar_t* Name() const override { return L"Report"; }

    void Show(Kit& kit) override {
        Now& now = *now_;
        kit.Title(L"Report", L"This is an early version. It will crash for some, and your report shows us where. Nothing is sent by itself.");

        kit.Head(L"The last time you played");
        const report::LastRun& last = now.last;
        const Level level = !last.any || last.running ? Level::Wait : last.bad ? (last.reported ? Level::Note : Level::Bad) : Level::Good;
        kit.Fact(level, last.any ? last.when : L"Nothing yet",
                 !last.any ? L"You have not played with this launcher yet." : last.says + (last.bad && last.reported ? L" You made a report of it." : L""));

        kit.Head(L"Tell us", L"Each button makes one zip file on your PC, shows below what is in it, and opens its folder and the page to fill in. "
                             L"Drag the zip into that page. You need a free GitHub account, and the page is public.");
        kit.Enable(!now.making);
        if (kit.Deed(L"Something is wrong", L"It crashed, froze, or the headset stayed black.", L"Report", last.bad && !last.reported ? ButtonKind::Main : ButtonKind::Plain)) Begin(true);
        if (kit.Deed(L"It did not crash", L"It ran, well or not so well. We need to hear that too.", L"Tell")) Begin(false);
        kit.Enable(true);
        kit.Space(8);
        if (now.making) kit.Progress(L"Making the report.", -1);
        if (now.made && !now.made->ok) kit.Fact(Level::Bad, L"No report", now.made->why);

        if (now.made && now.made->ok) {
            kit.Head(L"What is in it", L"Text files only. Your Windows name, this PC's name, your Steam account, network addresses and the names of "
                                       L"your own folders are taken out. Your saves are never in it. Look through it before you send it.");
            kit.Space(8);
            kit.Paper(L"contents", Contents(*now.made), 220);
            kit.Space(12);
            kit.Row();
            if (kit.Button(L"Open") && !host_.Open(now.made->zip)) host_.Say(L"The zip could not be opened.");
            if (kit.Button(L"Folder") && !host_.Open(now.made->folder)) host_.Say(L"The folder could not be opened.");
            if (kit.Button(L"Page")) Form(now.crashed);
            kit.EndRow();
        }
        kit.Space(8);
    }

    void Open() override { Read(); }
    bool Tick() override {  // the game may end while this page is open
        if (host_.Picture() || ++ticks_ < 20) return false;
        const std::wstring before = now_->last.says;
        Read();
        return before != now_->last.says;
    }
    bool Calls() const override {
        const auto t = std::chrono::steady_clock::now();
        if (!host_.Picture() && (!read_ || t - readAt_ > std::chrono::seconds(3))) Read();
        return now_->last.bad && !now_->last.reported;
    }

private:
    // Kept by the work under way as well.
    struct Now {
        report::LastRun last;
        std::unique_ptr<report::Made> made;
        bool making = false, crashed = true;
    };

    void Read() const {
        ticks_ = 0, read_ = true, readAt_ = std::chrono::steady_clock::now();
        if (!host_.Picture()) now_->last = parts_.last();
    }

    void Begin(bool crashed) {
        if (host_.Picture() || now_->making) return;
        now_->making = true, now_->crashed = crashed, now_->made.reset();
        auto made = std::make_shared<report::Made>();
        host_.Work([made, make = parts_.make] { *made = make(); },
                   [this, now = now_, made] {
                       now->making = false;
                       now->made = std::make_unique<report::Made>(*made);
                       host_.Log(made->ok ? "report: made, " + std::to_string(made->items.size()) + " files; not sent: the player does that" : std::string("report: NOT made"));
                       if (made->ok) {
                           if (!host_.Open(made->folder)) host_.Say(L"The folder could not be opened.");
                           Form(now->crashed);
                       }
                       Read();
                       host_.Redraw();
                   });
    }

    void Form(bool crashed) {
        if (!host_.Open(report::FormAddress(crashed))) host_.Say(L"No browser opened. The address is in TESTING.md.");
    }

    static std::wstring Size(uint64_t bytes) {
        if (bytes < 1024) return std::to_wstring(bytes) + L" bytes";
        if (bytes < 1024 * 1024) return std::to_wstring((bytes + 512) / 1024) + L" KB";
        return std::to_wstring((bytes + 512 * 1024) / (1024 * 1024)) + L" MB";
    }
    static std::wstring Contents(const report::Made& made) {
        std::wstring text;
        for (const report::Item& i : made.items) text += i.name + L" (" + Size(i.bytes) + L"): " + i.what + L"\n";
        std::wstring summary = made.summary;
        std::erase(summary, L'\r');
        return text + L"\n" + summary;
    }

    Host& host_;
    Parts parts_;
    std::shared_ptr<Now> now_;
    mutable int ticks_ = 0;
    mutable bool read_ = false;
    mutable std::chrono::steady_clock::time_point readAt_;
};

std::unique_ptr<Page> MakeReportPage(Host& host);

}  // namespace rv::ui
