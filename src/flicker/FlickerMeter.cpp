// The flicker meter's threads, log and pictures (flicker/FlickerMeter.h). Written new for Rubicon Eyes.
#include "flicker/FlickerMeter.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <memory>
#include <mutex>
#include <utility>

#include "common/Exiting.h"
#include "common/Log.h"
#include "flicker/JumpMath.h"
#include "nstereo/PngWrite.h"

namespace rv::flicker::meter {
namespace {

using Microsoft::WRL::ComPtr;

constexpr const wchar_t* kFolder = L"rubiconvr_flicker\\";  // the pictures', next to the log
constexpr int kListedMost = 10;                             // `list`: lines a second

std::wstring g_dir;

double Ms() {
    static const double perMs = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return static_cast<double>(f.QuadPart) / 1000.0;
    }();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) / perMs;
}

// ---- Between the XR thread and the meter's ------------------------------------------------------------------------------
// At most one Lent is alive. The meter's thread makes it and puts it into g_fresh; the XR thread takes it, uses it and
// puts it into g_spent when it is done with it (another image size, called back, the session's end); the meter's
// thread frees it once the GPU is past its last use. Nobody waits for anybody.

struct Lent {
    std::unique_ptr<FlickerGpu> gpu;
    ComPtr<ID3D12Fence> fence;
    uint32_t session = 0;
    std::atomic<bool> recall{false};  // the meter's thread wants it back
};
std::atomic<Lent*> g_fresh{nullptr}, g_spent{nullptr};
std::atomic<uint64_t> g_want{0};      // width << 32 | height the XR thread would like one for; 0: it has one
std::atomic<uint64_t> g_noRoom{0};    // pairs not measured: no free place (the meter's thread was late)
std::atomic<uint64_t> g_sized{0};     // width << 32 | height of the last pair of another size than the one measured (it gets no measure)
std::atomic<uint32_t> g_sizes{0};     // ... how many

// The session: written at its start and end only, read by the meter's thread when it makes a Lent.
std::mutex g_sessionMutex;
ComPtr<ID3D12Device> g_device;
ComPtr<ID3D12Fence> g_fence;
double g_ticksPerMs = 0;
std::atomic<uint32_t> g_session{0};  // odd: one is running

// The XR thread's own.
Lent* x_lent = nullptr;
uint64_t x_seq = 0;
uint64_t x_lastValue = 0;
bool x_open = false;
double x_began = 0;
float x_cpuUs = 0;

void HandBack() {
    if (!x_lent) return;
    x_lent->gpu->lastUse = x_lastValue;
    g_spent.store(x_lent, std::memory_order_release);
    x_lent = nullptr;
}

// ---- The meter's thread ---------------------------------------------------------------------------------------------------

struct Cost {  // the meter's own, this second
    uint64_t gpuCount = 0, count = 0;
    double gpuMs = 0, gpuMost = 0, cpuUs = 0, cpuMost = 0, judgeMs = 0, judgeMost = 0;
};

std::atomic<bool> g_writing{false};  // a picture is being written

struct Picture {
    Finding finding;
    std::vector<uint8_t> image[6];
    uint32_t w = 0, h = 0;
    std::string name;
};

DWORD WINAPI WritePicture(void* p) {
    const std::unique_ptr<Picture> job(static_cast<Picture*>(p));
    {
        const exiting::ThreadScope scope("flicker picture");
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
        const Sheet sheet = MakeSheet(job->finding, job->image, job->w, job->h);
        const std::string png = nstereo::EncodePng(sheet.w, sheet.h, [&](uint32_t y) { return sheet.px.data() + static_cast<size_t>(y) * sheet.w * 4; });
        CreateDirectoryW((g_dir + kFolder).c_str(), nullptr);
        const std::wstring path = g_dir + kFolder + std::wstring(job->name.begin(), job->name.end());
        DWORD wrote = 0;
        const HANDLE f = exiting::Leaving() ? INVALID_HANDLE_VALUE
                                            : CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            WriteFile(f, png.data(), static_cast<DWORD>(png.size()), &wrote, nullptr);
            CloseHandle(f);
        }
        Log("flicker: picture %ls%s: %s", path.c_str(), wrote == png.size() ? "" : " NOT WRITTEN", FindingText(job->finding).c_str());
    }
    g_writing.store(false, std::memory_order_release);
    return 0;
}

