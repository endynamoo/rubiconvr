#pragma once

// Something slow, made on a thread of its own for a caller that asks with every picture and never waits: FSR's contexts and DLSS's features
// (docs/UPSCALE.md "No stall at the start"). In run92 the first use of FSR held the headset's thread for two and a half seconds, a tenth of it for
// making the contexts, the rest in the first picture AMD's file drew with them. So the first picture is drawn aside as well (WarmUp).
//
// One caller, one job at a time. What a job uses belongs to it until Busy() is false: neither AMD's nor NVIDIA's file is called from two
// threads at once.

#include <d3d12.h>
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <thread>
#include <utility>

#include "upscale/UpscaleMath.h"

namespace rv::upscale {

struct EyeInputs;

enum class Got { Yes, NotYet, No };

template <class Thing>
class MadeAside {
public:
    MadeAside() = default;
    ~MadeAside() { Drop(kMostWaitMs); }
    MadeAside(const MadeAside&) = delete;
    MadeAside& operator=(const MadeAside&) = delete;

    // A job runs, or one that was left behind still does.
    bool Busy() const { return Runs(job_) || Runs(left_); }
    bool Done() const { return job_ && !Runs(job_); }
    // `make` gives nullptr when it could not. Not while Busy().
    void Start(std::function<std::unique_ptr<Thing>()> make) {
        job_ = std::make_shared<Job>();
        std::thread([job = job_, make = std::move(make)]() mutable {
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);  // the game goes first
            job->result = make();
            make = nullptr;  // what it held goes before anybody hears that it is done
            job->running.store(false, std::memory_order_release);
        }).detach();
    }
    // Done: the thing, once.
    std::unique_ptr<Thing> Take() {
        std::unique_ptr<Thing> r = std::move(job_->result);
        job_.reset();
        return r;
    }
    // The end of a session. A job is waited for, `ms` at most, and what it made goes. False: it still runs. It is left behind, and what it makes goes
    // when it is done; nothing new is begun before (Busy).
    bool Drop(DWORD ms) {
        for (const ULONGLONG from = GetTickCount64(); Runs(job_) && GetTickCount64() - from < ms;) Sleep(5);
        const bool done = !Runs(job_);
        if (!done) left_ = job_;
        job_.reset();
        return done;
    }
    static constexpr DWORD kMostWaitMs = 1500;

private:
    struct Job {
        std::unique_ptr<Thing> result;
        std::atomic<bool> running{true};
    };
    static bool Runs(const std::shared_ptr<Job>& j) { return j && j->running.load(std::memory_order_acquire); }
    std::shared_ptr<Job> job_, left_;
};

// Records with `record` on a command list and a queue of its own, and waits until the card is done with it. False: Direct3D said no, `record` did, or it
// took more than ten seconds. For the job's thread.
bool RunAside(ID3D12Device* device, const std::function<bool(ID3D12GraphicsCommandList*)>& record);
// One picture for each eye out of empty textures of the real sizes and formats (DXGI numbers), drawn by `draw`: its first use, with nobody waiting.
bool WarmUp(ID3D12Device* device, Size render, Size out, int64_t colourFormat, int64_t outFormat,
            const std::function<uint32_t(int eye, const EyeInputs& in)>& draw);

// A texture whose contents nobody reads before they are written: Windows need not clear it, which for these sizes takes the caller many
// milliseconds. On a Windows that does not know the word: cleared, as ever.
HRESULT MakeUncleared(ID3D12Device* device, const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state, REFIID iid, void** out);

}  // namespace rv::upscale
