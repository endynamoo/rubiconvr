// See render/RootSignatures.h. Microsoft's documentation: D3D12CreateVersionedRootSignatureDeserializer and
// D3D12_DESCRIPTOR_RANGE1 (an appended range starts where the one before it ends).
#include "render/RootSignatures.h"

#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

namespace rv::rootsig {

bool Read(const void* blob, size_t bytes, nstereo::RootLayout* out) {
    out->params.clear();
    if (!blob || !bytes) return false;
    Microsoft::WRL::ComPtr<ID3D12VersionedRootSignatureDeserializer> reader;
    if (FAILED(D3D12CreateVersionedRootSignatureDeserializer(blob, bytes, IID_PPV_ARGS(&reader))) || !reader) return false;
    const D3D12_VERSIONED_ROOT_SIGNATURE_DESC* d = nullptr;
    if (FAILED(reader->GetRootSignatureDescAtVersion(D3D_ROOT_SIGNATURE_VERSION_1_1, &d)) || !d ||
        d->Version != D3D_ROOT_SIGNATURE_VERSION_1_1)
        return false;
    static_assert(D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND == nstereo::kToTheEnd);
    const D3D12_ROOT_SIGNATURE_DESC1& s = d->Desc_1_1;
    out->params.resize(s.NumParameters);
    for (UINT i = 0; i < s.NumParameters; ++i) {
        const D3D12_ROOT_PARAMETER1& p = s.pParameters[i];
        if (p.ParameterType != D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE) continue;
        nstereo::TableBuilder table(&out->params[i]);
        for (UINT r = 0; r < p.DescriptorTable.NumDescriptorRanges; ++r) {
            const D3D12_DESCRIPTOR_RANGE1& range = p.DescriptorTable.pDescriptorRanges[r];
            table.Range(range.RangeType == D3D12_DESCRIPTOR_RANGE_TYPE_CBV, range.NumDescriptors,
                        range.OffsetInDescriptorsFromTableStart);
        }
    }
    return true;
}

}  // namespace rv::rootsig