class Worker {
public:
    void Run() {
        const exiting::ThreadScope scope("flicker meter");
        SetThreadDescription(GetCurrentThread(), L"RubiconVR flicker");
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        while (!exiting::Leaving()) {
            const double now = Ms();
            if (now >= nextFile_) {
                nextFile_ = now + 500.0;
                LookAtFile();
            }
            Lending(now);
            if (lent_ && cfg_.on) Drain();
            if (cfg_.on) {
                Pictures(now);
                if (now >= nextLog_) {
                    nextLog_ = std::max(nextLog_ + 1000.0, now + 500.0);
                    LogSecond();
                }
            }
            Sleep(cfg_.on ? 4 : lent_ ? 50 : 250);
        }
    }

private:
    // ---- The switch file ----
    void LookAtFile() {
        const std::wstring path = g_dir + kFlickerFile;
        WIN32_FILE_ATTRIBUTE_DATA a{};
        const bool there = GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a) != 0;
        if (there == had_ && (!there || CompareFileTime(&a.ftLastWriteTime, &fileTime_) == 0)) return;
        Config next;
        if (there) {
            const HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
            if (f == INVALID_HANDLE_VALUE) return;  // being written: the next look
            char text[4096];
            DWORD got = 0;
            const BOOL ok = ReadFile(f, text, sizeof(text), &got, nullptr);
            CloseHandle(f);
            if (!ok) return;
            next = ParseConfig(std::string_view(text, got));
        }
        had_ = there;
        fileTime_ = a.ftLastWriteTime;
        for (const std::string& e : next.errors) Log("flicker: %ls: %s (ignored)", kFlickerFile, e.c_str());
        const bool was = cfg_.on;
        cfg_ = next;
        g_asked.store(cfg_.on, std::memory_order_relaxed);
        if (!cfg_.on) {
            if (was || there) Log("flicker: off (%ls %s)", kFlickerFile, there ? "without `on` or `snap`, or with `off`" : "is not there");
            return;
        }
        Log("flicker: ON: both eyes' images as they go to the headset, %d x %d cells each; a frame flickers when %d of an eye's %d tiles are %d or "
            "more levels outside the pairs before and after it; %s",
            kW, kH, cfg_.tiles, kTiles, cfg_.level,
            cfg_.pictures ? "pictures of the worst ones into rubiconvr_flicker\\ next to the game's exe" : "no pictures (`snap` makes them)");
        if (!was) {
            meter_.Forget();
            meter_.Take();
            jumps_.Forget();
            jumps_.Take();
            cost_ = {};
            g_noRoom.store(0, std::memory_order_relaxed);
            nextLog_ = Ms() + 1000.0;
            quiet_ = false;
        }
    }

    // ---- The GPU objects, made and freed here ----
    void Lending(double now) {
        if (lent_ && (!cfg_.on || lent_->gpu->Pictures() != (cfg_.pictures > 0) || lent_->session != g_session.load(std::memory_order_acquire))) {
            lent_->recall.store(true, std::memory_order_release);
            Lent* none = lent_;
            // Never taken by the XR thread: ours again at once.
            if (g_fresh.compare_exchange_strong(none, nullptr, std::memory_order_acq_rel)) Free();
        }
        if (Lent* back = g_spent.exchange(nullptr, std::memory_order_acq_rel)) spent_ = back;
        if (spent_ && spent_->fence->GetCompletedValue() >= spent_->gpu->lastUse) {
            spent_ = nullptr;
            Free();
        }
        const uint64_t want = g_want.load(std::memory_order_acquire);
        if (lent_ || !cfg_.on || !want || now < retryAt_) return;
        ComPtr<ID3D12Device> device;
        ComPtr<ID3D12Fence> fence;
        double ticks = 0;
        const uint32_t session = g_session.load(std::memory_order_acquire);
        {
            std::lock_guard lock(g_sessionMutex);
            device = g_device;
            fence = g_fence;
            ticks = g_ticksPerMs;
        }
        if (!(session & 1) || !device || !fence) return;
        const uint32_t w = static_cast<uint32_t>(want >> 32), h = static_cast<uint32_t>(want);
        std::string why;
        std::unique_ptr<FlickerGpu> gpu(FlickerGpu::Make(device.Get(), w, h, cfg_.pictures > 0, ticks, &why));
        if (!gpu) {
            Log("flicker: NOT MEASURING: %s (tried again in 30 s)", why.c_str());
            retryAt_ = now + 30000.0;
            return;
        }
        Log("flicker: measuring eye images of %u x %u; %s", w, h,
            cfg_.pictures ? "the last 16 pairs are kept at a quarter of that for the pictures" : "nothing is kept");
        g_want.store(0, std::memory_order_relaxed);
        lent_ = new Lent;
        lent_->gpu = std::move(gpu);
        lent_->fence = fence;
        lent_->session = session;
        g_fresh.store(lent_, std::memory_order_release);
    }

    void Free() {
        delete lent_;
        lent_ = nullptr;
        meter_.Forget();
        jumps_.Forget();
    }

    // ---- The pairs the GPU is done with ----
    void Drain() {
        FlickerGpu::Done d;
        const uint64_t done = lent_->fence->GetCompletedValue();
        if (done == UINT64_MAX) return;  // the device is lost: nothing more comes
        while (lent_->gpu->Oldest(done, &d)) {
            const double t0 = Ms();
            FrameNote note;
            if (g_notes.Read(d.info.gameFrame, &note)) {
                d.info.notes = note.bits;
                d.info.shift = note.shift;
                if (!d.info.haveCamera) {  // else the one it is shown with, which can be another frame's
                    d.info.haveCamera = note.haveCamera;
                    std::copy(std::begin(note.world), std::end(note.world), std::begin(d.info.world));
                }
            }
            const uint8_t* const eyes[2] = {d.eye[0], d.eye[1]};
            Finding f;
            const bool found = meter_.Push(d.info, eyes, d.pitch, cfg_, &g_notes, &f);
            jump::Jump j;
            const bool jumped = cfg_.jumps && jumps_.Push(d.info, eyes, d.pitch, static_cast<float>(cfg_.jumps) * 0.1f, &g_notes, &j);
            lent_->gpu->Free();
            const double ms = Ms() - t0;
            ++cost_.count;
            cost_.judgeMs += ms;
            cost_.judgeMost = std::max(cost_.judgeMost, ms);
            cost_.cpuUs += d.cpuUs;
            cost_.cpuMost = std::max(cost_.cpuMost, static_cast<double>(d.cpuUs));
            if (d.gpuMs >= 0) {
                ++cost_.gpuCount;
                cost_.gpuMs += d.gpuMs;
                cost_.gpuMost = std::max(cost_.gpuMost, d.gpuMs);
            }
            if (found) Found(f, done);
            if (jumped) Found(jump::ToFinding(j), done);
        }
    }

    void Found(const Finding& f, uint64_t done) {
        if ((cfg_.list && listed_ < kListedMost) || f.sides) {
            ++listed_;
            Log("flicker: %s", FindingText(f).c_str());
        }
        // The worst of these seconds: fetched now, while its images are still there; written when the seconds are over.
        // A quarter worse than the one held at least, so a storm of flicker does not fetch each time.
        if (!lent_->gpu->Pictures() || saved_ >= cfg_.pictures || (best_ && f.score < best_->finding.score * 1.25)) return;
        auto p = std::make_unique<Picture>();
        std::string why;
        if (!lent_->gpu->Pull(f.seq, done, p->image, &why)) {
            ++notPulled_;
            return;
        }
        p->finding = f;
        p->w = lent_->gpu->QuarterW();
        p->h = lent_->gpu->QuarterH();
        SYSTEMTIME t;
        GetLocalTime(&t);
        p->name = PictureName(t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, f);
        best_ = std::move(p);
    }

    void Pictures(double now) {
        if (!best_ || now < nextPicture_ || g_writing.load(std::memory_order_acquire)) return;
        nextPicture_ = now + kPictureEveryMs;
        g_writing.store(true, std::memory_order_release);
        Picture* p = best_.release();
        const HANDLE t = CreateThread(nullptr, 0, WritePicture, p, 0, nullptr);
        if (!t) {
            delete p;
            g_writing.store(false, std::memory_order_release);
            return;
        }
        CloseHandle(t);
        if (++saved_ == cfg_.pictures) Log("flicker: %d pictures this run: the last one (`snap <n>` allows more)", saved_);
    }

    // ---- The log ----
    void LogSecond() {
        const Second s = meter_.Take();
        const uint64_t missed = g_noRoom.exchange(0, std::memory_order_relaxed);
        listed_ = 0;
        if (!s.pairs && !missed) {
            if (!quiet_) Log("flicker: no new pairs for the headset (a menu, a load, the flat screen, or native stereo off)");
            quiet_ = true;
            return;
        }
        quiet_ = false;
        Log("flicker: %s", SecondText(s, missed).c_str());
        const double n = static_cast<double>(std::max<uint64_t>(cost_.count, 1)), g = static_cast<double>(std::max<uint64_t>(cost_.gpuCount, 1));
        Log("flicker: %s; the meter's own cost a pair: GPU %.3f ms (at most %.3f), XR thread %.0f us (at most %.0f), its own thread %.2f ms (at "
            "most %.2f)%s",
            SecondMore(s).c_str(), cost_.gpuMs / g, cost_.gpuMost, cost_.cpuUs / n, cost_.cpuMost, cost_.judgeMs / n, cost_.judgeMost,
            notPulled_ ? "; a picture's images were gone too soon" : "");
        if (cfg_.jumps) Log("flicker: %s", jump::SecondText(jumps_.Take()).c_str());
        if (const uint32_t sizes = g_sizes.exchange(0, std::memory_order_relaxed)) {
            const uint64_t to = g_sized.load(std::memory_order_relaxed);
            Log("flicker: the eye images changed their size %u times this second (one was %u x %u): the whole picture jumps with it", sizes,
                static_cast<unsigned>(to >> 32), static_cast<unsigned>(to));
        }
        cost_ = {};
        notPulled_ = 0;
    }

    Config cfg_;
    bool had_ = false;
    FILETIME fileTime_{};
    double nextFile_ = 0, nextLog_ = 0, retryAt_ = 0, nextPicture_ = 0;
    Meter meter_;
    jump::Judge jumps_;
    Lent* lent_ = nullptr;   // the one alive, wherever it is
    Lent* spent_ = nullptr;  // the same, back from the XR thread, until the GPU is past it
    Cost cost_;
    std::unique_ptr<Picture> best_;
    int saved_ = 0, listed_ = 0, notPulled_ = 0;
    bool quiet_ = false;
};

