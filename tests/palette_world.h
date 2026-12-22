#pragma once

// What the palette module's live self-tests stand on: the hooks, the bridge, the camera and the log as stand-ins, one
// block of memory with everything of the made-up game in it, an upload ring, a descriptor heap, the VRIK body's answer,
// and the comparison of what a draw reads with what it should. One test program includes it once.

#include <d3d12.h>
#include <windows.h>
#include <timeapi.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "body/AcEyes.h"
#include "body/AcLayout.h"
#include "body/CamRig.h"
#include "bridge/Bridge.h"
#include "nstereo/BoundPlaces.h"
#include "palette_rig.h"
#include "render/CamWrite.h"
#include "render/ListMirror.h"
#include "render/NsProbe.h"
#include "render/NsReplay.h"
#include "render/Palette.h"
#include "render/PresentHook.h"
#include "xr/HandPose.h"

using namespace palettetest;
using rv::listmirror::PaletteEvent;

namespace {

int g_failures = 0;
bool g_verbose = false;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// ---- The stand-ins' state ----------------------------------------------------------------------------------------

std::mutex g_logMutex;
std::vector<std::string> g_logLines;
int Logged(const char* part) {
    std::lock_guard lock(g_logMutex);
    int n = 0;
    for (const std::string& l : g_logLines) n += l.find(part) != std::string::npos;
    return n;
}
std::string LastLogged(const char* part) {
    std::lock_guard lock(g_logMutex);
    for (auto it = g_logLines.rbegin(); it != g_logLines.rend(); ++it)
        if (it->find(part) != std::string::npos) return *it;
    return "";
}

PaletteEvent g_event = nullptr;
std::unordered_map<uint64_t, rv::nstereo::RootLayout> g_rootLayouts;  // the game's root signatures (made before the module looks)
std::atomic<bool> g_gate{false};

// Memory the bridge may read: one block, everything of the game's in it.
constexpr size_t kArena = 1u << 20;
alignas(4096) uint8_t g_arena[kArena];
std::atomic<uintptr_t> g_poseAt{0};   // the pose's array, and how often it was read
std::atomic<uint32_t> g_poseReads{0};
class ArenaSpace final : public rv::bridge::Space {
public:
    bool Query(uintptr_t a, rv::bridge::Region* out) override {
        const auto base = reinterpret_cast<uintptr_t>(g_arena);
        if (a < base || a - base >= kArena) return false;
        *out = {base, kArena, true, true, true, false};
        return true;
    }
    bool RawRead(uintptr_t a, void* dst, size_t n) override {
        std::memcpy(dst, reinterpret_cast<const void*>(a), n);
        if (a == g_poseAt.load(std::memory_order_relaxed)) g_poseReads.fetch_add(1);
        return true;
    }
    bool RawWrite(uintptr_t, const void*, size_t) override { return false; }  // the module never writes the game's memory
    uint64_t NowMs() override { return GetTickCount64(); }
};
ArenaSpace g_space;
rv::bridge::Memory g_mem;
rv::bridge::AddressTable g_table;
rv::body::Layout g_layout;
std::mutex g_layoutMutex;
std::atomic<uint32_t> g_layoutGen{1};

// Upload memory (the CPU's view), and a buffer only the GPU sees.
constexpr uint64_t kUploadVa = 0x200000000ull, kGpuVa = 0x900000000ull;
constexpr size_t kUpload = 16u << 20, kGpu = 1u << 16;
alignas(4096) uint8_t g_upload[kUpload];
alignas(4096) uint8_t g_gpu[kGpu];

}  // namespace

// ---- The stand-ins -----------------------------------------------------------------------------------------------------

