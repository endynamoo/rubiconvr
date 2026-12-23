// Every way an eye pair can go to the headset (src/upscale/StereoUpscale.cpp), as the XR thread calls it, on a Direct3D device with the debug
// layer: `spatial` with the edges, `fsr` image by image, `fsr` and `dlss` with each eye's own history (`temporal on`: the real
// upscale/EyeTemporal.cpp and its pass), the way back to spatial from each of them, and all of it switched while it runs.
// DLSS is a stand-in here (this file's dlss::path, in place of upscale/DlssStereo.cpp): it takes only what the guide allows
// (upscale/DlssMath.h LookAtInputs), paints the output one colour an eye and binds a descriptor heap of its own, as NGX does. So this
// shows that the way there and back is right, NOT what DLSS draws. `fsr` runs for real with --gpu when amd_fidelityfx_dx12.dll lies
// beside this program (what it draws is measured by eye_path_proof). Needs no NVIDIA file.
// SKIP (exit 0) without a device. Run: build\bin\stereo_upscale_selftest.exe [--gpu]
#include "gpu_bench.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <string>

#include "render/DepthProbe.h"
#include "render/FrameProbe.h"
#include "upscale/DlssMath.h"
#include "upscale/DlssStereo.h"
#include "upscale/EyeUpscaler.h"
#include "upscale/FfxLoader.h"
#include "upscale/StereoUpscale.h"
#include "xr/EyeInputsLive.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

using namespace rv;
using namespace rv::upscale;
using namespace bench;

namespace {
std::vector<std::string> g_log;
}
// The mod's log, kept here, and the probes, which have nothing to look at.
namespace rv {
void Log(const char* fmt, ...) {
    char line[2048];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    g_log.push_back(line);
}
namespace depthprobe {
void SetOn(bool) {}
}  // namespace depthprobe
namespace frameprobe {
void SetOn(bool) {}
}  // namespace frameprobe
}  // namespace rv

namespace {
int g_failures = 0;
bool Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    std::fflush(stdout);
    if (!ok) ++g_failures;
    return ok;
}
bool Logged(const char* words, size_t from) {
    for (size_t i = from; i < g_log.size(); ++i)
        if (g_log[i].find(words) != std::string::npos) return true;
    return false;
}

// ---- The stand-in for DLSS ------------------------------------------------------------------------------------
struct StandIn {
    bool can = false;
    uint32_t code = 0;
    int finds = 0, begins = 0, ends = 0, makes = 0;
    int slow = 0;  // pairs for which the features are still being made
    Size out, render;
    InputShape shape;
    DlssMode mode = DlssMode::Auto;
    uint32_t preset = 0;
    bool made = false;
    dlss::BadInput bad = dlss::BadInput::None;
    uint64_t done[2] = {};
    std::vector<EyeInputs> seen[2];
    ComPtr<ID3D12Device> device;
    Heap visible, plain;
} g_dlss;
}  // namespace

