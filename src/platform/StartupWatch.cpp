// Adapted from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author),
// src/platform/StartupWatch.cpp at commit 088f0ed6b. Genkō's launch stage (CrashGuard,
// LaunchProgress) is replaced by MarkShown(); the rest as there.
#include "platform/StartupWatch.h"

#include <windows.h>
#include <winternl.h>
#include <intrin.h>

#include <atomic>
#include <cstdio>

#include "common/Exiting.h"
#include "common/Log.h"
#include "safetyhook.hpp"

namespace rv::startupwatch {
namespace {

using NtGetNextThreadFn = LONG(NTAPI*)(HANDLE, HANDLE, ACCESS_MASK, ULONG, ULONG, PHANDLE);
using NtQueryInformationThreadFn = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);

constexpr ULONG kThreadQuerySetWin32StartAddress = 9;
constexpr ULONG kThreadSuspendCount = 35;  // Windows 8.1 and later

NtGetNextThreadFn g_nextThread = nullptr;
NtQueryInformationThreadFn g_queryThread = nullptr;
ULONGLONG g_start = 0;
std::atomic<bool> g_shown{false};

// The loader lock's owner (PEB->LoaderLock, x64 offset 0x110), 0 if free. A plain read.
DWORD LoaderLockOwner(long* recursion) {
    const auto* peb = reinterpret_cast<const unsigned char*>(__readgsqword(0x60));
    if (!peb) return 0;
    const auto* lock = *reinterpret_cast<RTL_CRITICAL_SECTION* const*>(peb + 0x110);
    if (!lock) return 0;
    if (recursion) *recursion = lock->RecursionCount;
    return static_cast<DWORD>(reinterpret_cast<uintptr_t>(lock->OwningThread));
}

// Written straight to the file (Log.cpp LogRaw): the log's writer thread may be suspended too.
void Raw(const char* text, int length) {
    if (length > 0) LogRaw(text, static_cast<size_t>(length));
}

void Report(uint64_t quietMs) {
    char line[512];
    SYSTEMTIME st{};
    GetLocalTime(&st);
    long recursion = 0;
    const DWORD owner = LoaderLockOwner(&recursion);
    const safetyhook::FreezeStats fs = safetyhook::freeze_stats();
    Raw(line, std::snprintf(line, sizeof(line),
                            "[%02u:%02u:%02u.%03u] startup watch: no log line for %llu ms (%.1f s since the mod "
                            "loaded); the loader lock %s%lu (recursion %ld); hooks' thread freezes %llu, %llu "
                            "waited for another's, one in progress on thread %u\n",
                            st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
                            static_cast<unsigned long long>(quietMs), (GetTickCount64() - g_start) / 1000.0,
                            owner ? "held by thread " : "free ", owner, recursion,
                            static_cast<unsigned long long>(fs.freezes), static_cast<unsigned long long>(fs.waited),
                            fs.holder));
    if (!g_nextThread || !g_queryThread) {
        Raw(line, std::snprintf(line, sizeof(line), "startup watch:   the threads cannot be listed (ntdll)\n"));
        return;
    }
    int threads = 0, suspended = 0, listed = 0;
    HANDLE thread = nullptr;
    for (;;) {
        HANDLE next = nullptr;
        const LONG status = g_nextThread(GetCurrentProcess(), thread,
                                         THREAD_QUERY_INFORMATION | THREAD_QUERY_LIMITED_INFORMATION, 0, 0, &next);
        if (thread) CloseHandle(thread);
        if (status < 0) break;
        thread = next;
        ++threads;
        const DWORD tid = GetThreadId(thread);
        ULONG count = 0;
        long shown = -1;
        if (g_queryThread(thread, kThreadSuspendCount, &count, sizeof(count), nullptr) >= 0) {
            shown = static_cast<long>(count);
        }
        if (shown > 0) ++suspended;
        void* startAddress = nullptr;
        g_queryThread(thread, kThreadQuerySetWin32StartAddress, &startAddress, sizeof(startAddress), nullptr);
        const bool holds = tid == owner;
        const bool freezing = fs.holder && tid == fs.holder;
        if (Notable(shown, holds, freezing) && listed < 64) {
            ++listed;
            Raw(line, FormatThread(line, sizeof(line), tid, shown, reinterpret_cast<uint64_t>(startAddress), holds,
                                   freezing));
        }
    }
    Raw(line, std::snprintf(line, sizeof(line), "startup watch:   %d threads, %d suspended\n", threads, suspended));
}

DWORD WINAPI WatchThread(void*) {
    const exiting::ThreadScope scope("start-up watch");
    const Settings s;
    bool reported = false;
    uint64_t lastAtReport = 0;
    while (!exiting::Leaving()) {
        Sleep(static_cast<DWORD>(s.tickMs));
        const uint64_t now = GetTickCount64();
        const uint64_t last = LogLastTick();
        if (reported && StretchEnded(lastAtReport, last)) reported = false;
        const bool shown = g_shown.load(std::memory_order_acquire);
        const uint64_t quiet = last && now > last ? now - last : 0;
        switch (Decide(s, now - g_start, quiet, shown, reported)) {
            case Act::Stop:
                return 0;
            case Act::Report:
                Report(quiet);
                reported = true;
                lastAtReport = last;
                break;
            case Act::Wait:
                break;
        }
    }
    return 0;
}

}  // namespace

void Start() {
    g_start = GetTickCount64();
    if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
        g_nextThread = reinterpret_cast<NtGetNextThreadFn>(GetProcAddress(ntdll, "NtGetNextThread"));
        g_queryThread = reinterpret_cast<NtQueryInformationThreadFn>(GetProcAddress(ntdll, "NtQueryInformationThread"));
    }
    if (HANDLE t = CreateThread(nullptr, 64 * 1024, WatchThread, nullptr, 0, nullptr)) {
        CloseHandle(t);
        Log("startup watch: on (a quiet log for %llu s before the first frame in the headset: one report of the "
            "threads, the loader lock and the hooks' freezes; read only)",
            static_cast<unsigned long long>(Settings{}.quietMs / 1000));
    }
}

void MarkShown() {
    g_shown.store(true, std::memory_order_release);
}

}  // namespace rv::startupwatch
