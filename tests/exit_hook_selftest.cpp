// The ExitProcess hook (src/platform/CleanExit.cpp, docs/EXIT.md), in child processes of this program: what ends
// before the process does, its exit code, and how long it takes. No game, no headset. Run:
//   build\bin\exit_hook_selftest.exe
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "platform/CleanExit.h"

namespace exiting = rv::exiting;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// Shared with the child: what its threads got done before the process ended.
struct Shared {
    volatile LONG ready;     // the threads are in their loops
    volatile LONG order;     // the next event's number
    volatile LONG headset;   // the headset session's end finished (its number, 0: never)
    volatile LONG worker;    // the worker left its loop
    volatile LONG hooked;
};
Shared* g_shared = nullptr;

void Mark(volatile LONG* at) { InterlockedExchange(at, InterlockedIncrement(&g_shared->order)); }

DWORD WINAPI Headset(void* stuck) {
    const exiting::ThreadScope scope("xr", exiting::Kind::Headset);
    InterlockedIncrement(&g_shared->ready);
    if (stuck) Sleep(INFINITE);  // a runtime that never returns
    while (!exiting::Leaving()) Sleep(1);
    Sleep(300);  // the session's end takes a while
    Mark(&g_shared->headset);
    return 0;
}

DWORD WINAPI Worker(void* stuck) {
    const exiting::ThreadScope scope("worker");
    InterlockedIncrement(&g_shared->ready);
    if (stuck) Sleep(INFINITE);
    while (!exiting::Leaving()) rv::cleanexit::Pause(5000);
    Mark(&g_shared->worker);
    return 0;
}

int Child(const std::string& mode, HANDLE mapping) {
    g_shared = static_cast<Shared*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)));
    if (!g_shared) return 99;
    exiting::WaitLimits limits;
    if (mode == "stuck-headset") limits.headsetMs = 600;
    if (mode == "stuck-worker") limits.workersMs = 400;
    if (mode != "no-hook") g_shared->hooked = rv::cleanexit::Start(limits) ? 1 : 0;
    CloseHandle(CreateThread(nullptr, 0, Headset, mode == "stuck-headset" ? &limits : nullptr, 0, nullptr));
    CloseHandle(CreateThread(nullptr, 0, Worker, mode == "stuck-worker" ? &limits : nullptr, 0, nullptr));
    while (g_shared->ready < 2) Sleep(1);
    if (mode == "return") return 44;  // the C runtime's exit, as the game's (kernel32!ExitProcess under it)
    ExitProcess(41);
}

struct Result {
    DWORD code = STILL_ACTIVE;
    uint64_t ms = 0;
    Shared s{};
};

Result Run(const char* mode) {
    Result r;
    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    HANDLE mapping = CreateFileMappingA(INVALID_HANDLE_VALUE, &inherit, PAGE_READWRITE, 0, sizeof(Shared), nullptr);
    auto* shared = static_cast<Shared*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)));
    char exe[MAX_PATH]{};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    char line[MAX_PATH + 96];
    std::snprintf(line, sizeof(line), "\"%s\" --child %s %llu", exe, mode,
                  static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(mapping)));
    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessA(nullptr, line, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &si, &pi)) return r;
    while (shared->ready < 2 && WaitForSingleObject(pi.hProcess, 1) == WAIT_TIMEOUT) {
    }
    const uint64_t t0 = GetTickCount64();
    if (WaitForSingleObject(pi.hProcess, 30000) == WAIT_TIMEOUT) TerminateProcess(pi.hProcess, 77);  // our own child
    WaitForSingleObject(pi.hProcess, 5000);
    r.ms = GetTickCount64() - t0;
    GetExitCodeProcess(pi.hProcess, &r.code);
    std::memcpy(&r.s, shared, sizeof(r.s));
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    UnmapViewOfFile(shared);
    CloseHandle(mapping);
    std::printf("      %s: exit code %lu after %llu ms; headset end %ld, worker end %ld, hooked %ld\n", mode, r.code,
                static_cast<unsigned long long>(r.ms), r.s.headset, r.s.worker, r.s.hooked);
    return r;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc == 4 && std::strcmp(argv[1], "--child") == 0)
        return Child(argv[2], reinterpret_cast<HANDLE>(static_cast<uintptr_t>(std::strtoull(argv[3], nullptr, 10))));

    // Upper times are wide: a busy CI machine. The lower ones are the point.
    Result r = Run("no-hook");
    Check(r.code == 41 && !r.s.headset, "without the hook: the process ends with the headset's session still alive");

    r = Run("clean");
    Check(r.s.hooked == 1, "ExitProcess is hooked (kernel32.dll)");
    Check(r.code == 41, "the exit code is the caller's");
    Check(r.s.headset > 0 && r.s.worker > 0, "the headset's session and the worker ended before the process");
    Check(r.ms >= 250 && r.ms < 10000, "as long as the session's end took");

    r = Run("return");
    Check(r.code == 44 && r.s.headset > 0 && r.s.worker > 0, "the same when main returns (the C runtime's exit)");

    r = Run("stuck-headset");
    Check(r.code == 41 && !r.s.headset, "a runtime that never returns: the process still ends, with its code");
    Check(r.ms >= 500 && r.ms < 10000, "after the limit, not before, and no hang");

    r = Run("stuck-worker");
    Check(r.code == 41 && r.s.headset > 0, "a worker that never ends: the session still ended first");
    Check(r.ms < 10000, "no hang");

    std::printf("exit_hook_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
