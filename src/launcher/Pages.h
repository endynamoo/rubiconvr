#pragma once

// The launcher's pages, in the side bar's order. A new page is one line in Pages.cpp.

#include <functional>
#include <memory>
#include <vector>

#include "launcher/HomePage.h"
#include "launcher/Page.h"

namespace rv::ui {

struct Pages {
    std::vector<std::unique_ptr<Page>> all;
    HomePage* home = nullptr;  // one of them
};
Pages MakePages(Host& host, std::function<void()> beforeStart);

}  // namespace rv::ui
