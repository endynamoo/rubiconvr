// xr/HandTrackLive.h.
#include "xr/HandTrackLive.h"

#include <windows.h>

#include <share.h>

#include <atomic>
#include <cstdio>
#include <memory>
#include <string>

#include "common/Exiting.h"
#include "common/Log.h"
#include "xr/StereoPose.h"

namespace rv::handtrack {
namespace {

constexpr uint32_t kRows = 1024;  // 8 s at 120 Hz
constexpr long kMostBytes = 64 * 1024 * 1024;  // about an hour of it, then no more

stereo::SeqBox<stereo::HandTrackConfig> g_words;
std::atomic<bool> g_trace{false};
std::unique_ptr<Row[]> g_rows;
std::atomic<uint32_t> g_put{0}, g_got{0};

std::wstring Dir() {
    wchar_t p[MAX_PATH]{};
    GetModuleFileNameW(nullptr, p, MAX_PATH);
    const std::wstring s = p;
    const size_t cut = s.find_last_of(L"\\/");
    return cut == std::wstring::npos ? std::wstring() : s.substr(0, cut + 1);
}

void WriteRow(FILE* f, const Row& r) {
    std::fprintf(f, "%llu,%lld,%.4f,%.4f,%.4f,%.5f,%.5f,%.5f,%.5f", static_cast<unsigned long long>(r.tickMs), static_cast<long long>(r.timeNs), r.head.p.x,
                 r.head.p.y, r.head.p.z, r.head.q.x, r.head.q.y, r.head.q.z, r.head.q.w);
    for (int i = 0; i < 2; ++i)
        std::fprintf(f, ",%u,%.4f,%.4f,%.4f,%.5f,%.5f,%.5f,%.5f,%.4f,%.4f,%.4f", r.flags[i], r.raw[i].p.x, r.raw[i].p.y, r.raw[i].p.z, r.aim[i].q.x,
                     r.aim[i].q.y, r.aim[i].q.z, r.aim[i].q.w, r.used[i].x, r.used[i].y, r.used[i].z);
    std::fprintf(f, ",%lld", static_cast<long long>(r.displayNs));
    for (int i = 0; i < 2; ++i)
        std::fprintf(f, ",%.4f,%.4f,%.4f,%.5f,%.5f,%.5f,%.5f", r.now[i].p.x, r.now[i].p.y, r.now[i].p.z, r.usedAim[i].x, r.usedAim[i].y, r.usedAim[i].z,
                     r.usedAim[i].w);
    std::fputc('\n', f);
}

DWORD WINAPI Run(void*) {
    const std::wstring dir = Dir();
    std::string text = "?";
    bool had = false, full = false;
    FILE* csv = nullptr;
    for (uint32_t turn = 0; !exiting::Leaving(); ++turn) {
        if (turn % 2 == 0) {
            std::string now;
            bool has = false;
            if (FILE* f = _wfsopen((dir + stereo::kHandsFile).c_str(), L"rb", _SH_DENYNO)) {
                char buf[1024];
                now.assign(buf, std::fread(buf, 1, sizeof(buf), f));
                std::fclose(f);
                has = true;
            }
            if (now != text || has != had) {
                text = now;
                had = has;
                std::string errors;
                const stereo::HandTrackConfig c = stereo::ParseHandTrack(text, &errors);
                g_words.Write(c);
                g_trace.store(c.trace, std::memory_order_release);
                char lead[64], late[24] = "auto";
                if (c.lateMs >= 0) std::snprintf(late, sizeof(late), "%.1f ms", c.lateMs);
                if (c.lead == stereo::LeadKind::Fixed) std::snprintf(lead, sizeof(lead), "%.1f ms past the headset's frame", c.leadMs);
                else
                    std::snprintf(lead, sizeof(lead), "%s", c.lead == stereo::LeadKind::Auto ? "auto, for the moment the picture lights up" : "OFF, as before");
                Log("hands: lead %s, late arms %s, less for a braking hand %s; a controller out of the cameras' sight: %s (hold after %.2f s, back in %.2f s); trace %s; the right stick up and down in play: %s%s%s "
                    "(%ls%s)",
                    lead, late, c.brake ? "on" : "off", c.hold ? "held where it was" : "as the headset guesses it", c.grace, c.back, c.trace ? "on" : "off",
                    c.stickDpad ? "the game's D-pad (repair kit, scan)" : "as the game has it",
                    errors.empty() ? "" : "; IGNORED: ",
                    errors.c_str(), stereo::kHandsFile, has ? "" : " is not there: the defaults");
            }
        }
        const uint32_t put = g_put.load(std::memory_order_acquire);
        uint32_t got = g_got.load(std::memory_order_relaxed);
        if (got != put && !csv && !full) {
            csv = _wfsopen((dir + L"rubiconvr_hand_trace.csv").c_str(), L"wb", _SH_DENYWR);
            if (csv) {
                SYSTEMTIME t;
                GetLocalTime(&t);
                // The clock's line first: which tick the wall clock was at.
                std::fprintf(csv, "# tick %llu = %02u:%02u:%02u.%03u\n", static_cast<unsigned long long>(GetTickCount64()), t.wHour, t.wMinute, t.wSecond,
                             t.wMilliseconds);
                std::fputs("tick_ms,time_ns,hx,hy,hz,hqx,hqy,hqz,hqw", csv);
                for (const char* s : {"l", "r"})
                    std::fprintf(csv, ",%sflags,%sx,%sy,%sz,%saqx,%saqy,%saqz,%saqw,%sux,%suy,%suz", s, s, s, s, s, s, s, s, s, s, s);
                std::fputs(",display_ns", csv);
                for (const char* s : {"l", "r"}) std::fprintf(csv, ",%snx,%sny,%snz,%svqx,%svqy,%svqz,%svqw", s, s, s, s, s, s, s);
                std::fputc('\n', csv);
            } else {
                full = true;
                Log("hands: the trace's file cannot be written");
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
                g_trace.store(false, std::memory_order_release);
                Log("hands: the trace is full: no more of it");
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
    g_rows = std::make_unique<Row[]>(kRows);
    g_words.Write(stereo::HandTrackConfig{});
    if (HANDLE t = CreateThread(nullptr, 0, Run, nullptr, 0, nullptr)) CloseHandle(t);
}

stereo::HandTrackConfig Words() {
    stereo::HandTrackConfig c;
    g_words.Read(&c);
    return c;
}

void Trace(const Row& r) {
    if (!g_trace.load(std::memory_order_acquire)) return;
    const uint32_t put = g_put.load(std::memory_order_relaxed);
    if (put - g_got.load(std::memory_order_acquire) >= kRows) return;
    g_rows[put % kRows] = r;
    g_put.store(put + 1, std::memory_order_release);
}

}  // namespace rv::handtrack
