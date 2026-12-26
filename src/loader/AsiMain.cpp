// Adapted from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author),
// src/loader/AsiMain.cpp at commit 088f0ed6b. M0: the log and the start-up watch; M1: the VR screen
// (xr/XrScreen.h: DXGI hooks in dxgi.dll, never in the game's exe, and the OpenXR thread).
#include <windows.h>

#include <string>
#include <vector>

#include "aim/ShotAim.h"
#include "blade/BladeEnergy.h"
#include "blade/Blade.h"
#include "blade/BladeHits.h"
#include "blade/BladeSound.h"
#include "body/AcEyes.h"
#include "body/DrawHide.h"
#include "body/HeadXf.h"
#include "body/HeadHide.h"
#include "body/PlaceProbes.h"
#include "body/Vrik.h"
#include "blade/BladeDraw.h"
#include "slash/SwordSlash.h"
#include "boom/Boom.h"
#include "sparks/Sparks.h"
#include "bridge/Bridge.h"
#include "carry/Carry.h"
#include "carry/CarrySound.h"
#include "comfort/VignetteLive.h"
#include "common/Crumb.h"
#include "common/Log.h"
#include "common/LogFormat.h"
#include "common/Switches.h"
#include "director/DirectorLive.h"
#include "effect/SwordEffect.h"
#include "wreck/BreakUp.h"
#include "wreck/DeathWatchLive.h"
#include "wreck/EnemyMesh.h"
#include "wreck/WreckDraw.h"
#include "input/InputHooks.h"
#include "mod_version.h"
#include "platform/BackgroundFocus.h"
#include "platform/CleanExit.h"
#include "platform/CrumbLive.h"
#include "platform/StartupWatch.h"
#include "push/SwordPush.h"
#include "reload/GameSounds.h"
#include "reload/MagazineView.h"
#include "reload/PartHold.h"
#include "reload/PartPlanStore.h"
#include "reload/PartWatch.h"
#include "reload/Reload.h"
#include "reload/ReloadSound.h"
#include "reload/SignLive.h"
#include "reload/WeaponAmmo.h"
#include "render/CamWrite.h"
#include "render/FaceLook.h"
#include "render/NsProbe.h"
#include "render/NsReplay.h"
#include "render/Palette.h"
#include "render/RenderSize.h"
#include "render/RenderSizeMath.h"
#include "comfort/AnchorsLive.h"
#include "comfort/MotionLive.h"
#include "comfort/SteadyLive.h"
#include "comfort/TurningLive.h"
#include "roomscale/RoomScaleLive.h"
#include "sound/Player.h"
#include "spectator/Spectator.h"
#include "ui/IconContext.h"
#include "ui/IconSwap.h"
#include "ui/UiHooks.h"
#include "ui/UiSplit.h"
#include "xr/XrInput.h"
#include "xr/XrScreen.h"

namespace {

// The game's executable: its file name (UTF-8) and its file version ("?" when it has none).
void LogHost() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    const wchar_t* name = path;
    for (const wchar_t* p = path; *p; ++p) {
        if (*p == L'\\' || *p == L'/') name = p + 1;
    }
    char narrow[MAX_PATH * 4]{};
    WideCharToMultiByte(CP_UTF8, 0, name, -1, narrow, sizeof(narrow), nullptr, nullptr);

    std::string version = "?";
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(path, &ignored);
    if (size) {
        std::vector<unsigned char> block(size);
        VS_FIXEDFILEINFO* info = nullptr;
        UINT infoSize = 0;
        if (GetFileVersionInfoW(path, 0, size, block.data()) &&
            VerQueryValueW(block.data(), L"\\", reinterpret_cast<void**>(&info), &infoSize) && info &&
            infoSize >= sizeof(VS_FIXEDFILEINFO)) {
            version = rv::logformat::FileVersion(info->dwFileVersionMS, info->dwFileVersionLS);
        }
    }
    rv::Log("loader: host %s, file version %s, process %lu", narrow, version.c_str(), GetCurrentProcessId());
}

