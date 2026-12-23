// An offline measure of the REAL stereo path (src/upscale/StereoUpscale.cpp with its switch file, its history and its fallbacks), a tool, not
// a self-test: both eyes of a made-up scene (tests/proof_scene.h), drawn as the game draws them (2560 x 1440, one sample a pixel, reversed
// depth, the jitter that was asked for), go through eyes::Plan, Prepare and Record as xr/XrStereo.cpp calls them, for a Quest 3's lens and
// size, and what comes out for the headset is compared with the same view drawn with 16 samples for each output pixel: how far off it is,
// and how much it changes from image to image when the true one does not (the flicker). Then the two eyes' histories: does the left eye's
// picture change when the right eye is shown something else altogether?
// Needs AMD's DLL (beside this program, or %RUBICONVR_FFX_DIR%) and a real card; DLSS cannot be measured on this PC. Run:
//   build\bin\eye_path_proof.exe <folder for the pictures> [sharpness] [eyes]
#include "test_gpu.h"

#include <algorithm>
#include <cstdarg>
#include <cstdlib>
#include <string>

#include "proof_scene.h"
#include "render/DepthProbe.h"
#include "render/FrameProbe.h"
#include "upscale/StereoUpscale.h"
#include "xr/EyeInputsLive.h"

#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")

using namespace rv;
using namespace rv::upscale;
using namespace testgpu;
using namespace proof;

namespace {
std::vector<std::string> g_log;
}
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

constexpr float kEyeApart = 0.52f;                         // a player's, in the AC's metres
constexpr uint32_t kCropW = 1200, kCropH = 1000;           // what is measured of each eye's output, round its middle
constexpr int kLead = 45, kWarm = 61, kFrames = 105;       // the scene stands while the history and the jitter begin; then what is measured
constexpr DXGI_FORMAT kRgba = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr D3D12_RESOURCE_STATES kTarget = D3D12_RESOURCE_STATE_RENDER_TARGET;

struct Way {
    const char *name, *words;
};
const Way kWays[] = {{"standard: edges + EASU + RCAS (what ships)", "spatial\nedges smaa\n"},
                     {"fsr, each picture by itself, with edges", "fsr\ntemporal off\nedges smaa\n"},
                     {"fsr with each eye's own history", "fsr\nedges smaa\n"},
                     {"... and the jitter", "fsr\njitter on\nedges smaa\n"}};
constexpr int kWayCount = 4;

