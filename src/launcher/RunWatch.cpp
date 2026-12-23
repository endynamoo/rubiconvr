// The watcher beside the running game (launcher/RunWatch.h).
#include "launcher/RunWatch.h"

#include <winevt.h>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "common/Crumb.h"
#include "launcher/LaunchRules.h"
#include "launcher/RunRecord.h"
#include "render/FrameRing.h"

namespace rv::runwatch {
namespace {

constexpr DWORD kLookMs = 500;
constexpr uint64_t kStretchMs = 2000;   // no picture for this long is written down
constexpr size_t kStretches = 20;       // that many of them
constexpr uint64_t kSaveMs = 15000;     // the record is kept up to date, for a PC that goes down
constexpr size_t kRunsKept = 10;

std::string Utf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring Name(const wchar_t* what, DWORD pid) { return std::wstring(L"Local\\RubiconVR_") + what + L"_" + std::to_wstring(pid); }

uint64_t Ticks(const FILETIME& t) { return static_cast<uint64_t>(t.dwHighDateTime) << 32 | t.dwLowDateTime; }  // 100 ns

bool Times(HANDLE process, uint64_t* created, uint64_t* ended) {
    FILETIME c{}, e{}, k{}, u{};
    if (!GetProcessTimes(process, &c, &e, &k, &u)) return false;
    *created = Ticks(c), *ended = Ticks(e);
    return true;
}

std::string LocalTime(uint64_t ticks) {
    const FILETIME utc{static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
    SYSTEMTIME s{}, local{};
    FileTimeToSystemTime(&utc, &s);
    SystemTimeToTzSpecificLocalTime(nullptr, &s, &local);
    char text[32];
    std::snprintf(text, sizeof(text), "%04u-%02u-%02u %02u:%02u:%02u", local.wYear, local.wMonth, local.wDay, local.wHour, local.wMinute, local.wSecond);
    return text;
}

uint64_t Now() {
    FILETIME t{};
    GetSystemTimeAsFileTime(&t);
    return Ticks(t);
}

// A new file beside it, then moved over it: never half a record.
bool WriteWhole(const std::wstring& path, const std::string& bytes) {
    const std::wstring temp = path + L".new";
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) && written == bytes.size();
    CloseHandle(file);
    if (ok && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    DeleteFileW(temp.c_str());
    return false;
}

void Prune(const std::wstring& folder) {
    std::vector<std::wstring> runs;
    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileW((folder + L"*.txt").c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        const std::wstring name = data.cFileName;
        if (name.size() > 4 && launch::IsBackupName(name.substr(0, name.size() - 4))) runs.push_back(name.substr(0, name.size() - 4));
    } while (FindNextFileW(find, &data));
    FindClose(find);
    std::sort(runs.begin(), runs.end(), launch::BackupOlder);
    for (size_t i = 0; i + kRunsKept < runs.size(); ++i) DeleteFileW((folder + runs[i] + L".txt").c_str());
}

// --- Windows' own entries ----------------------------------------------------------------------------------------

// "2026-12-22T18:58:17.4990000Z": the entries' times compare as text.
std::string UtcText(uint64_t ticks) {
    const FILETIME t{static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
    SYSTEMTIME s{};
    FileTimeToSystemTime(&t, &s);
    char text[40];
    std::snprintf(text, sizeof(text), "%04u-%02u-%02uT%02u:%02u:%02u", s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute, s.wSecond);
    return text;
}

// The entries of this kind since `from`, the newest first. It walks back from the end and stops at the first older one: a
// question with a filter would read the whole log when there is none, which can take many seconds.
std::vector<std::string> Events(const wchar_t* log, const char* provider, int id, uint64_t from) {
    std::vector<std::string> out;
    EVT_HANDLE all = EvtQuery(nullptr, log, L"*", EvtQueryChannelPath | EvtQueryReverseDirection);
    if (!all) return out;
    const std::string since = UtcText(from), kind = ">" + std::to_string(id) + "</EventID>";
    std::vector<wchar_t> text(1 << 14);
    EVT_HANDLE events[16]{};
    DWORD got = 0;
    bool older = false;
    for (int looked = 0; looked < 5000 && !older && EvtNext(all, 16, events, 2000, 0, &got); looked += static_cast<int>(got)) {
        for (DWORD i = 0; i < got; ++i) {
            DWORD used = 0, count = 0;
            bool read = !older && EvtRender(nullptr, events[i], EvtRenderEventXml, static_cast<DWORD>(text.size() * sizeof(wchar_t)), text.data(), &used, &count);
            if (!read && !older && GetLastError() == ERROR_INSUFFICIENT_BUFFER && used < (1u << 20)) {
                text.resize(used / sizeof(wchar_t) + 1);
                read = EvtRender(nullptr, events[i], EvtRenderEventXml, static_cast<DWORD>(text.size() * sizeof(wchar_t)), text.data(), &used, &count);
            }
            EvtClose(events[i]);
            if (!read) continue;
            const std::string xml = Utf8(text.data());
            const size_t at = xml.find("SystemTime=");
            if (at != std::string::npos && xml.compare(at + 12, since.size(), since) < 0) older = true;
            else if (xml.find(kind) != std::string::npos && xml.find(provider) != std::string::npos) out.push_back(xml);
        }
    }
    EvtClose(all);
    return out;
}

// One named value of an entry, only from the characters a module name, a number or a version has. Never the entry whole: it
// names the computer and the Windows account.
std::string Field(const std::string& xml, const std::string& name) {
    for (const char quote : {'\'', '"'}) {
        const std::string mark = "<Data Name=" + std::string(1, quote) + name + quote + ">";
        const size_t at = xml.find(mark);
        if (at == std::string::npos) continue;
        std::string out;
        for (size_t i = at + mark.size(); i < xml.size() && xml[i] != '<' && out.size() < 96; ++i) {
            const char c = xml[i];
            const bool good = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '_' || c == '-' || c == ' ' || c == '+';
            out += good ? c : '?';
        }
        return out;
    }
    return {};
}

// "module 1.2.3.4 + 0xfcb2, code 0xc0000005" for this very process, or empty.
std::string CrashEntry(DWORD pid, uint64_t from) {
    for (const std::string& xml : Events(L"Application", "Application Error", 1000, from)) {
        if (std::strtoul(Field(xml, "ProcessId").c_str(), nullptr, 16) != pid) continue;
        const size_t digits = Field(xml, "FaultingOffset").find_first_not_of('0');
        const std::string offset = Field(xml, "FaultingOffset");
        return Field(xml, "ModuleName") + ", version " + Field(xml, "ModuleVersion") + ", at +0x" +
               (digits == std::string::npos ? "0" : offset.substr(digits)) + ", code 0x" + Field(xml, "ExceptionCode");
    }
    return {};
}

// How often Windows restarted the graphics driver in this time.
size_t DriverResets(uint64_t from) { return Events(L"System", "Display", 4101, from).size(); }

// --- The record --------------------------------------------------------------------------------------------------

struct Watching {
    std::wstring path;
    std::string mod, how;
    DWORD pid = 0;
    uint64_t created = 0;
    const crumb::Box* box = nullptr;
    std::vector<std::string> stretches;
    size_t stretchCount = 0;
    std::string windows;
    size_t resets = 0;
    bool hung = false;
};

std::string Number(double v) {
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f", v);
    return text;
}

std::string RecordText(const Watching& w, const run::Facts& f, run::End end) {
    std::string t = std::string(run::kHead) + "\r\n";
    auto line = [&t](const char* name, const std::string& value) { t += std::string(name) + ": " + run::OneLine(value) + "\r\n"; };
    char code[64];
    std::snprintf(code, sizeof(code), "0x%08X", f.exitCode);
    const crumb::Seen& s = f.seen;
    line("verdict", run::EndName(end));
    line("bad", run::Bad(end) ? "yes" : "no");
    line("says", run::Says(end, f));
    line("started", LocalTime(w.created));
    line("written", LocalTime(Now()));
    line("seconds", Number(static_cast<double>(f.ranMs) / 1000.0));
    line("process", std::to_string(w.pid));
    line("from", w.how);
    line("mod", w.mod);
    if (f.ended) line("exit code", std::string(code) + (*run::CodeName(f.exitCode) ? std::string(", ") + run::CodeName(f.exitCode) : ""));
    if (!w.windows.empty()) line("Windows' entry", w.windows);
    if (w.resets) line("graphics driver restarts", std::to_string(w.resets));
    if (w.hung) line("window", "did not answer Windows");
    if (!s.there) {
        line("mod at work", "no: it never wrote a step");
    } else if (!s.readable) {
        line("mod at work", "yes, but of another version than this launcher");
    } else {
        line("mod at work", "yes");
        line("frames", std::to_string(s.frames));
        line("last frame before the end", s.frames ? Number(static_cast<double>(f.quietMs) / 1000.0) + " s, it took " + Number(s.lastUs / 1000.0) + " ms" : "none");
        line("last step", crumb::PlaceName(s.place));
        line("situation", s.sceneOn && s.scene < static_cast<uint32_t>(director::kStates) ? director::StateName(static_cast<director::State>(s.scene)) : "unknown");
        line("right eye", std::string(s.eyeBusy ? "at work" : "waiting") + ", " + std::to_string(s.eyeJobs) + " frames");
        line("headset", run::HeadsetSays(s));
        line("headset's step", framering::StageName(static_cast<framering::Stage>(s.xrStage)));
        line("asked to close", s.closeAsked ? "yes" : "no");
        line("window gone", s.windowGone ? "yes" : "no");
        line("left in order", s.exitCalled || s.detached ? "yes" : "no");
        if (s.deviceLost) {
            std::snprintf(code, sizeof(code), "0x%08X", s.deviceLost);
            line("graphics card gave up", code);
        }
        for (size_t i = 0; i < w.stretches.size(); ++i) line(("no picture " + std::to_string(i + 1)).c_str(), w.stretches[i]);
        if (w.stretchCount > w.stretches.size()) line("no picture, more", std::to_string(w.stretchCount - w.stretches.size()));
        line("last minute", crumb::LastMinute(*w.box));  // frames / the longest in ms, second by second
        t += std::string(run::kLines) + "\r\n" + crumb::LastLines(*w.box);
    }
    return t;
}

}  // namespace

bool Watched(DWORD pid) {
    HANDLE mutex = OpenMutexW(SYNCHRONIZE, FALSE, Name(L"watch", pid).c_str());
    if (mutex) CloseHandle(mutex);
    return mutex != nullptr;
}

bool Begin(HANDLE game, DWORD pid, const Start& start) {
    auto say = [&start](const std::string& line) {
        if (start.log) start.log(line);
    };
    uint64_t created = 0, ended = 0;
    if (start.dataDir.empty() || !Times(game, &created, &ended)) {
        say("watch: no watcher: no data folder or no start time");
        return false;
    }
    SYSTEMTIME n{};
    GetLocalTime(&n);
    const std::wstring folder = start.dataDir + L"runs\\";
    CreateDirectoryW(start.dataDir.c_str(), nullptr);
    CreateDirectoryW(folder.c_str(), nullptr);
    std::wstring run = launch::BackupName(n.wYear, n.wMonth, n.wDay, n.wHour, n.wMinute, n.wSecond);
    for (int i = 2; i < 100 && GetFileAttributesW((folder + run + L".txt").c_str()) != INVALID_FILE_ATTRIBUTES; ++i)
        run = run.substr(0, 15) + L"-" + std::to_wstring(i);

    HANDLE box = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(crumb::Box), Name(L"crumb", pid).c_str());
    HANDLE there = CreateEventW(nullptr, TRUE, FALSE, Name(L"watching", pid).c_str());
    std::wstring exe = start.launcherExe;
    if (exe.empty()) {
        exe.resize(32768);
        exe.resize(GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size())));
    }
    std::wstring data = start.dataDir;
    while (!data.empty() && data.back() == L'\\') data.pop_back();  // a last backslash would take the quote behind it along
    std::wstring line = L"\"" + exe + L"\" --watch " + std::to_wstring(pid) + L" " + std::to_wstring(created) + L" " + run + L" " +
                        (start.fromWindow ? L"window" : L"start") + L" \"" + data + L"\" \"" + std::wstring(start.mod.begin(), start.mod.end()) + L"\"";
    wchar_t system[MAX_PATH]{};
    GetSystemDirectoryW(system, MAX_PATH);
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    bool ok = false;
    if (!box || !there) {
        say("watch: no watcher: its memory or event could not be made (error " + std::to_string(GetLastError()) + ")");
    } else if (!CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, system, &si, &pi)) {
        say("watch: no watcher: it could not be started (error " + std::to_string(GetLastError()) + ")");
    } else {
        const HANDLE either[2] = {there, pi.hProcess};
        ok = WaitForMultipleObjects(2, either, FALSE, 3000) == WAIT_OBJECT_0;
        say(ok ? "watch: process " + std::to_string(pi.dwProcessId) + " watches the game from outside (run " + Utf8(run) + ")"
               : std::string("watch: the watcher did not report: how this run ends may not be written down"));
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    if (there) CloseHandle(there);
    if (box) CloseHandle(box);  // the watcher holds it now
    return ok;
}