// The game's folder, with a trailing backslash (the switch files are next to its exe).
std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos) dir.resize(slash + 1);
    return dir;
}

DWORD WINAPI MainThread(LPVOID) {
    rv::LogInit();
    rv::crumb::Attach();  // the launcher's watcher reads how this run ends (common/Crumb.h, docs/CRASH-REPORT.md)
    rv::Log("loader: rubiconvr.asi attached, version %s, commit %s", RUBICONVR_VERSION,
            RUBICONVR_COMMIT[0] ? RUBICONVR_COMMIT : "unknown");
    LogHost();
    // A start that goes quiet before the headset shows the game: one report of the threads, the
    // loader lock and the hooks' freezes. Read only; before any hook. The XR thread calls MarkShown
    // at the game's first image in the headset (with the VR screen off, the watch gives up later).
    rv::startupwatch::Start();
    // The render size above the monitor's, only with rubiconvr_render_size.txt next to the game's exe
    // (render/RenderSize.h): dxgi.dll's and user32.dll's monitor answers, before the game asks.
    rv::rendersize::Start();
    // The launcher holds the game suspended until this event is set (at most a few seconds), so the
    // hooks above are in before the game's first instruction.
    const std::wstring ready = rv::rendersize::ReadyEventName(GetCurrentProcessId());
    if (HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, ready.c_str())) {
        SetEvent(event);
        CloseHandle(event);
        rv::Log("loader: told the launcher the early hooks are in (%ls)", ready.c_str());
    }
    // The game bridge: the exe's build and every address the features use, checked once; features
    // that need something missing stay off (bridge/Bridge.h, docs/GAME-BRIDGE.md). Data reads only.
    rv::bridge::Start();
    // The director (director/Director.h, docs/DIRECTOR.md): which situation the game is in, and the view handed over and
    // back. Only while rubiconvr_director.txt is next to the game's exe (re-read live); it reads, and writes nothing.
    rv::director::Start();
    // M3, the AC's eyes: the body probe, only with rubiconvr_body_probe.txt next to the game's exe
    // (body/AcEyes.h; read-only). Without it, the finder starts when the head file asks for `anchor ac`.
    rv::acEyes::Start();
    // The AC's place probes, each only while its file is next to the game's exe, switched live (checked
    // twice a second): rubiconvr_place_camrig.txt, as the chase camera reads it (body/CamRig.h), and
    // rubiconvr_place_havok.txt, from the physics world (body/HavokPlace.h). Read-only; the camera does not
    // use them yet. While one is on, a `facing:` line a second compares their yaws with the AC eyes'
    // (body/PlaceProbes.h).
    rv::acplace::StartProbes();
    // Which parts are on, and by whom: a file beside the game (ours, for a test), what ships without one, what the player chose in the
    // launcher (common/Switches.h, docs/LAUNCHER-SETTINGS.md). "Only with rubiconvr_x.txt" below means that x is on in one of these ways.
    {
        const rv::switches::State s = rv::switches::Look(ExeDir());
        auto text = [](const std::string& v) { return v.empty() ? "-" : v.c_str(); };
        rv::Log("switches: from a file: %s | as shipped: %s | off by a .off name: %s | chosen in the launcher: %s", text(s.files),
                text(s.shipped), text(s.off), text(s.chosen));
    }
    // M2 P1: the native-stereo probe, only with rubiconvr_ns_probe.txt next to the game's exe. First,
    // so D3D12CreateDevice is hooked before the game makes its device (render/NsProbe.h).
    // Native stereo (rubiconvr_native.txt): read first, it arms the probe's D3D12 hooks too.
    rv::nsreplay::Start();
    // The VR UI (docs/VR-UI.md): rubiconvr_vr_ui.txt, read before the probe's hooks go in (its CreateRenderTargetView
    // detour feeds the split from the first descriptor the game makes).
    rv::uisplit::Configure(ExeDir());
    // M3: the AC's bones as drawn (render/Palette.h, docs/BONE-PALETTE.md): the arms or the head changed in the AC
    // parts' bone palettes, in upload memory, just before the game submits the lists that use them. Only with
    // rubiconvr_palette.txt next to the game's exe at start (it arms the probe's descriptor hooks), and only with
    // native stereo's. Nothing in the exe. The arms are the VRIK body's answer (body/Vrik.h), which stays in the
    // AC's pose as well: the game decides by that what is in the picture.
    rv::palette::SetArmSource(&rv::vrik::LatestSolution);
    rv::palette::SetPoseHold(&rv::vrik::HoldWrites);
    rv::palette::SetDrawnHere(&rv::vrik::DrawnByPalettes);
    rv::palette::Start();
    // The game's own sword effect (effect/SwordEffect.h, docs/SWORD-EFFECT.md): only with rubiconvr_sword_effect.txt next to the
    // game's exe at start (it listens to the list mirror and notes the pipelines). `probe` only reads.
    rv::effect::Start();
    // The enemies' draws (wreck/EnemyMesh.h, docs/WRECK.md): only with rubiconvr_wreck.txt next to the game's exe at start. `probe` only reads.
    rv::wreck::SetKeeper(&rv::wreck::draw::Keep);
    rv::wreck::Start();
    // The VR controllers' buttons where the game draws an Xbox button (ui/IconSwap.h, docs/BUTTON-ICONS.md): on
    // without a file, by rubiconvr_icons.txt, and with native stereo's hooks. In play or not: what the buttons themselves ask, and
    // a training's window, which stops the game to tell of play's.
    rv::icons::SetSources(&rv::icons::PicturesInPlay, &rv::xrinput::CurrentFamily);
    rv::icons::Start();
    rv::nsprobe::Start();
    // The VR UI's hooks after the probe's (ui/UiPass.h PlanHooks): with native stereo the split rides on the list
    // mirror's detours; otherwise its own, outermost. Before the game makes its device.
    rv::uihooks::Start();
    // M1: the game's image on a flat screen in the headset, unless rubiconvr_flat.txt is next to
    // the game's exe. Before the game makes its swap chain (the launcher loads us suspended).
    const bool vrScreen = rv::xrscreen::Start();
    // The mod's exit (platform/CleanExit.h, docs/EXIT.md): the game's ExitProcess waits, bounded, until the
    // headset's session has ended. Not in flat mode: no session, nothing hooked.
    if (vrScreen) rv::cleanexit::Start();
    // The game's window as the pilot sees it, for recordings and streams (spectator/Spectator.h): off without `on` in rubiconvr_spectator.txt.
    if (vrScreen) rv::spectator::Start();
    rv::crumb::StartWatch();
    // M2 P2: the camera write, only with rubiconvr_cam_test.txt or rubiconvr_cam_head.txt next to the
    // game's exe (render/CamWrite.h). Data writes into the camera objects; nothing in the exe's code.
    rv::camwrite::Start(vrScreen);
    // M3, face-look: the head's yaw drives the game's camera rig, so the AC turns and aims where the player
    // looks; only with rubiconvr_face_look.txt next to the game's exe (render/FaceLook.h, docs/FACE-LOOK.md).
    // Data through the bridge only; after the camera write, whose head reference and gate it reads.
    rv::facelook::Start();
    // M3, the VRIK body: the AC's arms follow the controllers; only while rubiconvr_vrik.txt next to the game's
    // exe says so (body/Vrik.h, docs/VRIK-V1-BUILD.md; re-read live). Data through the bridge only.
    rv::vrik::Start();
    // Reloads by hand: a magazine from the hip into the other arm's weapon; only while rubiconvr_reload.txt is next to
    // the game's exe (reload/Reload.h, docs/RELOAD.md; re-read live). It runs right after the arms above.
    rv::reload::Start();
    // Holsters behind the shoulders: the grip there stows a weapon and draws it; only while rubiconvr_holsters.txt is next to the
    // game's exe (carry/Carry.h, docs/HOLSTERS.md; re-read live). It runs right after the arms too.
    rv::carry::Start();
    // The magazines in both eyes, and where each arm weapon's magazine well is (reload/MagazineView.h); the same file.
    rv::reload::view::Start(&rv::weaponammo::Latest);
    rv::reload::sign::Start();  // the sign at a gun that wants a reload, behind rubiconvr_reload_sign.txt (reload/SignLive.h)
    // The energy blade (blade/Blade.h, docs/BLADE.md): a melee weapon's trigger switches a blade in the AC's hand; only while
    // rubiconvr_blade.txt is next to the game's exe (re-read live; rubiconvr_sword.txt goes before it: docs/GAME-SWORD.md). It runs right after the arms above, spends the AC's
    // energy, and hands each blade to the hits and the picture.
    {
        rv::blade::Parts parts;
        parts.energy = &rv::blade::TakeEnergy;
        parts.cost = &rv::blade::SetEnergyCost;
        parts.charge = &rv::blade::ChargeEnergy;  // rubiconvr_sword.txt (docs/GAME-SWORD.md)
        parts.burning = &rv::blade::hits::Burning;
        parts.hits = [](const rv::blade::Blade& b) { return rv::blade::hits::Give(b.arm, b); };
        parts.event = &rv::bladesound::Tell;
        parts.inHand = [](int arm) {  // a stowed sword is not lit, and goes out on its way behind the shoulder
            rv::carry::Carry c;
            return !rv::carry::Latest(&c) || rv::carry::Ready(c, arm);
        };
        rv::blade::Use(parts);
        rv::blade::Start();
        // In both eyes (blade/BladeDraw.h); the word `test` in the same file draws one without a melee weapon.
        rv::blade::draw::Start(&rv::blade::Latest);
        rv::slash::Start();  // the slash along the real cut, behind rubiconvr_sword_slash.txt (docs/SWORD-SLASH.md)
        rv::sparks::Start();  // the sword's sparks, behind rubiconvr_sparks.txt (docs/SPARKS.md)
        rv::comfort::view::Start();  // the closing view, behind rubiconvr_comfort.txt (docs/COMFORT.md)
    }
    // M5, where the shots go (docs/SHOT-AIM.md): the arm weapons' shots where the hands' guns point, the shoulders by the
    // game's reticle; only while rubiconvr_aim.txt next to the game's exe says so (aim/ShotAim.h; re-read live).
    // Data through the bridge only.
    rv::shots::Start();
    // Manual reloads, the game's side (reload/WeaponAmmo.h, docs/RELOAD.md): the arm weapons' reload waits for the
    // player's magazine; only while rubiconvr_reload.txt is there without `hold off` or `sim` (re-read live). Data through the
    // bridge only.
    // It hands the hands (reload/Reload.h) the ammunition and takes their events. Its arguments are the picture's: where
    // a magazine well is (without one nothing is held but by `hold test`), and who else hears the events.
    rv::weaponammo::Start(&rv::reload::view::WellOf, &rv::reload::view::OnEvent);
    // The weapon's own parts (docs/RELOAD-PARTS.md), the same file's `parts` words. The hands shut them: where each gun is, and
    // its plan. Without a plan a weapon is loaded with its magazine.
    {
        rv::reload::PartSources parts;
        parts.gun = &rv::reload::view::GunOf;
        parts.plan = &rv::reload::plans::Plan;
        parts.free = &rv::reload::plans::WantsFree;
        rv::reload::Use(parts);
    }
    // ... the plans, each learned from one watched reload of the game's own and kept on this PC (reload/PartPlanStore.h) ...
    rv::reload::plans::Start({&rv::weaponammo::Latest, [](rv::reload::Arm arm, rv::reload::plans::Rigged* out) {
                                  rv::reload::watch::Watched w;
                                  if (!rv::reload::watch::Latest(arm, &w) || !w.rig) return false;
                                  *out = {w.weapon, w.rig->model, w.rig->names, w.rig->parents, w.rig->toWeapon, w.rig->measured, w.rig->rest};
                                  return true;
                              }});
    // ... the watch, which finds each arm weapon's pose (reload/PartWatch.h; `parts trace` writes every reload down), and the
    // hold, which keeps the parts in it where the player has them (reload/PartHold.h). One Start for the watch: a second does
    // nothing.
    {
        rv::reload::watch::Others others;
        others.writing = &rv::reload::parthold::Writing;
        others.track = &rv::reload::plans::Learn;
        rv::reload::watch::Start(others);
        rv::reload::parthold::Sources held;
        held.wanted = &rv::reload::LatestParts;
        held.plan = &rv::reload::plans::Plan;
        rv::reload::parthold::Start(held);
    }
    // The energy blade's cost (docs/BLADE.md): taken where the blade is stepped (blade/BladeEnergy.h TakeEnergy); this
    // starts its log lines and the read-only probe behind rubiconvr_energy_probe.txt.
    rv::blade::StartEnergy();
    // The energy blade's hits (docs/BLADE.md): what the swung blade goes through, and the AP it takes; only while
    // rubiconvr_blade.txt next to the game's exe says so (blade/BladeHits.h; re-read live). Data through the bridge only.
    rv::blade::hits::Start();
    // Who died, by what, from where (wreck/DeathWatchLive.h, docs/WRECK.md): the word `deaths` in rubiconvr_wreck.txt. It only reads.
    rv::wreck::deaths::Start((ExeDir() + rv::wreck::kFile).c_str());
    // ... and the word `break`: whoever the pilot kills comes apart (wreck/BreakUp.h). Two threads of ours, asleep without it.
    rv::wreck::breakup::World world;
    world.speed = &rv::wreck::deaths::WorldSpeed;
    world.play = &rv::camwrite::AcEyesOn;
    world.still = &rv::camwrite::GameCameraQuiet;
    world.ground = &rv::wreck::deaths::GroundNear;
    world.want = &rv::wreck::deaths::Want;
    world.blast = &rv::boom::ShotDown;
    rv::wreck::deaths::Listen({&rv::wreck::breakup::Died, &rv::wreck::breakup::Rose});
    rv::wreck::breakup::Start((ExeDir() + rv::wreck::kFile).c_str(), world);
    // The explosion around a dying enemy, ours on top of the game's (boom/Boom.h, docs/BOOM.md), behind rubiconvr_boom.txt.
    rv::boom::Start();
    // The momentum behind a sword swing (push/SwordPush.h, docs/SWORD-PUSH.md): each one moves the AC at the enemy; only while
    // rubiconvr_sword_push.txt is next to the game's exe (re-read live). Data through the bridge only.
    rv::swordpush::Start();
    // M5a: the VR controllers into the game through its own input API (Steam Input or XInput;
    // hooks in Steam's and the system's DLLs only), and the input probe when its switch is there.
    rv::inputhooks::Start(vrScreen);
    // M3: the AC's head out of the view. The probe (rubiconvr_head_probe.txt, read-only) and the first
    // toggle (rubiconvr_head_hide.txt): data through the bridge, nothing in the exe (body/HeadHide.h).
    rv::headhide::Start();
    // The same, at the draw level (body/DrawHide.h, docs/HEAD-HIDE.md 9): the head's draws left out in the list
    // mirror's detours (D3D12Core.dll), in the view's passes only. Off without its words in rubiconvr_head_hide.txt
    // (learn, draws on) and while the AC eyes' gate is off; needs native stereo's hooks.
    rv::drawhide::Start();
    // The head's true transform (body/HeadXf.h, docs/HEAD-TRANSFORM.md): the tracker behind the head file's
    // `source draw` and the read-only probe behind rubiconvr_head_xf.txt. Idle without either.
    rv::headxf::Start();
    // M3: room scale's log thread (roomscale/RoomScaleLive.h); room scale itself is off unless the head file
    // says `roomscale on`: the head's place inside the AC, and the AC walking after the player (left stick).
    rv::roomscale::Start();
    // Comfort (comfort/MotionLive.h, docs/COMFORT.md): the words of rubiconvr_comfort.txt and what moves the pilot's view, for the vignette, the
    // anchors, the turning and the steady camera. Off until the file or the launcher's Comfort page asks for something.
    rv::comfort::Start();
    rv::comfort::anchors::Start();  // the cockpit, the visor, the crosses, the horizon
    rv::comfort::turning::SetBlink(&rv::comfort::Blink);  // the short dark: at a snap turn, and at a boost
    rv::comfort::steady::SetBlink(&rv::comfort::Blink);
    // Manual reloads' sounds (reload/ReloadSound.h, docs/RELOAD.md): only while rubiconvr_reload.txt is next to the
    // game's exe. A thread of ours and Windows' sound output; nothing of the game's.
    rv::reloadsound::Start();
    // Which of the game's own sounds belong to a reload (reload/GameSounds.h, docs/GAME-SOUNDS.md): read only, and only while
    // rubiconvr_reload.txt says `sounds watch`.
    rv::reload::gamesound::Start();
    // The holsters' and the energy blade's (carry/CarrySound.h, blade/BladeSound.h), in the same stream: only while
    // rubiconvr_holsters.txt or rubiconvr_blade.txt is there. First what the player asks of the headset.
    rv::sound::ConnectHeadset();
    rv::carrysound::Start();
    rv::bladesound::Start();
    // Comfort's hum in the hands (comfort/SteadyLive.h, docs/COMFORT.md), in the same player: off until the word `rumble`.
    rv::comfort::steady::Start();
    // Background focus: while the headset shows the game, clicking the desktop does not pause it
    // (platform/BackgroundFocus.h; user32 hooks and a subclass of the game's window, in-process).
    // rubiconvr_focus.txt `off` turns it off; on without the file.
    rv::bgfocus::Start(vrScreen);
    return 0;
}

}  // namespace

