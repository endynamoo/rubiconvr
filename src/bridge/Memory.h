#pragma once

// The game bridge's first layer (docs/GAME-BRIDGE.md): every read and write of the game's memory. A
// read is checked against the page's protection (VirtualQuery, cached) and copied under __try; a
// write is refused anywhere in the exe's image (its code, its read-only data, and its .data unless that
// address was opted in), on any executable page, and on any page that is not already writable: the
// bridge never changes a page's protection. Pointer chains are walked one checked step at a time.
//
// Pure (no Windows code): the backend that touches real memory is a Space (WinSpace in Memory.cpp; the
// self-test has a fake one). bridge_memory_selftest.

#include <cstddef>
#include <cstdint>
#include <atomic>
#include <cstring>
#include <mutex>

#include "common/Exiting.h"

namespace rv::bridge {

// ---- The exe's image: its sections, from its PE headers ------------------------------------------

enum SectionFlags : uint32_t {
    kSecCode = 1,   // executable
    kSecRead = 2,
    kSecWrite = 4,
};

struct Section {
    char name[9] = {};
    uint32_t rva = 0;
    uint32_t size = 0;   // the virtual size
    uint32_t flags = 0;  // SectionFlags
};

inline constexpr int kMostSections = 24;

struct ImageLayout {
    uintptr_t base = 0;
    size_t size = 0;  // SizeOfImage
    uint32_t timestamp = 0;
    Section sections[kMostSections];
    int count = 0;

    bool Inside(uintptr_t a) const { return base && a >= base && a - base < size; }
    // The section holding `a`, or null (the headers, a gap, or outside).
    const Section* At(uintptr_t a) const {
        if (!Inside(a)) return nullptr;
        const uint64_t rva = a - base;
        for (int i = 0; i < count; ++i) {
            if (rva >= sections[i].rva && rva - sections[i].rva < sections[i].size) return &sections[i];
        }
        return nullptr;
    }
    // The first executable section named ".text": the plain code. A packer's later code section with
    // the same name (in this game, Arxan's second .text) is never scanned.
    const Section* PlainText() const {
        for (int i = 0; i < count; ++i) {
            if ((sections[i].flags & kSecCode) && std::strcmp(sections[i].name, ".text") == 0) return &sections[i];
        }
        return nullptr;
    }
    const Section* Named(const char* name) const {
        for (int i = 0; i < count; ++i) {
            if (std::strcmp(sections[i].name, name) == 0) return &sections[i];
        }
        return nullptr;
    }
};

namespace pe {
inline uint16_t U16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
inline uint32_t U32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24); }
}  // namespace pe

// Reads the layout from the image's first `n` bytes (its headers, as mapped). False when they are not a
// PE32+ image's headers.
inline bool ParseImage(const uint8_t* h, size_t n, uintptr_t base, ImageLayout* out) {
    *out = ImageLayout{};
    if (!h || n < 0x40 || h[0] != 'M' || h[1] != 'Z') return false;
    const uint32_t nt = pe::U32(h + 0x3C);
    if (nt > n || n - nt < 24 + 0x70 || pe::U32(h + nt) != 0x00004550u) return false;  // "PE\0\0"
    const uint8_t* file = h + nt + 4;
    const uint16_t sections = pe::U16(file + 2);
    const uint16_t optSize = pe::U16(file + 16);
    const uint8_t* opt = file + 20;
    if (pe::U16(opt) != 0x20B) return false;  // PE32+
    out->base = base;
    out->timestamp = pe::U32(file + 4);
    out->size = pe::U32(opt + 56);  // SizeOfImage
    const size_t table = nt + 4 + 20 + optSize;
    for (uint16_t i = 0; i < sections && out->count < kMostSections; ++i) {
        const size_t at = table + i * 40u;
        if (at + 40 > n) return false;
        const uint8_t* s = h + at;
        Section& sec = out->sections[out->count++];
        std::memcpy(sec.name, s, 8);
        sec.size = pe::U32(s + 8);
        sec.rva = pe::U32(s + 12);
        const uint32_t c = pe::U32(s + 36);
        sec.flags = ((c & 0x20000000u) ? kSecCode : 0) | ((c & 0x40000000u) ? kSecRead : 0) |
                    ((c & 0x80000000u) ? kSecWrite : 0);
    }
    return out->count > 0;
}

