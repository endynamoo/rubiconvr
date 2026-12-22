// The AC's bones as drawn, the running module (src/render/Palette.cpp) end to end against a made-up game: an AC that
// stands, walks and aims, another mech beside it, props; its parts' palettes built each frame in an upload ring and
// bound as the real game may bind them (a root CBV, a CBV in a descriptor table, a root SRV, a buffer in the GPU's
// own memory filled by a copy); lists recorded, submitted, and then "drawn": what the GPU would read is compared
// with what the pose asked for. The hooks, the bridge, the camera and the log are stand-ins. No GPU, no game. Run:
//   build\bin\palette_live_selftest.exe          (`-v`: the module's log too)
// It writes rubiconvr_palette.txt next to itself and deletes it again.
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
#include <vector>

#include "body/AcEyes.h"
#include "body/AcLayout.h"
#include "body/CamRig.h"
#include "bridge/Bridge.h"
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

enum class How2 { RootCbv, Table, RootSrv, Gpu };
struct PartDef {
    const char* name;
    PartOf part;
    How2 bound;
    Layout layout;
    uint32_t stride, off;
    uint64_t ib;
    int draws;       // material splits: several draws with one palette
    bool head;
    bool enemy;
    // This frame's:
    uint64_t va = 0;        // where its palette's entries start in upload memory
    uint64_t shadowVa = 0;  // the shadow passes' (the same, or a copy of its own)
};

struct Ring {
    size_t at = 0;
    uint64_t Take(size_t bytes) {
        bytes = (bytes + 255) & ~size_t{255};
        if (at + bytes > kUpload / 2) at = 0;  // the upper half: buffers that are not rebuilt
        const uint64_t va = kUploadVa + at;
        at += bytes;
        return va;
    }
};

struct Game {
    const Rig& r;
    std::vector<PartDef> parts;
    Ring ring;
    double t = 0;
    float yaw = 20;
    V3 at{-232, 6, -64};
    int frame = 0;
    bool frozen = false;        // the pose stays and nothing is built again (the game paused)
    bool headSplit = false;     // the shadow passes have a copy of the head's palette
    bool still = false;
    int kicks = 1;
    bool late = false;          // the palettes are built from the pose of the frame before
    bool blind = false;         // the pose is never seen whole
    double step = 0.008;        // the joints' time from one frame to the next
    std::vector<Qs> answered, answeredBefore;  // the arms solved for this frame, and for the one before
    Posed now, enemyNow;        // what the palettes are built from
    Posed newest;               // what is in the game's memory
    size_t tableAt = 0;
    int lists[8] = {};  // list objects are only addresses
    // What the checks of a frame found.
    std::vector<Xf> drawn[2];  // unused outside Draw
    std::function<void(const PartDef&, bool shadow, int draw, const std::vector<Xf>&)> onDrawn;
    int leftOut = 0, leftOutShadow = 0;

    explicit Game(const Rig& rig) : r(rig) {
        std::vector<int> left = ArmBonesOf(r), right;
        for (int b : left) {
            std::string n = r.names[b];
            n[0] = 'R';
            right.push_back(r.Find(n.c_str()));
        }
        const std::vector<int> core = {r.Find("Spine1"), r.Find("L_Clavicle"), r.Find("R_Clavicle"), r.Find("Pelvis"),
                                       r.Find("L_ArmJoint"), r.Find("R_ArmJoint")};
        const std::vector<int> legs = {r.Find("Pelvis"), r.Find("L_Thigh"), r.Find("L_Calf"), r.Find("L_Foot"),
                                       r.Find("R_Thigh"), r.Find("R_Calf"), r.Find("R_Foot")};
        const std::vector<int> head = {r.Find("Neck"), r.Find("Head"), r.Find("Head_Antenna"), r.Find("Head"), r.Find("Head_Antenna")};
        const std::vector<int> gun(5, r.Find("R_Weapon_00"));
        // The arms' palettes the four ways, so the writer meets each.
        parts.push_back({"left arm", OwnBind(r, left, 51), How2::RootCbv, Layout::Cols3, 0x30, 0x40, 0x1000, 2, false, false});
        parts.push_back({"right arm", OwnBind(r, right, 52), How2::Table, Layout::Cols3, 0x30, 0, 0x2000, 3, false, false});
        parts.push_back({"core", RestPart(r, core), How2::RootCbv, Layout::Cols4, 0x40, 0, 0x3000, 1, false, false});
        parts.push_back({"legs", RestPart(r, legs), How2::RootSrv, Layout::Rows4, 0x40, 0, 0x4000, 1, false, false});
        parts.push_back({"head", OwnBind(r, head, 55), How2::RootSrv, Layout::Cols3, 0x30, 0, 0x5000, 2, true, false});
        parts.push_back({"gun", OwnBind(r, gun, 56), How2::Gpu, Layout::Cols3, 0x30, 0, 0x6000, 1, false, false});
        parts.push_back({"another mech's arm", OwnBind(r, left, 57), How2::Table, Layout::Cols3, 0x30, 0, 0x7000, 1, false, true});
    }

