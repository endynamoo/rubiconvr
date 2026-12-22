// reload/PartWatch.h: the two threads. One looks at the weapons and cuts the reloads out; the other writes the trace's file
// and the log's longer lines, and hands the tracks on. What they decide is in PartFind.h and PartTrack.h.
#include "reload/PartWatch.h"

#include <windows.h>

#include <share.h>

#include <atomic>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "bridge/AmmoObjects.h"
#include "bridge/Bridge.h"
#include "bridge/Objects.h"
#include "common/Exiting.h"
#include "common/Log.h"
#include "input/PadSnapshot.h"
#include "reload/AmmoConfig.h"
#include "reload/PartFind.h"
#include "reload/PartTrack.h"
#include "reload/WeaponAmmo.h"

namespace rv::reload::watch {
namespace {

constexpr const wchar_t* kCsv = L"rubiconvr_reload_parts.csv";
constexpr const wchar_t* kCsvBefore = L"rubiconvr_reload_parts_before.csv";
constexpr long kMostBytes = 64 * 1024 * 1024;   // more than a hundred reloads
constexpr size_t kMostWaiting = 4000;           // frames the writer is behind: more are left out, and counted

std::atomic<bool> g_started{false};
std::wstring g_dir;
Others g_others;
bridge::Memory g_mem;       // the watching thread's own, over the process
Vtables g_vt;

padsnapshot::SeqSnapshot<Watched> g_newest[kArms];
std::atomic<uint64_t> g_askedAt{0};

// ---- Between the two threads: both ours, so a lock is fine -------------------------------------------------------------------

struct Item {
    std::string text;           // for the file as it is
    Frame frame;                // ... or a frame,
    std::unique_ptr<Cut> cut;   // ... or a reload
    Arm arm = Arm::Left;
    int reload = 0;
    bool hand = false;          // the cut goes to Others::track too
    bool isFrame = false;
    bool trace = false;         // how the cut's gun stands goes into the file
};
std::mutex g_lock;
std::vector<Item> g_waiting;
uint32_t g_leftOut = 0;

void Give(Item&& i) {
    std::lock_guard lock(g_lock);
    if (i.isFrame && g_waiting.size() >= kMostWaiting) {
        ++g_leftOut;
        return;
    }
    g_waiting.push_back(std::move(i));
}

const char* ArmName(Arm a) { return a == Arm::Left ? "L arm" : "R arm"; }

// ---- The writer ------------------------------------------------------------------------------------------------------------------

void SayCut(const Cut& c) {
    const PartTrack& t = c.track;
    Log("parts: %s: reload %d of %s (weapon %u): %d frames from %.2f to %.2f of its %.2f s; rounds %d, then %d; %s%s%s%s%s", ArmName(t.arm), c.number,
        t.model.c_str(), t.weapon, static_cast<int>(t.sample.size()), t.sample.empty() ? 0.0f : t.sample.front().at,
        t.sample.empty() ? 0.0f : t.sample.back().at, t.seconds, c.roundsBefore, c.roundsAfter, c.how, c.FromEmpty() ? "" : "; it began with rounds left",
        c.began ? "" : "; its beginning was missed", t.ours ? "; WE moved its bones in it" : "",
        c.measured ? "" : "; places in the model's OWN space: how it stands in the hand is not measured");
    if (t.stand.empty())
        Log("parts: %s: reload %d: the gun was not seen loaded and left alone for a second yet: its bones' ways are told from just before the reload, a shot's kick may be in them",
            ArmName(t.arm), c.number);
    Log("parts: %s: reload %d: %s", ArmName(t.arm), c.number, ClockLine(c.clock).c_str());
    const std::vector<Mover> movers = Movers(t);
    if (movers.empty()) Log("parts: %s: reload %d: NO bone moved by itself", ArmName(t.arm), c.number);
    for (size_t i = 0; i < movers.size() && i < 12; ++i) Log("parts: %s: reload %d: %s", ArmName(t.arm), c.number, MoverLine(t, movers[i]).c_str());
}

FILE* OpenCsv() {
    MoveFileExW((g_dir + kCsv).c_str(), (g_dir + kCsvBefore).c_str(), MOVEFILE_REPLACE_EXISTING);
    FILE* f = _wfsopen((g_dir + kCsv).c_str(), L"wb", _SH_DENYWR);
    if (!f) {
        Log("parts: the trace's file cannot be written");
        return nullptr;
    }
    SYSTEMTIME t;
    GetLocalTime(&t);
    LARGE_INTEGER now, rate;
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&rate);
    // The clock's line first: what the wall clock said at which t_s.
    std::fprintf(f, "# t_s %.4f = %02u:%02u:%02u.%03u\n", static_cast<double>(now.QuadPart) / static_cast<double>(rate.QuadPart), t.wHour, t.wMinute,
                 t.wSecond, t.wMilliseconds);
    std::fputs("# places in the weapon model's own space, metres; flags: 1 worked out from its parent, 2 unread, 4 hidden, 8 nothing moved\n", f);
    std::fputs(kCsvHead, f);
    return f;
}

DWORD WINAPI Writer(void*) {
    const exiting::ThreadScope scope("parts writer");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    FILE* csv = nullptr;
    bool full = false;
    long bytes = 0;
    std::vector<Item> work;
    std::string text;
    while (!exiting::Leaving()) {
        Sleep(50);
        uint32_t leftOut = 0;
        {
            std::lock_guard lock(g_lock);
            work.swap(g_waiting);
            std::swap(leftOut, g_leftOut);
        }
        if (leftOut) Log("parts: the trace fell behind: %u frame(s) left out", leftOut);
        text.clear();
        for (const Item& i : work) {
            if (i.cut) {
                SayCut(*i.cut);
                if (i.trace) text += CsvStand(i.cut->track, i.cut->number);
                if (i.hand && g_others.track) g_others.track(i.cut->track);
            } else if (i.isFrame) {
                CsvFrame(i.frame, i.arm, i.reload, &text);
            } else {
                text += i.text;
            }
        }
        work.clear();
        if (text.empty() || full) continue;
        if (!csv && !(csv = OpenCsv())) {
            full = true;
            continue;
        }
        std::fwrite(text.data(), 1, text.size(), csv);
        std::fflush(csv);
        bytes += static_cast<long>(text.size());
        if (bytes > kMostBytes) {
            std::fclose(csv);
            csv = nullptr;
            full = true;
            Log("parts: the trace's file is full (%ld MB): no more of it", bytes / (1024 * 1024));
        }
    }
    if (csv) std::fclose(csv);
    return 0;
}

// ---- The watching thread's own state ------------------------------------------------------------------------------------------------

struct ArmWatch {
    explicit ArmWatch(Arm a, Rigs* rigs) : arm(a), finder(a, rigs), cutter(a) {}
    Arm arm;
    Finder finder;
    Settle settle;
    RawPose raw;
    Cutter cutter;
    Gate gate;
    Measure measure;
    Bones last;                  // the newest frame's
    bool haveLast = false;
    uint32_t generation = 0;     // the one `settle` and `last` are of
    uint32_t said = 0;           // ... and the one last said in the log
    uint32_t weapon = 0;         // the newest id read
    bool wasOk = false;
    Miss miss = Miss::None;      // the last one said
    Miss missNow = Miss::None;
    uint64_t missSince = 0, measureAt = 0;
    std::set<std::pair<int, uint32_t>> searched;   // kind of failure and weapon: once each
    std::set<std::string> shown;                   // the models whose bones are in the log
    AnimNow anim;
    std::set<int> animsShown;    // whose data is in the log
    double csvTo = -1;           // the newest frame in the file
    std::map<std::string, Stance> stances;   // by the model: kept over the whole run
    Stance* stance = nullptr;                // the newest frame's
    std::set<std::string> stands;            // whose rest is in the log
    std::set<std::pair<std::string, NoMeasure>> notMeasured;   // model and reason: once each in the log
};

Rigs g_rigs;
ArmWatch g_arm[kArms] = {ArmWatch(Arm::Left, &g_rigs), ArmWatch(Arm::Right, &g_rigs)};
Route g_route;
Words g_words;
bool g_hasFile = false;
std::string g_text = "?";
int g_findLines = 0, g_animLines = 0;
uint64_t g_partsOf = 0;          // the AC's model whose parts are in the log

// The AC's own weapon bones, for measuring.
struct Hands {
    uint64_t skeleton = 0;
    std::vector<int16_t> parents;
    int bone[kArms] = {-1, -1};
    RawPose raw;
} g_hands;

double Seconds() {
    static const double rate = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<double>(f.QuadPart);
    }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) / rate;
}

