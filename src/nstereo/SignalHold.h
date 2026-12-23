#pragma once
// The game's fence signals the mod keeps back until the right eye's replay is queued, and their way out.
//
// Keep() stores one; Release() hands everything kept to `issue`, in the order it came in. One thread issues at a
// time, and NEVER with the lock held: `issue` calls into Direct3D, which takes its queue's own lock, and Direct3D
// calls the mod's hooks (a queue's Wait inside ExecuteCommandLists, for the swap chain) with that lock already
// taken. Run60 (2026-12-22, 11:26:45) hung on exactly that: the worker held this lock and waited for the queue's,
// the game's render thread held the queue's and waited for this one (docs/NATIVE-STEREO-RESEARCH.md 8w).
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <vector>

namespace rv::nstereo {

template <class Item>
class SignalHold {
public:
    // What to do when another thread is issuing: go away; wait for it (only where no Direct3D lock can be held:
    // the Present hook); or wait a few milliseconds at most (a hook that may sit inside a Direct3D call).
    enum class Busy { Leave, Wait, WaitBriefly };

    void Keep(const Item& item, int64_t now) {
        std::lock_guard lock(m_);
        if (kept_.empty()) since_ = now;
        kept_.push_back(item);
    }
    // When the oldest one kept came in; 0 when none is kept.
    int64_t Since() const {
        std::lock_guard lock(m_);
        return kept_.empty() ? 0 : since_;
    }
    // One that `same` says yes to is kept, or on its way out.
    template <class Same>
    bool Has(Same&& same) const {
        std::lock_guard lock(m_);
        for (const Item& i : kept_)
            if (same(i)) return true;
        for (const Item& i : out_)
            if (same(i)) return true;
        return false;
    }
    // Everything kept now goes to issue(const std::vector<Item>&); how many. What is kept meanwhile stays for the
    // next Release, so the order holds.
    template <class Issue>
    size_t Release(Busy busy, Issue&& issue) {
        std::unique_lock lock(m_);
        if (issuing_) {
            if (busy == Busy::Leave) return 0;
            if (busy == Busy::Wait) done_.wait(lock, [this] { return !issuing_; });
            else if (!done_.wait_for(lock, std::chrono::milliseconds(5), [this] { return !issuing_; })) return 0;
        }
        if (kept_.empty()) return 0;
        issuing_ = true;
        out_.swap(kept_);
        since_ = 0;
        const size_t n = out_.size();
        lock.unlock();
        issue(static_cast<const std::vector<Item>&>(out_));
        lock.lock();
        out_.clear();
        issuing_ = false;
        lock.unlock();
        done_.notify_all();
        return n;
    }

private:
    mutable std::mutex m_;
    std::condition_variable done_;
    std::vector<Item> kept_, out_;
    int64_t since_ = 0;
    bool issuing_ = false;
};

}  // namespace rv::nstereo