std::wstring g_dir;
void WriteWords(const std::string& text) {
    HANDLE f = CreateFileW((g_dir + kUpscaleFile).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    DWORD wrote = 0;
    WriteFile(f, text.data(), static_cast<DWORD>(text.size()), &wrote, nullptr);
    CloseHandle(f);
}

Moment EyeAt(const Moment& head, int eye) {
    Moment m = head;
    for (int i = 0; i < 3 && eye; ++i) m.cam.m[12 + i] += kEyeApart * m.cam.m[i];
    return m;
}

struct Score {
    double err[3] = {}, flick[3] = {};
    size_t n[3] = {};
    double Err(int k) const { return n[k] ? err[k] / static_cast<double>(n[k]) : 0; }
    double Flick(int k) const { return n[k] ? flick[k] / static_cast<double>(n[k]) : 0; }
};

struct Rig {
    Gpu g;
    ID3D12Resource *colour[2] = {}, *depth[2] = {}, *mv = nullptr, *ref = nullptr, *refDepth = nullptr, *target[2] = {};
    uint32_t outW = 0, outH = 0;
    int li = 0;
    Reader readRef[2], readOut[2];
    uint64_t frame = 1000;

    bool Open() {
        if (!testgpu::Open(g, false) || !MakeScene(g)) return false;
        const auto uaf = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        for (int e = 0; e < 2; ++e) {
            colour[e] = Texture(g, kRgba, kImgW, kImgH, uaf);
            depth[e] = Texture(g, DXGI_FORMAT_R32_FLOAT, kImgW, kImgH, uaf);
        }
        mv = Texture(g, DXGI_FORMAT_R16G16_FLOAT, kImgW, kImgH, uaf, kUavState);
        ref = Texture(g, kRgba, kCropW, kCropH, uaf, kUavState);
        refDepth = Texture(g, DXGI_FORMAT_R32_FLOAT, kImgW, kImgH, uaf, kUavState);
        if (!colour[0] || !colour[1] || !depth[0] || !depth[1] || !mv || !ref || !refDepth) return false;
        for (int e = 0; e < 2; ++e) {
            Uav(g, colour[e], kRgba, e * 3);
            Uav(g, depth[e], DXGI_FORMAT_R32_FLOAT, e * 3 + 1);
            Uav(g, mv, DXGI_FORMAT_R16G16_FLOAT, e * 3 + 2);
        }
        Uav(g, ref, kRgba, 6);
        Uav(g, refDepth, DXGI_FORMAT_R32_FLOAT, 7);
        Uav(g, mv, DXGI_FORMAT_R16G16_FLOAT, 8);
        return true;
    }

    // One headset frame. `other`: the right eye sees another scene (another place and another way to turn). The crops of what comes out, and of
    // the truth if `truth`.
    bool Frame(Move move, int n, bool other, std::vector<uint8_t> out[2], std::vector<uint8_t> truth[2]) {
        eyes::Poll();
        eyes::ListDone(li);
        ++frame;
        const int at = std::max(0, n - kLead), was = std::max(0, at - 1);
        const Move moves[2] = {move, other ? (move == kStand ? kBoost : kStand) : move};
        Moment now[2], before[2];
        for (int e = 0; e < 2; ++e) {
            const int shift = e && other ? 200 : 0;
            // While the scene waits only the head sways.
            now[e] = EyeAt(When(move == kStand && !shift ? kStand : moves[e], (move == kStand ? n : at) + shift), e);
            before[e] = EyeAt(When(move == kStand && !shift ? kStand : moves[e], (move == kStand ? std::max(0, n - 1) : was) + shift), e);
        }
        Jitter j;
        eyeinputs::Live().JitterFor(frame, &j);
        Begin(g);
        for (int e = 0; e < 2; ++e) {
            SceneConstants k = Constants(now[e], before[e]);
            k.jitter[0] = j.x;
            k.jitter[1] = j.y;
            Barrier(g, colour[e], D3D12_RESOURCE_STATE_COMMON, kUavState);
            Barrier(g, depth[e], D3D12_RESOURCE_STATE_COMMON, kUavState);
            DrawScene(g, k, static_cast<UINT>(e * 3));
            Barrier(g, colour[e], kUavState, D3D12_RESOURCE_STATE_COMMON);
            Barrier(g, depth[e], kUavState, D3D12_RESOURCE_STATE_COMMON);
        }
        if (!Finish(g)) return false;
        eyeinputs::Live().NoteDrawn(frame, 2 * j.x / kImgW, -2 * j.y / kImgH, kLens.a, kLens.b, kImgW, kImgH);

        stereo::EyeImage pair[2];
        const float right = std::atan(kTanX), up = std::atan(kTanY), deg = static_cast<float>(kDeg);
        const stereo::Fov seen[2] = {{-54 * deg, 40 * deg, 44 * deg, -54.9f * deg}, {-40 * deg, 54 * deg, 44 * deg, -54.9f * deg}};
        for (int e = 0; e < 2; ++e) {
            pair[e].frameId = pair[e].gameFrame = frame;
            pair[e].view.fov = {-right, right, up, -up};
            pair[e].texture = colour[e];
            pair[e].depth = depth[e];
            pair[e].width = kImgW;
            pair[e].height = kImgH;
            pair[e].format = kRgba;
            pair[e].haveCamera = pair[e].haveBody = true;
            std::memcpy(pair[e].camera, now[e].cam.m, sizeof(pair[e].camera));
            std::memcpy(pair[e].body, now[e].body.m, sizeof(pair[e].body));
        }
        EyePlan plans[2];
        if (!eyes::Plan(pair, seen, 2688, 2880, plans)) return false;
        if (!target[0] || outW != plans[0].outW || outH != plans[0].outH) {
            outW = plans[0].outW;
            outH = plans[0].outH;
            for (ID3D12Resource*& t : target) {
                Release(t);
                t = Texture(g, kRgba, outW, outH, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, kTarget);
            }
            std::printf("      each eye keeps %ux%u of %ux%u, drawn at %ux%u\n", plans[0].srcW, plans[0].srcH, kImgW, kImgH, outW, outH);
        }
        if (!target[0] || !target[1] || !eyes::Prepare(plans, kRgba, kRgba)) return false;
        for (int i = 0; i < 3000 && eyes::Settling(); ++i) Sleep(5), eyes::Prepare(plans, kRgba, kRgba);  // FSR's contexts are made aside
        const uint32_t cx = (outW - kCropW) / 2, cy = (outH - kCropH) / 2;
        Begin(g);
        eyes::Record(g.list, li, pair, plans, target);
        for (int e = 0; e < 2; ++e) ReadBox(g, readOut[e], target[e], kTarget, kRgba, cx, cy, kCropW, kCropH);
        if (!Finish(g)) return false;
        li = (li + 1) % eyes::kListSlots;
        for (int e = 0; e < 2; ++e) out[e] = Take(readOut[e], kCropW, kCropH);
        if (!truth) return true;
        Begin(g);
        ID3D12DescriptorHeap* heaps[] = {g.heap};
        g.list->SetDescriptorHeaps(1, heaps);
        for (int e = 0; e < 2; ++e) {
            SceneConstants k = Constants(now[e], before[e]);
            k.samples = 16;
            k.size[0] = kCropW;
            k.size[1] = kCropH;
            k.scale[0] = static_cast<float>(plans[e].srcW) / static_cast<float>(outW);
            k.scale[1] = static_cast<float>(plans[e].srcH) / static_cast<float>(outH);
            k.origin[0] = static_cast<float>(plans[e].srcX) + static_cast<float>(cx) * k.scale[0];
            k.origin[1] = static_cast<float>(plans[e].srcY) + static_cast<float>(cy) * k.scale[1];
            DrawScene(g, k, 6);
            ReadBox(g, readRef[e], ref, kUavState, kRgba, 0, 0, kCropW, kCropH);
        }
        if (!Finish(g)) return false;
        for (int e = 0; e < 2; ++e) truth[e] = Take(readRef[e], kCropW, kCropH);
        return true;
    }

    void Start(const std::string& words) {
        g_log.clear();
        frame = 1000;  // the same jitter in the same picture, whatever ran before
        WriteWords(words);
        eyes::Configure(g_dir);
        eyes::Begin(g.device, g.queue, g.fence, &g.value);
    }
};

int KindOf(uint8_t a) { return a < 64 ? 0 : a < 192 ? 1 : 2; }  // the scene's alpha: the world, the gun, the enemy

const std::string* LastLine(const char* words) {
    for (size_t i = g_log.size(); i-- > 0;)
        if (g_log[i].find(words) != std::string::npos) return &g_log[i];
    return nullptr;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("eye_path_proof <folder for the pictures> [sharpness] [eyes]\n");
        return 2;
    }
    const std::string folder = argv[1], sharp = argc > 2 ? argv[2] : "0.5";
    const bool eyesOnly = argc > 3 && !std::strcmp(argv[3], "eyes");  // only the two histories
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    g_dir = std::wstring(temp) + L"rubiconvr_eye_path_" + std::to_wstring(GetCurrentProcessId()) + L"\\";
    CreateDirectoryW(g_dir.c_str(), nullptr);
    SetEnvironmentVariableW(L"LOCALAPPDATA", g_dir.substr(0, g_dir.size() - 1).c_str());
    Rig rig;
    if (!rig.Open()) {
        std::printf("no D3D12 card, or the scene was not made\n");
        return 1;
    }
    std::printf("sharpness %s; error and flicker in steps of 255, both eyes (the world | the AC's gun | the enemy); %d images of each eye\n", sharp.c_str(),
                kFrames - kWarm);
    for (int mv = 0; mv < kMoves && !eyesOnly; ++mv) {
        const Move move = static_cast<Move>(mv);
        std::printf("\n%s\n", kMoveNames[mv]);
        std::vector<uint8_t> keep[kWayCount], keepTruth;
        for (int w = 0; w < kWayCount; ++w) {
            rig.Start(std::string(kWays[w].words) + "sharpness " + sharp + "\n");
            Score eye[2];
            std::vector<uint8_t> out[2], truth[2], outBefore[2], truthBefore[2];
            const ULONGLONG from = GetTickCount64();
            for (int n = 0; n < kFrames; ++n) {
                const bool look = n >= kWarm - 1;
                if (!rig.Frame(move, n, false, out, look ? truth : nullptr)) {
                    std::printf("a frame failed (0x%08X)\n", static_cast<unsigned>(rig.g.device->GetDeviceRemovedReason()));
                    for (const std::string& l : g_log) std::printf("      log: %s\n", l.c_str());
                    return 1;
                }
                for (int e = 0; e < 2 && n >= kWarm; ++e)
                    for (size_t i = 0; i < truth[e].size(); i += 4) {
                        const int kind = KindOf(truth[e][i + 3]);
                        int off = 0, change = 0;
                        for (int k = 0; k < 3; ++k) {
                            off += std::abs(out[e][i + k] - truth[e][i + k]);
                            change += std::abs((out[e][i + k] - outBefore[e][i + k]) - (truth[e][i + k] - truthBefore[e][i + k]));
                        }
                        eye[e].err[kind] += off / 3.0;
                        eye[e].flick[kind] += change / 3.0;
                        ++eye[e].n[kind];
                    }
                for (int e = 0; e < 2; ++e) outBefore[e] = out[e], truthBefore[e] = truth[e];
            }
            keep[w] = out[0];
            keepTruth = truth[0];
            Score both;
            for (int e = 0; e < 2; ++e)
                for (int k = 0; k < 3; ++k) both.err[k] += eye[e].err[k], both.flick[k] += eye[e].flick[k], both.n[k] += eye[e].n[k];
            std::printf("  %-46s error %5.2f | %5.2f | %5.2f   flicker %5.2f | %5.2f | %5.2f   (left/right error %.2f/%.2f; %llu ms an image)\n", kWays[w].name,
                        both.Err(0), both.Err(1), both.Err(2), both.Flick(0), both.Flick(1), both.Flick(2), eye[0].Err(0), eye[1].Err(0),
                        (GetTickCount64() - from) / kFrames);
            if (const std::string* l = LastLine("upscaling: ")) std::printf("      %s\n", l->c_str());
            if (mv == 0)
                if (const std::string* l = LastLine("GPU ms per eye")) std::printf("      %s\n", l->c_str());
            if (const std::string* l = LastLine("FSR is ready:")) std::printf("      %s\n", l->c_str());
            if (const std::string* l = LastLine("upscale: temporal: per second")) std::printf("      %s\n", l->substr(0, 420).c_str());
            eyes::End();
        }
        constexpr uint32_t pw = 400, ph = 480, px = 250, py = 220;
        std::vector<uint8_t> sheet(static_cast<size_t>(pw) * (kWayCount + 1) * ph * 4);
        for (int t = 0; t <= kWayCount; ++t) {
            const std::vector<uint8_t>& from = t ? keep[t - 1] : keepTruth;
            for (uint32_t y = 0; y < ph; ++y)
                std::memcpy(&sheet[(static_cast<size_t>(y) * pw * (kWayCount + 1) + t * pw) * 4], &from[(static_cast<size_t>(y + py) * kCropW + px) * 4], (pw - 4) * 4);
        }
        SavePng(folder + "\\path_" + (move == kStand ? "stand" : move == kTurn ? "turn" : "boost") + "__true_standard_single_history_jitter.png", pw * (kWayCount + 1), ph,
                sheet);
    }

    // The two histories. The left eye's picture with the right eye beside it, once more the same, and with the right eye in another place. The same
    // bytes in do not give the same bytes out for ever: AMD's file drifts apart by a little from about the fifteenth image on (seen 2026-12-23
    // with FSR 4.1.2: colour, depth and vectors the same to the bit, single-frame FSR and `spatial` as well).
    std::printf("\nthe left eye's picture, turning, with FSR, history and jitter:\n");
    std::vector<uint8_t> left[3], right[3];
    for (int run = 0; run < 3; ++run) {
        rig.Start("fsr\njitter on\nsharpness " + sharp + "\n");
        std::vector<uint8_t> out[2];
        for (int n = 0; n < kFrames; ++n)
            if (!rig.Frame(kTurn, n, run == 2, out, nullptr)) return 1;
        left[run] = out[0];
        right[run] = out[1];
        eyes::End();
    }
    const auto apart = [](const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, double* mean) {
        int most = 0;
        double sum = 0;
        for (size_t i = 0; i < a.size(); ++i) {
            const int d = i % 4 == 3 ? 0 : std::abs(a[i] - b[i]);
            most = std::max(most, d);
            sum += d;
        }
        *mean = a.empty() ? 0 : sum / (static_cast<double>(a.size()) * 0.75);
        return most;
    };
    double same = 0, other = 0, own = 0;
    const int mostSame = apart(left[0], left[1], &same), mostOther = apart(left[0], left[2], &other), mostOwn = apart(right[0], right[2], &own);
    std::printf("  the same once more:               %.4f apart, %d at most\n", same, mostSame);
    std::printf("  the right eye in another place:   %.4f apart, %d at most (the right eye's own picture: %.1f apart, %d at most)\n", other, mostOther, own, mostOwn);
    const bool clean = other <= same + 0.02 && own > 5.0;
    std::printf("  %s\n", clean ? "the left eye's history knows nothing of the right eye" : "THE HISTORIES MIX, or AMD's own drift is larger than this can tell");
    DeleteFileW((g_dir + kUpscaleFile).c_str());
    RemoveDirectoryW(g_dir.c_str());
    return clean ? 0 : 1;
}