bool ReadText(const std::wstring& path, std::string* out) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    char buf[8192];
    DWORD got = 0;
    const bool ok = ReadFile(f, buf, sizeof(buf), &got, nullptr) != 0;
    CloseHandle(f);
    if (ok) out->assign(buf, got);
    return ok;
}

void PollFile() {
    std::string text;
    const bool has = ReadText(g_dir + weaponammo::kFile, &text);
    if (has == g_hasFile && text == g_text) return;
    const Words was = g_words;
    const bool had = g_hasFile;
    g_hasFile = has;
    g_text = text;
    g_words = has ? ParseWords(text) : Words{};
    if (g_words.trace == was.trace && g_words.off == was.off && had == has) return;
    if (!has) Log("parts: %ls is gone: the weapons are not watched", weaponammo::kFile);
    else
        Log("parts: %s%s", g_words.trace ? "TRACE on: the weapons' bones go into this log, every reload into rubiconvr_reload_parts.csv" : "trace off",
            g_words.off ? "; parts off: nobody is handed anything" : "");
    if (g_words.trace && !was.trace)
        for (ArmWatch& a : g_arm) a.shown.clear();
}

// ---- One look ------------------------------------------------------------------------------------------------------------------------

Count ReadCount(const bridge::ammo::WeaponModule& w, bool module, Arm arm) {
    Count c;
    c.waits = weaponammo::Waits(arm);
    c.ours = g_others.writing && g_others.writing(arm);
    if (!module) return c;
    const bridge::ammo::Slot s = w.Read(static_cast<int>(arm));
    if (!s.ok) return c;
    c.ok = true;
    if (s.empty) return c;
    c.weapon = static_cast<uint32_t>(s.unit.weapon);
    c.rounds = s.unit.rounds;
    c.reserve = s.unit.reserve;
    c.aside = s.unit.aside;
    c.active = s.unit.active && std::isfinite(s.unit.total) && std::isfinite(s.unit.elapsed);
    if (c.active) {
        c.elapsed = s.unit.elapsed;
        c.total = s.unit.total;
    }
    return c;
}

