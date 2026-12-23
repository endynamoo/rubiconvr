// The Report page with its real parts (launcher/ReportPage.h).
#include "launcher/ReportPage.h"

#include "launcher/SystemInfoWin.h"

namespace rv::ui {

std::unique_ptr<Page> MakeReportPage(Host& host) {
    ReportPage::Parts parts;
    parts.last = [&host] { return report::ReadLastRun(host.Where().data); };
    parts.make = [&host] {
        const Places at = host.Where();
        return report::Make({at.data, at.game, at.launcher}, sysinfo::Collect());
    };
    return std::make_unique<ReportPage>(host, std::move(parts));
}

}  // namespace rv::ui
