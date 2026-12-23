#pragma once

// The installer's part of the launcher's window. Everything it decides is in InstallFlow.h.

#include <memory>

#include "launcher/Page.h"
#include "launcher/Upscalers.h"

namespace rv::ui {

Stand StandNow(Host& host);   // Home's big button, its sentence and the lamps: at once, from the last look
void LookAgain(Host& host);   // a new look on a thread of its own; Host::Redraw() when something changed

std::unique_ptr<Page> MakeSystemPage(Host& host);
std::unique_ptr<Page> MakeUpdatePage(Host& host);

UpscalerDesk UpscalersFor(Host& host);  // the cards, DLSS and its fetching, for Home and the Graphics page

// First thing in window mode, before the window is made. True: the installed launcher was started instead of this one (it is
// whole and not older), so just end. After an install or an update it also waits here until the old launcher has closed.
// Not for --start, --dry-run, --shot and the other words.
bool HandOver();

// `--check`: prints what the System page shows (the headset is not asked) and changes nothing. True: it was that word, end
// with `exitCode` (0: nothing stops a start, 1: something does).
bool InstallWords(int argc, wchar_t** argv, int& exitCode);

}  // namespace rv::ui
