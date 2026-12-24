// body/ArmTrace.h's live part.
#include "body/ArmTrace.h"

#include <windows.h>

#include <share.h>

#include <atomic>
#include <cstdio>
#include <memory>

#include "common/Exiting.h"
#include "common/Log.h"

namespace rv::armtrace {
namespace {

constexpr uint32_t kRows = 1024;                // 8 s at 120 a second
constexpr long kMostBytes = 160 * 1024 * 1024;  // about 20 minutes, then no more

std::atomic<bool> g_on{false};
std::unique_ptr<Row[]> g_rows;
std::atomic<uint32_t> g_put{0}, g_got{0}, g_lost{0};
Row g_next;              // the caller's lock: waits for its looks
bool g_have = false;     // the caller's lock
double g_perMs = 1.0;    // QPC counts a millisecond

std::wstring Dir() {
    wchar_t p[MAX_PATH]{};
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    const std::wstring s = p;
    const size_t cut = s.find_last_of(L"\\/");
    return cut == std::wstring::npos ? std::wstring() : s.substr(0, cut + 1);
}

void Put(FILE* f, V3 v) { std::fprintf(f, ",%.4f,%.4f,%.4f", v.x, v.y, v.z); }
void Put(FILE* f, stereo::Vec3 v) { std::fprintf(f, ",%.4f,%.4f,%.4f", v.x, v.y, v.z); }
void Put(FILE* f, Quat q) { std::fprintf(f, ",%.5f,%.5f,%.5f,%.5f", q.x, q.y, q.z, q.w); }

void Names3(FILE* f, const char* a, const char* b) { std::fprintf(f, ",%s%s_x,%s%s_y,%s%s_z", a, b, a, b, a, b); }
void Names4(FILE* f, const char* a, const char* b) { std::fprintf(f, ",%s%s_qx,%s%s_qy,%s%s_qz,%s%s_qw", a, b, a, b, a, b, a, b); }

// The same order as WriteRow.
void WriteNames(FILE* f) {
    std::fputs("frame,tick_ms,qpc,head_ns,hands_ns,hands_tick_ms", f);
    Names3(f, "", "ref");
    Names4(f, "", "ref");
    Names3(f, "", "head");
    Names4(f, "", "head");
    std::fputs(",eye_camera", f);
    Names3(f, "", "origin");
    Names3(f, "", "bone");
    Names3(f, "", "eye");
    std::fputs(",have_written", f);
    Names3(f, "", "written");
    Names3(f, "", "fwd");
    Names3(f, "", "ac");
    Names4(f, "", "ac");
    std::fputs(",view_yaw", f);
    for (const char* look : {"present", "render"}) {
        std::fprintf(f, ",%s_looks,%s_after_ms", look, look);
        for (const char* s : {"_l", "_r"}) {
            std::fprintf(f, ",%s%s_ours", look, s);
            Names3(f, look, s);
        }
    }
    for (const char* s : {"l", "r"}) {
        std::fprintf(f, ",%s_flags", s);
        Names3(f, s, "_raw");
        Names3(f, s, "_used");
        Names4(f, s, "_aim");
        for (const char* n : {"_goal", "_shoulder", "_hand", "_muzzle", "_barrel"}) Names3(f, s, n);
        std::fprintf(f, ",%s_longer,%s_off_deg,%s_fade,%s_trigger,%s_err_up,%s_err_right,%s_err", s, s, s, s, s, s, s);
    }
    Names3(f, "hips", "");
    Names4(f, "hips", "");
    Names4(f, "chest", "");
    std::fprintf(f, ",made");
    Names3(f, "made", "_l");
    Names3(f, "made", "_r");
    Names4(f, "made", "_hips");
    std::fputc('\n', f);
}

void WriteRow(FILE* f, const Row& r) {
    std::fprintf(f, "%llu,%llu,%lld,%lld,%lld,%llu", static_cast<unsigned long long>(r.frame), static_cast<unsigned long long>(r.tickMs),
                 static_cast<long long>(r.qpc), static_cast<long long>(r.headNs), static_cast<long long>(r.handsNs),
                 static_cast<unsigned long long>(r.handsTickMs));
    Put(f, r.ref.p);
    Put(f, r.ref.q);
    Put(f, r.head.p);
    Put(f, r.head.q);
    std::fprintf(f, ",%u", r.eyeCamera);
    Put(f, r.origin);
    Put(f, r.bone);
    Put(f, r.eyeWorld);
    std::fprintf(f, ",%u", r.haveWritten);
    Put(f, r.written);
    Put(f, r.writtenFwd);
    Put(f, r.acPos);
    Put(f, r.acTurn);
    std::fprintf(f, ",%.5f", r.viewYaw);
    for (const Look* l : {&r.present, &r.render}) {
        std::fprintf(f, ",%u,%.3f", l->looks, l->afterMs);
        for (int i = 0; i < 2; ++i) {
            std::fprintf(f, ",%u", l->ours[i]);
            Put(f, l->hand[i]);
        }
    }
    for (int i = 0; i < 2; ++i) {
        const Arm& a = r.arm[i];
        const Off o = OffOf(r, i);
        std::fprintf(f, ",%u", a.flags);
        Put(f, a.raw);
        Put(f, a.used);
        Put(f, a.aim);
        for (const V3& v : {a.goal, a.shoulder, a.hand, a.muzzle, a.barrel}) Put(f, v);
        std::fprintf(f, ",%.4f,%.3f,%.2f,%.2f,%.3f,%.3f,%.3f", a.longer, a.offDeg, a.fade, a.trigger, o.up, o.right, o.whole);
    }
    Put(f, r.hips);
    Put(f, r.hipsTurn);
    Put(f, r.chestTurn);
    std::fprintf(f, ",%u", r.made);
    Put(f, r.madeHand[0]);
    Put(f, r.madeHand[1]);
    Put(f, r.madeHips);
    std::fputc('\n', f);
}

DWORD WINAPI Run(void*) {
    const std::wstring dir = Dir();
    FILE* csv = nullptr;
    bool full = false, on = false;
    for (uint32_t turn = 0; !exiting::Leaving(); ++turn) {
        if (turn % 2 == 0) {
            std::string text;
            if (FILE* f = _wfsopen((dir + kFile).c_str(), L"rb", _SH_DENYNO)) {
                char buf[1024];
                text.assign(buf, std::fread(buf, 1, sizeof(buf), f));
                std::fclose(f);
            }
            const bool now = ParseOn(text);
            if (now != on) {
                on = now;
                Log("arm trace: %s (%ls); %u rows lost so far", on ? "on" : "off", kFile, g_lost.load(std::memory_order_relaxed));
            }
            g_on.store(on && !full, std::memory_order_release);
        }
        const uint32_t put = g_put.load(std::memory_order_acquire);
        uint32_t got = g_got.load(std::memory_order_relaxed);
        if (got != put && !csv && !full) {
            csv = _wfsopen((dir + kCsv).c_str(), L"wb", _SH_DENYWR);
            if (csv) {
                // The clocks' line first: one moment by the tick count, the wall clock and the performance counter.
                SYSTEMTIME t;
                LARGE_INTEGER q;
                GetLocalTime(&t);
                QueryPerformanceCounter(&q);
                std::fprintf(csv, "# tick %llu = %02u:%02u:%02u.%03u = qpc %lld at %.0f a second\n", static_cast<unsigned long long>(GetTickCount64()),
                             t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, static_cast<long long>(q.QuadPart), g_perMs * 1000);
                WriteNames(csv);
            } else {
                full = true;
                Log("arm trace: the file cannot be written");
            }
        }
        for (; got != put; ++got)
            if (csv) WriteRow(csv, g_rows[got % kRows]);
        g_got.store(got, std::memory_order_release);
        if (csv) {
            std::fflush(csv);
            if (std::ftell(csv) > kMostBytes) {
                std::fclose(csv);
                csv = nullptr;
                full = true;
                g_on.store(false, std::memory_order_release);
                Log("arm trace: the file is full: no more of it");
            }
        }
        Sleep(250);
    }
    if (csv) std::fclose(csv);
    return 0;
}

}  // namespace

void Start() {
    static bool started = false;
    if (started) return;
    started = true;
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_perMs = static_cast<double>(f.QuadPart) / 1000.0;
    g_rows = std::make_unique<Row[]>(kRows);
    if (HANDLE t = CreateThread(nullptr, 0, Run, nullptr, 0, nullptr)) CloseHandle(t);
}

bool On() { return g_on.load(std::memory_order_acquire); }

void Solved(const Row& r) {
    if (g_have) {
        const uint32_t put = g_put.load(std::memory_order_relaxed);
        if (put - g_got.load(std::memory_order_acquire) < kRows) {
            g_rows[put % kRows] = g_next;
            g_put.store(put + 1, std::memory_order_release);
        } else {
            g_lost.fetch_add(1, std::memory_order_relaxed);  // the disk is behind
        }
    }
    g_have = On();
    g_next = r;
}

void Made(const V3 hand[2], Quat hips) {
    if (!g_have) return;
    ++g_next.made;
    g_next.madeHand[0] = hand[0];
    g_next.madeHand[1] = hand[1];
    g_next.madeHips = hips;
}

void Looked(bool render, int64_t qpc, const bool ours[2], const V3 hand[2]) {
    if (!g_have) return;
    Look& l = render ? g_next.render : g_next.present;
    ++l.looks;
    l.afterMs = static_cast<float>(static_cast<double>(qpc - g_next.qpc) / g_perMs);
    for (int i = 0; i < 2; ++i) {
        l.ours[i] = ours[i] ? 1u : 0u;
        l.hand[i] = hand[i];
    }
}

}  // namespace rv::armtrace
