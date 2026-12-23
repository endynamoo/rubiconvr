#pragma once

// A few helpers for one short job, done together with the caller and finished before it goes on: the scan of a frame's constants
// (nstereo/EyeScan.h), 3 to 6 ms on one thread in a mission. Each(n, f) calls f(0) to f(n-1), each once, in any order, on the
// caller and the helpers; it returns when all are done. The caller works too: helpers that come late cost nothing.
// Pure C++: ns_scan_selftest.

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <thread>
#include <vector>

namespace rv::nstereo {

class Crew {
public:
    explicit Crew(int helpers) {
        for (int i = 0; i < helpers; ++i) threads_.emplace_back([this] { Help(); });
    }
    ~Crew() {
        {
            std::lock_guard lock(mutex_);
            stop_ = true;
        }
        wake_.notify_all();
        for (std::thread& t : threads_) t.join();
    }
    Crew(const Crew&) = delete;
    Crew& operator=(const Crew&) = delete;

    // For each helper: a thread of the same priority as the caller's (Windows' call is the caller's to make).
    template <class F>
    void EachThread(F&& f) {
        for (std::thread& t : threads_) f(t.native_handle());
    }

    // One caller at a time.
    template <class F>
    void Each(size_t n, F&& f) {
        if (n < 2 || threads_.empty()) {
            for (size_t i = 0; i < n; ++i) f(i);
            return;
        }
        next_.store(0, std::memory_order_relaxed);
        {
            std::lock_guard lock(mutex_);
            count_ = n;
            with_ = const_cast<void*>(static_cast<const void*>(&f));
            call_ = [](void* with, size_t i) { (*static_cast<std::remove_reference_t<F>*>(with))(i); };
            open_ = true;
            ++job_;
        }
        wake_.notify_all();
        Work(call_, with_, n);
        std::unique_lock lock(mutex_);
        open_ = false;  // who has not come yet need not
        done_.wait(lock, [&] { return inside_ == 0; });
    }

private:
    using Call = void (*)(void*, size_t);
    void Work(Call call, void* with, size_t n) {
        for (size_t i; (i = next_.fetch_add(1, std::memory_order_relaxed)) < n;) call(with, i);
    }
    void Help() {
        unsigned long long seen = 0;
        std::unique_lock lock(mutex_);
        for (;;) {
            wake_.wait(lock, [&] { return stop_ || (open_ && job_ != seen); });
            if (stop_) return;
            seen = job_;
            ++inside_;
            const Call call = call_;
            void* const with = with_;
            const size_t n = count_;
            lock.unlock();
            Work(call, with, n);
            lock.lock();
            if (--inside_ == 0) done_.notify_one();
        }
    }

    std::mutex mutex_;
    std::condition_variable wake_, done_;
    std::vector<std::thread> threads_;
    std::atomic<size_t> next_{0};
    Call call_ = nullptr;
    void* with_ = nullptr;
    size_t count_ = 0;
    unsigned long long job_ = 0;
    int inside_ = 0;
    bool open_ = false, stop_ = false;
};

}  // namespace rv::nstereo
