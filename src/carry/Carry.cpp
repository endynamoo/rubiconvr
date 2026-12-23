// Holsters behind the shoulders, the live part of the hands (carry/Carry.h). What is decided is CarryFlow.h's; this file only reads
// the controllers and hands the answer on.
//
// Threads: the arms' thread (body/Vrik.cpp) calls AfterArms and owns everything under "The arms' thread"; a thread of ours
// reads the settings file every 250 ms and writes the line a second. Neither is the game's or OpenXR's.
#include "carry/Carry.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <string>

#include "bridge/Bridge.h"
#include "bridge/Objects.h"
#include "carry/CarryConfig.h"
#include "carry/CarryFlow.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "common/NewestBox.h"
#include "director/DirectorLive.h"
#include "input/HolsterHold.h"
#include "input/PadMap.h"
#include "platform/CleanExit.h"
#include "reload/HipPlace.h"
#include "reload/Reload.h"
#include "render/CamWrite.h"
#include "xr/GameEyeSource.h"
#include "xr/StereoPose.h"
#include "xr/XrInput.h"
#include "xr/XrStereo.h"

namespace rv::carry {
namespace {

constexpr uint64_t kFreshMs = 250;
constexpr float kNearby = 28.0f; // cm: a hand this near a holster makes the line a second; at rest they are further off (run69)

const char* Side(int i) { return i == 0 ? "left" : "right"; }

NewestBox<Carry> g_box;            // one writer: the arms' thread
NewestBox<Config> g_cfgBox;        // one writer: our thread
std::atomic<uint32_t> g_cfgGen{0};
std::atomic<bool> g_started{false};
std::atomic<bool> g_on{false};
std::atomic<bool> g_forget{false};  // out of play long enough, or switched off: both weapons back in their hands

// What the line a second says: both threads', held for a copy only.
SRWLOCK g_lock = SRWLOCK_INIT;
struct Second {
    uint32_t steps = 0, paused = 0;
    float nearest[kSides] = {1e6f, 1e6f};
    V3 place[kSides];  // ... where that was
    uint32_t claimed[kSides] = {};  // steps with the grip taken
    bool tracked[kSides] = {};
    Grip grip[kSides] = {Grip::Gone, Grip::Gone};
    Weapon weapon[kWeapons];
};
Second g_second;

// ---- The arms' thread --------------------------------------------------------------------------------------------

CarryFlow g_flow;
reload::hands::BodyFrame g_body;
reload::hands::HipPlace g_hipPlace[kSides];
Config g_cfg;
uint32_t g_usedGen = 0;
double g_last = -1;
bool g_trigger[kSides] = {};
uint64_t g_player = 0;
uint32_t g_events = 0;
double g_whyAt[kSides] = {-1e9, -1e9};
uint32_t g_pairs[kSides] = {};
bool g_behind[kSides] = {};
bool g_everSeen[kSides] = {};  // the runtime does say when a camera sees this controller

// A hand's place for the log: what the next choice of places and zone is made from.
struct PlaceText {
    char s[64];
    explicit PlaceText(V3 b) {
        std::snprintf(s, sizeof(s), "%.0f right, %.0f up, %.0f ahead of the neck", b.x, b.y, b.z);
    }
};

// ... and how long the headset has not seen it.
struct LostText {
    char s[48] = "";
    explicit LostText(float lost) {
        if (lost > 0 && lost < 1000) std::snprintf(s, sizeof(s), "; out of the cameras' sight for %.2f s", lost);
    }
};

void Tell(const Input& in, const Output& out) {
    const Carry& c = out.carry;
    const PlaceText at(in.hand[c.eventHand].raw);
    const LostText lost(out.lost[c.eventHand]);
    const char *weapon = Side(c.eventWeapon), *shoulder = Side(c.eventSide), *hand = Side(c.eventHand);
    const float cm = c.reachCm[c.eventHand];
    switch (c.event) {
        case Event::Stowed: Log("holsters: STOWED: the %s arm's weapon is behind the %s shoulder (the hand %.0f cm from the holster: %s%s)", weapon, shoulder, cm, at.s, lost.s); break;
        case Event::Drawn: Log("holsters: DRAWN: the %s arm's weapon is in the hand, from behind the %s shoulder (%.0f cm: %s%s)", weapon, shoulder, cm, at.s, lost.s); break;
        case Event::Near:
            if (g_cfg.sim) Log("holsters: the %s hand came behind the %s shoulder, %.0f cm (%s%s): a squeeze moves the weapon", hand, shoulder, cm, at.s, lost.s);
            break;
        case Event::Refused: Log("holsters: REFUSED: the %s hand behind the %s shoulder, %.0f cm", hand, shoulder, cm); break;
        default: break;
    }
}

void Count(const Input& in, const Output& out) {
    AcquireSRWLockExclusive(&g_lock);
    Second& s = g_second;
    ++s.steps;
    if (in.mode == Mode::Paused) ++s.paused;
    for (int i = 0; i < kSides; ++i) {
        s.tracked[i] = in.hand[i].tracked;
        s.grip[i] = in.hand[i].grip;
        s.claimed[i] += out.carry.gripTaken[i];
        if (out.carry.reachCm[i] >= 0 && out.carry.reachCm[i] < s.nearest[i]) {
            s.nearest[i] = out.carry.reachCm[i];
            s.place[i] = in.hand[i].raw;
        }
        s.weapon[i] = out.carry.weapon[i];
    }
    ReleaseSRWLockExclusive(&g_lock);
}

// Whose a grip at a hip was, when it was no magazine's though one is wanted.
bool AtTheHip(Why w) { return w == Why::NoThumb || w == Why::Lies || w == Why::Tapped; }
void TellHip(const Input& in, const Output& out, const reload::hands::Config& words, double now) {
    const int i = out.whyHand;
    if (!AtTheHip(out.why) || now - g_whyAt[i] <= 0.5) return;
    g_whyAt[i] = now;
    Log("reload: the %s grip %.0f cm from a hip, %.0f from the magazine's place (it moved %.0f cm in the last 0.8 s, the eyes at %.0f deg): %s",
        Side(i), reload::hands::HipDistance(words, in.hand[i].body), out.grabCm[i], out.movedCm[i], in.pitch, WhyText(out.why));
}

// `words`: the reload's; `only`: nothing but its grips is asked for.
void Step(double nowSec, const reload::hands::ForGrips& reload, const reload::hands::Config& words, bool only) {
    const uint32_t gen = g_cfgGen.load(std::memory_order_acquire);
    if (gen != g_usedGen && g_cfgBox.Read(&g_cfg)) g_usedGen = gen;
    const uint64_t ms = GetTickCount64();

    // A new sortie begins with both weapons in the hands.
    const uint64_t player = bridge::Player::Find(bridge::Mem(), bridge::Table()).Address();
    if (g_forget.exchange(false, std::memory_order_acq_rel) || (player && g_player && player != g_player)) {
        g_flow.Reset();
        g_body.Reset();
        for (reload::hands::HipPlace& p : g_hipPlace) p.Reset();
    }
    if (player) g_player = player;

    Input in;
    in.reload = reload;
    in.dt = g_last >= 0 ? static_cast<float>(nowSec - g_last) : 0.0f;
    g_last = nowSec;
    xrinput::HandTouch touch;
    const bool controls = xrinput::NewestTouch(&touch) && touch.focused && ms - touch.tickMs < kFreshMs;
    in.mode = !camwrite::AcEyesOn() ? Mode::Away : (!controls || stereo::gameeyes::SceneStill() ? Mode::Paused : Mode::Play);

    stereo::HeadSnapshot head;
    if (xrstereo::ReadPose(&head) && head.valid) {
        g_body.Step(head.head, std::clamp(in.dt, 0.0f, kLongStep));
        in.pitch = reload::hands::PitchOf(head.head.q);
    }
    stereo::HandsSnapshot poses;
    const bool havePoses = xrinput::NewestHands(&poses) && ms - poses.tickMs < kFreshMs;
    for (int i = 0; i < kSides; ++i) {
        HandIn& h = in.hand[i];
        h.tracked = havePoses && poses.valid[i] && g_body.Have();
        if (h.tracked) {
            h.body = g_hipPlace[i].Step(g_body.In(poses.grip[i].p), poses.tracked[i] != 0, in.dt);
            h.raw = g_body.In(poses.raw[i]);  // the held place would stop short of a holster
            g_everSeen[i] = g_everSeen[i] || poses.tracked[i];
            h.seen = poses.tracked[i] || !g_everSeen[i];
        }
        h.grip = !controls || touch.grip[i] == xrinput::kGripGone ? Grip::Gone
                 : touch.grip[i] == xrinput::kGripPressed         ? Grip::Pressed
                                                                  : Grip::Open;
        g_trigger[i] = controls && touch.trigger[i] > (g_trigger[i] ? padmap::kReleaseAt : padmap::kPressAt);
        h.trigger = g_trigger[i];
        h.rest = controls && (reload.gripOnly ? touch.grip[i] == xrinput::kGripPressed : touch.rest[i]);  // `take grip`
    }

    g_cfg.hips = words;
    Output out = g_flow.Step(in, only ? Config::ForReloads(words) : g_cfg);
    out.carry.tickMs = ms;
    holsterhold::Publish(out.carry.gripTaken, out.withhold, out.press, static_cast<uint32_t>(ms));
    for (int i = 0; i < kSides; ++i) {
        g_pairs[i] = out.pairs[i];
        g_behind[i] = out.behind[i];
    }
    if (only) {
        TellHip(in, out, words, nowSec);
        return;
    }
    g_box.Write(out.carry);

    if (out.carry.events != g_events) {
        g_events = out.carry.events;
        Tell(in, out);
    }
    const int i = out.whyHand;
    if (AtTheHip(out.why)) TellHip(in, out, words, nowSec);
    else if (out.why != Why::None && nowSec - g_whyAt[i] > 0.5) {
        g_whyAt[i] = nowSec;
        Log("holsters: the %s grip %.0f cm from its holster (%s%s), %.0f cm/s: %s", Side(i), out.carry.reachCm[i],
            PlaceText(in.hand[i].raw).s, LostText(out.lost[i]).s, out.speed[i], WhyText(out.why));
    }
    Count(in, out);
}

// ---- Our thread --------------------------------------------------------------------------------------------------------

std::wstring g_dir;
std::string g_text;
bool g_hadFile = false;
bool g_waitingLogged = false;
bool g_logOn = true;
uint32_t g_saidGrips = 0, g_saidTriggers = 0;

std::wstring ExeDir() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring dir = path;
    const size_t slash = dir.find_last_of(L"\\/");
    dir.resize(slash == std::wstring::npos ? 0 : slash + 1);
    return dir;
}

bool ReadText(std::string* out) {
    HANDLE f = CreateFileW((g_dir + kFile).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    char buf[4096];
    DWORD got = 0;
    const BOOL ok = ReadFile(f, buf, sizeof(buf), &got, nullptr);
    CloseHandle(f);
    if (!ok) return false;
    out->assign(buf, got);
    return true;
}

void PollFile() {
    std::string text;
    const bool has = ReadText(&text);
    if (has == g_hadFile && text == g_text) return;
    g_hadFile = has;
    g_text = text;
    ConfigParse p;
    if (has) p = ParseConfig(text);
    g_cfgBox.Write(p.config);
    g_cfgGen.fetch_add(1, std::memory_order_release);
    g_logOn = p.config.log;
    g_waitingLogged = false;
    if (!p.config.on) g_forget.store(true, std::memory_order_release);
    g_on.store(p.config.on, std::memory_order_release);
    if (!has) {
        Log("holsters: %ls is gone: off, both weapons are in the hands and every grip fires its shoulder", kFile);
        return;
    }
    Log("holsters: %ls: %s%s%s%s%s", kFile, p.notes.c_str(), p.errors.empty() ? "" : "; IGNORED: ", p.errors.c_str(),
        p.others.empty() ? "" : "; not the hands' words: ", p.others.c_str());
}

void WeaponText(const Weapon& w, char* s, size_t n) {
    std::snprintf(s, n, "%s%s", w.way < 1.0f ? "on its way to be " : "",
                  w.Held() ? "in the hand" : (w.side == 0 ? "behind the left shoulder" : "behind the right shoulder"));
}

void OnceASecond() {
    AcquireSRWLockExclusive(&g_lock);
    const Second s = g_second;
    g_second = Second{};
    ReleaseSRWLockExclusive(&g_lock);
    if (!s.steps) {
        if (!g_waitingLogged && camwrite::AcEyesOn()) {
            g_waitingLogged = true;
            Log("holsters: waiting for the arms: rubiconvr_vrik.txt needs `arms on`");
        }
        return;
    }
    g_waitingLogged = false;
    const uint32_t grips = holsterhold::g_grips.load(std::memory_order_relaxed), triggers = holsterhold::g_triggers.load(std::memory_order_relaxed);
    const bool kept = grips != g_saidGrips || triggers != g_saidTriggers;
    const bool close = s.nearest[0] < kNearby || s.nearest[1] < kNearby;
    if (!g_logOn || (!kept && !close && s.weapon[0].Held() && s.weapon[1].Held())) return;  // nothing goes on
    char hand[kSides][160], weapon[kWeapons][48];
    for (int i = 0; i < kSides; ++i) {
        const char* grip = s.grip[i] == Grip::Gone ? ", no grip" : (s.grip[i] == Grip::Pressed ? ", squeezed" : "");
        char mine[40] = "";
        if (s.claimed[i]) std::snprintf(mine, sizeof(mine), ", %u%% the holster's", s.claimed[i] * 100 / s.steps);
        if (!s.tracked[i] || s.nearest[i] > 1e5f) std::snprintf(hand[i], sizeof(hand[i]), "not tracked%s%s", grip, mine);
        else
            std::snprintf(hand[i], sizeof(hand[i]), "%.0f cm (%s)%s%s", std::min(s.nearest[i], 999.0f), PlaceText(s.place[i]).s, grip, mine);
        WeaponText(s.weapon[i], weapon[i], sizeof(weapon[i]));
    }
    Log("holsters: L weapon %s, R %s; nearest to a holster L %s, R %s; kept from the game: %u reads with a grip, %u with a trigger; "
        "%u steps%s",
        weapon[0], weapon[1], hand[0], hand[1], grips - g_saidGrips, triggers - g_saidTriggers, s.steps, s.paused ? " (some paused)" : "");
    g_saidGrips = grips;
    g_saidTriggers = triggers;
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("holsters");
    uint64_t lastSecond = 0, lastPlay = GetTickCount64();
    while (!exiting::Leaving()) {
        PollFile();
        if (g_on.load(std::memory_order_acquire)) {
            const uint64_t now = GetTickCount64();
            // The garage, a loading, a long scene: the arms do not call then, so the flow cannot see it.
            // The director (docs/DIRECTOR.md): over a scene they stay where they are, however long it is.
            if (camwrite::AcEyesOn() || director::Keeps(director::Part::Holsters)) lastPlay = now;
            else if (now - lastPlay > static_cast<uint64_t>(kAwayKeep * 1000)) g_forget.store(true, std::memory_order_release);
            if (now - lastSecond >= 1000) {
                lastSecond = now;
                OnceASecond();
            }
        }
        cleanexit::Pause(250);
    }
    return 0;
}

}  // namespace

bool Latest(Carry* out) {
    Carry c;
    if (!g_on.load(std::memory_order_acquire) || !g_box.Read(&c)) return false;
    // While the game stands still in play (its pause menu) no camera may be written: they stay where they are.
    if (GetTickCount64() - c.tickMs > kFreshMs && !(stereo::gameeyes::SceneStill() && camwrite::AcEyesOn())) return false;
    *out = c;
    return true;
}

void AfterArms(double nowSec) {
    reload::hands::ForGrips reload;
    reload::hands::Config words;
    const bool with = reload::hands::Grips(&reload, &words);
    const bool on = g_on.load(std::memory_order_acquire);
    if (on || with) Step(nowSec, reload, words, !on);
}

void ForReload(uint32_t pairs[kSides], bool behind[kSides]) {
    for (int i = 0; i < kSides; ++i) {
        pairs[i] = g_pairs[i];
        behind[i] = g_behind[i];
    }
}

void Start() {
    if (g_started.exchange(true)) return;
    g_dir = ExeDir();
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
    Log("holsters: watching for %ls (weapons behind the shoulders; off without it)", kFile);
}

}  // namespace rv::carry