// The DLL's entry (CMakeLists.txt: /ENTRY), in front of the C runtime's. When the process ends, our static objects
// are NOT destroyed: the other threads are gone by then, maybe with our locks, and D3D12, whose objects those
// statics hold, may have had its own exit already; Windows takes the memory back anyway. Only what the log still
// holds is written, waiting for nothing. No /GS check: on attach its cookie is not made yet.
extern "C" BOOL WINAPI _DllMainCRTStartup(HINSTANCE instance, DWORD reason, LPVOID reserved);
extern "C" __declspec(safebuffers) BOOL WINAPI RubiconDllEntry(HINSTANCE instance, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_DETACH && reserved) {
        rv::crumb::Detached();
        static const char kLast[] = "loader: the process ends\n";
        rv::LogRaw(kLast, sizeof(kLast) - 1);
        return TRUE;
    }
    return _DllMainCRTStartup(instance, reason, reserved);
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    switch (reason) {
        case DLL_PROCESS_ATTACH:
            DisableThreadLibraryCalls(module);
            if (HANDLE thread = CreateThread(nullptr, 0, MainThread, nullptr, 0, nullptr)) {
                CloseHandle(thread);
            }
            break;
        case DLL_PROCESS_DETACH:  // unloaded on its own (never by the game): the process's end stops in RubiconDllEntry
            rv::LogClose();
            break;
        default:
            break;
    }
    return TRUE;
}