// ---- The backend ----------------------------------------------------------------------------------------

// What VirtualQuery says about the region holding an address, in our own terms.
struct Region {
    uintptr_t base = 0;
    size_t size = 0;
    bool committed = false;
    bool readable = false;
    bool writable = false;  // writable without a protection change (copy-on-write counts: an image's data)
    bool executable = false;
    bool Contains(uintptr_t a, size_t n) const { return a >= base && n <= size && a - base <= size - n; }
};

class Space {
public:
    virtual ~Space() = default;
    virtual bool Query(uintptr_t address, Region* out) = 0;
    // The one page that holds `address`, in a moment: its flags in `out` (base and size too). False: cannot be told so (the
    // page is not in memory now, or the backend cannot).
    virtual bool QueryPage(uintptr_t, Region* /*out*/) { return false; }
    // Copies under an exception guard: false when the copy faulted.
    virtual bool RawRead(uintptr_t address, void* dst, size_t n) = 0;
    virtual bool RawWrite(uintptr_t address, const void* src, size_t n) = 0;
    // A 4-aligned word set to `now` only while it still holds `was`, in one step (no thread of the game gets in
    // between); `seen`: what it held. False when it faulted, or the backend cannot.
    virtual bool RawSwap32(uintptr_t, uint32_t /*was*/, uint32_t /*now*/, uint32_t* /*seen*/) { return false; }
    // The same for two words side by side, 8-aligned.
    virtual bool RawSwap64(uintptr_t, uint64_t /*was*/, uint64_t /*now*/, uint64_t* /*seen*/) { return false; }
    virtual uint64_t NowMs() = 0;
};

// ---- The region cache: VirtualQuery once per region, again after a fault ----------------------------------
//
// VirtualQuery finds a region's END by walking its pages, and holds the lock of the process's memory meanwhile. The game keeps
// its objects in two regions of 2.3 and 1.9 GB: 5 to 8 ms for each question [measured on the running game, 2026-12-22]. Until
// that day every region was asked for again after a quarter of a second, by each of our threads that came by, all at once: a
// frame of 20 ms three times a second in every run, in which the game had its own arms back. So a region that is known and
// old is looked at only where it is touched (QueryPage: one page, about a microsecond), and is good for another while.

class RegionCache {
public:
    static constexpr int kEntries = 64;
    static constexpr uint64_t kLifeMs = 250;
    static constexpr size_t kBig = size_t{16} << 20;  // one that is slow to ask for

    enum class Hit : uint8_t { None, Old, Fresh };
    Hit Look(uintptr_t a, size_t n, uint64_t now, Region* out) const {
        Hit hit = Hit::None;
        for (const auto& e : e_) {
            if (!e.used || !e.region.Contains(a, n)) continue;
            *out = e.region;
            if (now - e.stamp < kLifeMs) return Hit::Fresh;
            hit = Hit::Old;
        }
        return hit;
    }
    bool Find(uintptr_t a, size_t n, uint64_t now, Region* out) const { return Look(a, n, now, out) == Hit::Fresh; }
    // Still as it was: good for another kLifeMs.
    void Renew(const Region& r, uint64_t now) {
        for (auto& e : e_)
            if (e.used && e.region.base == r.base && e.region.size == r.size) e.stamp = now;
    }
    // In the place of what it covers, else of nothing, else of the one asked for longest ago. The big ones stay as long as there
    // is a small one to go.
    void Put(const Region& r, uint64_t now) {
        Entry* to = nullptr;
        for (auto& e : e_) {
            if (e.used && e.region.base >= r.base && e.region.size <= r.size && e.region.base - r.base <= r.size - e.region.size) {
                if (to) e.used = false;
                else to = &e;
            }
        }
        for (auto& e : e_) {
            if (to) break;
            if (!e.used) to = &e;
        }
        if (!to) {
            to = &e_[0];
            for (auto& e : e_) {
                const bool big = e.region.size >= kBig, was = to->region.size >= kBig;
                if (big != was ? was : e.stamp < to->stamp) to = &e;
            }
        }
        to->region = r;
        to->stamp = now;
        to->used = true;
    }
    void Forget(uintptr_t a) {
        for (auto& e : e_) {
            if (e.used && e.region.Contains(a, 1)) e.used = false;
        }
    }

private:
    struct Entry {
        Region region;
        uint64_t stamp = 0;
        bool used = false;
    };
    Entry e_[kEntries];
};

