#pragma once

// Native stereo: the game's root signatures, by their pointer, and the constant buffers of their tables (BoundPlaces.h). Every
// SetGraphicsRootSignature and SetComputeRootSignature of every recording thread looks here, so a look takes no lock: a table of
// atomics that only grows. Pure: tests/ns_record_selftest.cpp.

#include <atomic>
#include <cstdint>
#include <mutex>

#include "nstereo/BoundPlaces.h"

namespace rv::nstereo {

class RootBook {
public:
    static constexpr size_t kCells = 4096, kMost = 3072;  // the game makes a few dozen

    // `layout` nullptr: its bytes could not be read. An address used again is the newest one's. The layout is never freed. False:
    // the book is full (the signature stays unknown: the first descriptors of its tables are looked at).
    bool Put(uint64_t signature, const RootLayout* layout) {
        std::lock_guard lock(writing_);
        for (size_t i = Home(signature);; i = (i + 1) % kCells) {
            Cell& c = cells_[i];
            const uint64_t key = c.signature.load(std::memory_order_relaxed);
            if (key != signature) {
                if (key) continue;
                if (used_ >= kMost) return false;
                ++used_;
            }
            c.layout.store(layout, std::memory_order_release);
            c.signature.store(signature, std::memory_order_release);
            return true;
        }
    }

    // nullptr: never seen, or not read.
    const RootLayout* Get(uint64_t signature) const {
        if (!signature) return nullptr;
        for (size_t i = Home(signature);; i = (i + 1) % kCells) {
            const uint64_t key = cells_[i].signature.load(std::memory_order_acquire);
            if (key == signature) return cells_[i].layout.load(std::memory_order_acquire);
            if (!key) return nullptr;
        }
    }

private:
    struct Cell {
        std::atomic<uint64_t> signature{0};
        std::atomic<const RootLayout*> layout{nullptr};
    };
    static size_t Home(uint64_t signature) { return static_cast<size_t>((signature >> 4) * 0x9E3779B97F4A7C15ull >> 40) % kCells; }
    Cell cells_[kCells];
    std::mutex writing_;
    size_t used_ = 0;
};

}  // namespace rv::nstereo