void SayRig(ArmWatch& a, const Watched& w) {
    if (!g_words.trace || !a.shown.insert(w.rig->model + "/" + std::to_string(w.bones)).second) return;
    Log("parts: %s: the bones of %s, places in the model's own space, metres:", ArmName(a.arm), w.rig->model.c_str());
    for (size_t i = 0; i < w.rig->names.size(); ++i) Log("parts: %s: bone %s", ArmName(a.arm), RestLine(*w.rig, static_cast<int>(i)).c_str());
    Item i;
    i.text = CsvRig(*w.rig, a.arm, w.weapon);
    Give(std::move(i));
}

void SayParts(const Way& way) {
    if (!g_words.trace || !way.model || g_partsOf == way.model) return;
    g_partsOf = way.model;
    Log("parts: what the AC is put together from: %s", PartsLine(g_mem, g_vt, g_route, way.player).c_str());
}

void SayFound(ArmWatch& a, const Watched& w, uint64_t now) {
    const Way& way = a.finder.LastWay();
    if (w.ok) {
        if (w.generation != a.said) {
            a.said = w.generation;
            if (++g_findLines <= 80)
                Log("parts: %s: found %s, weapon %u, %d bones (generation %u): poser %llX, pose object %llX, skeleton %llX%s", ArmName(a.arm),
                    w.rig->model.empty() ? "a model without a name" : w.rig->model.c_str(), w.weapon, w.bones, w.generation,
                    static_cast<unsigned long long>(w.poser), static_cast<unsigned long long>(w.object), static_cast<unsigned long long>(w.skeleton),
                    w.rig->measured ? ", its place in the hand known" : "");
            SayRig(a, w);
            SayParts(way);
        }
        a.wasOk = true;
        a.miss = a.missNow = Miss::None;
        return;
    }
    if (way.miss != a.missNow) {
        a.missNow = way.miss;
        a.missSince = now;
    }
    // A moment's miss (loading, the garage changing a weapon) is no news.
    if (a.miss == way.miss || now - a.missSince < 1500) return;
    a.miss = way.miss;
    if (way.miss == Miss::Player && !a.wasOk) return;
    a.wasOk = false;
    if (++g_findLines > 80) return;
    const uint64_t image = g_mem.Image().base;
    const bool inExe = g_mem.Image().Inside(static_cast<uintptr_t>(way.seen));
    Log("parts: %s: %s (weapon %u; at %llX: %s%llX%s)", ArmName(a.arm), MissText(way.miss), a.weapon, static_cast<unsigned long long>(way.at),
        inExe ? "exe +" : "", static_cast<unsigned long long>(inExe ? way.seen - image : way.seen),
        way.seen && !inExe && PlausiblePointer(way.seen) ? (", class " + body::RttiName(g_mem, detail::Pointer(g_mem, way.seen))).c_str() : "");
    SayParts(way);
    if (!WorthASearch(way.miss) || !a.weapon || !a.searched.insert({static_cast<int>(way.miss), a.weapon}).second) return;
    Route r;
    std::string said;
    const bool found = Search(g_mem, g_vt, way.player, PartOf(a.arm), &r, &said);
    Log("parts: %s: looked for near by: %s", ArmName(a.arm), said.c_str());
    if (found) g_route = r;
}

