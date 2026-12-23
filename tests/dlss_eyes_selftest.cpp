// DLSS per eye against a stand-in (src/upscale/DlssEyes.h over upscale/DlssApi.h): two features, each eye's own parameters and
// new starts, how NGX is asked, and that it is not touched on a PC without an NVIDIA card. Needs no NVIDIA file, no
// graphics card and no Direct3D device. The stand-in only writes down what it is asked: this shows what the mod asks of DLSS,
// NOT what DLSS does with it. Run:
//   build\bin\dlss_eyes_selftest.exe
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "upscale/DlssEyes.h"

using namespace rv::upscale;
using namespace rv::upscale::dlss;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

// Never looked into.
template <class T>
T* Fake(uintptr_t n) {
    return reinterpret_cast<T*>(n * 0x100);
}

class StandIn : public Api {
public:
    Requirements ask{kNgxSuccess, 0, ""};
    uint32_t start = kNgxSuccess;
    Capabilities caps{kNgxSuccess, false, 0, 0, true, kNgxSuccess};
    uint32_t create[2] = {kNgxSuccess, kNgxSuccess};
    uint32_t evaluate = kNgxSuccess;
    bool onlyQuality = false;  // no mode but Quality takes any size

    std::string calls;  // A(sk) S(tart) L(ook) C(reate) E(valuate) R(elease) X(stop), in their order
    Place place;
    std::vector<Feature> features;
    std::vector<void*> alive;
    struct Shown {
        ID3D12GraphicsCommandList* list;
        void* handle;
        Frame frame;
    };
    std::vector<Shown> shown;

    Requirements Ask(IDXGIAdapter*, const Place& p) override {
        calls += 'A';
        place = p;
        return ask;
    }
    uint32_t Start(ID3D12Device*, const Place& p) override {
        calls += 'S';
        place = p;
        return start;
    }
    Capabilities Look() override {
        calls += 'L';
        return caps;
    }
    // As the guide describes it: the best size by the mode's stretch, from half to all of the output.
    Range Sizes(Size out, uint32_t quality) override {
        Range r;
        r.result = kNgxSuccess;
        if (onlyQuality && quality != kNgxQuality) return r;
        const double by = quality == kNgxDlaa ? 1.0 : quality == kNgxQuality ? 1.5 : quality == kNgxBalanced ? 1.724 : 2.0;
        r.best = {static_cast<uint32_t>(out.w / by), static_cast<uint32_t>(out.h / by)};
        r.most = out;
        r.least = quality == kNgxDlaa ? out : Size{(out.w + 1) / 2, (out.h + 1) / 2};
        return r;
    }
    uint32_t Create(ID3D12GraphicsCommandList*, const Feature& f, void** handle) override {
        calls += 'C';
        const uint32_t r = create[features.size() & 1];
        features.push_back(f);
        if (Failed(r)) return r;
        *handle = Fake<void>(0x7000 + features.size());
        alive.push_back(*handle);
        return r;
    }
    uint32_t Evaluate(ID3D12GraphicsCommandList* list, void* handle, const Frame& f) override {
        calls += 'E';
        shown.push_back({list, handle, f});
        return evaluate;
    }
    uint32_t Release(void* handle) override {
        calls += 'R';
        std::erase(alive, handle);
        return kNgxSuccess;
    }
    uint64_t Memory() override { return 288ull << 20; }
    void Stop(ID3D12Device*) override {
        calls += 'X';
        if (!alive.empty()) stoppedTooEarly = true;
    }
    bool stoppedTooEarly = false;
};

ID3D12Device* const kDevice = Fake<ID3D12Device>(1);
ID3D12GraphicsCommandList* const kList = Fake<ID3D12GraphicsCommandList>(2);
const Adapter kCard{nullptr, true, kVendorNvidia};
const Place kPlace{L"C:\\mod", L"C:\\data"};
const File kFile{true, true, "310.9.16.0"};
const AddonState kAddon{true, true, ""};

InputShape Scene() {
    InputShape s;  // an HDR scene with the game's exposure
    s.hdr = true;
    s.reversedZ = true;
    s.autoExposure = false;
    return s;
}

