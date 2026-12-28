// The hook guard: nothing in the game's exe is hooked (src/render/HookTarget.h). Run:
//   build\bin\hook_target_selftest.exe
#include <cstdio>
#include <cstring>

#include "render/HookTarget.h"

using namespace rv::hooktarget;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
}  // namespace

int main() {
    const uintptr_t base = 0x140000000ull;
    const size_t size = 0x6A00000;
    Check(InsideImage(base, base, size), "the exe's first byte: inside");
    Check(InsideImage(base + size - 1, base, size), "its last byte: inside");
    Check(!InsideImage(base + size, base, size), "just past it: outside");
    Check(!InsideImage(base - 1, base, size), "just before it: outside");
    Check(!InsideImage(0x7FFB12340000ull, base, size), "dxgi.dll's code: outside");
    Check(!InsideImage(base, 0, size), "no base: never inside");

    Check(std::strcmp(BaseName("C:\\Windows\\System32\\dxgi.dll"), "dxgi.dll") == 0, "a path's file name");
    Check(std::strcmp(BaseName("dxgi.dll"), "dxgi.dll") == 0, "a bare name");
    Check(std::strcmp(BaseName(nullptr), "") == 0, "no path");

    Check(AllowedModule("dxgi.dll", true) && AllowedModule("DXGI.DLL", true), "dxgi.dll is allowed, any case");
    Check(!AllowedModule("armoredcore6.exe", true), "the game's exe never");
    Check(!AllowedModule("dxgi.dll.bak", true) && !AllowedModule("dxg", true), "only the exact name");
    Check(!AllowedModule("GameOverlayRenderer64.dll", true) && !AllowedModule(nullptr, true), "nothing else");
    Check(AllowedModule("d3d12.dll", true) && AllowedModule("D3D12Core.dll", true), "the D3D12 runtime (the NS probe)");
    Check(!AllowedModule("d3d12core.dll.old", true) && !AllowedModule("d3d11.dll", true) && !AllowedModule("d3d12", true),
          "only the runtime's exact names");
    // ReShade is a dxgi.dll (or a d3d12.dll) beside the game: its wrappers are not the runtime.
    Check(!AllowedModule("dxgi.dll", false) && !AllowedModule("d3d12.dll", false), "a mod's file of the same name never");
    Check(AllowedModule("D3D12Core.dll", false), "D3D12Core.dll a game brings itself");
    Check(!AllowedDisplayModule("dxgi.dll", false) && !AllowedDisplayModule("user32.dll", false), "render size: only Windows' own files");

    // The input hooks' list: the system XInput/DirectInput DLLs and Steam's, never the exe.
    Check(AllowedInputModule("XINPUT9_1_0.dll") && AllowedInputModule("xinput1_4.dll") &&
              AllowedInputModule("XInput1_3.dll"),
          "input: every XInput DLL, any case");
    Check(AllowedInputModule("DINPUT8.dll"), "input: dinput8.dll");
    Check(AllowedInputModule("steam_api64.dll") && AllowedInputModule("steamclient64.dll"), "input: Steam's DLLs");
    Check(!AllowedInputModule("armoredcore6.exe"), "input: the game's exe never");
    Check(!AllowedInputModule("dxgi.dll") && !AllowedInputModule("gameoverlayrenderer64.dll") &&
              !AllowedInputModule("xinput1_4.dll.bak") && !AllowedInputModule(nullptr),
          "input: nothing else");
    Check(!AllowedModule("steamclient64.dll", true), "the render list stays dxgi.dll only");

    // The render size hooks: dxgi.dll and user32.dll (system DLLs), never the exe or the game's AGS.
    Check(AllowedDisplayModule("dxgi.dll", true) && AllowedDisplayModule("USER32.dll", true), "render size: dxgi and user32");
    Check(!AllowedDisplayModule("armoredcore6.exe", true) && !AllowedDisplayModule("amd_ags_x64.dll", true) &&
              !AllowedDisplayModule("win32u.dll", true) && !AllowedDisplayModule("user32.dll.bak", true) &&
              !AllowedDisplayModule(nullptr, true),
          "render size: nothing else");
    Check(!AllowedModule("user32.dll", true), "the render list does not take user32");

    // The background focus hooks: user32.dll only.
    Check(AllowedFocusModule("user32.dll") && AllowedFocusModule("USER32.DLL"), "focus: user32, any case");
    Check(!AllowedFocusModule("armoredcore6.exe") && !AllowedFocusModule("dxgi.dll") &&
              !AllowedFocusModule("win32u.dll") && !AllowedFocusModule("gameoverlayrenderer64.dll") &&
              !AllowedFocusModule("user32.dll.bak") && !AllowedFocusModule(nullptr),
          "focus: nothing else");

    // The exit hook: kernel32.dll and kernelbase.dll only (ExitProcess).
    Check(AllowedExitModule("KERNEL32.DLL") && AllowedExitModule("kernelbase.dll"), "exit: kernel32 and kernelbase");
    Check(!AllowedExitModule("armoredcore6.exe") && !AllowedExitModule("ntdll.dll") && !AllowedExitModule("user32.dll") &&
              !AllowedExitModule("kernel32.dll.bak") && !AllowedExitModule(nullptr),
          "exit: nothing else");
    Check(!AllowedModule("kernel32.dll", true) && !AllowedInputModule("kernel32.dll") && !AllowedFocusModule("kernel32.dll"),
          "no other list takes kernel32");

    std::printf("hook_target_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