namespace rv::upscale::dlss::path {
void Find() { ++g_dlss.finds; }
void Begin(ID3D12Device* device) {
    ++g_dlss.begins;
    g_dlss.device = device;
    g_dlss.visible.Make(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2, true);
    g_dlss.plain.Make(device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 2, false);
}
void End() {
    ++g_dlss.ends;
    g_dlss.made = false;
    g_dlss.visible = {};
    g_dlss.plain = {};
    g_dlss.device.Reset();
}
bool Available() { return g_dlss.can && g_dlss.device; }
std::string Why() { return "a stand-in that says no"; }
Got Get(Size out, Size render, const InputShape& shape, DlssMode mode, uint32_t preset, int64_t, int64_t, void (*)()) {
    if (g_dlss.made && out == g_dlss.out && render == g_dlss.render && CreateFlags(shape) == CreateFlags(g_dlss.shape) && mode == g_dlss.mode &&
        preset == g_dlss.preset)
        return Got::Yes;
    if (g_dlss.slow > 0) return --g_dlss.slow, Got::NotYet;
    ++g_dlss.makes;
    g_dlss.out = out;
    g_dlss.render = render;
    g_dlss.shape = shape;
    g_dlss.mode = mode;
    g_dlss.preset = preset;
    g_dlss.made = true;
    g_dlss.done[0] = g_dlss.done[1] = 0;
    return Got::Yes;
}
uint32_t Dispatch(int eye, const EyeInputs& in) {
    g_dlss.seen[eye].push_back(in);
    InputLook look;
    look.list = in.list != nullptr;
    look.color = in.color != nullptr;
    look.depth = in.depth != nullptr;
    look.motion = in.motionVectors != nullptr;
    look.output = in.output != nullptr;
    look.inputState = in.inputState;
    look.outputState = in.outputState;
    look.render = in.render;
    look.out = g_dlss.out;
    look.jitter = in.jitter;
    look.mvScale = in.mvScale;
    Range range;  // a guess at NGX's: half the output to all of it
    range.best = range.least = {(g_dlss.out.w + 1) / 2, (g_dlss.out.h + 1) / 2};
    range.most = g_dlss.out;
    g_dlss.bad = LookAtInputs(look, range);
    if (g_dlss.bad != BadInput::None) return kNgxInvalidParameter;
    if (g_dlss.code) return g_dlss.code;
    ID3D12DescriptorHeap* heaps[] = {g_dlss.visible.heap.Get()};
    in.list->SetDescriptorHeaps(1, heaps);
    g_dlss.device->CreateUnorderedAccessView(in.output, nullptr, nullptr, g_dlss.visible.Cpu(eye));
    g_dlss.device->CreateUnorderedAccessView(in.output, nullptr, nullptr, g_dlss.plain.Cpu(eye));
    const float blue[4] = {0.0f, eye ? 0.5f : 0.0f, 1.0f, 1.0f};
    in.list->ClearUnorderedAccessViewFloat(g_dlss.visible.At(eye), g_dlss.plain.Cpu(eye), in.output, blue, 0, nullptr);
    ++g_dlss.done[eye];
    return 0;
}
bool Show(int eye) { return g_dlss.done[eye] > 1; }
std::string Refusal(int) { return g_dlss.bad == BadInput::None ? "a stand-in's refusal" : BadInputText(g_dlss.bad); }
std::string Stats() { return "a stand-in"; }
}  // namespace rv::upscale::dlss::path

