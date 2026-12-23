// The PC's graphics cards from DXGI (CardWin.h).
#include "launcher/CardWin.h"

#include <windows.h>

#include <dxgi1_2.h>
#include <wrl/client.h>

namespace rv::card {

std::vector<Card> Cards() {
    using Microsoft::WRL::ComPtr;
    std::vector<Card> cards;
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return cards;
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT i = 0; i < 16 && factory->EnumAdapters1(i, adapter.ReleaseAndGetAddressOf()) == S_OK; ++i) {
        DXGI_ADAPTER_DESC1 d{};
        if (FAILED(adapter->GetDesc1(&d))) continue;
        d.Description[ARRAYSIZE(d.Description) - 1] = L'\0';
        cards.push_back({d.VendorId, d.Description, d.DedicatedVideoMemory, (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0});
    }
    return cards;
}

}  // namespace rv::card
