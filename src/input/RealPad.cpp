#include "input/RealPad.h"

#include <windows.h>

#include <atomic>
#include <thread>

#include "common/Exiting.h"
#include "common/Log.h"
#include "common/Switches.h"
#include "input/PadSnapshot.h"

namespace rv::realpad {
namespace {

struct Held {
    padmap::XPad pad;
    uint64_t tickMs = 0;  // 0: no pad
};
constexpr uint64_t kOldMs = 250;     // a read that hangs lets go of every button
constexpr DWORD kReadEveryMs = 4;    // 250 times a second
constexpr DWORD kLookEveryMs = 1000; // for a pad that is not there

padsnapshot::SeqSnapshot<Held> g_held;
std::atomic<bool> g_off{false};
std::atomic<bool> g_running{false};
std::thread g_thread;

void Main(Reader read) {
    const exiting::ThreadScope scope("pad");
    int slot = -1;  // the pad's; -1: none
    bool saidOff = false, saidNone = false;
    uint64_t askedAt = 0;
    while (g_running.load(std::memory_order_relaxed) && !exiting::Leaving()) {
        const uint64_t now = GetTickCount64();
        if (!askedAt || now - askedAt >= 250) {
            askedAt = now;
            const bool off = switches::MotionOff(*switches::detail::Ini());
            if (off != saidOff) {
                saidOff = off;
                saidNone = false;
                Log("pad: motion controls %s (launcher.ini motion.mode)", off ? "OFF: a gamepad plays, you aim by looking, and the VR controllers are a gamepad too" : "on");
            }
            g_off.store(off, std::memory_order_relaxed);
        }
        if (!saidOff) {
            if (slot >= 0) g_held.Write(Held{});
            slot = -1;
            Sleep(250);
            continue;
        }
        Held h;
        if (slot >= 0 && !read(static_cast<unsigned>(slot), &h.pad)) {
            Log("pad: the gamepad in slot %d is gone", slot);
            slot = -1;
            g_held.Write(Held{});
        }
        for (int i = 0; slot < 0 && i < 4; ++i) {
            if (!read(static_cast<unsigned>(i), &h.pad)) continue;
            slot = i;
            Log("pad: a gamepad in slot %d", i);
        }
        if (slot < 0) {
            if (!saidNone) Log("pad: no gamepad yet: looking every second");
            saidNone = true;
            for (DWORD ms = 0; ms < kLookEveryMs && g_running.load(std::memory_order_relaxed) && !exiting::Leaving(); ms += 100) Sleep(100);
            continue;
        }
        h.tickMs = now;
        g_held.Write(h);
        Sleep(kReadEveryMs);
    }
    g_held.Write(Held{});
}

}  // namespace

void Start(Reader read) {
    if (!read || g_running.exchange(true)) return;
    g_thread = std::thread(Main, read);
}

void Stop() {
    if (!g_running.exchange(false)) return;
    if (g_thread.joinable()) g_thread.join();
}

bool Off() { return g_off.load(std::memory_order_relaxed); }

padmap::XPad Now() {
    Held h;
    const uint64_t now = GetTickCount64();
    if (!Off() || !g_held.Read(h) || !h.tickMs || (now > h.tickMs && now - h.tickMs > kOldMs)) return {};
    return h.pad;
}

}  // namespace rv::realpad