namespace {
// A quarter of what the mod draws each way: the game's 2560 x 1440 for a Quest 3's 2688 x 2880, of which an eye keeps 2082 x 1440.
constexpr uint32_t W = 640, H = 360, kEyeW = 672, kEyeH = 720;
constexpr DXGI_FORMAT kImage = DXGI_FORMAT_R8G8B8A8_UNORM, kChain = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr D3D12_RESOURCE_STATES kTarget = D3D12_RESOURCE_STATE_RENDER_TARGET, kRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
constexpr float kDeg = 3.14159265358979f / 180.0f;
const temporal::DepthLens kLens{-1.0f / 9999.0f, 10000.0f / 9999.0f};

// Slanted edges, red in the left eye's image and green in the right one's.
void Scene(int eye, int x, int y, float c[3]) {
    const bool lit = std::fmod(y + 0.17 * x + 11.0 * eye + 1000.0, 40.0) < 18.0;
    c[0] = lit ? (eye ? 0.10f : 0.80f) : 0.12f;
    c[1] = lit ? (eye ? 0.75f : 0.15f) : 0.11f;
    c[2] = lit ? 0.20f : 0.10f;
}

std::wstring g_dir;
void WriteWords(const std::string& text) {
    HANDLE f = CreateFileW((g_dir + kUpscaleFile).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD wrote = 0;
    WriteFile(f, text.data(), static_cast<DWORD>(text.size()), &wrote, nullptr);
    CloseHandle(f);
}

enum class Shows { Nothing, Picture, Dlss, Other };
struct Out {
    EyePlan plan[2];
    std::vector<uint8_t> px[2];
    Shows eye[2] = {Shows::Nothing, Shows::Nothing};
    bool Both(Shows s) const { return eye[0] == s && eye[1] == s; }
};
const char* ShowsName(Shows s) {
    return s == Shows::Picture ? "its picture" : s == Shows::Dlss ? "the stand-in's colour" : s == Shows::Other ? "something else" : "nothing";
}

struct Path {
    Gpu gpu;
    ComPtr<ID3D12Resource> image[2], depth[2], target[2];
    std::vector<uint8_t> pixels[2];
    uint32_t outW = 0, outH = 0;
    int li = 0;
    uint64_t frame = 100;
    bool withDepth = true, noteLens = true;
    float push = 0;  // the game's own offset on top of ours, in pixels
    double held = 0;  // how long the last picture's Plan, Prepare and Record took their caller, ms

    bool Open(bool hardware) {
        if (!gpu.Open(!hardware, true)) return false;
        for (int e = 0; e < 2; ++e) {
            image[e] = gpu.Texture(kImage, W, H, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON);
            depth[e] = gpu.Texture(DXGI_FORMAT_R32_TYPELESS, W, H, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COMMON);
            pixels[e] = Paint(kImage, W, H, [&](int x, int y, float c[3]) { Scene(e, x, y, c); });
            const std::vector<float> z(static_cast<size_t>(W) * H, kLens.a + kLens.b / 40.0f);  // a wall at 40 m
            if (!image[e] || !depth[e] || !gpu.Upload(image[e].Get(), pixels[e].data()) || !gpu.Upload(depth[e].Get(), z.data())) return false;
        }
        return true;
    }
    void Begin(const char* words) {
        WriteWords(words);
        eyes::Configure(g_dir);
        eyes::Begin(gpu.device.Get(), gpu.queue.Get(), gpu.fence.Get(), &gpu.value);
    }
    // The switch file changed, and the look at it a second later.
    void NewWords(const char* words) {
        Sleep(1100);
        WriteWords(words);
        eyes::Poll();
    }

    // What the picture in the headset's image is.
    Shows Look(int e, const EyePlan& p, const std::vector<uint8_t>& px) const {
        double sum = 0, own = 0;
        size_t n = 0;
        const float paint[3] = {0.0f, e ? 0.5f : 0.0f, 1.0f};
        for (uint32_t y = 4; y + 4 < p.outH && !px.empty(); y += 3)
            for (uint32_t x = 4; x + 4 < p.outW; x += 3, ++n) {
                const uint8_t* at = &px[(static_cast<size_t>(y) * p.outW + x) * 4];
                const uint32_t sx = p.srcX + std::min(p.srcW - 1, static_cast<uint32_t>((x + 0.5) * p.srcW / p.outW));
                const uint32_t sy = p.srcY + std::min(p.srcH - 1, static_cast<uint32_t>((y + 0.5) * p.srcH / p.outH));
                const uint8_t* from = &pixels[e][(static_cast<size_t>(sy) * W + sx) * 4];
                for (int k = 0; k < 3; ++k) {
                    sum += std::abs(at[k] - from[k]) / 3.0;
                    own += std::fabs(at[k] - paint[k] * 255.0) / 3.0;
                }
            }
        if (!n) return Shows::Nothing;
        return own / n < 2.0 ? Shows::Dlss : sum / n < 12.0 ? Shows::Picture : Shows::Other;
    }

    // One headset frame with a new pair, as XrStereo.cpp Frame does it. The game drew it with the jitter that was asked for.
    Out Frame(bool look = true) {
        Out out;
        eyes::Poll();
        eyes::ListDone(li);
        ++frame;
        Jitter j;
        eyeinputs::Live().JitterFor(frame, &j);
        j.x += push;
        if (noteLens) eyeinputs::Live().NoteDrawn(frame, 2 * j.x / W, -2 * j.y / H, kLens.a, kLens.b, W, H);
        stereo::EyeImage pair[2];
        const float right = std::atan(1.597f), up = std::atan(0.898f);  // the game's lens as it ships
        const stereo::Fov seen[2] = {{-54 * kDeg, 40 * kDeg, 44 * kDeg, -54.9f * kDeg}, {-40 * kDeg, 54 * kDeg, 44 * kDeg, -54.9f * kDeg}};
        for (int e = 0; e < 2; ++e) {
            pair[e].frameId = pair[e].gameFrame = frame;
            pair[e].view.fov = {-right, right, up, -up};
            pair[e].texture = image[e].Get();
            pair[e].width = W;
            pair[e].height = H;
            pair[e].format = kImage;
            pair[e].haveCamera = true;
            const float cam[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0.5f * e, 10, 0, 1};
            std::memcpy(pair[e].camera, cam, sizeof(cam));
            pair[e].depth = withDepth ? depth[e].Get() : nullptr;
        }
        LARGE_INTEGER from{}, to_{}, hz{};
        QueryPerformanceFrequency(&hz);
        QueryPerformanceCounter(&from);
        if (!eyes::Plan(pair, seen, kEyeW, kEyeH, out.plan)) return out;
        if (!target[0] || outW != out.plan[0].outW || outH != out.plan[0].outH) {
            outW = out.plan[0].outW;
            outH = out.plan[0].outH;
            for (auto& t : target) t = gpu.Texture(kChain, outW, outH, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, kTarget);
        }
        if (!target[0] || !target[1] || !eyes::Prepare(out.plan, kImage, kChain)) return out;
        ID3D12Resource* const to[2] = {target[0].Get(), target[1].Get()};
        gpu.Begin();
        eyes::Record(gpu.list.Get(), li, pair, out.plan, to);
        QueryPerformanceCounter(&to_);
        held = 1000.0 * static_cast<double>(to_.QuadPart - from.QuadPart) / static_cast<double>(hz.QuadPart);
        if (!gpu.Run()) return out;
        li = (li + 1) % eyes::kListSlots;
        for (int e = 0; e < 2 && look; ++e) {
            out.px[e] = gpu.Read(target[e].Get(), kTarget);
            out.eye[e] = Look(e, out.plan[e], out.px[e]);
        }
        return out;
    }
    void Frames(int n) {
        for (int i = 0; i < n; ++i) Frame(false);
    }
    // Until what the words ask for is made (upscale/MadeAside.h), at most 30 s. The longest that one picture held up its caller, in ms.
    double Settle() {
        double most = 0;
        for (const ULONGLONG from = GetTickCount64(); GetTickCount64() - from < 30000;) {
            Frame(false);
            most = std::max(most, held);
            if (!eyes::Settling()) break;
            Sleep(5);
        }
        return most;
    }

    // Is what the upscaler got (in NON_PIXEL_SHADER_RESOURCE) the kept part exactly as the game drew it?
    bool Raw(int e, const EyePlan& p, ID3D12Resource* colour) {
        if (BytesOf(colour->GetDesc().Format) != 4 || colour->GetDesc().Format != kImage) return false;
        const std::vector<uint8_t> got = gpu.Read(colour, kRead);
        const uint32_t w = static_cast<uint32_t>(colour->GetDesc().Width);
        for (uint32_t y = 0; y < p.srcH && !got.empty(); ++y)
            if (std::memcmp(&got[static_cast<size_t>(y) * w * 4], &pixels[e][(static_cast<size_t>(y + p.srcY) * W + p.srcX) * 4], p.srcW * 4) != 0)
                return false;
        return !got.empty();
    }
};

bool Is(const Out& o, Shows s, const char* what) {
    if (!o.Both(s)) std::printf("      the left eye shows %s, the right eye %s\n", ShowsName(o.eye[0]), ShowsName(o.eye[1]));
    return Check(o.Both(s), what);
}
const EyeInputs& Last(int eye) {
    static const EyeInputs none;
    return g_dlss.seen[eye].empty() ? none : g_dlss.seen[eye].back();
}
}  // namespace

int main(int argc, char** argv) {
    const bool hardware = argc > 1 && !std::strcmp(argv[1], "--gpu");
    // Folders of our own: the switch file, and no launcher.ini of the player's.
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    g_dir = std::wstring(temp) + L"rubiconvr_stereo_upscale_" + std::to_wstring(GetCurrentProcessId()) + L"\\";
    CreateDirectoryW(g_dir.c_str(), nullptr);
    SetEnvironmentVariableW(L"LOCALAPPDATA", g_dir.substr(0, g_dir.size() - 1).c_str());

    Path path;
    if (!path.Open(hardware)) {
        std::printf("SKIP: no Direct3D 12 device\n");
        return 0;
    }
    std::printf("      %ls; D3D12 debug layer %s\n", path.gpu.name, path.gpu.debug ? "on" : "not available");
    const auto clean = [&] { Check(path.gpu.Errors() == 0, "no error from the debug layer"); };
    eyeinputs::Board& board = eyeinputs::Live();

    // --- spatial, with the edges ---
    path.Begin("spatial\nsharpness 1\nedges smaa\n");
    Check(g_dlss.finds == 0 && g_dlss.begins == 0 && eyes::On(), "`spatial`: NVIDIA's file is not looked for, DLSS not started");
    const Out spatial = path.Frame();
    Is(spatial, Shows::Picture, "spatial: each eye its own image");
    std::printf("      each eye keeps %ux%u, drawn at %ux%u\n", spatial.plan[0].srcW, spatial.plan[0].srcH, spatial.plan[0].outW, spatial.plan[0].outH);
    Check(!board.WantsDepth() && !board.WantsJitter(), "nothing is asked of the game's side");
    // Live, without having been there at the start.
    g_dlss.can = true;
    path.NewWords("dlss\nsharpness 1\nedges smaa\n");
    Is(path.Frame(), Shows::Picture, "`dlss` only now: spatial until the game is started again");
    Check(g_dlss.makes == 0 && !board.WantsDepth(), "... nothing made, no depth wanted");
    g_dlss.can = false;
    eyes::End();
    clean();

    // --- dlss, not available: the picture as it ships ---
    size_t at = g_log.size();
    path.Begin("dlss\njitter on\nsharpness 1\nedges smaa\n");
    Check(g_dlss.finds == 1 && g_dlss.begins == 1, "`dlss` at the start: looked for and started");
    const Out no = path.Frame();
    Check(no.px[0] == spatial.px[0] && no.px[1] == spatial.px[1] && !no.px[0].empty(), "not available: byte for byte what `spatial` draws, both eyes");
    path.Frames(40);
    Check(!board.WantsDepth() && !board.WantsJitter() && Logged("`dlss` is not available: a stand-in that says no", at) &&
              Logged("upscaling: standard draws, not dlss: a stand-in that says no", at),
          "no depth, no jitter wanted, and the log says why");
    // --- available, but the history switched off ---
    g_dlss.can = true;
    at = g_log.size();
    path.NewWords("dlss\ntemporal off\nsharpness 1\nedges smaa\n");
    Is(path.Frame(), Shows::Picture, "available, with `temporal off`: spatial");
    Check(g_dlss.makes == 0 && g_dlss.seen[0].empty() && Logged("the file says `temporal off`", at), "... DLSS is not asked, and the log says what is missing");

    // --- dlss with each eye's own history: one word ---
    at = g_log.size();
    g_dlss.slow = 3;
    path.NewWords("dlss\nsharpness 1\nedges smaa\n");
    bool waits = true;
    for (int i = 0; i < 3; ++i) waits = path.Frame().Both(Shows::Picture) && eyes::Settling() && g_dlss.seen[0].empty() && board.WantsDepth() && waits;
    Check(waits, "while its features are being made: spatial, DLSS not asked, the game's depth on its way already");
    Is(path.Frame(), Shows::Picture, "with it: DLSS's very first picture is not shown, spatial draws that pair");
    Check(g_dlss.makes == 1 && g_dlss.done[0] == 1 && g_dlss.done[1] == 1 && Last(0).frame.gameReset && Last(1).frame.gameReset &&
              g_dlss.bad == dlss::BadInput::None,
          "... two features made, both histories begun, the inputs as the guide wants them");
    Out o = path.Frame();
    Is(o, Shows::Dlss, "then DLSS's, each eye its own, through RCAS");
    {
        const EyeInputs l = Last(0), r = Last(1);
        Check(l.depth && l.depth != r.depth && l.motionVectors && l.motionVectors != r.motionVectors && l.color && l.color != r.color && l.output != r.output,
              "each eye its own depth, vectors, colour and output");
        Check(!l.frame.gameReset && !r.frame.gameReset && l.frame.ownPrevious && l.mvScale.x == 1.0f && l.mvScale.y == 1.0f && l.jitter.x == 0.0f &&
                  l.jitter.y == 0.0f,
              "the history goes on; vectors in render pixels; no jitter, for none was asked for");
        Check(l.frame.gameFrameMs > 0.0f && l.frame.gameFrameMs < 5000.0f, "... with the real time since the last pair");
        Check(path.Raw(0, o.plan[0], l.color) && path.Raw(1, o.plan[1], r.color), "the image goes in as the game drew it: `edges smaa` does not touch it");
        Check(l.render.w == o.plan[0].srcW && l.render == r.render && g_dlss.render == l.render && g_dlss.preset == kDlssPresetK && g_dlss.shape.nonLinear &&
                  !g_dlss.shape.hdr && std::fabs(ScaleX(o.plan[0]) - 1.5) < 0.005 && std::fabs(ScaleY(o.plan[0]) - 1.5) < 0.005,
              "one render size for both, preset K, 1.5 times each way (Quality), finished colour");
        std::printf("      %ux%u to %ux%u\n", l.render.w, l.render.h, g_dlss.out.w, g_dlss.out.h);
    }
    path.Frames(40);
    Check(Logged("upscaling: dlss draws, Quality", at) && Logged("edges: smaa is ready", at),
          "the log says that DLSS draws, and that the edges stand by");
    clean();

    // --- one pair, then many, without the inputs ---
    path.withDepth = false;
    size_t before = g_dlss.seen[0].size();
    Is(path.Frame(), Shows::Picture, "a pair without the game's depth: spatial, both eyes");
    Check(g_dlss.seen[0].size() == before && g_dlss.seen[1].size() == before, "... DLSS is not asked");
    path.withDepth = true;
    Is(path.Frame(), Shows::Dlss, "DLSS again for the next");
    Check(Last(0).frame.gameReset && Last(1).frame.gameReset && g_dlss.makes == 1, "... which starts both histories anew, with the same features");
    path.Frame(false);
    path.Frame(false);
    Check(!Last(0).frame.gameReset, "... and goes on from there");
    path.noteLens = false;
    Is(path.Frame(), Shows::Picture, "a pair whose lens was not read: the same");
    path.noteLens = true;
    at = g_log.size();
    path.withDepth = false;
    path.Frames(35);
    Check(Logged("upscaling: standard draws, not dlss: the game's depth did not come with the images", at),
          "35 pairs without it: said once, with the reason");
    path.withDepth = true;
    path.Frames(35);
    Check(Logged("upscaling: dlss draws, Quality", at), "and that it is back");

    // --- the jitter ---
    path.NewWords("dlss\njitter on\nsharpness 1\nedges smaa\n");
    path.Frame(false);
    Check(!board.WantsJitter(), "`jitter on`: not before the inputs come steadily");
    path.Frames(32);
    Jitter j, first, again, half;
    Check(board.WantsJitter() && board.JitterFor(path.frame, &j) && Last(0).jitter.x == Last(1).jitter.x && std::fabs(Last(0).jitter.x - j.x) < 1e-3f &&
              std::fabs(Last(0).jitter.y - j.y) < 1e-3f && std::fabs(j.x) + std::fabs(j.y) > 0.01f,
          "... then the frames get one, and DLSS is told what they were drawn with, both eyes the same");
    board.JitterFor(1000, &first), board.JitterFor(1018, &again), board.JitterFor(1009, &half);
    Check(first.x == again.x && first.y == again.y && (first.x != half.x || first.y != half.y), "Quality: 18 places");
    path.push = 0.31f;
    path.Frame(false);
    Check(Last(0).jitter.x == 0.0f && Last(0).jitter.y == 0.0f, "a frame drawn with something else on top: none is told");
    path.push = 0;
    path.withDepth = false;
    path.Frames(2);
    Check(!board.WantsJitter() && board.WantsDepth(), "no depth: no jitter either, for `spatial` would show it as shaking");
    path.withDepth = true;

    // --- DLAA, by its one word ---
    path.NewWords("dlaa\njitter on\ndlss_preset L\ndlss_flip y\nsharpness 0\nedges smaa\n");
    path.Frame(false);
    Check(Last(0).frame.gameReset, "another output size: both histories start anew");
    o = path.Frame();
    Is(o, Shows::Dlss, "`dlaa`, live");
    Check(g_dlss.makes == 2 && g_dlss.out == g_dlss.render && g_dlss.preset == kDlssPresetL && g_dlss.bad == dlss::BadInput::None,
          "... made again: the output the render's size, another preset, no RCAS");
    path.Frames(32);
    board.JitterFor(1000, &first), board.JitterFor(1016, &again), board.JitterFor(1008, &half);
    Check(first.x == again.x && first.y == again.y && (first.x != half.x || first.y != half.y), "DLAA: 16 places, not FSR's 8");
    Check(board.JitterFor(path.frame, &j) && std::fabs(Last(0).jitter.x - j.x) < 1e-3f && std::fabs(Last(0).jitter.y + j.y) < 1e-3f,
          "dlss_flip y: only the jitter's y has the other sign");
    // The fallback against the real `spatial`: drawn 1:1, both have the same plan.
    path.NewWords("dlaa\nsharpness 1\nedges smaa\n");
    path.withDepth = false;
    const Out fallback = path.Frame();
    path.withDepth = true;
    path.NewWords("spatial\nsharpness 1\nedges smaa\nout 64x64\n");
    const Out one = path.Frame();
    Check(fallback.plan[0].outW == one.plan[0].outW && fallback.plan[0].srcW == one.plan[0].srcW && fallback.px[0] == one.px[0] && fallback.px[1] == one.px[1] &&
              !one.px[0].empty(),
          "a pair DLSS does not get is byte for byte `spatial`'s: edges, EASU, RCAS");
    Check(!board.WantsDepth(), "`spatial`, live: nothing is wanted any more");
    clean();

    // --- a refusal ---
    path.NewWords("dlss\nsharpness 1\nedges smaa\n");
    path.Frames(2);
    Is(path.Frame(), Shows::Dlss, "back to `dlss`, live");
    at = g_log.size();
    g_dlss.code = 0xBAD00005u;
    Is(path.Frame(), Shows::Picture, "refused: spatial for these eyes");
    before = g_dlss.seen[0].size();
    Is(path.Frame(), Shows::Picture, "and from the next pair on");
    Check(g_dlss.seen[0].size() == before && Logged("DLSS refused the left eye's frame", at) && !board.WantsDepth(),
          "... DLSS not asked again, said once, nothing wanted");
    g_dlss.code = 0;
    path.NewWords("dlss\nsharpness 1\nedges smaa\n");
    path.Frames(2);
    Is(path.Frame(), Shows::Dlss, "until the file changes");

    // --- the single-frame test ---
    path.NewWords("dlss\ndlss_single on\nsharpness 0.5\nedges smaa\n");
    path.Frames(1);
    o = path.Frame();
    Is(o, Shows::Dlss, "dlss_single on, without a history: DLSS on the finished image");
    Check(Last(0).frame.gameReset && Last(1).frame.gameReset && Last(0).depth && !path.Raw(0, o.plan[0], Last(0).color),
          "... a new start every frame, from smoothed edges");
    clean();
    const int ends = g_dlss.ends;
    eyes::End();
    Check(g_dlss.ends > ends && !eyes::On() && !board.WantsDepth(), "the session's end takes DLSS and the history with it");

    // --- fsr ---
    const bool real = hardware && GetFileAttributesW((OwnModuleDir() + L"\\" + kFfxDllName).c_str()) != INVALID_FILE_ATTRIBUTES;
    if (!real) {
        std::printf("SKIP: `fsr`: no amd_fidelityfx_dx12.dll beside this program, or not asked for (--gpu)\n");
    } else {
        at = g_log.size();
        // Chosen while the game runs: one word.
        path.Begin("spatial\nsharpness 0.5\nedges smaa\n");
        path.Frame(false);
        path.NewWords("fsr\njitter on\nsharpness 0.5\nedges smaa\n");
        Is(path.Frame(), Shows::Picture, "`fsr`, live: the picture stays while AMD's file is loaded");
        const double most = path.Settle();
        std::printf("      while FSR was made ready, one picture took its caller at most %.1f ms\n", most);
        for (const std::string& line : g_log)
            if (line.find("FSR is ready:") != std::string::npos) std::printf("      %s\n", line.c_str());
        Check(!eyes::Settling() && most < 150.0 && Logged("FSR is ready:", at), "... and its contexts and first picture are made aside: nobody waits for them");
        path.Frames(40);
        o = path.Frame();
        Is(o, Shows::Picture, "fsr with each eye's own history: each eye its own picture");
        Check(Logged("upscaling: fsr draws, FSR ", at) && Logged(", Quality", at) && !Logged("by itself", at) && !Logged("refused", at), "... which draws every pair, says the log");
        Check(board.WantsJitter() && std::fabs(ScaleX(o.plan[0]) - ScaleX(spatial.plan[0])) < 1e-6, "with the jitter, at the headset's own size");
        const auto sized = [&](const char* mode, double times) {
            path.NewWords((std::string("fsr\nsharpness 0.5\nfsr_mode ") + mode + "\n").c_str());
            path.Settle();
            path.Frames(2);
            const Out f = path.Frame();
            std::printf("      fsr_mode %s: %ux%u to %ux%u\n", mode, f.plan[0].srcW, f.plan[0].srcH, f.plan[0].outW, f.plan[0].outH);
            return f.Both(Shows::Picture) && std::fabs(ScaleX(f.plan[0]) - times) < 0.02 && std::fabs(ScaleY(f.plan[0]) - times) < 0.02;
        };
        Check(sized("native", 1.0) && sized("quality", 1.5) && sized("performance", std::max(ScaleX(spatial.plan[0]), ScaleY(spatial.plan[0]))),
              "fsr_mode, live: the output 1 and 1.5 times the kept part, and never more than the headset takes");
        path.NewWords("fsr\njitter on\nsharpness 0.5\nedges smaa\n");
        path.Settle();
        path.Frames(3);
        path.withDepth = false;
        Is(path.Frame(), Shows::Picture, "a pair without the depth: by itself");
        path.withDepth = true;
        Is(path.Frame(), Shows::Picture, "and the next one with its history again");
        // `edges` changes the image that goes in by itself, never one with a history. The same pictures each time, from a new start. With a
        // history AMD's file does not give the same bytes twice for the same bytes in (from about the fifteenth image on): so against that.
        const auto run = [&](const char* words) {
            path.NewWords(words);
            path.Settle();
            path.Frames(35);
            return path.Frame();
        };
        const auto apart = [&](const Out& a, const Out& b) {
            double sum = 0;
            for (int e = 0; e < 2; ++e)
                for (size_t i = 0; i < a.px[e].size() && a.px[e].size() == b.px[e].size(); ++i) sum += std::abs(a.px[e][i] - b.px[e][i]);
            return a.px[0].size() == b.px[0].size() && !a.px[0].empty() ? sum / (static_cast<double>(a.px[0].size()) * 1.5) : 999.0;
        };
        const Out t2 = run("fsr\nsharpness 0.5\nedges smaa\nmargin 5\n"), t1 = run("fsr\nsharpness 0.5\nedges smaa\n"), t0 = run("fsr\nsharpness 0.5\nedges off\n");
        const Out s1 = run("fsr\ntemporal off\nsharpness 0.5\nedges smaa\n"), s0 = run("fsr\ntemporal off\nsharpness 0.5\nedges off\n");
        std::printf("      edges on against off: with a history %.3f apart (the same words twice: %.3f), image by image %.3f\n", apart(t1, t0), apart(t1, t2),
                    apart(s1, s0));
        Check(apart(t1, t0) <= apart(t1, t2) * 1.5 + 0.02 && apart(s1, s0) > 1.0 && apart(s1, s0) < 999.0,
              "`edges smaa` does nothing to an image with a history, and smooths one by itself");
        Check(Logged(", Quality, each picture by itself: the file says so", at), "single-frame fsr says so");
        for (const std::string& line : g_log)
            if (line.find("context made") != std::string::npos) {
                std::printf("      %s\n", line.c_str());
                break;
            }
        eyes::End();
        clean();
    }

    DeleteFileW((g_dir + kUpscaleFile).c_str());
    RemoveDirectoryW(g_dir.c_str());
    if (g_failures)
        for (const std::string& line : g_log) std::printf("      log: %s\n", line.c_str());
    if (g_failures) std::printf("%d FAILED\n", g_failures);
    else std::printf("all ok (DLSS was a stand-in%s)\n", real ? "" : ", FSR did not run");
    return g_failures ? 1 : 0;
}