void SayAnims(ArmWatch& a, const Frame& f) {
    for (int i = 0; i < way::kDecoAnimCount; ++i) {
        if (f.anim.id[i] == a.anim.id[i]) continue;
        if (g_words.trace && ++g_animLines <= 150)
            Log("parts: %s: animation place %d: %d, was %d; its clock %.3f s; the reload %s %.3f of %.3f s", ArmName(a.arm), i, f.anim.id[i], a.anim.id[i],
                f.anim.time[i], f.count.active ? "runs" : "is over", f.count.elapsed, f.count.total);
        if (g_words.trace && f.anim.at[i] && a.animsShown.insert(f.anim.id[i]).second)
            Log("parts: %s: animation %d is stored as %s", ArmName(a.arm), f.anim.id[i], AnimData(g_mem, f.anim.at[i]).c_str());
    }
    a.anim = f.anim;
}

// Where the model stands in the weapon bone's frame: the AC's matrix and its weapon bone against the weapon model's matrix.
bool OneLook(ArmWatch& a, const Watched& w) {
    auto failed = [&a](NoMeasure why) {
        a.measure.Failed(why);
        return false;
    };
    const uint64_t acModel = detail::Pointer(g_mem, w.player + way::kBody);
    if (!PlausiblePointer(acModel)) return failed(NoMeasure::Body);
    Way ac;
    if (!FollowPoser(g_mem, g_vt, detail::Pointer(g_mem, acModel + way::kBodyPoser), &ac)) return failed(NoMeasure::Pose);
    if (ac.skeleton != g_hands.skeleton) {
        body::Skeleton s;
        std::string why;
        if (!body::ParseSkeleton(g_mem, ac.skeleton, &s, &why)) return failed(NoMeasure::Skeleton);
        g_hands.skeleton = ac.skeleton;
        g_hands.parents = s.parents;
        g_hands.bone[0] = s.Find("L_Weapon_00");
        g_hands.bone[1] = s.Find("R_Weapon_00");
    }
    body::Xf place, model, bone;
    int composed = 0;
    if (!ReadPlace(g_mem, g_vt, acModel, &place)) return failed(NoMeasure::BodyPlace);
    if (!ReadRaw(g_mem, ac.local, ac.posed, ac.flags, ac.bones, &g_hands.raw)) return failed(NoMeasure::Pose);
    if (!DecodeOne(g_hands.raw, g_hands.parents, g_hands.bone[static_cast<int>(a.arm)], &bone, &composed)) return failed(NoMeasure::Bone);
    if (!ReadPlace(g_mem, g_vt, w.part, &model)) return failed(NoMeasure::ModelPlace);
    return a.measure.Tick(body::Compose(bone, place), model);
}

// Each reason once for a weapon; it is tried on all the same.
void SayNotMeasured(ArmWatch& a, const Watched& w) {
    if (a.notMeasured.insert({w.rig->model, a.measure.Why()}).second)
        Log("parts: %s: %s: NOT MEASURED yet how it stands in the hand, so no plan can be made or used: %s", ArmName(a.arm), w.rig->model.c_str(),
            a.measure.WhyText().c_str());
}

