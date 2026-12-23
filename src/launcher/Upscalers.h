#pragma once

// What the pages need to know about the upscalers on this PC, and what they may ask for: the seam between the page rows (PictureRows.h) and the
// installer that has the files and the network (InstallFlow.h). No Windows code.

#include <functional>
#include <string>

#include "launcher/Addon.h"
#include "launcher/Card.h"
#include "launcher/GameResolution.h"
#include "launcher/Page.h"

namespace rv::ui {

// Where the fetching of DLSS stands.
enum class Fetch {
    No,       // nothing is going on
    Asking,   // GitHub: is it there for this version, how large
    Loading,  // on its way, into memory
    Waiting,  // whole and checked; the game runs, and its files cannot be changed under it
    Placing,  // being put beside the mod
};

struct UpscalerNow {
    bool looked = false;     // the first look is done; before it nothing is said about files
    bool installed = true;   // the mod is on this PC: DLSS has a folder to go into
    card::Card card;
    bool fsrFile = true;     // AMD's DLL is beside the mod
    addon::Seen dlss;
    Fetch fetch = Fetch::No;
    float part = -1;         // Loading: 0 to 1; below 0: no telling
    long long size = 0;      // of the download, bytes
    std::wstring failed;     // why the last try did not work; empty: it did, or there was none
    res::Size asked;         // each eye's size as the headset's software asks for it; not Valid(): it has not answered yet
};

struct UpscalerDesk {
    std::function<UpscalerNow()> now;                      // at once, from the last look
    std::function<void(std::function<void()> then)> get;   // DLSS, all of it: the terms, the download, the checks, the files. `then`: they are in
    std::function<void()> stop;                            // a download on its way; also takes back what is said about the last one
    std::function<bool()> tick;                            // about 10 times a second while a page with it is in view. True: draw again
    std::function<void(bool)> hold;                        // the game is being started: no file is changed meanwhile
    std::function<std::wstring()> terms;
};

// Asked once, with NVIDIA's terms under it. `size`: "58 MB".
inline Question DlssQuestion(const std::wstring& size, std::wstring terms, std::function<void()> then) {
    Question q;
    q.title = L"DLSS from NVIDIA";
    q.text = L"DLSS is NVIDIA's own software, not part of Rubicon Eyes, and has terms of its own. If you accept them, " + size +
             L" are fetched from our release on GitHub, checked and turned on.";
    q.yes = L"Accept";
    q.then = std::move(then);
    q.paper = std::move(terms);
    return q;
}

}  // namespace rv::ui