namespace rv {
void Log(const char* fmt, ...) {
    char s[4096];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(s, sizeof(s), fmt, a);
    va_end(a);
    std::lock_guard lock(g_logMutex);
    g_logLines.push_back(s);
    if (g_verbose) std::printf("    | %s\n", s);
}
namespace bridge {
Memory& Mem() { return g_mem; }
const AddressTable& Table() { return g_table; }
bool Has(Feature) { return true; }
}  // namespace bridge
namespace acEyes {
uint32_t LayoutGeneration() { return g_layoutGen.load(); }
uint32_t CopyLayout(body::Layout* out) {
    std::lock_guard lock(g_layoutMutex);
    *out = g_layout;
    return g_layoutGen.load();
}
}  // namespace acEyes
namespace camwrite {
bool AcEyesOn() { return g_gate.load(); }
bool HeadAtEyes() { return g_gate.load(); }
size_t CameraCandidates(CameraCandidate* out, size_t max) {
    if (!max) return 0;
    *out = CameraCandidate{};
    out->world[0] = out->world[5] = out->world[10] = out->world[15] = 1;
    out->world[12] = 777;
    return 1;
}
}  // namespace camwrite
namespace nsprobe {
bool UploadCpu(uint64_t va, uint8_t** cpu, size_t* avail) {
    if (va < kUploadVa || va - kUploadVa >= kUpload) return false;
    *cpu = g_upload + (va - kUploadVa);
    *avail = kUpload - static_cast<size_t>(va - kUploadVa);
    return true;
}
size_t UploadList(uint64_t* vas, uint64_t* sizes, size_t max) {
    if (!max) return 0;
    vas[0] = kUploadVa;
    sizes[0] = kUpload;
    return 1;
}
bool TargetSize(uint64_t handle, uint32_t* w, uint32_t* h) {
    *w = handle == 2 ? 2048 : 2560;  // 2: a shadow map; else the screen's depth
    *h = handle == 2 ? 2048 : 1440;
    return true;
}
}  // namespace nsprobe
namespace nsreplay {
bool Armed() { return true; }
void ScreenSize(uint32_t* w, uint32_t* h) { *w = 2560, *h = 1440; }
const nstereo::RootLayout* RootLayoutOf(uint64_t signature) {
    const auto it = g_rootLayouts.find(signature);
    return it != g_rootLayouts.end() ? &it->second : nullptr;  // not registered: a signature whose bytes were not read
}
}  // namespace nsreplay
namespace listmirror {
bool Installed() { return true; }
void SetPaletteEvent(PaletteEvent fn) { g_event = fn; }
}  // namespace listmirror
namespace presenthook {
bool InPresent() { return false; }
}  // namespace presenthook
namespace xrinput {
bool NewestHands(stereo::HandsSnapshot* out) {
    *out = stereo::HandsSnapshot{};
    out->tickMs = GetTickCount64() - 5;
    return true;
}
}  // namespace xrinput
}  // namespace rv

namespace {

// A descriptor heap the module can ask for its handles.
struct FakeHeap final : ID3D12DescriptorHeap {
    SIZE_T cpu = 0;
    UINT64 gpu = 0;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT*, void*) override { return E_FAIL; }
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void*) override { return E_FAIL; }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown*) override { return E_FAIL; }
    HRESULT STDMETHODCALLTYPE SetName(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetDevice(REFIID, void**) override { return E_FAIL; }
    D3D12_DESCRIPTOR_HEAP_DESC STDMETHODCALLTYPE GetDesc() override { return {}; }
    D3D12_CPU_DESCRIPTOR_HANDLE STDMETHODCALLTYPE GetCPUDescriptorHandleForHeapStart() override { return {cpu}; }
    D3D12_GPU_DESCRIPTOR_HANDLE STDMETHODCALLTYPE GetGPUDescriptorHandleForHeapStart() override { return {gpu}; }
};
FakeHeap g_making, g_visible;  // where the game makes its descriptors, and the shader-visible ring they are copied to
constexpr UINT kInc = 32, kDescriptors = 65536;

// ---- The made-up game ----------------------------------------------------------------------------------------------------

