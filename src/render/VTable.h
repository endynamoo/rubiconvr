#pragma once

// Copied from Genkō: Fallen Tsushima (endynamoo/tsushimavr, MIT, same author),
// src/platform/VTable.h at commit 088f0ed6b (namespace renamed). Used only on vtables that live in
// system DLLs (dxgi.dll): never on anything inside the game's executable (Arxan, docs/RESEARCH-AC6.md 2).

#include <windows.h>

namespace rv {

// Replaces one slot of a COM vtable in place (the vtable is shared by all
// instances of the class) and remembers the original pointer.
class VTablePatch {
public:
    VTablePatch() = default;
    ~VTablePatch() { Remove(); }

    VTablePatch(const VTablePatch&) = delete;
    VTablePatch& operator=(const VTablePatch&) = delete;

    bool Install(void** vtable, size_t index, void* detour) {
        if (!vtable || slot_) {
            return false;
        }
        slot_ = &vtable[index];
        DWORD oldProtect = 0;
        if (!VirtualProtect(slot_, sizeof(void*), PAGE_READWRITE, &oldProtect)) {
            slot_ = nullptr;
            return false;
        }
        original_ = *slot_;
        *slot_ = detour;
        DWORD ignored = 0;
        VirtualProtect(slot_, sizeof(void*), oldProtect, &ignored);
        return true;
    }

    void Remove() {
        if (!slot_) {
            return;
        }
        DWORD oldProtect = 0;
        if (VirtualProtect(slot_, sizeof(void*), PAGE_READWRITE, &oldProtect)) {
            *slot_ = original_;
            DWORD ignored = 0;
            VirtualProtect(slot_, sizeof(void*), oldProtect, &ignored);
        }
        slot_ = nullptr;
        original_ = nullptr;
    }

    void* original() const { return original_; }
    bool installed() const { return slot_ != nullptr; }

private:
    void** slot_ = nullptr;
    void* original_ = nullptr;
};

}  // namespace rv