void TryMeasure(ArmWatch& a, const Watched& w, uint64_t now) {
    if (w.rig->measured || a.cutter.Running() || now - a.measureAt < 50) return;
    a.measureAt = now;
    const bool settled = OneLook(a, w);
    if (settled && a.measure.Fits()) {
        const body::Xf r = a.measure.Result();
        Log("parts: %s: %s stands (%.3f, %.3f, %.3f) m and %.1f deg off its weapon bone: taken", ArmName(a.arm), w.rig->model.c_str(), r.t.x, r.t.y, r.t.z,
            TurnBetween(r, body::Xf{}));
        a.finder.Measured(r);
    } else if (settled || a.measure.Tries() >= 600) {   // half a minute
        SayNotMeasured(a, w);
        if (settled)
            a.measure = Measure{};
        else
            a.measure.CountAnew();
    }
}

void GiveFrame(ArmWatch& a, const Frame& f) {
    if (f.t <= a.csvTo) return;
    a.csvTo = f.t;
    Item i;
    i.isFrame = true;
    i.arm = a.arm;
    i.reload = a.cutter.Number();
    i.frame = f;
    Give(std::move(i));
}

// Once for a weapon: from here on its reloads can be learned from.
void SayStands(ArmWatch& a, const Rig& r) {
    if (!a.stance->Known() || !a.stands.insert(r.model).second) return;
    int elsewhere = 0;
    const int n = a.stance->Bones(&elsewhere);
    Log("parts: %s: %s: it is known how it stands at rest: %d of its %d bones stand still, %d of them not where the skeleton has them", ArmName(a.arm),
        r.model.c_str(), n, static_cast<int>(r.names.size()), elsewhere);
}

void GiveCut(ArmWatch& a, Cut&& c) {
    // The track's own weapon: the one in the hand may be another by now.
    if (const auto it = a.stances.find(c.track.model); it != a.stances.end()) it->second.Fill(&c.track);
    Item i;
    i.trace = g_words.trace;
    i.arm = a.arm;
    i.hand = !g_words.off;
    i.cut = std::make_unique<Cut>(std::move(c));
    Give(std::move(i));
}

void LookAt(ArmWatch& a, const bridge::ammo::WeaponModule& module, uint64_t player, uint64_t now, double t) {
    const Count c = ReadCount(module, module.Address() != 0, a.arm);
    if (c.ok) a.weapon = c.weapon;
    if (!player) a.weapon = 0;
    const Watched w = a.finder.Tick(g_mem, g_vt, g_route, player, a.weapon, now);
    SayFound(a, w, now);
    Watched out = w;
    if (g_words.off) out.ok = false;
    g_newest[static_cast<int>(a.arm)].Write(out);
    Cut cut;
    if (!w.ok || !ReadRaw(g_mem, w, &a.raw)) {
        if (a.cutter.Lost(t, w.ok ? "its bones could not be read" : MissText(a.finder.LastWay().miss), &cut)) GiveCut(a, std::move(cut));
        return;
    }
    if (w.generation != a.generation) {
        a.generation = w.generation;
        a.settle.Reset();
        a.haveLast = false;
        a.measure = Measure{};
        a.stance = &a.stances[w.rig->model];
    }
    TryMeasure(a, w, now);
    double at = t;
    const Settle::Is is = a.settle.Tick(t, &a.raw, &at);
    if (is == Settle::Is::Nothing) return;
    Frame f;
    f.t = at;
    f.tickMs = now;
    f.count = c;
    f.rig = w.rig;
    f.generation = w.generation;
    f.still = is == Settle::Is::Still;
    f.bones = Decode(a.settle.Pose(), w.rig->parents);
    f.anim = ReadAnim(g_mem, w.deco, w.ctrl);
    const bool moved = !f.still && (!a.haveLast || Moved(f.bones, a.last) > Cutter::kStillMove);
    a.last = f.bones;
    a.haveLast = true;
    SayAnims(a, f);
    if (a.stance) {
        a.stance->Tick(f);
        SayStands(a, *w.rig);
    }
    const bool done = a.cutter.Tick(f, &cut);
    if (a.cutter.Began()) {
        Log("parts: %s: a reload begins: weapon %u, rounds %d (aside %d), %.2f of %.2f s", ArmName(a.arm), c.weapon, c.rounds, c.aside, c.elapsed, c.total);
        if (!w.rig->measured && a.measure.Tries()) SayNotMeasured(a, w);
        if (g_words.trace)
            for (const Frame& b : a.cutter.Before())
                if (b.t < f.t) GiveFrame(a, b);
    }
    if (a.gate.Tick(f, moved) && g_words.trace) GiveFrame(a, f);
    if (done) GiveCut(a, std::move(cut));
}

