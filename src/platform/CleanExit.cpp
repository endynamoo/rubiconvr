// The mod's exit (platform/CleanExit.h, docs/EXIT.md). New for Rubicon Eyes; the hook's guard and install log
// follow platform/BackgroundFocus.cpp.
#include "platform/CleanExit.h"

#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstring>

#include <safetyhook.hpp>

#include "common/Crumb.h"
#include "common/Log.h"
#include "render/HookTarget.h"

namespace rv::cleanexit {
namespace {

using PFN_ExitProcess = void(WINAPI*)(UINT);

// Never destroyed: a C runtime destroying its static objects on the way to ExitProcess would unhook it just before.
SafetyHookInline& g_hook = *new SafetyHookInline;
std::atomic<PFN_ExitProcess> g_original{nullptr};
exiting::WaitLimits g_limits;

// Waits, bounded, until the mod's threads have ended, and says how it went. Terminate: the headset's session
// is still alive.
exiting::Wait WaitForThreads() {
    const uint64_t start = GetTickCount64();
    exiting::Wait next;
    while ((next = exiting::Next(GetTickCount64() - start, exiting::Count(), g_limits)) == exiting::Wait::Keep)
        Sleep(2);
    char left[256];
    exiting::Names(left, sizeof(left));
    const auto ms = static_cast<unsigned long long>(GetTickCount64() - start);
    if (next == exiting::Wait::Terminate)
        Log("exit: after %llu ms the headset's session has still not ended (running: %s)", ms, left);
    else
        Log("exit: the headset's session and the mod's threads ended in %llu ms%s%s", ms, left[0] ? "; not waited for: " : "",
            left);
    return next;
}

void WINAPI HkExitProcess(UINT code) {
    PFN_ExitProcess call = g_original.load(std::memory_order_acquire);
    while (!call) {
        YieldProcessor();
        call = g_original.load(std::memory_order_acquire);
    }
    char running[256];
    exiting::Names(running, sizeof(running));
    exiting::OnExitCalled();
    crumb::ExitCalled(code);
    Log("exit: the game ends its process (ExitProcess %u): the mod stops first (running: %s)", code, running);
    const exiting::Wait next = WaitForThreads();
    const bool terminate = next == exiting::Wait::Terminate;
    // With what the log still holds, through a handle of its own: never waits for the log's writer.
    const char* last = terminate ? "exit: the process ends here, without the DLLs' own exits (the headset runtime's would "
                                   "crash)\n"
                                 : "exit: the mod is done; the game's exit goes on\n";
    LogRaw(last, std::strlen(last));
    if (terminate) TerminateProcess(GetCurrentProcess(), code);
    call(code);
}

bool InsideGameExe(const void* address) {
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    return hooktarget::InsideImage(reinterpret_cast<uintptr_t>(address), base, nt->OptionalHeader.SizeOfImage);
}

bool ModuleName(const void* address, char* name, size_t size) {
    HMODULE m = nullptr;
    name[0] = '\0';
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            static_cast<LPCWSTR>(address), &m) ||
        !m) {
        return false;
    }
    char path[MAX_PATH]{};
    GetModuleFileNameA(m, path, MAX_PATH);
    strncpy_s(name, size, hooktarget::BaseName(path), _TRUNCATE);
    return true;
}

bool InstallHook() {
    HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
    void* target = kernel32 ? reinterpret_cast<void*>(GetProcAddress(kernel32, "ExitProcess")) : nullptr;
    char name[MAX_PATH]{};
    if (!target || !ModuleName(target, name, sizeof(name)) || InsideGameExe(target) ||
        !hooktarget::AllowedExitModule(name)) {
        Log("exit: ExitProcess at %p is in %s: NOT hooked (only kernel32.dll and kernelbase.dll; never the game's exe)",
            target, name[0] ? name : "no module");
        return false;
    }
    g_hook = safetyhook::create_inline(target, reinterpret_cast<void*>(&HkExitProcess));
    if (!g_hook) {
        Log("exit: FAILED to hook ExitProcess at %p (%s)", target, name);
        return false;
    }
    g_original.store(g_hook.original<PFN_ExitProcess>(), std::memory_order_release);
    Log("exit: ExitProcess hooked at %p (%s): the mod's threads and the headset's session end before the game's "
        "process does (at most %llu ms)", target, name, static_cast<unsigned long long>(g_limits.headsetMs));
    return true;
}

// The phases as time passes, and a line for each.
DWORD WINAPI Watcher(void*) {
    exiting::Phase last = exiting::Phase::Running;
    for (;;) {
        const exiting::Phase now = exiting::Tick(GetTickCount64());
        if (now != last) {
            Log("exit: %s%s", exiting::PhaseName(now),
                now == exiting::Phase::Running   ? ": the game goes on after all; the mod works again"
                : now == exiting::Phase::Closing ? ": nothing of the game's is written, held or replayed any more"
                                                 : ": the mod's threads stop and the headset's session ends");
            last = now;
        }
        if (now == exiting::Phase::Leaving) return 0;
        Sleep(50);
    }
}

}  // namespace

bool Start(const exiting::WaitLimits& limits) {
    static std::atomic<bool> started{false};
    if (started.exchange(true)) return g_original.load(std::memory_order_acquire) != nullptr;
    g_limits = limits;
    const bool hooked = InstallHook();
    if (HANDLE t = CreateThread(nullptr, 64 * 1024, Watcher, nullptr, 0, nullptr)) CloseHandle(t);
    return hooked;
}

void OnClose() {
    exiting::OnClose(GetTickCount64());
    crumb::CloseAsked();
    Log("exit: the game's window is asked to close");
}

void OnWindowGone() {
    exiting::OnWindowGone(GetTickCount64());
    crumb::WindowGone();
    Log("exit: the game's window is being destroyed");
    if (g_original.load(std::memory_order_acquire)) return;
    // No hook on the process's end: this is the last place the game waits for us.
    exiting::OnExitCalled();
    WaitForThreads();
}

void Pause(uint32_t ms) {
    const uint64_t start = GetTickCount64();
    while (!exiting::Leaving()) {
        const uint64_t waited = GetTickCount64() - start;
        if (waited >= ms) return;
        const uint64_t left = ms - waited;
        Sleep(static_cast<DWORD>(left < 100 ? left : 100));
    }
}

}  // namespace rv::cleanexit
