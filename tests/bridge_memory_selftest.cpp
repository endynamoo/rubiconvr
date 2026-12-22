// The game bridge's memory layer (src/bridge/Memory.h): the image's sections from its headers, the
// write policy (nothing into the exe's code or read-only data, its .data only by opt-in, no executable
// or read-only page anywhere), guarded reads, the region cache and pointer-chain walks. Run:
//   build\bin\bridge_memory_selftest.exe
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#include "bridge/Memory.h"
#include "bridge_fake.h"

using namespace rv::bridge;
using bridgetest::Check;

namespace {

void Put16(std::vector<uint8_t>& b, size_t at, uint16_t v) { std::memcpy(b.data() + at, &v, 2); }
void Put32(std::vector<uint8_t>& b, size_t at, uint32_t v) { std::memcpy(b.data() + at, &v, 4); }

// A minimal PE32+ header page with 1.9.0.0's identity and three of its sections.
std::vector<uint8_t> FakeHeaders() {
    std::vector<uint8_t> h(0x1000);
    h[0] = 'M';
    h[1] = 'Z';
    const uint32_t nt = 0x100;
    Put32(h, 0x3C, nt);
    Put32(h, nt, 0x00004550);
    const size_t file = nt + 4;
    Put16(h, file + 0, 0x8664);
    Put16(h, file + 2, 3);           // sections
    Put32(h, file + 4, 0x6822405F);  // TimeDateStamp
    Put16(h, file + 16, 0xF0);       // SizeOfOptionalHeader
    const size_t opt = file + 20;
    Put16(h, opt, 0x20B);
    Put32(h, opt + 56, 0x6C2FC00);   // SizeOfImage
    const size_t table = opt + 0xF0;
    auto sec = [&](int i, const char* name, uint32_t vsize, uint32_t rva, uint32_t flags) {
        const size_t s = table + i * 40;
        std::memcpy(h.data() + s, name, std::strlen(name));
        Put32(h, s + 8, vsize);
        Put32(h, s + 12, rva);
        Put32(h, s + 36, flags);
    };
    sec(0, ".text", 0x3702C00, 0x1000, 0x60000020);    // code, execute, read
    sec(1, ".rdata", 0x15A5400, 0x3704000, 0x40000040);
    sec(2, ".data", 0x3422D0, 0x4CAA000, 0xC0000040);  // read, write
    return h;
}

}  // namespace

