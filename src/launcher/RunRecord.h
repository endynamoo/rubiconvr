#pragma once

// How a run of the game ended (docs/CRASH-REPORT.md): the facts the watcher saw, the judgement on them, and the small
// text file it keeps of each run (%LOCALAPPDATA%\RubiconVR\runs\<date>-<time>.txt).
//
// The one thing to know about this game: asked to close, it shows no new picture for 6 to 19 seconds before it is gone
// (every run of 2026-12-22 that was closed by its window). That looks like a crash from inside a headset and is none:
// a request to close is looked at first.
//
// Pure (no Windows code): run_record_selftest.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <string_view>

#include "common/Crumb.h"
#include "director/Director.h"

namespace rv::run {

enum class End {
    Running,       // not over
    Closed,        // the player closed it, or it left in good order and nothing says otherwise
    ClosedItself,  // in good order, but in the middle of play and nobody asked
    Crashed,
    CrashedClosing,  // while it was closing: nothing of the player's was lost
    Froze,           // no picture for a while, then it was ended
    Stopped,         // gone from one moment to the next, no crash code: ended from outside, or by itself
    StoppedClosing,
    NoPicture,       // gone before its first picture
    NoMod,           // the mod never wrote a word
    Lost,            // the record stops while it ran: the PC, or our watcher, went down
};

inline const char* EndName(End e) {
    switch (e) {
        case End::Running: return "running";
        case End::Closed: return "closed";
        case End::ClosedItself: return "closed-itself";
        case End::Crashed: return "crashed";
        case End::CrashedClosing: return "crashed-closing";
        case End::Froze: return "froze";
        case End::Stopped: return "stopped";
        case End::StoppedClosing: return "stopped-closing";
        case End::NoPicture: return "no-picture";
        case End::NoMod: return "no-mod";
        case End::Lost: return "lost";
    }
    return "?";
}

struct Facts {
    bool ended = false;
    uint32_t exitCode = 0;
    uint64_t ranMs = 0;
    uint64_t quietMs = 0;  // from the last frame to the end (or to now)
    crumb::Seen seen;
};

constexpr uint64_t kFrozenMs = 10000;  // no frame for this long, and nobody asked it to close

// The launcher's own: it closed the game before it ran, and has said why (Easy Anti-Cheat came up). Nothing to report.
constexpr uint32_t kRefusedExit = 0x52564E4F;

// An exit code Windows gives a program that died of an error. -1 is not one: programs end themselves with it.
inline bool CrashCode(uint32_t code) {
    if (code == 0xFFFFFFFFu || code == 0xC000013Au) return false;  // ... nor is a console's Ctrl+C
    return (code & 0xC0000000u) == 0xC0000000u || code == 0x80000003u || code == 0x80000004u;
}

inline const char* CodeName(uint32_t code) {
    switch (code) {
        case 0xC0000005u: return "access violation";
        case 0xC0000006u: return "a file could not be read";
        case 0xC000001Du: return "illegal instruction";
        case 0xC0000094u: return "division by zero";
        case 0xC00000FDu: return "stack overflow";
        case 0xC0000142u: return "a DLL would not start";
        case 0xC0000374u: return "heap corruption";
        case 0xC0000409u: return "fast fail";
        case 0x80000003u: return "breakpoint";
        case 0xE06D7363u: return "C++ exception";
        default: return "";
    }
}

inline bool InPlay(const crumb::Seen& s) {
    const auto state = static_cast<director::State>(s.scene);
    return s.sceneOn && (state == director::State::Play || state == director::State::Scene || state == director::State::Dead);
}

inline End Judge(const Facts& f) {
    const crumb::Seen& s = f.seen;
    if (!f.ended) return End::Running;
    if (f.exitCode == kRefusedExit) return End::Closed;
    const bool crash = CrashCode(f.exitCode);
    const bool closing = s.closeAsked || s.windowGone || s.exitCalled;
    if (crash) return closing ? End::CrashedClosing : End::Crashed;
    if (!s.there) return End::NoMod;
    if (s.exitCalled || s.detached) {
        if (s.closeAsked) return End::Closed;
        if (s.deviceLost || f.quietMs >= kFrozenMs * 3) return End::ClosedItself;
        if (!s.frames) return End::NoPicture;
        return InPlay(s) ? End::ClosedItself : End::Closed;
    }
    if (closing) return End::StoppedClosing;
    if (!s.frames) return End::NoPicture;
    return f.quietMs >= kFrozenMs ? End::Froze : End::Stopped;
}

// Worth asking the player for a report.
inline bool Bad(End e) { return e != End::Running && e != End::Closed && e != End::StoppedClosing; }

inline std::string Time(uint64_t ms) {
    const uint64_t s = (ms + 500) / 1000;
    if (s < 90) return std::to_string(s) + (s == 1 ? " second" : " seconds");
    return std::to_string((s + 30) / 60) + " minutes";
}

// One sentence for the player.
inline std::string Says(End e, const Facts& f) {
    const std::string after = " after " + Time(f.ranMs);
    const std::string card = f.seen.deviceLost ? " The graphics card's driver gave up." : "";
    switch (e) {
        case End::Running: return "The game is running.";
        case End::Closed: return "The game closed normally" + after + ".";
        case End::ClosedItself: return "The game closed by itself" + after + "." + card;
        case End::Crashed: return "The game crashed" + after + "." + card;
        case End::CrashedClosing: return "The game crashed while it was closing.";
        case End::Froze: return "The game froze" + after + "." + card;
        case End::Stopped: return "The game ended suddenly" + after + "." + card;
        case End::StoppedClosing: return "The game was ended while it was closing.";
        case End::NoPicture: return "The game ended before its first picture.";
        case End::NoMod: return "The game ended before the mod was at work.";
        case End::Lost: return "The last run broke off: the PC or the launcher's watcher went down.";
    }
    return "";
}

// What the headset got, for a black one.
inline std::string HeadsetSays(const crumb::Seen& s) {
    static const char* const kStates[] = {"no session", "idle", "ready", "synchronized", "visible", "focused", "stopping", "loss pending", "exiting"};
    if (!s.readable) return "unknown";
    std::string out = s.xrState < 9 ? kStates[s.xrState] : "?";
    if (!s.xrFrames) return out + ", no frame was ever sent to it";
    return out + ", " + std::to_string(s.xrFrames) + " frames sent, " + std::to_string(s.xrPictures) + " with a picture";
}

// --- The file: "name: value" lines, then the log's last lines ----------------------------------------------------

inline constexpr std::string_view kHead = "rubicon run 1";
inline constexpr std::string_view kLines = "--- the log's last lines";

struct Record {
    std::map<std::string, std::string> values;
    std::string lines;
    std::string Get(const std::string& name) const {
        const auto at = values.find(name);
        return at == values.end() ? std::string() : at->second;
    }
};

// A value never breaks out of its line.
inline std::string OneLine(std::string v) {
    for (char& c : v) {
        if (static_cast<unsigned char>(c) < 0x20) c = ' ';
    }
    return v;
}

inline Record Parse(std::string_view text) {
    Record r;
    bool head = false;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        std::string_view line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (!head) {
            if (line != kHead) return {};
            head = true;
            continue;
        }
        if (line == kLines) {
            r.lines = std::string(text);
            break;
        }
        const size_t colon = line.find(": ");
        if (colon != std::string_view::npos) r.values[std::string(line.substr(0, colon))] = std::string(line.substr(colon + 2));
    }
    return r;
}

}  // namespace rv::run