template <class T>
void Put(size_t at, const T& v) {
    std::memcpy(g_arena + at, &v, sizeof(T));
}
uint64_t At(size_t at) { return reinterpret_cast<uint64_t>(g_arena) + at; }

constexpr size_t kSlot = 0x100, kWcm = 0x1000, kPlayer = 0x20000, kCtrl = 0x40000, kModules = 0x41000, kPhysics = 0x42000, kOwner = 0x44000,
                 kModel = 0x50000, kWcmVt = 0x200, kPlayerVt = 0x208;

void BuildWorld(const Rig& r) {
    namespace rig = rv::acplace::rig;
    using rv::bridge::Addr;
    g_mem.Reset(&g_space, rv::bridge::ImageLayout{});
    g_poseAt = At(kModel);
    g_table.base = At(0);
    auto address = [&](Addr a, uint32_t rva) {
        auto& x = g_table.at[static_cast<int>(a)];
        x.rva = rva;
        x.state = rv::bridge::AddrState::Ok;
    };
    address(Addr::WorldChrMan, kSlot);
    address(Addr::WorldChrManVtable, kWcmVt);
    address(Addr::PlayerInsVtable, kPlayerVt);
    Put(kSlot, At(kWcm));
    Put(kWcm, At(kWcmVt));
    Put(kWcm + rig::kWcmPlayer, At(kPlayer));
    Put(kPlayer, At(kPlayerVt));
    Put(kPlayer + rig::kChrToCtrl, At(kCtrl));
    Put(kCtrl + rig::kCtrlToChr, At(kPlayer));
    Put(kPlayer + rig::kModules, At(kModules));
    Put(kModules + rig::kPhysicsModule, At(kPhysics));
    Put(kPlayer + 0x58, At(kOwner));
    Put(kOwner + 0x78, At(kModel));
    Put(kOwner + 0x80, static_cast<int32_t>(r.N()));
    rv::body::Layout& L = g_layout;
    L.ok = L.hasPose = true;
    L.player = At(kPlayer);
    L.playerVt = At(kPlayerVt);
    L.poseOwner.off[0] = 0x58;
    L.poseOwner.steps = 1;
    L.arrayOff = 0x78;
    L.space = rv::body::PoseSpace::Hierarchical;
    L.skeleton.address = At(kOwner);
    L.skeleton.name = "c0001_CSSkeleton";
    L.skeleton.bones = r.names;
    L.skeleton.parents = r.parents;
    L.skeleton.reference = r.rest;
    for (const Qs& q : r.rest) L.skeleton.refT.push_back(q.t);
}

// A pose from its joints, at a place.
Posed PosedFrom(const Rig& r, const std::vector<Qs>& local, V3 at, float yaw) {
    Posed p;
    p.model.resize(local.size());
    p.pose = std::make_shared<Pose>();
    p.pose->n = r.N();
    for (int i = 0; i < r.N(); ++i) {
        vrik::ModelFromLocal(local, r.parents, i, &p.model[i]);
        p.pose->model[i] = rv::body::FromQs(p.model[i]);
    }
    p.pose->world = Rigid(Turn({0, 1, 0}, yaw), at);
    return p;
}

// The AC (or another mech) at a moment: every joint swings about its own axis.
Posed Swing(const Rig& r, double t, float amount, V3 at, float yaw, uint64_t seed) {
    Rng rng(seed);
    std::vector<Qs> local = r.rest;
    for (int i = 0; i < r.N(); ++i) {
        const V3 axis = rng.Dir();
        const float speed = rng.Range(0.6f, 1.6f), phase = rng.Range(0, 6);
        const float deg = amount * static_cast<float>(std::sin(t * speed + phase));
        local[i].q = vrik::QNorm(vrik::QMul(local[i].q, Turn(axis, deg)));
    }
    return PosedFrom(r, local, at, yaw);
}