int Watch(int argc, wchar_t** argv, const std::function<void()>& gameGone) {
    if (argc < 6) return 2;
    Watching w;
    w.pid = std::wcstoul(argv[0], nullptr, 10);
    w.created = _wcstoui64(argv[1], nullptr, 10);
    const std::wstring run = argv[2];
    const bool window = std::wstring(argv[3]) == L"window";
    w.how = window ? "the window" : "--start";
    w.mod = Utf8(argv[5]);
    if (!launch::IsBackupName(run)) return 2;
    const std::wstring folder = std::wstring(argv[4]) + L"\\runs\\";
    w.path = folder + run + L".txt";

    HANDLE one = CreateMutexW(nullptr, FALSE, Name(L"watch", w.pid).c_str());
    if (!one || GetLastError() == ERROR_ALREADY_EXISTS) return 3;  // never a second one for the same game
    HANDLE game = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, w.pid);
    uint64_t created = 0, ended = 0;
    if (!game || !Times(game, &created, &ended) || created != w.created) return 4;  // another process by now
    HANDLE section = OpenFileMappingW(FILE_MAP_READ, FALSE, Name(L"crumb", w.pid).c_str());
    w.box = section ? static_cast<const crumb::Box*>(MapViewOfFile(section, FILE_MAP_READ, 0, 0, sizeof(crumb::Box))) : nullptr;
    if (!w.box) return 5;
    if (HANDLE there = OpenEventW(EVENT_MODIFY_STATE, FALSE, Name(L"watching", w.pid).c_str())) {
        SetEvent(there);
        CloseHandle(there);
    }

    const uint64_t began = GetTickCount64();
    auto facts = [&](bool over, uint64_t tick) {
        run::Facts f;
        f.ended = over;
        f.seen = crumb::Look(*w.box);
        f.ranMs = over && ended > created ? (ended - created) / 10000 : (Now() - created) / 10000;
        f.quietMs = f.seen.frameAt && tick > f.seen.frameAt ? tick - f.seen.frameAt : 0;
        return f;
    };
    uint64_t stretchFrom = 0, savedAt = 0;
    std::string stretchWhere;
    auto endStretch = [&](uint64_t tick) {
        if (!stretchFrom) return;
        const uint64_t at = stretchFrom > began ? stretchFrom - began : 0;
        ++w.stretchCount;
        if (w.stretches.size() < kStretches)
            w.stretches.push_back(Number(static_cast<double>(tick - stretchFrom) / 1000.0) + " s, " + Number(static_cast<double>(at) / 1000.0) + " s after the start, in " + stretchWhere);
        stretchFrom = 0;
    };
    for (;;) {
        const uint64_t tick = GetTickCount64();
        const run::Facts f = facts(false, tick);
        const crumb::Seen& s = f.seen;
        const bool closing = s.closeAsked || s.windowGone || s.exitCalled;
        if (stretchFrom && (closing || s.frameAt > stretchFrom)) endStretch(s.frameAt > stretchFrom ? s.frameAt : tick);
        if (!stretchFrom && !closing && s.frameAt && f.quietMs >= kStretchMs) {
            stretchFrom = s.frameAt;
            stretchWhere = std::string(crumb::PlaceName(s.place)) + ", " +
                           (s.sceneOn && s.scene < static_cast<uint32_t>(director::kStates) ? director::StateName(static_cast<director::State>(s.scene)) : "situation unknown");
        }
        w.hung = stretchFrom && s.window && IsHungAppWindow(reinterpret_cast<HWND>(s.window));
        if (!savedAt || tick - savedAt >= kSaveMs) {
            savedAt = tick;
            WriteWhole(w.path, RecordText(w, f, run::End::Running));
        }
        if (WaitForSingleObject(game, kLookMs) == WAIT_OBJECT_0) break;
    }
    const uint64_t overAt = GetTickCount64();
    Times(game, &created, &ended);
    run::Facts f = facts(true, overAt - (Now() > ended ? (std::min<uint64_t>)((Now() - ended) / 10000, kLookMs * 4) : 0));
    DWORD code = 0;
    GetExitCodeProcess(game, &code);
    f.exitCode = code;
    CloseHandle(game);
    endStretch(overAt);
    const run::End end = run::Judge(f);
    WriteWhole(w.path, RecordText(w, f, end));  // at once: the player may press Report now
    if (gameGone) gameGone();
    if (run::Bad(end)) {
        // Windows writes its entry a moment later, and only for a crash.
        for (int i = 0; i < (run::CrashCode(code) ? 20 : 4) && w.windows.empty(); ++i) {
            Sleep(500);
            w.windows = CrashEntry(w.pid, w.created);
        }
        w.resets = DriverResets(w.created);
        WriteWhole(w.path, RecordText(w, f, end));
    }
    Prune(folder);
    CloseHandle(one);
    if (window && run::Bad(end) && end != run::End::NoMod) {  // the launcher that started it saw that itself, and says why
        std::wstring exe(32768, L'\0');
        exe.resize(GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size())));
        std::wstring line = L"\"" + exe + L"\" --page Report";
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    return 0;
}

}  // namespace rv::runwatch