int main() {
    // ---- The image's layout from its headers.
    {
        const auto h = FakeHeaders();
        ImageLayout img;
        Check(ParseImage(h.data(), h.size(), 0x140000000ull, &img), "headers: parsed");
        Check(img.count == 3 && img.size == 0x6C2FC00 && img.timestamp == 0x6822405F, "headers: size, time, 3 sections");
        Check(img.sections[0].flags == (kSecCode | kSecRead) && img.sections[2].flags == (kSecRead | kSecWrite),
              "headers: section flags");
        Check(img.PlainText() && img.PlainText()->rva == 0x1000, "headers: the plain .text");
        auto bad = h;
        bad[0] = 'X';
        Check(!ParseImage(bad.data(), bad.size(), 0x140000000ull, &img), "headers: not MZ, refused");
        bad = h;
        Put16(bad, 0x100 + 4 + 20, 0x10B);
        Check(!ParseImage(bad.data(), bad.size(), 0x140000000ull, &img), "headers: PE32 (not PE32+), refused");
        Check(!ParseImage(h.data(), 0x100, 0x140000000ull, &img), "headers: cut short, refused");
    }

    const ImageLayout img = bridgetest::Ac6Layout();
    Check(img.PlainText() && img.PlainText()->rva == 0x1000, "the first .text is the plain one, never Arxan's second");

    // ---- The image part of the write policy.
    const uintptr_t B = img.base;
    Check(ImageVerdict(img, B + 0x6EF070, 8, true) == WriteVerdict::ImageCode, "write: the exe's code, refused even opted in");
    Check(ImageVerdict(img, B + 0x53CB000 + 0x100, 8, true) == WriteVerdict::ImageCode, "write: the second .text, refused");
    Check(ImageVerdict(img, B + 0x37D4200, 8, true) == WriteVerdict::ImageReadOnly, "write: a vtable in .rdata, refused");
    Check(ImageVerdict(img, B + 0x10, 8, true) == WriteVerdict::ImageReadOnly, "write: the headers, refused");
    Check(ImageVerdict(img, B + 0x4E09E80, 8, false) == WriteVerdict::ImageDataNotOptedIn,
          "write: CSCamera's slot in .data, refused without an opt-in");
    Check(ImageVerdict(img, B + 0x4E09E80, 8, true) == WriteVerdict::Ok, "write: ... allowed with one");
    Check(ImageVerdict(img, B + 0x4CAA000 - 4, 8, true) == WriteVerdict::ImageReadOnly,
          "write: across .rdata's end into .data, refused");
    Check(ImageVerdict(img, B + 0x3703BFC, 8, true) == WriteVerdict::ImageCode ||
              ImageVerdict(img, B + 0x3703BFC, 8, true) == WriteVerdict::ImageReadOnly,
          "write: across .text's end, refused");
    Check(ImageVerdict(img, B - 4, 8, true) == WriteVerdict::ImageReadOnly, "write: across the image's start, refused");
    Check(ImageVerdict(img, 0x2A000001000ull, 64, false) == WriteVerdict::Ok, "write: a heap object outside the image: the image part passes");
    Check(ImageVerdict(img, 0, 8, false) == WriteVerdict::Null, "write: null");
    Check(ImageVerdict(img, ~0ull - 3, 8, false) == WriteVerdict::Null, "write: a wrap past the top");

    // ---- Memory over a fake space: the exe's .data, a heap and a code page outside the image.
    bridgetest::FakeSpace space;
    space.Add(B + 0x4CAA000, 0x1000, true, true, false);   // the first page of .data
    space.Add(B + 0x1000, 0x1000, true, false, true);      // the first page of .text
    space.Add(0x2A000000000ull, 0x10000, true, true, false);  // a heap
    space.Add(0x7FF800001000ull, 0x1000, true, false, true);  // a DLL's code
    space.Add(0x2B000000000ull, 0x1000, true, false, false);  // a read-only page
    Memory m(&space, img);

    const uintptr_t slot = B + 0x4CAA100, heap = 0x2A000000000ull;
    space.Put<uint64_t>(slot, heap + 0x100);
    space.Put<uint64_t>(heap + 0x100, 0x1437D4200ull);  // a vtable
    space.Put<uint64_t>(heap + 0x108, heap + 0x400);
    space.Put<uint64_t>(heap + 0x400 + 0x10, heap + 0x800);
    space.Put<float>(heap + 0x800 + 0x54, 0.7854f);

    uint64_t v = 0;
    Check(m.Read(slot, &v) && v == heap + 0x100, "read: a slot in the exe's .data");
    uint8_t code[4] = {};
    Check(m.ReadBytes(B + 0x1000, code, 4), "read: the exe's code is readable (as data)");
    Check(!m.Read(0x3000000000ull, &v), "read: unmapped, refused");
    Check(!m.Read(0, &v), "read: null, refused");
    Check(!m.Read(heap + 0x10000 - 4, &v), "read: running off the region's end, refused");

    // Writes.
    WriteVerdict why{};
    Check(m.Write<float>(heap + 0x854, 1.0f, &why) && why == WriteVerdict::Ok, "write: a heap object, allowed");
    Check(!m.Write<uint32_t>(B + 0x1000, 0xCC, &why) && why == WriteVerdict::ImageCode, "write: the exe's code page, refused");
    Check(space.Find(B + 0x1000)->bytes[0] == 0, "... and nothing was written there");
    Check(!m.Write<uint64_t>(slot, 0, &why) && why == WriteVerdict::ImageDataNotOptedIn, "write: the exe's .data slot, refused");
    Check(!m.AllowImageData(B + 0x1000, 8), "opt-in: the exe's code can never be opted in");
    Check(!m.AllowImageData(B + 0x37D4200, 8), "opt-in: nor its read-only data");
    Check(m.AllowImageData(slot, 8), "opt-in: one .data slot");
    Check(m.Write<uint64_t>(slot, heap + 0x100, &why) && why == WriteVerdict::Ok, "write: that slot, now allowed");
    Check(!m.Write<uint64_t>(slot + 8, 0, &why) && why == WriteVerdict::ImageDataNotOptedIn, "write: the slot next to it, still refused");
    Check(!m.Write<uint32_t>(0x7FF800001000ull, 0, &why) && why == WriteVerdict::Executable, "write: a DLL's code page, refused");
    Check(!m.Write<uint32_t>(0x2B000000000ull, 0, &why) && why == WriteVerdict::NotWritable, "write: a read-only page, refused");
    Check(!m.Write<uint32_t>(0x3000000000ull, 0, &why) && why == WriteVerdict::NotMapped, "write: unmapped, refused");
    Check(m.WritesRefused() == 6, "write: the refusals are counted");

    // ---- The region cache: one query per region, again after it ages or a copy faults.
    space.queries = 0;
    float f = 0;
    for (int i = 0; i < 10; ++i) m.Read(heap + 0x854, &f);
    Check(space.queries == 0, "cache: repeated reads of a known region query nothing");
    space.now += RegionCache::kLifeMs;
    m.Read(heap + 0x854, &f);
    Check(space.queries == 1, "cache: an aged entry is queried again");
    space.faultNext = true;
    Check(!m.Read(heap + 0x854, &f), "cache: a faulting copy fails the read");
    m.Read(heap + 0x854, &f);
    Check(space.queries == 2, "cache: ... and its region is queried again");
    RegionCache c;
    Region r;
    r.base = 0x1000;
    r.size = 0x1000;
    r.readable = true;
    c.Put(r, 0);
    Region got;
    Check(c.Find(0x1800, 8, 10, &got) && !c.Find(0x1FFC, 8, 10, &got), "cache: a range must fit the region");
    c.Forget(0x1004);
    Check(!c.Find(0x1800, 8, 10, &got), "cache: forgotten");

    // ---- An old region is looked at where it is touched, and never asked for as a whole again (the 20 ms frames of 2026-12-22).
    space.knowsPages = true;
    const uintptr_t big = 0x2C000000000ull;
    space.Add(big, RegionCache::kBig, true, true, false);
    m.Read(big + 0x100, &f);
    space.queries = space.pages = 0;
    for (int i = 0; i < 1000; ++i) {
        space.now += 40;
        m.Read(big + 0x3000 + 0x1000 * (i % 7), &f);
    }
    Check(space.queries == 0 && space.pages > 100 && space.pages < 200, "old: 40 s of reads: not one question for the whole region, one page four times a second");
    space.now += RegionCache::kLifeMs;
    space.pages = 0;
    m.Read(big + 0x4FFE, &f);
    Check(space.queries == 0 && space.pages == 2, "old: a read over a page's end looks at both");
    space.now += RegionCache::kLifeMs;
    space.pagedOut = true;
    Check(m.Read(big + 0x5000, &f) && space.queries == 0, "old: a page that is not in memory is fetched, then looked at");
    // Many small ones come and go: the big one stays known.
    for (int i = 0; i < 200; ++i) space.Add(0x2D000000000ull + 0x10000ull * i, 0x1000, true, true, false);
    for (int i = 0; i < 200; ++i) m.Read(0x2D000000000ull + 0x10000ull * i, &f);
    space.queries = 0;
    m.Read(big + 0x9000, &f);
    Check(space.queries == 0, "200 small regions later: the big one is still known");
    // What changed is found out, before a byte is written.
    space.now += RegionCache::kLifeMs;
    space.Find(big)->writable = false;
    Check(!m.Write<uint32_t>(big + 0x100, 1, &why) && why == WriteVerdict::NotWritable && space.queries == 1, "old: no longer writable: asked again, and refused");
    space.regions.erase(std::find_if(space.regions.begin(), space.regions.end(), [&](const auto& x) { return x.base == big; }));
    space.now += RegionCache::kLifeMs;
    Check(!m.Read(big + 0x100, &f), "old: freed: refused");
    space.knowsPages = false;

    // ---- The real thing: Windows' own answers for one page and for the whole region agree, and a big region is known from its start.
    {
        rv::bridge::Space& win = rv::bridge::ProcessSpace();
        constexpr size_t kLot = size_t{64} << 20;
        auto* lot = static_cast<uint8_t*>(VirtualAlloc(nullptr, kLot, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        Region whole, page;
        const auto at = reinterpret_cast<uintptr_t>(lot);
        Check(lot && win.Query(at + kLot / 2, &whole) && whole.base == at && whole.size == kLot && whole.writable, "Windows: asked in the middle, a big region is told from its start");
        Check(!win.QueryPage(at + 0x5000, &page), "Windows: a page never touched is not in memory: cannot be told in a moment");
        lot[0x5000] = 1;
        Check(win.QueryPage(at + 0x5123, &page) && page.base == at + 0x5000 && page.committed && page.readable && page.writable && !page.executable, "... touched: readable and writable");
        DWORD was = 0;
        VirtualProtect(lot + 0x5000, 0x1000, PAGE_READONLY, &was);
        Check(win.QueryPage(at + 0x5123, &page) && page.readable && !page.writable, "... made read-only: told at once");
        VirtualProtect(lot + 0x5000, 0x1000, PAGE_READWRITE | PAGE_GUARD, &was);
        Check(!win.QueryPage(at + 0x5123, &page) || !page.readable, "... a guard page is never readable");
        VirtualFree(lot, 0, MEM_RELEASE);
        Check(!win.QueryPage(at + 0x5123, &page), "... freed: nothing");
        static const int kConstant = 7;
        volatile int touch = kConstant;
        (void)touch;
        Region code;
        const auto fn = reinterpret_cast<uintptr_t>(&ParseImage);
        Check(win.Query(fn, &code) && win.QueryPage(fn, &page) && page.executable && code.executable && page.writable == code.writable, "... code: executable, both say so");
        // Memory over it: the same bytes, from many threads at once, through an age.
        Memory real(&win, img);
        auto* heapAt = static_cast<uint8_t*>(VirtualAlloc(nullptr, kLot, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
        std::memset(heapAt, 0x5A, kLot);
        std::atomic<int> wrong{0};
        std::vector<std::thread> many;
        for (int t = 0; t < 8; ++t)
            many.emplace_back([&, t] {
                const uint64_t end = GetTickCount64() + 700;
                for (size_t i = 0; GetTickCount64() < end; ++i) {
                    uint32_t x = 0;
                    if (!real.Read(reinterpret_cast<uintptr_t>(heapAt) + (i * 4096 + 64 * t) % (kLot - 8), &x) || x != 0x5A5A5A5Au) ++wrong;
                }
            });
        for (auto& t : many) t.join();
        Check(wrong == 0, "... eight threads read it for 0.7 s, over its age: every byte right");
        VirtualFree(heapAt, 0, MEM_RELEASE);
    }

    // ---- Pointer chains: [slot] -> +0x08 -> +0x10, then the field.
    Chain ch;
    ch.start = slot;
    ch.off[0] = 0x08;
    ch.off[1] = 0x10;
    ch.steps = 2;
    ChainResult cr = m.Walk(ch);
    Check(cr.ok() && cr.value == heap + 0x800, "chain: walked to the object");
    Check(m.Read(static_cast<uintptr_t>(cr.value + 0x54), &f) && f == 1.0f, "chain: its field (written above)");
    space.Put<uint64_t>(heap + 0x410, 0);
    cr = m.Walk(ch);
    Check(!cr.ok() && cr.fail == ChainFail::Null && cr.failedStep == 2, "chain: a null at step 2, named");
    space.Put<uint64_t>(heap + 0x410, 0x1234567ull);  // not 8-aligned
    cr = m.Walk(ch);
    Check(!cr.ok() && cr.fail == ChainFail::NotAPointer && cr.failedStep == 2, "chain: a misaligned value is not a pointer");
    space.Put<uint64_t>(heap + 0x410, 0x3000000000ull);  // aligned, but unmapped
    ch.steps = 3;
    ch.off[2] = 0;
    cr = m.Walk(ch);
    Check(!cr.ok() && cr.fail == ChainFail::Unreadable && cr.failedStep == 3, "chain: an unmapped pointer fails at the next read");
    space.Put<uint64_t>(slot, 0);
    cr = m.Walk(ch);
    Check(!cr.ok() && cr.fail == ChainFail::Null && cr.failedStep == 0, "chain: a null singleton, step 0");
    Check(!PlausiblePointer(0x8000) && !PlausiblePointer(0xFFFF800000000000ull) && PlausiblePointer(0x2A000000000ull),
          "chain: plausible pointers");

    // ---- Vtable checks.
    Check(m.HasVtable(heap + 0x100, 0x1437D4200ull), "vtable: matches");
    Check(!m.HasVtable(heap + 0x100, 0x1438D7050ull), "vtable: another class, no");
    Check(!m.HasVtable(0x3000000000ull, 0x1437D4200ull) && !m.HasVtable(heap + 0x100, 0), "vtable: unmapped, or none asked");

    // ---- Before the bridge starts: no backend, nothing read or written.
    Memory none;
    Check(!none.Read(heap, &v) && !none.Write<uint64_t>(heap, 1), "no backend: nothing");

    // ---- The game is closing (common/Exiting.h): nothing read, nothing written, and said why.
    {
        uint64_t before = 0, after = 0;
        Check(m.Write<uint64_t>(heap + 0x700, 7) && m.Read(heap + 0x700, &before) && before == 7, "closing: written before it");
        rv::exiting::OnClose(1000);
        WriteVerdict why = WriteVerdict::Ok;
        Check(!m.Write<uint64_t>(heap + 0x700, 8, &why) && why == WriteVerdict::Closing, "closing: a write is refused");
        Check(std::strcmp(VerdictText(why), "the game is closing") == 0, "closing: and says why");
        Check(!m.Read(heap + 0x700, &after) && !m.HasVtable(heap + 0x100, 0x1437D4200ull), "closing: nothing is found either");
        rv::exiting::OnPresent(11500);
        rv::exiting::Tick(11600);  // the game went on presenting: it refused the close
        Check(m.Read(heap + 0x700, &after) && after == 7, "closing refused: read again, and the value is the one before");
        Check(m.Write<uint64_t>(heap + 0x700, 8, &why) && why == WriteVerdict::Ok, "closing refused: written again");
    }

    std::printf("%s\n", bridgetest::g_failures ? "FAILED" : "all passed");
    return bridgetest::g_failures ? 1 : 0;
}
