#pragma once

// The game bridge's self-tests: a fake address space (regions of bytes with their protection) and a
// fake exe image shaped like armoredcore6.exe 1.9.0.0's sections (docs/RE-NOTES.md 2).

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "bridge/Memory.h"

namespace bridgetest {

inline int g_failures = 0;
inline void Check(bool ok, const char* what) {
    std::printf("%s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_failures;
}

struct FakeRegion {
    uintptr_t base;
    std::vector<uint8_t> bytes;
    bool readable, writable, executable;
};

class FakeSpace final : public rv::bridge::Space {
public:
    std::vector<FakeRegion> regions;
    uint64_t now = 1000;
    int queries = 0;
    bool faultNext = false;  // the next raw copy faults (a page freed after the query)
    int pages = 0;             // QueryPage's calls
    bool knowsPages = false;   // else it cannot tell, as a backend without it
    bool pagedOut = false;     // ... until a byte is read

    FakeRegion& Add(uintptr_t base, size_t size, bool r, bool w, bool x) {
        regions.push_back({base, std::vector<uint8_t>(size), r, w, x});
        return regions.back();
    }
    FakeRegion* Find(uintptr_t a) {
        for (auto& r : regions) {
            if (a >= r.base && a - r.base < r.bytes.size()) return &r;
        }
        return nullptr;
    }
    template <class T>
    void Put(uintptr_t a, const T& v) {
        FakeRegion* r = Find(a);
        if (r) std::memcpy(r->bytes.data() + (a - r->base), &v, sizeof(T));
    }
    bool Query(uintptr_t a, rv::bridge::Region* out) override {
        ++queries;
        FakeRegion* r = Find(a);
        if (!r) return false;
        out->base = r->base;
        out->size = r->bytes.size();
        out->committed = true;
        out->readable = r->readable;
        out->writable = r->writable;
        out->executable = r->executable;
        return true;
    }
    bool QueryPage(uintptr_t a, rv::bridge::Region* out) override {
        ++pages;
        FakeRegion* r = Find(a);
        if (!knowsPages || pagedOut || !r) return false;
        *out = {a & ~uintptr_t{0xFFF}, 0x1000, true, r->readable, r->writable, r->executable};
        return true;
    }
    bool Copy(uintptr_t a, size_t n, uint8_t** at) {
        pagedOut = false;
        if (faultNext) {
            faultNext = false;
            return false;
        }
        FakeRegion* r = Find(a);
        if (!r || n > r->bytes.size() - (a - r->base)) return false;
        *at = r->bytes.data() + (a - r->base);
        return true;
    }
    bool RawRead(uintptr_t a, void* dst, size_t n) override {
        uint8_t* at = nullptr;
        if (!Copy(a, n, &at)) return false;
        std::memcpy(dst, at, n);
        return true;
    }
    bool RawWrite(uintptr_t a, const void* src, size_t n) override {
        uint8_t* at = nullptr;
        if (!Copy(a, n, &at)) return false;
        std::memcpy(at, src, n);
        return true;
    }
    bool RawSwap32(uintptr_t a, uint32_t was, uint32_t now32, uint32_t* seen) override {
        uint8_t* at = nullptr;
        if (!Copy(a, 4, &at)) return false;
        std::memcpy(seen, at, 4);
        if (*seen == was) std::memcpy(at, &now32, 4);
        return true;
    }
    bool RawSwap64(uintptr_t a, uint64_t was, uint64_t now64, uint64_t* seen) override {
        uint8_t* at = nullptr;
        if (!Copy(a, 8, &at)) return false;
        std::memcpy(seen, at, 8);
        if (*seen == was) std::memcpy(at, &now64, 8);
        return true;
    }
    uint64_t NowMs() override { return now; }
};

// 1.9.0.0's section layout (RE-NOTES 2), without the bytes.
inline rv::bridge::ImageLayout Ac6Layout() {
    using namespace rv::bridge;
    ImageLayout img;
    img.base = 0x140000000ull;
    img.size = 0x6C2FC00;
    img.timestamp = 0x6822405F;
    auto add = [&](const char* name, uint32_t rva, uint32_t size, uint32_t flags) {
        Section& s = img.sections[img.count++];
        std::memcpy(s.name, name, std::strlen(name) < 8 ? std::strlen(name) : 8);
        s.rva = rva;
        s.size = size;
        s.flags = flags;
    };
    add(".text", 0x1000, 0x3702C00, kSecCode | kSecRead);
    add(".rdata", 0x3704000, 0x15A5400, kSecRead);
    add(".data", 0x4CAA000, 0x3422D0, kSecRead | kSecWrite);
    add(".pdata", 0x4FED000, 0x394400, kSecRead);
    add(".tls", 0x5382000, 0x200, kSecRead | kSecWrite);
    add(".rsrc", 0x5386000, 0x3FA00, kSecRead);
    add(".idata", 0x53C6000, 0x4A00, kSecRead | kSecWrite);
    add(".text", 0x53CB000, 0x1864C00, kSecCode | kSecRead);
    return img;
}

}  // namespace bridgetest
