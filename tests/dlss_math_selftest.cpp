// DLSS per eye, the pure parts (src/upscale/DlssMath.h, the `dlss` words of StereoUpscaleMath.h): the switch file, what draws
// when DLSS cannot, the modes and sizes, the flags, a frame's inputs, and every reason why DLSS is not available. Needs no
// NVIDIA file. Run:
//   build\bin\dlss_math_selftest.exe
// The expected numbers are NVIDIA's (DLSS Programming Guide 310.6.0: 3.4, 3.7, 3.8, 5.2.6, 5.3).
#include <cmath>
#include <cstdio>
#include <set>
#include <string>

#include "upscale/DlssMath.h"
#include "xr/StereoMath.h"

using namespace rv::upscale;
using namespace rv::upscale::dlss;

namespace {
int g_failures = 0;
void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}
bool Near(double a, double b, double eps) { return std::fabs(a - b) <= eps; }
constexpr float kDeg = 3.14159265358979f / 180.0f;

// An eye that keeps w x h of the game's 2560 x 1440 at (x, y), 500 pixels per tangent, to be drawn at ow x oh.
EyePlan PlanOf(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t ow, uint32_t oh) {
    EyePlan p;
    p.ok = true;
    p.cropped = true;
    p.imgW = 2560;
    p.imgH = 1440;
    p.srcX = x;
    p.srcY = y;
    p.srcW = w;
    p.srcH = h;
    p.outW = ow;
    p.outH = oh;
    p.fov.angleLeft = static_cast<float>(std::atan((x - 1280.0) / 500.0));
    p.fov.angleRight = static_cast<float>(std::atan((x + w - 1280.0) / 500.0));
    p.fov.angleUp = static_cast<float>(std::atan((720.0 - y) / 500.0));
    p.fov.angleDown = static_cast<float>(std::atan((720.0 - y - h) / 500.0));
    return p;
}
// Do its angles still say where its pixels are?
bool AnglesFit(const EyePlan& p) {
    const Tan4 t = TanOf(p.fov);
    return Near(t.l * 500 + 1280, p.srcX, 0.01) && Near(t.r * 500 + 1280, p.srcX + p.srcW, 0.01) &&
           Near(720 - t.u * 500, p.srcY, 0.01) && Near(720 - t.d * 500, p.srcY + p.srcH, 0.01);
}

// A PC where everything is right.
Facts Good() {
    Facts f;
    f.adapter = f.addon = f.addonGood = f.file = f.fileTheirs = f.folder = f.asked = f.inited = f.caps = f.available = true;
    f.vendor = kVendorNvidia;
    return f;
}
bool Says(const Facts& f, Why why, const char* word) {
    const std::string text = WhyText(Judge(f), f);
    std::printf("      %s\n", text.c_str());
    return Judge(f) == why && text.find(word) != std::string::npos;
}
}  // namespace