DWORD WINAPI Watcher(void*) {
    const exiting::ThreadScope scope("parts watch");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    // Windows 10 1803 and later; without it, Sleep at whatever the process' timer runs at.
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /*CREATE_WAITABLE_TIMER_HIGH_RESOLUTION*/, TIMER_ALL_ACCESS);
    uint64_t lastPoll = 0;
    bool fast = false;
    while (!exiting::Leaving()) {
        const uint64_t now = GetTickCount64();
        if (now - lastPoll >= 250) {
            lastPoll = now;
            PollFile();
        }
        const uint64_t asked = g_askedAt.load(std::memory_order_relaxed);
        const bool on = g_hasFile && (g_words.trace || (!g_words.off && (g_others.track || (asked && now < asked + 1000))));
        if (!on) {
            Sleep(250);
            continue;
        }
        const bridge::AddressTable& table = bridge::Table();
        const bridge::Player player = bridge::Player::Find(g_mem, table);
        const uint64_t at = player.Valid() ? player.Address() : 0;
        const auto module = at ? bridge::ammo::WeaponModule::Find(g_mem, table, at) : bridge::ammo::WeaponModule{};
        const double t = Seconds();
        bool busy = false;
        for (ArmWatch& a : g_arm) {
            LookAt(a, module, at, now, t);
            busy |= a.cutter.Running() || a.gate.On();
        }
        if (busy != fast) {
            fast = busy;
            SetThreadPriority(GetCurrentThread(), fast ? THREAD_PRIORITY_NORMAL : THREAD_PRIORITY_BELOW_NORMAL);
        }
        LARGE_INTEGER due;
        due.QuadPart = fast ? -20000 : -40000;  // 2 ms in a reload, 4 ms while waiting for one
        if (!at) Sleep(100);
        else if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 50);
        else Sleep(2);
    }
    if (timer) CloseHandle(timer);
    return 0;
}

}  // namespace

void Start(const Others& others) {
    if (g_started.exchange(true)) return;
    g_others = others;
    using bridge::Feature;
    g_vt = VtablesOf(bridge::Table());
    if (!bridge::Has(Feature::PartsRead) || !bridge::Has(Feature::AmmoRead) || !bridge::Has(Feature::BodyRead) || !g_vt.ok()) {
        Log("parts: the bridge cannot read the weapons' parts (rubiconvr_bridge_status.txt says why): every weapon is reloaded as before");
        return;
    }
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_dir = path;
    const size_t slash = g_dir.find_last_of(L"\\/");
    g_dir.resize(slash == std::wstring::npos ? 0 : slash + 1);
    g_mem.Reset(&bridge::ProcessSpace(), bridge::Mem().Image());
    if (HANDLE h = CreateThread(nullptr, 0, Writer, nullptr, 0, nullptr)) CloseHandle(h);
    if (HANDLE h = CreateThread(nullptr, 0, Watcher, nullptr, 0, nullptr)) CloseHandle(h);
    Log("parts: the arm weapons' own bones are watched while %ls is there (`parts trace` writes them down, `parts off` hands nothing on)",
        weaponammo::kFile);
}

bool Latest(Arm arm, Watched* out) {
    const uint64_t now = GetTickCount64();
    g_askedAt.store(now, std::memory_order_relaxed);
    Watched w;
    if (!g_newest[static_cast<int>(arm)].Read(w) || !w.ok || now > w.tickMs + 250) return false;
    *out = w;
    return true;
}

bool StillThere(const Watched& w) {
    if (!w.ok || !g_vt.ok()) return false;
    bridge::Memory& m = bridge::Mem();
    const bridge::Player player = bridge::Player::Find(m, bridge::Table());
    return player.Valid() && StillThere(m, g_vt, player.Address(), w);
}

}  // namespace rv::reload::watch
