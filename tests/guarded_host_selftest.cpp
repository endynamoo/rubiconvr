// The real rubiconvr.asi in a process with Control Flow Guard on (docs/SIGNING.md, cmake/TrustedFiles.cmake): do our hooks
// live with the guard? guarded_game.exe (this same file, built with RV_GUARDED_GAME) is the "game", copied into a folder of its own beside
// the tests, with the mod and its switch files. Never into Temp, and never a copy of the test itself: a program that copies itself there and
// loads a library that hooks is what Windows Defender took for a trojan on 2026-12-22. The game
// loads the mod first, as the launcher does, then makes a Direct3D 12 device on the software renderer (WARP), a window and a
// swap chain, draws and presents 90 frames, asks user32 what the mod answers, and leaves by ExitProcess, which the
// mod hooks too. No headset, no game: the OpenXR runtime is pointed at nothing. Then the same in a folder without any switch file, as a
// new player has it: everything that ships (common/ShippedSwitches.h) is on, and a headset is missing.
// And the guard is real: a second child makes a call to an address that is no function, and must be stopped for it.
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>

#include "render/RenderSizeMath.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "user32.lib")

namespace {

constexpr DWORD kGoodExit = 7;
constexpr DWORD kNoGraphics = 5;
constexpr DWORD kGuardStopped = 0xC0000409;  // STATUS_STACK_BUFFER_OVERRUN: a fast fail, here the guard's

constexpr const wchar_t* kGame = L"guarded_game.exe";

int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

[[noreturn]] void Fail(const char* what, long code) {
    std::printf("host: %s failed (0x%08lX)\n", what, static_cast<unsigned long>(code));
    std::fflush(stdout);
    ExitProcess(3);
}
#define MUST(call) \
    if (const HRESULT hr = (call); FAILED(hr)) Fail(#call, hr)
// What a machine without a desktop or without WARP cannot give is no fault of the hooks: those would crash, not say no.
[[noreturn]] void Skip(const char* what, long code) {
    std::printf("host: SKIP: %s says 0x%08lX on this machine\n", what, static_cast<unsigned long>(code));
    std::fflush(stdout);
    ExitProcess(kNoGraphics);
}
#define NEED(call) \
    if (const HRESULT hr = (call); FAILED(hr)) Skip(#call, hr)

bool GuardIsOn() {
    PROCESS_MITIGATION_CONTROL_FLOW_GUARD_POLICY policy{};
    return GetProcessMitigationPolicy(GetCurrentProcess(), ProcessControlFlowGuardPolicy, &policy, sizeof(policy)) &&
           policy.EnableControlFlowGuard;
}

using Plain = int (*)();
int Seven() { return 7; }

// A call into the middle of a function: only the guard minds.
int BadCall() {
    volatile Plain target = &Seven;
    const Plain wrong = reinterpret_cast<Plain>(reinterpret_cast<uintptr_t>(target) + 16);
    return wrong();
}

int Host(const std::wstring& dir) {
    std::printf("host: Control Flow Guard %s\n", GuardIsOn() ? "on" : "OFF");
    if (!GuardIsOn()) return 4;
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, rv::rendersize::ReadyEventName(GetCurrentProcessId()).c_str());
    if (!LoadLibraryW((dir + L"rubiconvr.asi").c_str())) Fail("loading rubiconvr.asi", static_cast<long>(GetLastError()));
    if (WaitForSingleObject(ready, 10000) != WAIT_OBJECT_0) Fail("the mod's early hooks", 0);
    Sleep(2000);  // the later hooks

    IDXGIFactory4* factory = nullptr;
    NEED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)));
    IDXGIAdapter* warp = nullptr;
    NEED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)));
    ID3D12Device* device = nullptr;
    NEED(D3D12CreateDevice(warp, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)));
    ID3D12CommandQueue* queue = nullptr;
    D3D12_COMMAND_QUEUE_DESC queueDesc{};
    MUST(device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue)));

    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"RvGuardedHost";
    RegisterClassW(&wc);
    HWND window = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP, 0, 0, 320, 180, nullptr,
                                  nullptr, wc.hInstance, nullptr);
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = 320;
    desc.Height = 180;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    IDXGISwapChain1* chain1 = nullptr;
    NEED(factory->CreateSwapChainForHwnd(queue, window, &desc, nullptr, nullptr, &chain1));
    IDXGISwapChain3* chain = nullptr;
    MUST(chain1->QueryInterface(IID_PPV_ARGS(&chain)));

    ID3D12DescriptorHeap* heap = nullptr;
    D3D12_DESCRIPTOR_HEAP_DESC heapDesc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 2, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    MUST(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&heap)));
    const UINT step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    ID3D12Resource* buffers[2]{};
    for (UINT i = 0; i < 2; ++i) {
        MUST(chain->GetBuffer(i, IID_PPV_ARGS(&buffers[i])));
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = heap->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += static_cast<SIZE_T>(i) * step;
        device->CreateRenderTargetView(buffers[i], nullptr, rtv);
    }
    ID3D12CommandAllocator* allocator = nullptr;
    MUST(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator)));
    ID3D12GraphicsCommandList* list = nullptr;
    MUST(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, nullptr, IID_PPV_ARGS(&list)));
    MUST(list->Close());
    ID3D12Fence* fence = nullptr;
    MUST(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)));
    HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    for (UINT64 frame = 1; frame <= 90; ++frame) {
        for (MSG msg; PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE);) DispatchMessageW(&msg);
        const UINT i = chain->GetCurrentBackBufferIndex();
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = heap->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += static_cast<SIZE_T>(i) * step;
        MUST(allocator->Reset());
        MUST(list->Reset(allocator, nullptr));
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Transition = {buffers[i], D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, D3D12_RESOURCE_STATE_PRESENT,
                              D3D12_RESOURCE_STATE_RENDER_TARGET};
        list->ResourceBarrier(1, &barrier);
        list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        const float colour[4] = {0.1f, 0.2f, 0.3f, 1.0f};
        list->ClearRenderTargetView(rtv, colour, 0, nullptr);
        std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        list->ResourceBarrier(1, &barrier);
        MUST(list->Close());
        ID3D12CommandList* lists[] = {list};
        queue->ExecuteCommandLists(1, lists);
        MUST(queue->Signal(fence, frame));
        MUST(chain->Present(0, 0));
        MUST(fence->SetEventOnCompletion(frame, done));
        if (WaitForSingleObject(done, 20000) != WAIT_OBJECT_0) Fail("the frame's fence", 0);
        POINT cursor{};
        RECT rect{};
        GetCursorPos(&cursor);
        GetWindowRect(GetDesktopWindow(), &rect);
        (void)GetForegroundWindow(), (void)GetFocus(), (void)GetAsyncKeyState(VK_F24), (void)GetSystemMetrics(SM_CXSCREEN);
    }
    std::printf("host: 90 frames presented\n");
    std::fflush(stdout);
    ExitProcess(kGoodExit);
}