DWORD WINAPI Thread(void*) {
    const std::unique_ptr<Worker> w = std::make_unique<Worker>();  // the images make it too big for a stack
    w->Run();
    return 0;
}

}  // namespace

void Configure(const std::wstring& exeDir) {
    static bool started = false;
    if (started) return;
    started = true;
    g_dir = exeDir;
    if (const HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
}

void Begin(ID3D12Device* device, ID3D12CommandQueue* queue, ID3D12Fence* fence) {
    if (g_session.load(std::memory_order_relaxed) & 1) End();
    UINT64 freq = 0;
    {
        std::lock_guard lock(g_sessionMutex);
        g_device = device;
        g_fence = fence;
        g_ticksPerMs = queue && SUCCEEDED(queue->GetTimestampFrequency(&freq)) && freq ? static_cast<double>(freq) / 1000.0 : 0.0;
    }
    x_lastValue = 0;
    x_open = false;
    g_want.store(0, std::memory_order_relaxed);
    g_session.fetch_add(1, std::memory_order_acq_rel);
}

void End() {
    if (!(g_session.load(std::memory_order_relaxed) & 1)) return;
    g_session.fetch_add(1, std::memory_order_acq_rel);
    g_want.store(0, std::memory_order_relaxed);
    if (!x_lent) x_lent = g_fresh.exchange(nullptr, std::memory_order_acq_rel);
    HandBack();
    std::lock_guard lock(g_sessionMutex);
    g_device.Reset();
    g_fence.Reset();
}

bool Busy() { return x_lent || Asked(); }

void Record(ID3D12GraphicsCommandList* list, int li, const EyeSource src[2], PairInfo info) {
    x_open = false;
    if (!x_lent) {
        if (!Asked()) return;
        x_lent = g_fresh.exchange(nullptr, std::memory_order_acq_rel);
        if (!x_lent) {
            g_want.store(static_cast<uint64_t>(src[0].w) << 32 | src[0].h, std::memory_order_release);
            return;
        }
        x_lastValue = 0;
    }
    if (!Asked() || x_lent->recall.load(std::memory_order_acquire) || x_lent->session != g_session.load(std::memory_order_relaxed) ||
        !x_lent->gpu->Fits(src[0].w, src[0].h)) {
        if (!x_lent->gpu->Fits(src[0].w, src[0].h)) {
            g_sized.store(static_cast<uint64_t>(src[0].w) << 32 | src[0].h, std::memory_order_relaxed);
            g_sizes.fetch_add(1, std::memory_order_relaxed);
        }
        HandBack();
        return;
    }
    x_began = Ms();
    info.seq = ++x_seq;
    info.ms = x_began;
    x_open = x_lent->gpu->Record(list, li, src, info);
    x_cpuUs = static_cast<float>((Ms() - x_began) * 1000.0);
    if (!x_open) g_noRoom.fetch_add(1, std::memory_order_relaxed);
}

void Queued(uint64_t fenceValue, bool ok) {
    if (!x_open) return;
    x_open = false;
    x_lastValue = fenceValue;
    x_lent->gpu->Queued(fenceValue, ok, x_cpuUs);
}

}  // namespace rv::flicker::meter