EyeInputs Inputs(int eye, uint64_t nowMs) {
    EyeInputs in;
    const uintptr_t at = eye ? 0x200 : 0x100;
    in.list = kList;
    in.color = Fake<ID3D12Resource>(at + 1);
    in.depth = Fake<ID3D12Resource>(at + 2);
    in.motionVectors = Fake<ID3D12Resource>(at + 3);
    in.exposure = Fake<ID3D12Resource>(at + 4);
    in.output = Fake<ID3D12Resource>(at + 5);
    in.reactive = Fake<ID3D12Resource>(at + 6);
    in.render = {1118, 1207};
    in.jitter = eye ? Jitter{-0.25f, 0.125f} : Jitter{0.375f, -0.4f};
    in.mvScale = eye ? MvScale{559.0f, -603.5f} : MvScale{1118.0f, 1207.0f};
    in.preExposure = eye ? 1.5f : 2.0f;
    in.frame.gameFrameMs = eye ? 13.5f : 13.9f;
    in.frame.nowMs = nowMs;
    return in;
}
}  // namespace

int main() {
    // --- NGX is asked only where it can be there ---
    {
        Runtime none(nullptr);
        Check(!none.Start(kDevice, kCard, {}, kPlace, kFile) && none.State() == Why::AddonMissing, "without the add-on: it says so");
        Check(!none.Start(kDevice, kCard, {true, false, "a reason"}, kPlace, kFile) && none.State() == Why::AddonBad && none.Text() == "a reason", "one that does not fit: its reason");
        struct Case {
            const char* what;
            Adapter card;
            Place place;
            File file;
            Why why;
        };
        const Case cases[] = {
            {"an AMD card: NGX is never touched", {nullptr, true, 0x1002}, kPlace, kFile, Why::NotNvidia},
            {"an Intel card: NGX is never touched", {nullptr, true, 0x8086}, kPlace, kFile, Why::NotNvidia},
            {"no card found: NGX is never touched", {}, kPlace, kFile, Why::NoAdapter},
            {"no DLL: NGX is never touched", kCard, kPlace, {}, Why::FileMissing},
            {"a DLL that is not signed by NVIDIA: NGX is never touched", kCard, kPlace, {true, false, ""}, Why::FileNotTheirs},
            {"no folder to write to: NGX is never touched", kCard, {L"C:\\mod", L""}, kFile, Why::NoFolder},
        };
        for (const Case& c : cases) {
            StandIn ngx;
            Runtime r(&ngx);
            const bool started = r.Start(kDevice, c.card, kAddon, c.place, c.file);
            r.Stop();
            Check(!started && !r.Ready() && r.State() == c.why && ngx.calls.empty(), c.what);
        }
    }
    // --- The order it is asked in, and that it is stopped whenever it was started ---
    {
        StandIn ngx;
        {
            Runtime r(&ngx);
            Check(r.Start(kDevice, kCard, kAddon, kPlace, kFile) && r.Ready() && ngx.calls == "ASL", "asked, started, looked at: ready");
            Check(ngx.place.dll == L"C:\\mod" && ngx.place.data == L"C:\\data", "with the mod's folder and the one it may write to");
        }
        Check(ngx.calls == "ASLX", "and stopped at the end");
    }
    {
        StandIn ngx;
        ngx.ask.support = kSupportAdapter;
        Runtime r(&ngx);
        Check(!r.Start(kDevice, kCard, kAddon, kPlace, kFile) && r.State() == Why::CardOld && ngx.calls == "A", "a card without RTX: not even started");
    }
    {
        StandIn ngx;
        ngx.start = kNgxDenied;
        Runtime r(&ngx);
        Check(!r.Start(kDevice, kCard, kAddon, kPlace, kFile) && r.State() == Why::Denied && ngx.calls == "AS", "the start denied: not stopped, not asked on");
    }
    {
        StandIn ngx;
        ngx.caps.needsDriver = true;
        ngx.caps.driverMajor = 531;
        ngx.caps.available = false;
        Runtime r(&ngx);
        Check(!r.Start(kDevice, kCard, kAddon, kPlace, kFile) && r.State() == Why::DriverOld && ngx.calls == "ASLX" && !r.Ready(),
              "an old driver: started, looked at, stopped");
        Eyes eyes(r);
        EyesConfig c;
        c.eye = {2236, 2414};
        c.render = {1118, 1207};
        Check(!eyes.Create(kList, c) && ngx.features.empty(), "and no features then");
        Check(eyes.Dispatch(0, Inputs(0, 1000)) != 0 && ngx.shown.empty(), "nor any frame");
    }

    // --- Two features, one per eye ---
    StandIn ngx;
    {
        Runtime runtime(&ngx);
        runtime.Start(kDevice, kCard, kAddon, kPlace, kFile);
        Eyes eyes(runtime);
        EyesConfig c;
        c.eye = {2236, 2414};
        c.render = {1118, 1207};
        c.shape = Scene();
        c.mode = DlssMode::Performance;
        Check(eyes.Create(kList, c) && eyes.Ready() && ngx.features.size() == 2 && ngx.alive.size() == 2 && ngx.alive[0] != ngx.alive[1],
              "two features, not one for both eyes");
        const Feature& f = ngx.features[0];
        Check(f.render == Size{1118, 1207} && f.out == Size{2236, 2414} && f.quality == kNgxPerformance && f.flags == 0x0B &&
                  f.preset == 11,
              "Performance, NGX's best size for it, flags 0x0B, preset K");
        Check(ngx.features[1].render == f.render && ngx.features[1].flags == f.flags && ngx.features[1].preset == f.preset &&
                  ngx.features[1].quality == f.quality,
              "the same for the right eye");

        // Each eye's own inputs, to its own feature.
        void* const left = ngx.alive[0];
        void* const right = ngx.alive[1];
        uint64_t now = 100000;
        for (int n = 0; n < 4; ++n, now += 14) {
            for (int e = 0; e < 2; ++e) Check(eyes.Dispatch(e, Inputs(e, now)) == 0, e ? "right eye recorded" : "left eye recorded");
            if (n == 0) Check(!eyes.Show(0) && !eyes.Show(1), "the very first pictures are not to be shown");
            if (n == 1) Check(eyes.Show(0) && eyes.Show(1), "the second ones are");
        }
        bool own = true, others = true, starts = true, exact = true;
        for (size_t i = 0; i < ngx.shown.size(); ++i) {
            const auto& s = ngx.shown[i];
            const int e = static_cast<int>(i & 1);
            const EyeInputs want = Inputs(e, 0);
            own = own && s.handle == (e ? right : left) && s.list == kList;
            others = others && s.frame.color == want.color && s.frame.depth == want.depth && s.frame.motion == want.motionVectors &&
                     s.frame.exposure == want.exposure && s.frame.output == want.output;
            exact = exact && s.frame.jitter.x == want.jitter.x && s.frame.jitter.y == want.jitter.y && s.frame.mvScale.x == want.mvScale.x &&
                    s.frame.mvScale.y == want.mvScale.y && s.frame.preExposure == want.preExposure &&
                    s.frame.frameMs == want.frame.gameFrameMs && s.frame.render == want.render;
            starts = starts && s.frame.reset == (i < 2);
        }
        Check(ngx.shown.size() == 8 && own, "each eye's frames go to its own feature, in turn");
        Check(others, "with its own colour, depth, vectors, exposure and output");
        Check(exact, "its own jitter, vector scale, pre-exposure, frame time and render size");
        Check(starts, "a new start only at each eye's first frame");

        // New starts, each eye by itself.
        ngx.shown.clear();
        EyeInputs cut = Inputs(0, now);
        cut.frame.gameReset = true;
        eyes.Dispatch(0, cut);
        eyes.Dispatch(1, Inputs(1, now));
        Check(ngx.shown[0].frame.reset && !ngx.shown[1].frame.reset, "a cut in the left eye: only its history starts anew");
        now += 14;
        EyeInputs jump = Inputs(1, now);
        jump.frame.turnedDeg = 90.0f;
        eyes.Dispatch(0, Inputs(0, now));
        eyes.Dispatch(1, jump);
        Check(!ngx.shown[2].frame.reset && ngx.shown[3].frame.reset, "a jump of the right eye: only its own");
        now += 400;
        eyes.Dispatch(0, Inputs(0, now));
        Check(ngx.shown[4].frame.reset, "400 ms without a frame: a new start");
        now += 14;
        EyeInputs foreign = Inputs(0, now);
        foreign.frame.ownPrevious = false;
        eyes.Dispatch(0, foreign);
        Check(ngx.shown[5].frame.reset && (eyes.Stats(0).lastWhy & kResetNotOwn), "vectors that do not point at the eye's own last image: a new start");

        // What is refused before NGX sees it.
        const size_t before = ngx.shown.size();
        EyeInputs bad = Inputs(0, now);
        bad.depth = nullptr;
        Check(eyes.Dispatch(0, bad) == kNgxInvalidParameter && eyes.LastBad(0) == BadInput::Texture, "no depth: refused");
        bad = Inputs(1, now);
        bad.inputState = 1u << 3;
        Check(eyes.Dispatch(1, bad) == kNgxInvalidParameter && eyes.LastBad(1) == BadInput::State, "a wrong state: refused");
        bad = Inputs(1, now);
        bad.render = {900, 972};
        Check(eyes.Dispatch(1, bad) == kNgxInvalidParameter && eyes.LastBad(1) == BadInput::Size, "a render smaller than the mode takes: refused");
        Check(ngx.shown.size() == before, "and none of them reached NGX");

        // NGX refuses one: the next starts anew.
        ngx.evaluate = kNgxOutOfGpuMemory;
        Check(eyes.Dispatch(1, Inputs(1, now)) == kNgxOutOfGpuMemory && eyes.Stats(1).lastError == kNgxOutOfGpuMemory, "NGX's own refusal comes back");
        ngx.evaluate = kNgxSuccess;
        eyes.Dispatch(1, Inputs(1, now + 14));
        Check(ngx.shown.back().frame.reset, "the frame after it: a new start");
        const EyeStats s = eyes.Stats(1);
        Check(s.failed == 3 && s.dispatches > 0 && s.resets > 0, "all of it counted");

        // Made again or not.
        EyesConfig again = c;
        Check(eyes.Same(again), "nothing changed: the same features");
        again.render = {1500, 1619};
        Check(eyes.Same(again), "another render size the mode takes: the same features");
        again.render = {1000, 1079};
        Check(!eyes.Same(again), "one it does not take: others");
        again = c;
        again.preset = kDlssPresetL;
        Check(!eyes.Same(again), "another preset: others (it is fixed for a feature's life)");
        again = c;
        again.shape.autoExposure = true;
        Check(!eyes.Same(again), "other flags: others");
        ngx.shown.clear();
        Check(eyes.Create(kList, again) && ngx.alive.size() == 2 && ngx.features.size() == 4 && ngx.features[2].flags == 0x4B,
              "made again: the old two released first, never four");
        eyes.Dispatch(0, Inputs(0, now + 28));
        Check(ngx.shown[0].frame.reset && ngx.shown[0].frame.exposure == nullptr && !eyes.Show(0),
              "a new start, auto exposure instead of the texture, the first picture not shown");

        // The modes and sizes.
        c.mode = DlssMode::Balanced;
        c.preset = kDlssPresetM;
        ngx.onlyQuality = true;
        Check(eyes.Create(kList, c) && eyes.Mode() == DlssMode::Quality && ngx.features.back().quality == kNgxQuality &&
                  ngx.features.back().preset == 13 && ngx.features.back().render == Size{1490, 1609},
              "Balanced not offered: Quality, made with NGX's own best size");
        c.mode = DlssMode::Quality;
        Check(eyes.Mode() == DlssMode::Quality && !eyes.Same(c), "asking for it by name makes them again");
        c.render = {500, 540};
        Check(!eyes.Create(kList, c) && !eyes.Ready() && ngx.alive.empty(), "no mode takes it: none made, none left");
        ngx.onlyQuality = false;
        c.render = c.eye;
        c.mode = DlssMode::Dlaa;
        Check(eyes.Create(kList, c) && eyes.Mode() == DlssMode::Dlaa && ngx.features.back().render == c.eye, "DLAA: the render as large as the output");
        c.shape.hdr = false;
        c.shape.nonLinear = false;
        Check(!eyes.Create(kList, c), "linear colour without the HDR flag: none made");
        c.shape = Scene();
        c.render = {3000, 3000};
        Check(!eyes.Create(kList, c), "a render larger than the output: none made");
        c.render = {20, 20};
        c.eye = {40, 40};
        Check(!eyes.Create(kList, c), "an output smaller than NVIDIA allows: none made");
        // The second eye fails: the first one's goes too.
        c.eye = {2236, 2414};
        c.render = {1118, 1207};
        c.mode = DlssMode::Performance;
        if (ngx.features.size() & 1) ngx.features.pop_back();
        ngx.create[1] = kNgxOutOfGpuMemory;
        Check(!eyes.Create(kList, c) && ngx.alive.empty() && !eyes.Ready(), "the right eye's feature not made: the left one's released");
        ngx.create[1] = kNgxSuccess;
        ngx.features.clear();
        Check(eyes.Create(kList, c) && ngx.alive.size() == 2, "and both at the next try");
    }
    Check(ngx.alive.empty() && !ngx.stoppedTooEarly && ngx.calls.back() == 'X', "at the end the features are released before NGX stops");

    std::printf(g_failures ? "%d FAILED\n" : "all ok (against a stand-in: DLSS itself did not run)\n", g_failures);
    return g_failures ? 1 : 0;
}