DWORD RunChild(const std::wstring& exe, const std::wstring& arguments, const std::wstring& dir) {
    std::wstring line = L"\"" + exe + L"\" " + arguments;
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    std::fflush(stdout);
    if (!CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, TRUE, 0, nullptr, dir.c_str(), &si, &pi)) return GetLastError();
    DWORD code = 0;
    if (WaitForSingleObject(pi.hProcess, 90000) != WAIT_OBJECT_0) {
        TerminateProcess(pi.hProcess, 99);
        WaitForSingleObject(pi.hProcess, 5000);
    }
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code;
}

int Count(const std::string& text, const char* what) {
    int n = 0;
    for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) ++n;
    return n;
}

// A folder made here: files only.
void Clear(const std::wstring& dir) {
    WIN32_FIND_DATAW data{};
    if (HANDLE find = FindFirstFileW((dir + L"*").c_str(), &data); find != INVALID_HANDLE_VALUE) {
        do {
            if (!(data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) DeleteFileW((dir + data.cFileName).c_str());
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }
    RemoveDirectoryW(dir.c_str());
}

// Only the program and the mod in the folder, and no launcher.ini either: LOCALAPPDATA is pointed at the folder.
void NewPlayer(const std::wstring& bin) {
    const std::wstring dir = bin + L"guarded new player " + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + L"\\";
    if (!CreateDirectoryW(dir.c_str(), nullptr) || !CopyFileW((bin + kGame).c_str(), (dir + kGame).c_str(), TRUE) ||
        !CopyFileW((bin + L"rubiconvr.asi").c_str(), (dir + L"rubiconvr.asi").c_str(), TRUE)) {
        Check(false, "a new player's folder");
        return;
    }
    SetEnvironmentVariableW(L"XR_RUNTIME_JSON", (dir + L"none.json").c_str());
    SetEnvironmentVariableW(L"LOCALAPPDATA", dir.c_str());
    const DWORD code = RunChild(dir + kGame, L"host", dir);
    std::printf("     a new player's folder, no switch file: exit 0x%08lX\n", code);
    Check(code == kGoodExit, "with everything that ships on and no headset, 90 frames and an orderly end");
    std::ifstream file(dir + L"rubiconvr.log", std::ios::binary);
    const std::string log((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    file.close();
    const int before = g_failures;
    Check(log.find("switches: from a file: - | as shipped: native, cam_head, vrik, vr_ui, upscale, pace, body_lock, boost_steer, aim, aim_dots, "
                   "reload, holsters, sword, sword_push, sword_slash, sparks, wreck, boom, reload_sign, focus, weight, icons, spectator, comfort | off by a .off name: - | chosen in the launcher: -") != std::string::npos,
          "the log says that all of it is as shipped");
    Check(log.find("native stereo is ARMED") != std::string::npos, "true stereo is armed");
    Check(log.find("NATIVE STEREO on a projection layer") != std::string::npos, "... and goes to its own layer");
    Check(log.find("the VR UI is on") != std::string::npos, "the HUD's own layer is on");
    Check(Count(log, "FAILED to hook") == 0 && Count(log, "IGNORED") == 0, "no hook failed, no word was ignored");
    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileW((dir + L"rubiconvr_*.csv").c_str(), &data);
    Check(find == INVALID_HANDLE_VALUE, "no trace file was begun");
    if (find != INVALID_HANDLE_VALUE) FindClose(find);
    if (g_failures != before) std::printf("---- rubiconvr.log\n%s\n----\n", log.c_str());
    Clear(dir);
}

}  // namespace

int main(int argc, char** argv) {
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    const std::wstring exe = self;
    const std::wstring bin = exe.substr(0, exe.find_last_of(L'\\') + 1);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#ifdef RV_GUARDED_GAME
    return argc > 1 && !std::strcmp(argv[1], "host") ? Host(bin) : 1;
#else
    if (argc > 1 && !std::strcmp(argv[1], "bad")) return BadCall();

    // A folder of its own: the mod writes its log and reads its switches beside the program.
    const std::wstring dir = bin + L"guarded game " + std::to_wstring(GetCurrentProcessId()) + L"-" +
                             std::to_wstring(GetTickCount64()) + L"\\";
    if (!CreateDirectoryW(dir.c_str(), nullptr)) {
        std::printf("FAIL no folder for the test\n");
        return 1;
    }
    const wchar_t* const names[] = {kGame, L"rubiconvr.asi", L"rubiconvr_native.txt", L"rubiconvr_ns_probe.txt",
                                    L"rubiconvr_vr_ui.txt", L"rubiconvr_render_size.txt", L"rubiconvr_pace.txt", L"rubiconvr.log",
                                    L"rubiconvr_bridge.txt"};
    Check(CopyFileW((bin + names[0]).c_str(), (dir + names[0]).c_str(), TRUE) && CopyFileW((bin + names[1]).c_str(), (dir + names[1]).c_str(), TRUE),
          "the program and the built mod in a folder of their own");
    std::ofstream(dir + names[2]) << "on\n";
    std::ofstream(dir + names[3]) << "\n";
    std::ofstream(dir + names[4]) << "on\n";
    std::ofstream(dir + names[5]) << "size 640x360\n";
    std::ofstream(dir + names[6]) << "long on\n";
    SetEnvironmentVariableW(L"XR_RUNTIME_JSON", (dir + L"none.json").c_str());

    const DWORD bad = RunChild(exe, L"bad", dir);
    std::printf("     a call to an address that is no function: exit 0x%08lX\n", bad);
    Check(bad == kGuardStopped, "the guard stops a wrong call");

    const DWORD code = RunChild(dir + names[0], L"host", dir);
    std::printf("     the host with the mod: exit 0x%08lX\n", code);
    if (code == kNoGraphics) {
        std::printf("SKIP no window or no WARP device here: only the hooks' installation is checked\n");
    } else {
        Check(code == kGoodExit, "with the mod's hooks in, 90 frames and an orderly end under the guard");
    }

    std::ifstream file(dir + names[7], std::ios::binary);
    const std::string log((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    file.close();
    const int hooked = Count(log, " hooked at 0") + Count(log, "inline-hooked at 0");
    std::printf("     the mod's log: %zu bytes, %d functions hooked one by one, %d failed\n", log.size(), hooked, Count(log, "FAILED to hook"));
    Check(hooked >= (code == kNoGraphics ? 5 : 15), "the hooks went in");
    Check(Count(log, "FAILED to hook") == 0, "none failed");
    if (code != kNoGraphics) Check(log.find("mirror recording installed") != std::string::npos, "native stereo's command list hooks went in");
    Check(log.find("ExitProcess hooked") != std::string::npos, "the exit hook went in");
    if (g_failures) std::printf("---- rubiconvr.log\n%s\n----\n", log.c_str());

    Clear(dir);

    if (code != kNoGraphics) NewPlayer(bin);
    std::printf("guarded_host_selftest: %d failure(s)\n", g_failures);
    return g_failures ? 1 : 0;
#endif
}