int main() {
    // --- The switch file ---
    {
        EyeOutParse p = ParseEyeOut("dlss\n");
        Check(p.errors.empty() && p.settings.mode == EyeMode::Dlss && p.settings.dlssMode == DlssMode::Auto &&
                  p.settings.dlssPreset == kDlssPresetK && !p.settings.dlssSingle,
              "`dlss` alone: mode auto, preset K, no single frames");
        Check(p.settings.temporal && !p.settings.temporalJitter && !ParseEyeOut("dlss\ntemporal off\n").settings.temporal &&
                  !ParseEyeOut("temporal off\ndlss\n").settings.temporal && !ParseEyeOut("dlss\ndlss_single on\n").settings.temporal &&
                  !ParseEyeOut("dlss\nspatial\n").settings.temporal,
              "`dlss` brings each eye's own history with it, unless the file says no; `spatial` does not");
        p = ParseEyeOut("spatial\nsharpness 1\nedges smaa\ndlss\ndlss_mode dlaa\n");
        Check(p.errors.empty() && p.settings.mode == EyeMode::Dlss && p.settings.dlssMode == DlssMode::Dlaa && p.settings.temporal,
              "what ships, with the launcher's two lines under it");
        p = ParseEyeOut("dlaa\n");
        Check(p.errors.empty() && p.settings.mode == EyeMode::Dlss && p.settings.dlssMode == DlssMode::Dlaa && p.settings.temporal &&
                  !p.settings.temporalJitter,
              "`dlaa`, one word: DLSS at the picture's own size");
        Check(ParseEyeOut("dlaa\ndlss\n").settings.dlssMode == DlssMode::Auto &&
                  ParseEyeOut("dlaa\ndlss_mode quality\ndlss\n").settings.dlssMode == DlssMode::Quality &&
                  ParseEyeOut("dlaa\nspatial\n").settings.mode == EyeMode::Spatial && !ParseEyeOut("dlaa on\n").errors.empty(),
              "the last word wins, here as well");
        p = ParseEyeOut("DLSS\ndlss_mode Balanced\ndlss_preset l  # heavier\ndlss_single on\nsharpness 0.3\n");
        Check(p.errors.empty() && p.settings.mode == EyeMode::Dlss && p.settings.dlssMode == DlssMode::Balanced &&
                  p.settings.dlssPreset == kDlssPresetL && p.settings.dlssSingle && Near(p.settings.sharpness, 0.3, 1e-6),
              "every `dlss` word, in any case");
        bool all = true;
        for (DlssMode m : {DlssMode::Auto, DlssMode::Dlaa, DlssMode::Quality, DlssMode::Balanced, DlssMode::Performance}) {
            p = ParseEyeOut(std::string("dlss_mode ") + DlssModeName(m));
            all = all && p.errors.empty() && p.settings.dlssMode == m;
        }
        for (uint32_t preset : {0u, 10u, 11u, 12u, 13u}) {
            p = ParseEyeOut(std::string("dlss_preset ") + DlssPresetName(preset));
            all = all && p.errors.empty() && p.settings.dlssPreset == preset;
        }
        Check(all, "each mode and preset by its name");
        const EyeOutSettings none = ParseEyeOut("dlss_flip none").settings, x = ParseEyeOut("dlss_flip x").settings,
                             y = ParseEyeOut("dlss_flip Y").settings, xy = ParseEyeOut("dlss_flip xy").settings;
        Check(!none.dlssFlipX && !none.dlssFlipY && x.dlssFlipX && !x.dlssFlipY && !y.dlssFlipX && y.dlssFlipY && xy.dlssFlipX && xy.dlssFlipY,
              "the jitter's signs");
        p = ParseEyeOut("dlss 2\ndlss_mode ultra\ndlss_mode\ndlss_preset E\ndlss_preset 11\ndlss_single maybe\ndlss_flip z\n");
        Check(p.errors.size() == 7 && !p.settings.dlssFlipX && p.settings.mode == EyeMode::Off && p.settings.dlssMode == DlssMode::Auto &&
                  p.settings.dlssPreset == kDlssPresetK && !p.settings.dlssSingle,
              "seven wrong lines: seven errors, nothing changed");
        p = ParseEyeOut("dlss\nspatial\n");
        Check(p.settings.mode == EyeMode::Spatial, "the last mode wins");
        Check(std::string(EyeModeName(EyeMode::Dlss)) == "dlss", "its name");
    }

    // --- What draws ---
    {
        const EyeCan all{true, true, true}, noDlss{true, true, false}, noFsr{true, false, true}, none{false, false, false},
            onlyDlss{false, false, true};
        Check(EffectiveMode(EyeMode::Dlss, all) == EyeMode::Dlss, "`dlss`, and it can: dlss");
        Check(EffectiveMode(EyeMode::Dlss, noDlss) == EyeMode::Spatial, "`dlss`, and it cannot: spatial, not fsr");
        Check(EffectiveMode(EyeMode::Dlss, none) == EyeMode::Off, "`dlss`, and spatial cannot either: the image as it is");
        Check(EffectiveMode(EyeMode::Dlss, onlyDlss) == EyeMode::Dlss, "`dlss` needs no spatial");
        Check(EffectiveMode(EyeMode::Fsr, all) == EyeMode::Fsr && EffectiveMode(EyeMode::Fsr, noFsr) == EyeMode::Spatial &&
                  EffectiveMode(EyeMode::Fsr, none) == EyeMode::Off && EffectiveMode(EyeMode::Spatial, all) == EyeMode::Spatial &&
                  EffectiveMode(EyeMode::Spatial, none) == EyeMode::Off && EffectiveMode(EyeMode::Off, all) == EyeMode::Off,
              "`fsr`, `spatial` and `off` as before");
    }

    // --- Modes ---
    {
        Check(NgxQuality(DlssMode::Performance) == 0 && NgxQuality(DlssMode::Balanced) == 1 && NgxQuality(DlssMode::Quality) == 2 &&
                  NgxQuality(DlssMode::Dlaa) == 5,
              "NGX's numbers of the modes");
        Check(Phases(Stretch(DlssMode::Quality)) == 18 && Phases(Stretch(DlssMode::Balanced)) == 24 &&
                  Phases(Stretch(DlssMode::Performance)) == 32,
              "jitter phases: 18, 24, 32 (the guide's table)");
        Check(Phases(1.0) == 16, "DLAA: 16 phases, never fewer (guide 2.2)");
        Check(PickMode(DlssMode::Auto, 1.0) == DlssMode::Dlaa && PickMode(DlssMode::Auto, 1.3) == DlssMode::Quality &&
                  PickMode(DlssMode::Auto, 1.5) == DlssMode::Quality && PickMode(DlssMode::Auto, 1.6) == DlssMode::Balanced &&
                  PickMode(DlssMode::Auto, 1.9) == DlssMode::Performance && PickMode(DlssMode::Auto, 2.4) == DlssMode::Performance,
              "auto: the gentlest mode that covers the stretch");
        Check(PickMode(DlssMode::Dlaa, 2.4) == DlssMode::Dlaa && PickMode(DlssMode::Performance, 1.0) == DlssMode::Performance,
              "a mode asked for is the mode");
        DlssMode order[4];
        TryOrder(DlssMode::Performance, order);
        Check(order[0] == DlssMode::Performance && order[1] == DlssMode::Balanced && order[2] == DlssMode::Quality &&
                  order[3] == DlssMode::Dlaa,
              "Performance refused: Balanced, Quality, DLAA");
        TryOrder(DlssMode::Balanced, order);
        Check(order[0] == DlssMode::Balanced && order[1] == DlssMode::Quality, "Balanced refused: Quality next");
        TryOrder(DlssMode::Auto, order);
        std::set<DlssMode> each(order, order + 4);
        Check(order[0] == DlssMode::Quality && each.size() == 4, "auto starts at Quality; each mode once");
    }

    // --- Sizes ---
    {
        // The game at 2560 x 1440, `fit cover`, a Quest 3: about 2.4x, more than Performance's 2x.
        EyePlan p[2] = {PlanOf(500, 233, 1117, 1207, 2688, 2904), PlanOf(942, 233, 1118, 1207, 2688, 2904)};
        DlssMode m = Fit(DlssMode::Auto, 0, 0, p);
        Check(m == DlssMode::Performance, "2.4x: Performance");
        Check(p[0].srcW == 1118 && p[1].srcW == 1118 && p[0].srcH == 1207, "both kept parts the same size");
        Check(AnglesFit(p[0]) && AnglesFit(p[1]), "the angles still say where the pixels are");
        Check(p[0].outW == p[1].outW && p[0].outH == p[1].outH && ScaleX(p[0]) <= 2.0 && ScaleY(p[0]) <= 2.0 && ScaleY(p[0]) > 1.99,
              "drawn at 2x the kept part, not at the headset's 2688 x 2904");
        Check(SameAspect({p[0].srcW, p[0].srcH}, {p[0].outW, p[0].outH}), "the output has the render's shape");
        std::printf("      %ux%u -> %ux%u\n", p[0].srcW, p[0].srcH, p[0].outW, p[0].outH);
        // Held through a wobble of a pixel.
        const uint32_t haveW = p[0].outW, haveH = p[0].outH;
        EyePlan q[2] = {PlanOf(500, 233, 1119, 1207, 2692, 2904), PlanOf(942, 233, 1119, 1207, 2692, 2904)};
        Fit(DlssMode::Auto, haveW, haveH, q);
        Check(q[0].outW == haveW && q[0].outH == haveH, "a kept part one pixel wider: the output stays");
        EyePlan r[2] = {PlanOf(500, 233, 1110, 1200, 2670, 2887), PlanOf(942, 233, 1110, 1200, 2670, 2887)};
        Fit(DlssMode::Auto, haveW, haveH, r);
        Check(r[0].outW <= 2 * r[0].srcW && r[0].outH <= 2 * r[0].srcH, "never held at more than the mode's stretch");
    }
    {
        // What the mod really draws (runs 61 to 88): 2082 x 1440 of the game's 2560 x 1440, 3151 x 2161 in a Quest 3, denser across than
        // up-down. Until this test the output was 3123 x 2141, which is not the render's shape, and every frame would have been refused.
        Range all;
        all.best = all.least = {1, 1};
        all.most = {4000, 4000};
        const auto look = [&](const EyePlan& p) {
            InputLook in;
            in.list = in.color = in.depth = in.motion = in.output = true;
            in.render = {p.srcW, p.srcH};
            in.out = {p.outW, p.outH};
            in.mvScale = {1, 1};
            return LookAtInputs(in, all);
        };
        struct {
            DlssMode wish, is;
            uint32_t w, h;
        } const cases[] = {{DlssMode::Auto, DlssMode::Quality, 3123, 2160},
                           {DlssMode::Dlaa, DlssMode::Dlaa, 2082, 1440},
                           {DlssMode::Quality, DlssMode::Quality, 3123, 2160},
                           {DlssMode::Performance, DlssMode::Performance, 3151, 2179}};
        for (const auto& c : cases) {
            EyePlan p[2] = {PlanOf(0, 0, 2082, 1440, 3151, 2161), PlanOf(478, 0, 2082, 1440, 3151, 2161)};
            const DlssMode m = Fit(c.wish, 0, 0, p);
            std::printf("      %s asked for: %s, %ux%u -> %ux%u\n", DlssModeName(c.wish), DlssModeName(m), p[0].srcW, p[0].srcH, p[0].outW, p[0].outH);
            Check(m == c.is && p[0].outW == c.w && p[0].outH == c.h && p[1].outW == c.w && look(p[0]) == BadInput::None && look(p[1]) == BadInput::None,
                  "the real sizes: DLSS is given what it takes");
            const uint32_t haveW = p[0].outW, haveH = p[0].outH;
            EyePlan q[2] = {PlanOf(0, 0, 2083, 1440, 3153, 2161), PlanOf(478, 0, 2082, 1440, 3153, 2161)};
            Fit(c.wish, haveW, haveH, q);
            Check((c.is == DlssMode::Dlaa || (q[0].outW == haveW && q[0].outH == haveH)) && look(q[0]) == BadInput::None,
                  "... and through a wobble of a pixel");
        }
        // The swapchains of `spatial`, when DLSS is switched on while they are there: not held on to.
        EyePlan p[2] = {PlanOf(0, 0, 2082, 1440, 3151, 2161), PlanOf(478, 0, 2082, 1440, 3151, 2161)};
        Fit(DlssMode::Auto, 3151, 2161, p);
        Check(p[0].outW == 3123 && p[0].outH == 2160, "from `spatial`'s size to its own");
    }
    {
        // A larger game picture: 1.3x.
        EyePlan p[2] = {PlanOf(100, 0, 1300, 1400, 1690, 1820), PlanOf(1160, 0, 1300, 1400, 1690, 1820)};
        Check(Fit(DlssMode::Auto, 0, 0, p) == DlssMode::Quality && p[0].outW == 1690 && p[0].outH == 1820,
              "1.3x: Quality, at the headset's own size");
        Check(Fit(DlssMode::Performance, 0, 0, p) == DlssMode::Performance && p[0].outW == 1690,
              "Performance asked for: never larger than the headset's size");
        Check(Fit(DlssMode::Dlaa, 0, 0, p) == DlssMode::Dlaa && p[0].outW == 1300 && p[0].outH == 1400 && p[1].outW == 1300,
              "DLAA: the output is the kept part's size");
        EyePlan q[2] = {PlanOf(100, 0, 1299, 1400, 1690, 1820), PlanOf(1160, 0, 1299, 1400, 1690, 1820)};
        Fit(DlssMode::Dlaa, 1300, 1400, q);
        Check(q[0].srcW == 1300 && q[0].outW == 1300 && q[1].srcW == 1300 && AnglesFit(q[0]) && AnglesFit(q[1]),
              "DLAA through a wobble: the size held, the render grown to it");
        EyePlan b[2] = {PlanOf(100, 0, 1000, 1000, 2000, 2000), PlanOf(1160, 0, 1000, 1000, 2000, 2000)};
        Fit(DlssMode::Quality, 0, 0, b);
        Check(b[0].outW == 1500 && b[0].outH == 1500, "Quality asked for at 2x: drawn at 1.5x");
        EyePlan bad[2] = {PlanOf(0, 0, 100, 100, 200, 200), {}};
        Check(Fit(DlssMode::Auto, 0, 0, bad) == DlssMode::Auto && bad[0].outW == 200, "an unusable plan: left alone");
    }
    {
        // Growing at the image's edge: to the other side.
        EyePlan p = PlanOf(2060, 940, 500, 500, 1000, 1000);
        GrowKept(p, 510, 504);
        Check(p.srcX == 2050 && p.srcW == 510 && p.srcY == 936 && p.srcH == 504 && AnglesFit(p), "no room right and below: left and up");
        GrowKept(p, 4000, 100);
        Check(p.srcX == 0 && p.srcW == 2560 && p.srcH == 504 && AnglesFit(p), "never beyond the image, never smaller");
    }
    {
        Range r;
        r.best = {960, 540};
        r.least = {960, 540};
        r.most = {1920, 1080};
        Check(Within(r, {960, 540}) && Within(r, {1920, 1080}) && !Within(r, {959, 540}) && !Within(r, {1920, 1081}),
              "NGX's range, both ends in it");
        r.best = {};
        Check(!Offered(r) && !Within(r, {1000, 600}), "a best size of 0: the mode is not offered");
        Check(SameAspect({1118, 1207}, {2236, 2415}) && !SameAspect({1000, 1000}, {2000, 2100}) && !SameAspect({0, 1}, {1, 1}), "the shape");
    }

    // --- Flags ---
    {
        InputShape s;
        s.hdr = true;
        s.reversedZ = true;
        s.mvJitterIncluded = false;
        s.autoExposure = false;
        Check(FeatureFlags(s) == 0x0B, "HDR, low-resolution vectors, inverted depth: 0x0B");
        s.autoExposure = true;
        s.mvJitterIncluded = true;
        Check(FeatureFlags(s) == 0x4F, "with jittered vectors and auto exposure: 0x4F");
        Check(FeatureFlags(FinishedFrameShape(false)) == 0x4A, "the game's finished frame: no HDR flag, 0x4A");
        Check(ShapeAllowed(FinishedFrameShape(false)) && ShapeAllowed(FinishedFrameShape(true)), "finished frames are allowed");
        s.hdr = false;
        s.nonLinear = false;
        Check(!ShapeAllowed(s), "linear colour without the HDR flag is not (guide 3.1.2)");
    }

    // --- A frame's inputs ---
    {
        Range r;
        r.best = r.least = {1118, 1207};
        r.most = {2236, 2414};
        InputLook ok;
        ok.list = ok.color = ok.depth = ok.motion = ok.output = true;
        ok.render = {1118, 1207};
        ok.out = {2236, 2414};
        ok.jitter = {0.25f, -0.5f};
        ok.mvScale = {1118.0f, 1207.0f};
        Check(LookAtInputs(ok, r) == BadInput::None, "good inputs");
        auto with = [&](auto change) {
            InputLook i = ok;
            change(i);
            return LookAtInputs(i, r);
        };
        Check(with([](InputLook& i) { i.depth = false; }) == BadInput::Texture && with([](InputLook& i) { i.motion = false; }) == BadInput::Texture &&
                  with([](InputLook& i) { i.output = false; }) == BadInput::Texture && with([](InputLook& i) { i.list = false; }) == BadInput::Texture,
              "a texture or the list missing");
        Check(with([](InputLook& i) { i.inputState = 1u << 3; }) == BadInput::State && with([](InputLook& i) { i.outputState = 1u << 2; }) == BadInput::State,
              "another state than the guide's");
        Check(with([](InputLook& i) { i.render = {1000, 1080}; }) == BadInput::Size && with([](InputLook& i) { i.render = {1300, 1207}; }) == BadInput::Size,
              "a size outside the mode's, or of another shape");
        Check(with([](InputLook& i) { i.jitter.x = 0.51f; }) == BadInput::Jitter && with([](InputLook& i) { i.jitter.y = NAN; }) == BadInput::Jitter,
              "jitter beyond half a pixel");
        Check(with([](InputLook& i) { i.mvScale.x = INFINITY; }) == BadInput::Vectors, "a scale that is no number");
        Check(with([](InputLook& i) { i.autoExposure = false; }) == BadInput::Exposure &&
                  with([](InputLook& i) { i.autoExposure = false, i.exposure = true; }) == BadInput::None,
              "no auto exposure needs the texture");
    }

    // --- Why not ---
    {
        Check(Judge(Good()) == Why::Ready, "everything right: ready");
        Facts f = Good();
        f.addon = false;
        Check(Says(f, Why::AddonMissing, "the DLSS add-on is not installed"), "no add-on");
        f.addon = true;
        f.addonGood = false;
        f.addonWhy = "rubiconvr_dlss.dll is of version 0.3.0.0, the mod of 0.4.0.0: fetch DLSS again in the launcher";
        Check(Says(f, Why::AddonBad, "of version 0.3.0.0"), "one that does not fit: its own reason");
        f.vendor = 0x1002;
        Check(Says(f, Why::NotNvidia, "not NVIDIA's"), "... but on another card that comes first");
        f = Good();
        f.adapter = false;
        Check(Says(f, Why::NoAdapter, "could not be found"), "no graphics card found");
        f = Good();
        f.vendor = 0x1002;
        f.file = false;
        Check(Says(f, Why::NotNvidia, "0x1002"), "an AMD card (said before the missing file)");
        f.vendor = 0x8086;
        Check(Says(f, Why::NotNvidia, "0x8086"), "an Intel one");
        f = Good();
        f.file = f.fileTheirs = false;
        Check(Says(f, Why::FileMissing, "nvngx_dlss.dll is not beside"), "the DLL missing");
        f = Good();
        f.fileTheirs = false;
        Check(Says(f, Why::FileNotTheirs, "signature"), "a DLL without NVIDIA's signature");
        f = Good();
        f.folder = false;
        Check(Says(f, Why::NoFolder, "write"), "no folder to write to");
        f = Good();
        f.support = kSupportAdapter;
        Check(Says(f, Why::CardOld, "RTX"), "an NVIDIA card that is not RTX");
        f.support = kSupportDriver;
        Check(Says(f, Why::DriverOld, "512.15"), "the driver too old, asked before the start: the guide's version");
        f.support = kSupportSystem;
        f.leastSystem = "10.0.10240";
        Check(Says(f, Why::SystemOld, "10.0.10240"), "Windows too old");
        f.support = kSupportNotImplemented;
        Check(Says(f, Why::Refused, "refused"), "not implemented");
        f.support = kSupportCheckNotPresent;
        Check(Judge(f) == Why::Ready, "a check that is not there is no refusal");
        f = Good();
        f.askResult = kNgxOutOfDate;
        f.support = 0;
        Check(Judge(f) == Why::Ready, "a question an old driver does not know is no refusal either: the start decides");
        f = Good();
        f.needsDriver = true;
        f.driverMajor = 531;
        f.driverMinor = 5;
        Check(Says(f, Why::DriverOld, "531.05"), "the driver too old: the version NGX names");
        f = Good();
        f.caps = false;
        f.initResult = kNgxDenied;
        Check(Says(f, Why::Denied, "0xBAD00011"), "denied at the start");
        f.initResult = kNgxNotSupported;
        Check(Says(f, Why::CardOld, "0xBAD00001"), "not supported at the start");
        f.initResult = kNgxUnableToWrite;
        Check(Says(f, Why::NoFolder, "0xBAD0000F"), "its folder not writable");
        f.initResult = kNgxPlatformError;
        Check(Says(f, Why::Refused, "platform error"), "any other code: refused, with the code");
        f = Good();
        f.capsResult = kNgxOutOfDate;
        Check(Says(f, Why::DriverOld, "capabilities"), "a driver without the capability question");
        f = Good();
        f.available = false;
        f.featureResult = kNgxUnableToInitializeFeature;
        Check(Says(f, Why::FileNotFound, "nvngx_dlss.dll"), "NGX could not load the DLL");
        f.featureResult = kNgxDenied;
        Check(Says(f, Why::Denied, "denied"), "the feature denied");
        f.featureResult = kNgxSuccess;
        Check(Says(f, Why::CardOld, "RTX"), "not available, without a code");
        f = Good();
        f.inited = f.caps = false;
        Check(Says(f, Why::NotStarted, "when the game starts"), "nothing asked yet");
        Check(std::string(ResultName(0xBAD00063u)) == "another code", "a code we do not know");
    }

    std::printf(g_failures ? "%d FAILED\n" : "all ok\n", g_failures);
    return g_failures ? 1 : 0;
}
