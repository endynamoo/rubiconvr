// The game bridge's real memory backend (bridge/Memory.h): VirtualQuery for the page's protection and
// copies under __try. It never calls VirtualProtect: a page that is not writable is refused.
#include "bridge/Memory.h"

#include <windows.h>

#include <psapi.h>

namespace rv::bridge {
namespace {

// No C++ objects in these two: __try needs a frame without unwinding.
bool CopyGuarded(void* dst, const void* src, size_t n) {
    __try {
        std::memcpy(dst, src, n);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

bool SwapGuarded(volatile long* at, uint32_t was, uint32_t now, uint32_t* seen) {
    __try {
        *seen = static_cast<uint32_t>(InterlockedCompareExchange(at, static_cast<long>(now), static_cast<long>(was)));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

bool SwapGuarded64(volatile long long* at, uint64_t was, uint64_t now, uint64_t* seen) {
    __try {
        *seen = static_cast<uint64_t>(InterlockedCompareExchange64(at, static_cast<long long>(now), static_cast<long long>(was)));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

class WinSpace final : public Space {
public:
    bool Query(uintptr_t address, Region* out) override {
        MEMORY_BASIC_INFORMATION mbi{};
        if (!VirtualQuery(reinterpret_cast<const void*>(address), &mbi, sizeof(mbi))) return false;
        // The answer begins at the address asked for. Of a big one the whole is wanted, or each lower address asks for it again.
        if (mbi.State == MEM_COMMIT && mbi.RegionSize >= RegionCache::kBig && mbi.AllocationBase < mbi.BaseAddress) {
            MEMORY_BASIC_INFORMATION all{};
            if (VirtualQuery(mbi.AllocationBase, &all, sizeof(all)) && all.State == mbi.State && all.Protect == mbi.Protect &&
                static_cast<uint8_t*>(all.BaseAddress) + all.RegionSize > reinterpret_cast<uint8_t*>(address))
                mbi = all;
        }
        *out = Told(reinterpret_cast<uintptr_t>(mbi.BaseAddress), mbi.RegionSize, mbi.State == MEM_COMMIT, mbi.Protect);
        return true;
    }
    bool QueryPage(uintptr_t address, Region* out) override {
        PSAPI_WORKING_SET_EX_INFORMATION page{};
        page.VirtualAddress = reinterpret_cast<void*>(address);
        if (!K32QueryWorkingSetEx(GetCurrentProcess(), &page, sizeof(page)) || !page.VirtualAttributes.Valid) return false;
        *out = Told(address & ~uintptr_t{0xFFF}, 0x1000, true, static_cast<DWORD>(page.VirtualAttributes.Win32Protection));
        return true;
    }
    static Region Told(uintptr_t base, size_t size, bool committed, DWORD p) {
        Region r;
        r.base = base;
        r.size = size;
        r.committed = committed;
        const bool blocked = (p & (PAGE_GUARD | PAGE_NOACCESS)) != 0 || !r.committed;
        const DWORD b = p & 0xFF;
        r.readable = !blocked && (b & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                                       PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
        r.writable = !blocked && (b & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE |
                                       PAGE_EXECUTE_WRITECOPY)) != 0;
        r.executable = (b & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
        return r;
    }
    bool RawRead(uintptr_t address, void* dst, size_t n) override {
        return CopyGuarded(dst, reinterpret_cast<const void*>(address), n);
    }
    bool RawWrite(uintptr_t address, const void* src, size_t n) override {
        return CopyGuarded(reinterpret_cast<void*>(address), src, n);
    }
    bool RawSwap32(uintptr_t address, uint32_t was, uint32_t now, uint32_t* seen) override {
        return SwapGuarded(reinterpret_cast<volatile long*>(address), was, now, seen);
    }
    bool RawSwap64(uintptr_t address, uint64_t was, uint64_t now, uint64_t* seen) override {
        return SwapGuarded64(reinterpret_cast<volatile long long*>(address), was, now, seen);
    }
    uint64_t NowMs() override { return GetTickCount64(); }
};

WinSpace g_space;
Memory g_memory;

}  // namespace

Memory& Mem() { return g_memory; }
Space& ProcessSpace() { return g_space; }

// Bridge.cpp sets the process's memory once it has the exe's layout.
void SetProcessImage(const ImageLayout& image) { g_memory.Reset(&g_space, image); }

}  // namespace rv::bridge