// ---- The write policy -----------------------------------------------------------------------------------

enum class WriteVerdict : uint8_t {
    Ok,
    Null,               // no address, or a wrap past the top
    NotMapped,          // no committed region holds it
    NotWritable,        // read-only, guard or copy-on-write: the bridge never changes protection
    Executable,         // any executable page, in any module
    ImageCode,          // the exe's code sections
    ImageReadOnly,      // the exe's .rdata, .pdata, headers ...
    ImageDataNotOptedIn,// the exe's writable data, not opted in for this address
    Closing             // the game is closing (common/Exiting.h): its objects are being freed
};

inline const char* VerdictText(WriteVerdict v) {
    switch (v) {
        case WriteVerdict::Ok: return "ok";
        case WriteVerdict::Null: return "null";
        case WriteVerdict::NotMapped: return "not mapped";
        case WriteVerdict::NotWritable: return "not writable";
        case WriteVerdict::Executable: return "executable page";
        case WriteVerdict::ImageCode: return "the exe's code";
        case WriteVerdict::ImageReadOnly: return "the exe's read-only data";
        case WriteVerdict::ImageDataNotOptedIn: return "the exe's data, not opted in";
        case WriteVerdict::Closing: return "the game is closing";
    }
    return "?";
}

// The image part of the policy (no page query): any byte of [a, a+n) inside the image decides.
inline WriteVerdict ImageVerdict(const ImageLayout& img, uintptr_t a, size_t n, bool optedIn) {
    if (!a || a + n < a) return WriteVerdict::Null;
    const uintptr_t lo = img.base, hi = img.base + img.size;
    if (!img.base || a + n <= lo || a >= hi) return WriteVerdict::Ok;  // wholly outside the image
    // Inside (or across its edge): every byte must be in a writable, non-code section, and opted in.
    // The headers, a gap between sections, or a range running out of the image count as read-only.
    for (uintptr_t p = a; p < a + n;) {
        const Section* s = img.At(p);
        if (!s) return WriteVerdict::ImageReadOnly;
        if (s->flags & kSecCode) return WriteVerdict::ImageCode;
        if (!(s->flags & kSecWrite)) return WriteVerdict::ImageReadOnly;
        p = img.base + s->rva + s->size;
    }
    return optedIn ? WriteVerdict::Ok : WriteVerdict::ImageDataNotOptedIn;
}

// ---- Pointer chains ---------------------------------------------------------------------------------------

// A user-mode heap or image pointer: above the first 64 KB, below the top of user space, 8-aligned.
inline bool PlausiblePointer(uint64_t p) { return p >= 0x10000ull && p < 0x00007FFFFFFF0000ull && (p & 7) == 0; }

inline constexpr int kMostSteps = 8;

// [start] -> +off[0] -> ... : read the pointer at `start`, then at (pointer + off[i]) for each step.
struct Chain {
    uintptr_t start = 0;
    uint32_t off[kMostSteps] = {};
    int steps = 0;
};

enum class ChainFail : uint8_t { None, Unreadable, Null, NotAPointer };

struct ChainResult {
    uint64_t value = 0;   // the last pointer read (valid when fail == None)
    int failedStep = -1;  // 0: the start; i + 1: off[i]
    ChainFail fail = ChainFail::None;
    bool ok() const { return fail == ChainFail::None; }
};

// ---- Memory --------------------------------------------------------------------------------------------------

class Memory {
public:
    Memory() = default;
    Memory(Space* space, const ImageLayout& image) { Reset(space, image); }
    void Reset(Space* space, const ImageLayout& image) {
        std::lock_guard lock(mutex_);
        space_ = space;
        image_ = image;
        cache_ = RegionCache{};
        optIns_ = 0;
    }
    const ImageLayout& Image() const { return image_; }

    // Lets writes into the exe's writable data at [a, a+n) through (a global the game keeps a pointer in,
    // when a feature must change that pointer). Code and read-only data can never be opted in.
    bool AllowImageData(uintptr_t a, size_t n) {
        std::lock_guard lock(mutex_);
        if (optIns_ >= kMostOptIns || ImageVerdict(image_, a, n, true) != WriteVerdict::Ok) return false;
        optIn_[optIns_++] = {a, n};
        return true;
    }

