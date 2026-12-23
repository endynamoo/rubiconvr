#pragma once

// The add-on from the mod's side (upscale/DlssAddon.h): its file checked and loaded, its table behind upscale/DlssApi.h, every call guarded
// (common/Guarded.h): NVIDIA's library, or whatever another version of it does, must not end the game. After a fault nothing of it is called
// again in this run.
//
// Threads: Check on the mod's thread (slow: it reads the file), the rest on the XR thread.

#include <string>

#include "upscale/CheckedDll.h"
#include "upscale/DlssAddon.h"

namespace rv::upscale::dlss {

class Addon final : public Api {
public:
    // <dir>\rubiconvr_dlss.dll: is it there, is it of the mod's own version (`mod`: the mod's version block; the launcher fetches the two together,
    // but files can be copied by hand), and the very one of this release (`sha256`, "" in a build that was not told)? Not loaded.
    bool Check(const std::wstring& dir, const char* sha256, const DllInfo& mod);
    // Loads it and takes its table. False: Why() says it (another version, it did not load, it threw).
    bool Open();
    bool Opened() const { return table_ != nullptr; }
    bool Missing() const { return dll_.Missing() || (!checked_ && why_.empty()); }  // no such file, or not looked for
    const std::string& Why() const { return why_; }
    const DllInfo& Info() const { return dll_.Info(); }

    Requirements Ask(IDXGIAdapter* adapter, const Place& place) override;
    uint32_t Start(ID3D12Device* device, const Place& place) override;
    Capabilities Look() override;
    Range Sizes(Size out, uint32_t quality) override;
    uint32_t Create(ID3D12GraphicsCommandList* list, const Feature& feature, void** handle) override;
    uint32_t Evaluate(ID3D12GraphicsCommandList* list, void* handle, const Frame& frame) override;
    uint32_t Release(void* handle) override;
    uint64_t Memory() override;
    void Stop(ID3D12Device* device) override;

private:
    template <class Call>
    bool Safely(const char* what, Call&& call);

    CheckedDll dll_;
    const AddonTable* table_ = nullptr;
    bool checked_ = false;
    bool dead_ = false;  // it faulted
    std::string why_;
};

}  // namespace rv::upscale::dlss