    std::vector<Xf> Wanted(const PartDef& d) const {
        return Entries(d.part, d.enemy ? *enemyNow.pose : *now.pose, Space::WorldTurned);
    }

    void Build(PartDef& d) {
        const std::vector<Xf> e = Wanted(d);
        const size_t bytes = d.off + e.size() * d.stride;
        auto fill = [&](uint64_t buffer) {
            uint8_t* p = g_upload + (buffer - kUploadVa);
            std::memset(p, 0, bytes);
            for (size_t i = 0; i < e.size(); ++i) {
                float m[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
                Pack(e[i], d.layout, m);
                std::memcpy(p + d.off + i * d.stride, m, FloatsOf(d.layout) * 4);
            }
            return buffer;
        };
        d.va = fill(ring.Take(bytes)) + d.off;
        d.shadowVa = d.head && headSplit ? fill(ring.Take(bytes)) + d.off : d.va;
    }

    bool Say(int list, int kind, uint64_t a = 0, uint64_t b = 0, uint64_t c = 0) { return g_event(&lists[list], kind, a, b, c); }

    void BindPart(int list, const PartDef& d, uint64_t va) {
        using namespace rv::listmirror;
        const uint64_t buffer = va - d.off;
        const uint32_t bytes = static_cast<uint32_t>((d.off + d.part.bones.size() * d.stride + 255) & ~size_t{255});
        // Every draw has a view constant buffer and a world matrix of its own beside the palette.
        const uint64_t view = ring.Take(256);
        float m[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -200, 3, 40, 1};
        std::memcpy(g_upload + (view - kUploadVa), m, sizeof(m));
        Say(list, kPalGfxCbv, 0, view);
        if (d.bound == How2::RootCbv) {
            Say(list, kPalGfxCbv, 1, buffer);
        } else if (d.bound == How2::RootSrv) {
            Say(list, kPalGfxSrv, 3, buffer);
        } else if (d.bound == How2::Gpu) {
            Say(list, kPalGfxSrv, 4, kGpuVa + 0x400);
        } else {
            // Made in one heap, copied to the ring that shaders see: descriptor 1 of the table.
            const D3D12_CONSTANT_BUFFER_VIEW_DESC cb{view, 256}, palette{buffer, bytes};
            const SIZE_T made = g_making.cpu + (static_cast<SIZE_T>(d.ib >> 12) * 2) * kInc;
            rv::palette::OnCbv(&cb, {made});
            rv::palette::OnCbv(&palette, {made + kInc});
            const size_t slot = tableAt;
            tableAt = (tableAt + 2) % (kDescriptors - 8);
            rv::palette::OnCopyDescriptor(2, {g_visible.cpu + slot * kInc}, {made});
            Say(list, kPalGfxTable, 2, g_visible.gpu + slot * kInc);
        }
    }

    // The module's thread has had a look since: a busy machine may not have let it run. (Not while it reads nothing.)
    void Seen() {
        const uint32_t from = g_poseReads.load();
        if (from == lastReads) return;
        lastReads = from;
        for (int i = 0; i < 100 && g_poseReads.load() - from < 4; ++i) Sleep(1);
    }
    uint32_t lastReads = 0;

    void Solve(const Posed& from) {
        answeredBefore = answered;
        answered = from.model;
        const int upper = r.Find("L_UpperArm");
        vrik::TurnSubtree(&answered, r.parents, upper, Turn({1, 0, 0}, -50.0f + 20.0f * static_cast<float>(std::sin(frame * 0.05))), true);
        std::lock_guard lock(g_answerMutex);
        g_answer.frame = static_cast<uint64_t>(frame);
        ++g_answer.count;
        g_answer.bones = r.N();
        std::fill(std::begin(g_answer.moved), std::end(g_answer.moved), uint8_t{0});
        for (int b : vrik::Subtree(r.parents, upper)) g_answer.moved[b] = rv::vrik::kMovedModel | (b == upper ? rv::vrik::kMovedLocal : 0);
        std::copy(from.model.begin(), from.model.end(), g_answer.game);
        std::copy(answered.begin(), answered.end(), g_answer.solved);
        // The right gun stowed (carry/CarryPose.h): it hangs at the hip, whatever the arm does.
        const int hand = r.Find("R_Hand"), wrist = r.Find("R_Wrist"), gun = r.Find("R_Weapon_00");
        g_answer.away[1] = stowed ? 1 : 0;
        std::fill(std::begin(g_answer.below), std::end(g_answer.below), uint8_t{0});
        if (!stowed) return;
        Qs hip;
        hip.t = {-2.2f, 4.6f + 0.2f * static_cast<float>(std::sin(frame * 0.1)), 0.7f};
        hip.q = Turn({0, 0, 1}, 80);
        g_answer.awayHand[1] = g_answer.awayWrist[1] = hip;
        g_answer.handBone[1] = hand;
        g_answer.wristBone[1] = wrist;
        for (int b : vrik::Subtree(r.parents, wrist)) g_answer.below[b] = vrik::IsUnder(r.parents, b, hand) ? 4 : 3;
        answered[gun] = vrik::Mul(hip, vrik::LocalFromModel(from.model[hand], from.model[gun]));
    }
    bool stowed = false;
    // The drawn pose with the answer's arm in it: that arm exactly where it was solved, whatever the game's animation did.
    std::vector<Qs> Answered() const {
        std::vector<Qs> m = now.model;
        for (int b : vrik::Subtree(r.parents, r.Find("L_UpperArm"))) m[b] = (late ? answeredBefore : answered)[b];
        if (stowed) m[r.Find("R_Weapon_00")] = (late ? answeredBefore : answered)[r.Find("R_Weapon_00")];
        return m;
    }

    // What a shader reads for a draw when the GPU gets to it.
    std::vector<Xf> Read(const PartDef& d, uint64_t va) const {
        const uint8_t* p = d.bound == How2::Gpu ? g_gpu + 0x400 : g_upload + (va - kUploadVa);
        std::vector<Xf> e;
        for (size_t i = 0; i < d.part.bones.size(); ++i) {
            float m[16] = {};
            std::memcpy(m, p + i * d.stride, FloatsOf(d.layout) * 4);
            e.push_back(Unpack(m, d.layout));
        }
        return e;
    }

    void Submit(int list) {
        ID3D12CommandList* l = reinterpret_cast<ID3D12CommandList*>(&lists[list]);
        rv::palette::OnEcl(1, &l);
    }

    void Frame() {
        using namespace rv::listmirror;
        ++frame;
        if (!frozen) {
            if (!still) {
                t += step;
                at = at + V3{0.012f, 0, 0.006f};
                yaw += 0.2f;
            }
            const Posed before = newest;
            newest = Swing(r, t, 14, at, yaw, 9);
            now = late && before.pose ? before : newest;
            enemyNow = Swing(r, frame * 0.008, 14, at + V3{6, 0, 3}, -yaw, 77);
            WriteGame(r, newest, yaw);
            WriteHalf(r, newest);  // at the camera write the pose is not finished
            Solve(before.pose ? before : newest);
        }
        for (int k = 0; k < kicks; ++k) {
            rv::palette::Kick(static_cast<uint64_t>(frame));  // the game wrote its camera (the watcher may see it several times in a frame)
            if (!frozen && !blind && k == 0) {
                Sleep(1);
                WriteGame(r, newest, yaw);
                Seen();
            }
            Sleep(3 / kicks);
        }
        if (!frozen)
            for (PartDef& d : parts) Build(d);
        // The copy for the part the GPU keeps, on a list of its own, submitted first.
        const PartDef* gpu = nullptr;
        for (const PartDef& d : parts)
            if (d.bound == How2::Gpu) gpu = &d;
        const size_t gpuBytes = gpu->part.bones.size() * gpu->stride;
        Say(0, kPalReset);
        Say(0, kPalCopyBuffer, kGpuVa + 0x400, gpu->va, gpuBytes);
        // The shadow pass, then the view (the same parts, some of them in several draws).
        struct Work {
            const PartDef* d;
            bool shadow;
            int draw;
        };
        std::vector<Work> work[2];
        for (int pass = 0; pass < 2; ++pass) {
            const int list = 1 + pass;
            const bool shadow = pass == 0;
            Say(list, kPalReset);
            Say(list, kPalGfxRootSig);
            Say(list, kPalTargets, shadow ? 0 : 3, shadow ? 0 : 50, shadow ? 2 : 1);
            for (const PartDef& d : parts) {
                Say(list, kPalGfxRootSig);  // each kind of draw has a root signature of its own
                Say(list, kPalIndexBuffer, d.ib);
                BindPart(list, d, shadow ? d.shadowVa : d.va);
                for (int k = 0; k < d.draws; ++k) {
                    if (Say(list, kPalDrawIndexed, 300 + k, 900 * k, 1)) {
                        ++(shadow ? leftOutShadow : leftOut);
                        continue;
                    }
                    work[pass].push_back({&d, shadow, k});
                }
            }
            // Props: one matrix each.
            for (int k = 0; k < 20; ++k) {
                const uint64_t cb = ring.Take(256);
                float m[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
                Pack(Rigid(Turn({0, 1, 0}, 30.0f * k), {-230.0f + k, 6, -60}), Layout::Rows4, m);
                std::memcpy(g_upload + (cb - kUploadVa), m, sizeof(m));
                Say(list, kPalIndexBuffer, 0x100000 + 0x1000 * k);
                Say(list, kPalGfxCbv, 0, cb);
                Say(list, kPalGfxCbv, 1, cb);
                Say(list, kPalDrawIndexed, 36, 0, 1);
            }
        }
        Submit(0);
        std::memcpy(g_gpu + 0x400, g_upload + (gpu->va - kUploadVa), gpuBytes);
        // The GPU may start on a list as soon as it is submitted, and still read it at the frame's end (and once more
        // for the right eye): both looks must be the same.
        std::vector<std::vector<Xf>> early;
        for (int pass = 0; pass < 2; ++pass) {
            Submit(1 + pass);
            for (const Work& w : work[pass]) early.push_back(Read(*w.d, w.shadow ? w.d->shadowVa : w.d->va));
        }
        size_t i = 0;
        for (int pass = 0; pass < 2; ++pass)
            for (const Work& w : work[pass]) {
                const std::vector<Xf> late = Read(*w.d, w.shadow ? w.d->shadowVa : w.d->va);
                torn |= std::memcmp(late.data(), early[i].data(), late.size() * sizeof(Xf)) != 0;
                if (onDrawn) onDrawn(*w.d, w.shadow, w.draw, late);
                ++i;
            }
        rv::palette::OnPresent();
        Sleep(3);
    }
    bool torn = false;

    // `n` frames: walking, with a stop of a quarter of a second in every second.
    void Run(int n) {
        for (int i = 0; i < n; ++i) {
            still = frame % 110 < 30;
            Frame();
        }
        still = false;
    }
};

std::wstring g_file;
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

int main(int argc, char** argv) {
    g_verbose = argc > 1 && std::strcmp(argv[1], "-v") == 0;
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_file = path;
    g_file.resize(g_file.find_last_of(L"\\/") + 1);
    g_file += rv::palette::kFile;
    DeleteFileW(g_file.c_str());
    timeBeginPeriod(1);

    const Rig r = MakeRig();
    BuildWorld(r);
    rv::palette::SetPoseHold(&Hold);

    rv::palette::Start();
    Check(!rv::palette::Armed() && !g_event, "without the file: nothing armed, no detour told anything");

    Words("learn");
    rv::palette::Start();
    Check(rv::palette::Armed() && g_event, "with the file: armed");
    g_making.cpu = 0x10000000;
    g_visible.cpu = 0x20000000;
    g_visible.gpu = 0x500000000ull;
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    hd.NumDescriptors = kDescriptors;
    rv::palette::OnHeap(&g_making, hd, kInc);
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    rv::palette::OnHeap(&g_visible, hd, kInc);

    Game game(r);
    int changed = 0;
    game.onDrawn = [&](const PartDef& d, bool, int, const std::vector<Xf>& e) { changed += Compare(e, game.Wanted(d), game.Wanted(d)).untouched ? 0 : 1; };
    game.Run(60);
    Check(Logged("the gate is ON") == 0 && Logged("FOUND") == 0, "the gate shut (a menu, the garage): nothing is looked at");

    // ---- learn -------------------------------------------------------------------------------------------------------------
    g_gate = true;
    game.still = true;
    for (int i = 0; i < 60; ++i) game.Frame();
    const int standing = Logged("FOUND #");
    Check(standing >= 2 && Logged("MATCHES standing still") >= 2, "standing still: the parts bound to the rest pose are found (core, legs)");
    game.Run(900);
    Check(Logged("palettes are in world space (the model turned 180 deg") == 1, "their space: the world's, the model turned half a turn");
    int parts = 0;
    for (const char* name : {", an arm:", ", the core:", ", the legs:", ", the head:", ", a hand or what it holds:"}) parts += Logged(name) > 0;
    Check(parts == 5, "walking: the arms, the core, the legs, the head and what the hand holds are found");
    Check(!LastLogged("root table 2, descriptor 1, +0x0 (CBV").empty(), "... one through a descriptor table");
    Check(!LastLogged("root CBV 1, +0x40").empty(), "... one behind a header in a root CBV");
    Check(!LastLogged("in the GPU's own memory at 0x900000400, copied from upload memory").empty(), "... one in the GPU's memory, by its copy's source");
    Check(!LastLogged("4x4, row vectors").empty() && !LastLogged("4x4, column vectors").empty() && !LastLogged("3x4, column vectors").empty(),
          "... in three layouts");
    Check(!LastLogged("a ring: rebuilt every frame").empty(), "... and that they are built anew each frame");
    Check(Logged("0x7000") == 0, "the other mech's arm is not taken for the AC's");
    Check(changed == 0, "learning changes nothing that is drawn");

    // ---- arms test ------------------------------------------------------------------------------------------------------------
    Words("arms test");
    game.Run(80);
    int right = 0, close = 0, wrong = 0, untouched = 0, others = 0;
    float worst = 0;
    auto judge = [&](const PartDef& d, const std::vector<Xf>& e, const std::vector<Qs>& solved, const std::vector<const char*>& moved) {
        const std::vector<Xf> game0 = game.Wanted(d);
        const bool moves = std::any_of(moved.begin(), moved.end(), [&](const char* n) { return std::strcmp(n, d.name) == 0; });
        if (!moves) {
            others += Compare(e, game0, game0).untouched ? 0 : 1;
            return;
        }
        Pose posed = *game.now.pose;
        for (int i = 0; i < r.N(); ++i) posed.model[i] = rv::body::FromQs(solved[i]);
        const Score s = Compare(e, Entries(d.part, posed, Space::WorldTurned), game0);
        if (g_verbose && (s.close || s.wrong)) {
            const std::vector<Xf> want = Entries(d.part, posed, Space::WorldTurned);
            for (size_t i = 0; i < e.size(); ++i)
                if (!Close(e[i], want[i], F2OfDeg(1.0f), 0.03f)) {
                    std::printf("    ! frame %d%s, %s, entry %zu (%s): %.2f deg, %.3f m off\n", game.frame, game.still ? " (still)" : "", d.name, i,
                                r.names[d.part.bones[i]].c_str(), DegOfF2(AxesF2(e[i], want[i])), Apart(e[i], want[i]));
                    break;
                }
        }
        right += s.right;
        close += s.close;
        wrong += s.wrong;
        untouched += s.untouched;
        if (!s.untouched) worst = std::max(worst, s.worst);
    };
    auto raised = [&] {
        std::vector<Qs> solved = game.now.model;
        vrik::TurnSubtree(&solved, r.parents, r.Find("R_UpperArm"), Turn({0, 0, 1}, 60), true);
        return solved;
    };
    game.torn = false;
    game.onDrawn = [&](const PartDef& d, bool, int, const std::vector<Xf>& e) { judge(d, e, raised(), {"right arm", "gun"}); };
    game.Run(440);
    std::printf("      arms test: %d draws right, %d a little off, %d wrong (the worst %.3f), %d left alone; %d others changed\n", right, close, wrong, worst,
                untouched, others);
    Check(right > 3000 && wrong == 0 && close * 50 < right && untouched * 50 < right, "arms test: the right arm and the gun in it drawn raised, in every pass, while the AC walks");
    Check(others == 0, "... and nothing else: the left arm, the core, the legs, the head, the other mech");
    Check(!game.torn, "... and a palette never changes between a frame's first and last use");

    // ---- the palettes a frame behind the pose -------------------------------------------------------------------------------
    game.late = true;
    game.kicks = 3;
    game.Run(10);
    right = close = wrong = untouched = others = 0, worst = 0;
    game.Run(220);
    std::printf("      a frame behind: %d draws right, %d a little off, %d wrong (the worst %.3f), %d left alone; %d others changed\n", right, close, wrong, worst,
                untouched, others);
    Check(right > 1500 && wrong == 0 && close * 50 < right && untouched == 0 && others == 0, "palettes made from the pose of the frame before: raised from that pose, exactly");
    game.late = false;
    game.kicks = 1;
    game.Run(5);

    // ---- the game stops building its palettes (paused) ------------------------------------------------------------------------------
    game.still = true;
    game.Frame();
    game.frozen = true;
    right = close = wrong = untouched = others = 0, worst = 0;
    for (int i = 0; i < 40; ++i) game.Frame();
    Check(right > 200 && wrong == 0 && others == 0, "the same bytes frame after frame: raised once, never again on top of itself");

    // ---- off: what is ours is put back -------------------------------------------------------------------------------------------------
    Words("");
    for (int i = 0; i < 90; ++i) game.Frame();
    Check(g_held.load() == 0, "off: the VRIK body's own write is let go");
    right = close = wrong = untouched = others = 0, worst = 0;
    for (int i = 0; i < 20; ++i) game.Frame();
    Check(right == 0 && wrong == 0 && untouched > 100, "off: the game's own bytes are back, though it built nothing");
    game.frozen = false;

    // ---- arms, from the VRIK body ----------------------------------------------------------------------------------------------------------
    Words("arms");
    game.Run(80);
    right = close = wrong = untouched = others = 0, worst = 0;
    game.Run(60);
    Check(right == 0 && wrong == 0 && Logged("`arms` has no source") > 0, "arms with no solve connected: said, and nothing written");
    Check(g_held.load() == 1, "... and the VRIK body's own write into the pose is held back");
    rv::palette::SetArmSource(&LatestAnswer);
    game.Run(200);
    Check(right == 0 && wrong == 0 && Logged("the VRIK body gives no arms") > 0, "arms with a VRIK body that gives none (no controller): said, and nothing written");
    g_haveAnswer = true;
    game.Run(40);
    right = close = wrong = untouched = others = 0, worst = 0;
    game.onDrawn = [&](const PartDef& d, bool, int, const std::vector<Xf>& e) { judge(d, e, game.Answered(), {"left arm"}); };
    game.Run(300);
    std::printf("      arms from the VRIK body: %d draws right, %d a little off, %d wrong (the worst %.3f), %d left alone; %d others changed\n", right, close, wrong,
                worst, untouched, others);
    std::printf("      %s\n", LastLogged("palette: ARMS:").c_str());
    Check(right > 1000 && wrong == 0 && close * 50 < right && untouched == 0 && others == 0,
          "arms from the VRIK body: the left arm exactly where its answer for the drawn frame has it, in every pass; nothing else moves");
    game.late = true;
    game.Run(10);
    right = close = wrong = untouched = others = 0, worst = 0;
    game.Run(150);
    std::printf("      ... the draws a frame behind: %d draws right, %d a little off, %d wrong (the worst %.3f), %d left alone; %d others changed\n", right, close,
                wrong, worst, untouched, others);
    Check(right > 500 && wrong == 0 && close * 50 < right && untouched == 0 && others == 0,
          "... with the draws a frame behind the camera: the answer of the frame that is drawn, not the newest");
    game.late = false;
    game.Run(5);
    // The right gun stowed: its palette alone goes to the hip, though the answer leaves the right arm to the game.
    game.stowed = true;
    game.Run(10);
    right = close = wrong = untouched = others = 0, worst = 0;
    game.onDrawn = [&](const PartDef& d, bool, int, const std::vector<Xf>& e) { judge(d, e, game.Answered(), {"left arm", "gun"}); };
    game.Run(200);
    std::printf("      the right gun stowed: %d draws right, %d a little off, %d wrong (the worst %.3f), %d left alone; %d others changed\n", right, close, wrong, worst,
                untouched, others);
    Check(right > 1000 && wrong == 0 && close * 50 < right && untouched == 0 && others == 0,
          "a stowed gun is drawn at the hip in every pass; the right arm that held it, and all else, stays the game's");
    game.stowed = false;
    game.Run(10);
    game.onDrawn = [&](const PartDef& d, bool, int, const std::vector<Xf>& e) { judge(d, e, game.Answered(), {"left arm"}); };
    right = close = wrong = untouched = others = 0, worst = 0;
    game.Run(60);
    Check(right > 200 && wrong == 0 && untouched == 0 && others == 0, "... and back in the hand it is the game's again");
    // Fast moves whose poses are not all seen (the game finished them too late for us): never the game's arm for a frame.
    game.step = 0.05;
    right = close = wrong = untouched = others = 0, worst = 0;
    for (int i = 0; i < 160; ++i) {
        game.blind = i % 8 >= 6;
        game.Frame();
    }
    game.blind = false;
    game.step = 0.008;
    std::printf("      fast, one pose in four never seen: %d draws right, %d a little off, %d wrong (the worst %.3f), %d left alone; %d others changed\n", right,
                close, wrong, worst, untouched, others);
    Check(right > 300 && close > 20 && wrong == 0 && untouched == 0 && others == 0,
          "fast moves with poses never seen whole: the arm a little off for those frames, never back to the game's (no flicker)");
    Words("arms pose");
    game.Run(60);
    Check(g_held.load() == 0, "`pose`: the VRIK body may write the pose as well");
    g_haveAnswer = false;

    // ---- the head --------------------------------------------------------------------------------------------------------------------------------
    int flatView = 0, flatShadow = 0, headView = 0, headShadow = 0;
    game.onDrawn = [&](const PartDef& d, bool shadow, int, const std::vector<Xf>& e) {
        if (!d.head) return;
        bool flat = true;
        const V3 neck = rv::body::Apply(SpaceXf(Space::WorldTurned, *game.now.pose, Xf{}), game.now.model[r.Find("Neck")].t);
        for (const Xf& x : e) flat &= camwrite::Len(x.r0) == 0 && camwrite::Len(x.r2) == 0 && camwrite::Len(x.t - neck) < 0.03f;
        (shadow ? headShadow : headView) += 1;
        (shadow ? flatShadow : flatView) += flat;
    };
    Words("hide head");
    game.Run(160);
    Check(flatView == 0 && flatShadow == 0 && Logged("SHARED with the shadows") > 0, "hide head, one palette for the shadows and the view: said, and left alone");
    Words("hide head draws");
    game.Run(60);
    game.leftOut = game.leftOutShadow = headView = headShadow = 0;
    game.Run(60);
    Check(game.leftOut == 120 && headView == 0 && game.leftOutShadow == 0 && headShadow == 120, "hide head draws: out of the view, whole in the shadow");
    Words("hide head");
    game.headSplit = true;
    game.Run(260);
    flatView = flatShadow = headView = headShadow = 0;
    game.Run(110);
    std::printf("      hide head: %d of %d view draws flat, %d of %d shadow draws\n", flatView, headView, flatShadow, headShadow);
    Check(flatView * 100 > headView * 98 && flatShadow == 0 && headShadow == 220, "hide head, the shadows with a copy of their own: flat in the view only");

    // ---- the gate shuts ----------------------------------------------------------------------------------------------------------------------------
    g_gate = false;
    game.Run(60);
    flatView = headView = 0;
    game.Run(60);
    Check(flatView == 0 && headView == 120, "the gate shut (a menu, the garage): the head is whole again");

    // ---- a sweep ---------------------------------------------------------------------------------------------------------------------------------------
    g_gate = true;
    Words("learn sweep");
    game.still = true;
    for (int i = 0; i < 2000 && !Logged("SWEEP done"); ++i) game.Frame();
    Check(Logged("SWEEP done") == 1 && Logged("SWEEP: THE AC'S BONES") > 0, "a sweep of all upload memory finds the parts by their bones");

    // ---- another sortie: everything learned was the last AC's --------------------------------------------------------------------------------------------
    Words("arms test");
    game.Run(60);
    right = close = wrong = untouched = others = 0, worst = 0;
    game.onDrawn = [&](const PartDef& d, bool, int, const std::vector<Xf>& e) { judge(d, e, raised(), {"right arm", "gun"}); };
    game.Run(20);
    const bool before = right > 100 && wrong == 0;
    {
        std::lock_guard lock(g_layoutMutex);
        g_layout.skeleton.address += 0x100;
    }
    // Standing still from here: the arm's own bind is learned from moving only.
    game.still = true;
    ++g_layoutGen;
    for (int i = 0; i < 400 && !Logged("everything learned is forgotten"); ++i) game.Frame();
    game.Frame();
    right = close = wrong = untouched = others = 0, worst = 0;
    for (int i = 0; i < 20; ++i) game.Frame();
    Check(before && Logged("everything learned is forgotten") == 1 && right == 0 && wrong == 0 && untouched > 100 && others == 0,
          "a new AC: what was learned is forgotten and nothing is written until it is learned again");
    game.Run(700);
    right = close = wrong = untouched = others = 0, worst = 0;
    game.Run(60);
    Check(right > 400 && wrong == 0 && untouched == 0 && others == 0, "... and it is learned again while `arms` is on");

    if (g_failures && !g_verbose) {
        std::lock_guard lock(g_logMutex);
        const size_t n = g_logLines.size();
        for (size_t i = n > 60 ? n - 60 : 0; i < n; ++i) std::printf("    | %s\n", g_logLines[i].c_str());
    }
    std::printf("      %s\n", LastLogged("ms this second on the submitting threads").c_str());
    DeleteFileW(g_file.c_str());
    std::printf("palette_live_selftest: %d failure(s)\n", g_failures);
    std::fflush(stdout);
    ExitProcess(g_failures == 0 ? 0 : 1);  // the module's threads never end
}