void WriteGame(const Rig& r, const Posed& p, float yaw) {
    for (int i = 0; i < r.N(); ++i) vrik::StoreQs(g_arena + kModel + static_cast<size_t>(i) * 0x30, p.model[i]);
    const Quat q = Turn({0, 1, 0}, yaw);
    const float rot[4] = {q.x, q.y, q.z, q.w}, pos[4] = {p.pose->world.t.x, p.pose->world.t.y, p.pose->world.t.z, 1};
    std::memcpy(g_arena + kPhysics + 0x50, rot, sizeof(rot));
    std::memcpy(g_arena + kPhysics + 0x60, pos, sizeof(pos));
}

// The same while the game is still blending: every place and scale a weighted sum, the turns unit length (run58).
void WriteHalf(const Rig& r, const Posed& p) {
    for (int i = 0; i < r.N(); ++i) {
        Qs x = p.model[i];
        const float k = 1.5f + 0.1f * static_cast<float>(i % 60);
        x.t = x.t * k;
        x.s = x.s * k;
        vrik::StoreQs(g_arena + kModel + static_cast<size_t>(i) * 0x30, x);
    }
}

// The VRIK body's answer, as body/Vrik.cpp publishes it: solved at the camera write from the last whole pose (the frame's
// own is still being blended), the left arm turned and following a hand that moves by itself.
std::mutex g_answerMutex;
rv::vrik::Solution g_answer;
bool g_haveAnswer = false;
bool LatestAnswer(rv::vrik::Solution* out) {
    std::lock_guard lock(g_answerMutex);
    if (!g_haveAnswer) return false;
    *out = g_answer;
    return true;
}
std::atomic<int> g_held{-1};
void Hold(bool on) { g_held.store(on ? 1 : 0); }
std::atomic<int> g_drawnHere{-1};
void DrawnHere(bool on) { g_drawnHere.store(on ? 1 : 0); }


std::wstring g_file;
// Windows 11 gives a program nobody sees its coarse timer back, whatever timeBeginPeriod asked for: Sleep(1) is 15 ms then.
void KeepTimer() {
    PROCESS_POWER_THROTTLING_STATE s{};
    s.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    s.ControlMask = PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION | PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &s, sizeof(s));
}

// The words file lies next to the program: of the tests that write it one runs at a time in a folder.
void OneAtATime() {
    KeepTimer();
    const std::wstring name = L"Local\\rubiconvr_palette_selftests_" + std::to_wstring(std::hash<std::wstring>{}(g_file));
    WaitForSingleObject(CreateMutexW(nullptr, FALSE, name.c_str()), 600000);  // the process's end lets it go
}
void Words(const char* text) {
    HANDLE f = CreateFileW(g_file.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD wrote = 0;
    if (f == INVALID_HANDLE_VALUE) return;
    WriteFile(f, text, static_cast<DWORD>(std::strlen(text)), &wrote, nullptr);
    CloseHandle(f);
}

// A frame's draws against a pose: how many draws had every entry right, wrong or untouched.
struct Score {
    int right = 0, close = 0, wrong = 0, untouched = 0;  // close: within what a frame or two of moving changes
    float worst = 0;
};
Score Compare(const std::vector<Xf>& got, const std::vector<Xf>& want, const std::vector<Xf>& game) {
    Score s;
    bool all = true, same = true, close = true;
    for (size_t i = 0; i < got.size(); ++i) {
        const float off = Apart(got[i], want[i]) + std::sqrt(AxesF2(got[i], want[i]));
        s.worst = std::max(s.worst, off);
        all &= Close(got[i], want[i], F2OfDeg(1.0f), 0.03f);
        close &= Close(got[i], want[i], F2OfDeg(10.0f), 0.8f);
        same &= Close(got[i], game[i], 1e-8f, 1e-4f);
    }
    s.right = all;
    s.untouched = same;
    s.close = !all && !same && close;
    s.wrong = !all && !same && !close;
    return s;
}


}  // namespace
