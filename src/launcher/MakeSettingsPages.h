#pragma once

// The player's pages, for the list in Pages.cpp (docs/LAUNCHER-SETTINGS.md).

#include <memory>

#include "launcher/Page.h"

namespace rv::ui {

std::unique_ptr<Page> MakeGraphicsPage(Host& host);
std::unique_ptr<Page> MakeHeadsetPage(Host& host);
std::unique_ptr<Page> MakeComfortPage(Host& host);
std::unique_ptr<Page> MakeCombatPage(Host& host);
std::unique_ptr<Page> MakeControlsPage(Host& host);

}  // namespace rv::ui