    // Neither reads nor writes once the game is closing: a feature that cannot find its objects stands still, and
    // one that found them before writes nothing into what may be freed by now.
    bool ReadBytes(uintptr_t a, void* dst, size_t n) {
        if (!space_ || !a || !n || a + n < a || exiting::Quiet()) return false;
        Region r;
        if (!RegionFor(a, n, &r) || !r.readable) {
            reads_failed_.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        if (!space_->RawRead(a, dst, n)) {
            Forget(a);
            reads_failed_.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
        return true;
    }
    template <class T>
    bool Read(uintptr_t a, T* out) {
        return ReadBytes(a, out, sizeof(T));
    }

    WriteVerdict CheckWrite(uintptr_t a, size_t n) {
        if (exiting::Quiet()) return WriteVerdict::Closing;
        const WriteVerdict img = ImageVerdict(image_, a, n, OptedIn(a, n));
        if (img != WriteVerdict::Ok) return img;
        if (!space_) return WriteVerdict::NotMapped;
        Region r;
        if (!RegionFor(a, n, &r)) return WriteVerdict::NotMapped;
        if (r.executable) return WriteVerdict::Executable;
        if (!r.writable) return WriteVerdict::NotWritable;
        return WriteVerdict::Ok;
    }
    bool WriteBytes(uintptr_t a, const void* src, size_t n, WriteVerdict* why = nullptr) {
        WriteVerdict v = CheckWrite(a, n);
        if (v == WriteVerdict::Ok && !space_->RawWrite(a, src, n)) {
            Forget(a);
            v = WriteVerdict::NotMapped;
        }
        if (why) *why = v;
        if (v != WriteVerdict::Ok) writes_refused_.fetch_add(1, std::memory_order_relaxed);
        return v == WriteVerdict::Ok;
    }
    template <class T>
    bool Write(uintptr_t a, const T& value, WriteVerdict* why = nullptr) {
        return WriteBytes(a, &value, sizeof(T), why);
    }

    // The same policy for a word the game changes too: `now` only over `was`, in one step. True when it was looked at;
    // written if *seen == was.
    bool Swap32(uintptr_t a, uint32_t was, uint32_t now, uint32_t* seen, WriteVerdict* why = nullptr) {
        WriteVerdict v = (a & 3) ? WriteVerdict::NotWritable : CheckWrite(a, 4);
        if (v == WriteVerdict::Ok && !space_->RawSwap32(a, was, now, seen)) {
            Forget(a);
            v = WriteVerdict::NotMapped;
        }
        if (why) *why = v;
        if (v != WriteVerdict::Ok) writes_refused_.fetch_add(1, std::memory_order_relaxed);
        return v == WriteVerdict::Ok;
    }
    // Two words side by side that belong together, over both of them or not at all.
    bool Swap64(uintptr_t a, uint64_t was, uint64_t now, uint64_t* seen) {
        WriteVerdict v = (a & 7) ? WriteVerdict::NotWritable : CheckWrite(a, 8);
        if (v == WriteVerdict::Ok && !space_->RawSwap64(a, was, now, seen)) {
            Forget(a);
            v = WriteVerdict::NotMapped;
        }
        if (v != WriteVerdict::Ok) writes_refused_.fetch_add(1, std::memory_order_relaxed);
        return v == WriteVerdict::Ok;
    }

    ChainResult Walk(const Chain& c) {
        ChainResult r;
        uint64_t p = 0;
        if (!Read(c.start, &p)) return Fail(r, 0, ChainFail::Unreadable);
        if (!p) return Fail(r, 0, ChainFail::Null);
        if (!PlausiblePointer(p)) return Fail(r, 0, ChainFail::NotAPointer);
        for (int i = 0; i < c.steps && i < kMostSteps; ++i) {
            uint64_t next = 0;
            if (!Read(static_cast<uintptr_t>(p + c.off[i]), &next)) return Fail(r, i + 1, ChainFail::Unreadable);
            if (!next) return Fail(r, i + 1, ChainFail::Null);
            if (!PlausiblePointer(next)) return Fail(r, i + 1, ChainFail::NotAPointer);
            p = next;
        }
        r.value = p;
        return r;
    }

    // The object's first 8 bytes equal `vtable` (an object check before any typed access).
    bool HasVtable(uint64_t object, uint64_t vtable) {
        uint64_t v = 0;
        return vtable && PlausiblePointer(object) && Read(static_cast<uintptr_t>(object), &v) && v == vtable;
    }

    uint64_t ReadsFailed() const { return reads_failed_.load(std::memory_order_relaxed); }
    uint64_t WritesRefused() const { return writes_refused_.load(std::memory_order_relaxed); }

private:
    static constexpr int kMostOptIns = 16;
    struct Range {
        uintptr_t a = 0;
        size_t n = 0;
    };

    static ChainResult Fail(ChainResult r, int step, ChainFail why) {
        r.failedStep = step;
        r.fail = why;
        return r;
    }
    bool OptedIn(uintptr_t a, size_t n) {
        std::lock_guard lock(mutex_);
        for (int i = 0; i < optIns_; ++i) {
            if (a >= optIn_[i].a && n <= optIn_[i].n && a - optIn_[i].a <= optIn_[i].n - n) return true;
        }
        return false;
    }
    bool RegionFor(uintptr_t a, size_t n, Region* r) {
        const uint64_t now = space_->NowMs();
        auto look = [&](Region* out) {
            std::lock_guard lock(mutex_);
            return cache_.Look(a, n, now, out);
        };
        const RegionCache::Hit hit = look(r);
        if (hit == RegionCache::Hit::Fresh || (hit == RegionCache::Hit::Old && StillSo(a, n, *r, now))) return true;
        // One thread asks for what nobody knows; the others wait for its answer instead of asking the same.
        std::lock_guard asking(asking_);
        if (look(r) == RegionCache::Hit::Fresh) return true;
        // A range across two regions is queried region by region; all must agree to be readable/writable.
        Region whole;
        uintptr_t p = a;
        bool first = true;
        while (p < a + n) {
            Region q;
            if (!space_->Query(p, &q) || !q.committed || !q.Contains(p, 1)) return false;
            {
                std::lock_guard lock(mutex_);
                cache_.Put(q, now);
            }
            if (first) {
                whole = q;
                first = false;
            } else {
                whole.readable &= q.readable;
                whole.writable &= q.writable;
                whole.executable |= q.executable;
            }
            p = q.base + q.size;
            if (p <= q.base) break;  // the top of the address space
        }
        whole.base = a;
        whole.size = n;
        *r = whole;
        return true;
    }
    // An old region, looked at only where it is touched now: the first page and the last. One that is not in memory at the moment is
    // fetched by reading a byte of it (guarded), which the caller is about to do anyway.
    bool StillSo(uintptr_t a, size_t n, const Region& r, uint64_t now) {
        const uintptr_t at[2] = {a, a + n - 1};
        Region page;
        for (int i = 0; i < 2; ++i) {
            if (i && page.Contains(at[1], 1)) break;
            uint8_t byte = 0;
            if (!space_->QueryPage(at[i], &page) && (!r.readable || !space_->RawRead(at[i], &byte, 1) || !space_->QueryPage(at[i], &page))) return false;
            if (!page.committed || page.readable != r.readable || page.writable != r.writable || page.executable != r.executable) return false;
        }
        std::lock_guard lock(mutex_);
        cache_.Renew(r, now);
        return true;
    }
    void Forget(uintptr_t a) {
        std::lock_guard lock(mutex_);
        cache_.Forget(a);
    }

    std::mutex mutex_;   // the cache and the opt-ins; never held while Windows is asked
    std::mutex asking_;  // held while a region is asked for
    Space* space_ = nullptr;
    ImageLayout image_;
    RegionCache cache_;
    Range optIn_[kMostOptIns];
    int optIns_ = 0;
    std::atomic<uint64_t> reads_failed_{0};  // for the log
    std::atomic<uint64_t> writes_refused_{0};
};

// The process's bridge memory (Memory.cpp): the real backend and the game exe's layout, set by
// bridge::Start (Bridge.h).
Memory& Mem();
// The real backend itself, for a feature that looks at much every frame and keeps a Memory of its own over it (the same checks,
// its own cache of regions): effect/SwordEffect.cpp.
Space& ProcessSpace();

}  // namespace rv::bridge
