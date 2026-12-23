// The DLSS add-on from the mod's side (upscale/DlssLoad.h). Written new for Rubicon Eyes; no NVIDIA code here.
#include "upscale/DlssLoad.h"

#include "common/Guarded.h"
#include "common/Log.h"
#include "common/NoPaths.h"

namespace rv::upscale::dlss {
namespace {

// NGX names folders in its lines, and a folder may hold the player's name.
void __cdecl OnLine(const char* text) {
    if (text) Log("%s", NoPaths(text).c_str());
}

}  // namespace

template <class Call>
bool Addon::Safely(const char* what, Call&& call) {
    if (!table_ || dead_) return false;
    DWORD code = 0;
    const Threw threw = Guarded(call, &code);
    if (threw == Threw::No) return true;
    if (threw == Threw::Fault) dead_ = true;
    Log("dlss: %s threw %s (0x%08lX)%s", what, ThrewText(threw), code, dead_ ? ": nothing of it is called again in this run" : "");
    return false;
}

bool Addon::Check(const std::wstring& dir, const char* sha256, const DllInfo& mod) {
    DllRule rule;
    rule.sha256 = sha256 ? sha256 : "";
    rule.any = rule.sha256.empty();  // a build of our own that was not told the add-on's hash: the version still has to fit
    checked_ = dll_.Check(dir, kAddonFile, rule);
    why_ = dll_.Why();
    if (!dll_.Missing() && dll_.Info().Version() != mod.Version()) {
        why_ = "rubiconvr_dlss.dll is of version " + dll_.Info().Version() + ", the mod of " + mod.Version() + ": fetch DLSS again in the launcher";
        dll_.LetGo();
        checked_ = false;
    }
    return checked_;
}

bool Addon::Open() {
    if (table_) return true;
    if (!checked_) return false;
    bool loaded = false;
    DWORD code = 0;
    if (Guarded([&] { loaded = dll_.Load(false); }, &code) != Threw::No) {
        why_ = "rubiconvr_dlss.dll crashed while it was loaded";
        checked_ = false;
        return false;
    }
    if (!loaded) {
        why_ = "rubiconvr_dlss.dll: " + dll_.Why();
        checked_ = false;
        return false;
    }
    const AddonTable* table = nullptr;
    if (const auto get = reinterpret_cast<AddonExport>(GetProcAddress(dll_.Module(), kAddonExport)))
        if (Guarded([&] { table = get(kAddonVersion); }, &code) != Threw::No) table = nullptr;
    if (!table || table->version != kAddonVersion || table->size != sizeof(AddonTable)) {
        why_ = "rubiconvr_dlss.dll does not fit this mod: fetch DLSS again in the launcher";
        dll_.Free();
        checked_ = false;
        return false;
    }
    table_ = table;
    Safely("its log", [&] { table_->log(&OnLine); });
    return true;
}

Requirements Addon::Ask(IDXGIAdapter* adapter, const Place& place) {
    Requirements out;
    AddonRequirements r{};
    const AddonPlace p{place.dll.c_str(), place.data.c_str()};
    if (!Safely("asking what it needs", [&] { table_->ask(adapter, &p, &r); })) {
        out.result = kNgxThrew;
        return out;
    }
    r.leastSystem[sizeof(r.leastSystem) - 1] = 0;
    out.result = r.result;
    out.support = r.support;
    out.leastSystem = r.leastSystem;
    return out;
}

uint32_t Addon::Start(ID3D12Device* device, const Place& place) {
    uint32_t r = kNgxThrew;
    const AddonPlace p{place.dll.c_str(), place.data.c_str()};
    return Safely("its start", [&] { r = table_->start(device, &p); }) ? r : kNgxThrew;
}

Capabilities Addon::Look() {
    Capabilities c;
    if (!Safely("asking what the card can", [&] { table_->look(&c); })) {
        c = {};
        c.result = kNgxThrew;
    }
    return c;
}

Range Addon::Sizes(Size out, uint32_t quality) {
    Range r;
    if (!Safely("asking for its sizes", [&] { table_->sizes(out, quality, &r); })) {
        r = {};
        r.result = kNgxThrew;
    }
    return r;
}

uint32_t Addon::Create(ID3D12GraphicsCommandList* list, const Feature& feature, void** handle) {
    uint32_t r = kNgxThrew;
    *handle = nullptr;
    if (Safely("making a feature", [&] { r = table_->create(list, &feature, handle); })) return r;
    *handle = nullptr;
    return kNgxThrew;
}

uint32_t Addon::Evaluate(ID3D12GraphicsCommandList* list, void* handle, const Frame& frame) {
    uint32_t r = kNgxThrew;
    return Safely("drawing", [&] { r = table_->evaluate(list, handle, &frame); }) ? r : kNgxThrew;
}

uint32_t Addon::Release(void* handle) {
    uint32_t r = kNgxThrew;
    return Safely("releasing a feature", [&] { r = table_->release(handle); }) ? r : kNgxThrew;
}

uint64_t Addon::Memory() {
    uint64_t r = 0;
    return Safely("asking for its memory", [&] { r = table_->memory(); }) ? r : 0;
}

void Addon::Stop(ID3D12Device* device) {
    Safely("its end", [&] { table_->stop(device); });
}

}  // namespace rv::upscale::dlss
