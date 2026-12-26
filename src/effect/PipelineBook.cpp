// The game's pipelines, told apart: see effect/PipelineBook.h. Written for this mod. The stream's layout is Microsoft's documentation
// (D3D12_PIPELINE_STATE_STREAM_DESC: each part its type, then its own struct, both aligned as a pointer).
#include "effect/PipelineBook.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <unordered_map>

namespace rv::effect::book {
namespace {

std::atomic<bool> g_wanted{false};
SRWLOCK g_lock = SRWLOCK_INIT;
std::unordered_map<uint64_t, Page> g_pages;

// A shader's container: "DXBC", then 16 bytes of digest.
uint64_t Digest(const D3D12_SHADER_BYTECODE& c) {
    uint64_t d = 0;
    if (c.pShaderBytecode && c.BytecodeLength >= 20) std::memcpy(&d, static_cast<const uint8_t*>(c.pShaderBytecode) + 4, 8);
    return d;
}
void Take(Page* p, const D3D12_BLEND_DESC& b) {
    const D3D12_RENDER_TARGET_BLEND_DESC& r = b.RenderTarget[0];
    p->blend = r.BlendEnable ? 1 : 0;
    p->src = static_cast<uint8_t>(r.SrcBlend);
    p->dst = static_cast<uint8_t>(r.DestBlend);
    p->op = static_cast<uint8_t>(r.BlendOp);
    p->srcA = static_cast<uint8_t>(r.SrcBlendAlpha);
    p->dstA = static_cast<uint8_t>(r.DestBlendAlpha);
    p->mask = r.RenderTargetWriteMask;
}
template <class D> void TakeDepth(Page* p, const D& d) {
    p->depth = d.DepthEnable ? 1 : 0;
    p->depthWrite = d.DepthWriteMask == D3D12_DEPTH_WRITE_MASK_ALL ? 1 : 0;
    p->depthFunc = static_cast<uint8_t>(d.DepthFunc);
}
void Take(Page* p, const D3D12_INPUT_LAYOUT_DESC& l) {
    p->elements = static_cast<uint8_t>(std::min<UINT>(l.NumElements, 255));
    for (UINT i = 0; l.pInputElementDescs && i < std::min<UINT>(l.NumElements, 16); ++i) {
        const D3D12_INPUT_ELEMENT_DESC& e = l.pInputElementDescs[i];
        Page::Element& o = p->element[i];
        strncpy_s(o.name, e.SemanticName ? e.SemanticName : "", _TRUNCATE);
        o.index = static_cast<uint8_t>(e.SemanticIndex);
        o.slot = static_cast<uint8_t>(e.InputSlot);
        o.perInstance = e.InputSlotClass == D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA;
        o.offset = static_cast<uint16_t>(e.AlignedByteOffset);
        o.format = e.Format;
    }
}
void Take(Page* p, const D3D12_SHADER_BYTECODE& c, bool pixel) {
    (pixel ? p->ps : p->vs) = Digest(c);
    (pixel ? p->psBytes : p->vsBytes) = static_cast<uint32_t>(c.BytecodeLength);
}
void Put(Page p, void* pso) {
    if (!pso) return;
    p.pso = reinterpret_cast<uint64_t>(pso);
    AcquireSRWLockExclusive(&g_lock);
    g_pages[p.pso] = p;
    ReleaseSRWLockExclusive(&g_lock);
}

// A part of the stream: its type, then T.
template <class T> const T* Part(const uint8_t* base, size_t bytes, size_t* at) {
    const size_t inner = (sizeof(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE) + alignof(T) - 1) & ~(alignof(T) - 1);
    const size_t end = *at + inner + sizeof(T);
    if (end > bytes) return nullptr;
    const T* t = reinterpret_cast<const T*>(base + *at + inner);
    *at = (end + sizeof(void*) - 1) & ~(sizeof(void*) - 1);
    return t;
}

}  // namespace

void SetWanted(bool on) { g_wanted.store(on, std::memory_order_release); }
bool Wanted() { return g_wanted.load(std::memory_order_acquire); }

bool ReadStream(const void* stream, size_t bytes, Page* out) {
    const auto* b = static_cast<const uint8_t*>(stream);
    size_t at = 0;
    while (at + sizeof(D3D12_PIPELINE_STATE_SUBOBJECT_TYPE) <= bytes) {
        D3D12_PIPELINE_STATE_SUBOBJECT_TYPE type;
        std::memcpy(&type, b + at, sizeof(type));
        bool ok = true;
        switch (type) {
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_ROOT_SIGNATURE:
                if (auto* p = Part<ID3D12RootSignature*>(b, bytes, &at)) out->rootSig = reinterpret_cast<uint64_t>(*p); else ok = false;
                break;
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_VS:
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_MS:
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_CS:
                if (auto* p = Part<D3D12_SHADER_BYTECODE>(b, bytes, &at)) {
                    if (!p->BytecodeLength) break;  // a stream may carry the parts it does not use, empty
                    Take(out, *p, false);
                    if (type == D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_CS) out->compute = 1;
                    if (type == D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_MS) out->mesh = 1;
                } else ok = false;
                break;
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PS:
                if (auto* p = Part<D3D12_SHADER_BYTECODE>(b, bytes, &at)) Take(out, *p, true); else ok = false;
                break;
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_GS:
                if (auto* p = Part<D3D12_SHADER_BYTECODE>(b, bytes, &at)) out->geometry = p->BytecodeLength != 0; else ok = false;
                break;
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DS:
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_HS:
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_AS: ok = Part<D3D12_SHADER_BYTECODE>(b, bytes, &at) != nullptr; break;
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_STREAM_OUTPUT: ok = Part<D3D12_STREAM_OUTPUT_DESC>(b, bytes, &at) != nullptr; break;
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_BLEND:
                if (auto* p = Part<D3D12_BLEND_DESC>(b, bytes, &at)) Take(out, *p); else ok = false;
                break;
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_MASK: ok = Part<UINT>(b, bytes, &at) != nullptr; break;
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RASTERIZER:
                if (auto* p = Part<D3D12_RASTERIZER_DESC>(b, bytes, &at)) out->cull = static_cast<uint8_t>(p->CullMode); else ok = false;
                break;
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL:
                if (auto* p = Part<D3D12_DEPTH_STENCIL_DESC>(b, bytes, &at)) TakeDepth(out, *p); else ok = false;
                break;
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL1:
                if (auto* p = Part<D3D12_DEPTH_STENCIL_DESC1>(b, bytes, &at)) TakeDepth(out, *p); else ok = false;
                break;
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_INPUT_LAYOUT:
                if (auto* p = Part<D3D12_INPUT_LAYOUT_DESC>(b, bytes, &at)) Take(out, *p); else ok = false;
                break;
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_IB_STRIP_CUT_VALUE: ok = Part<D3D12_INDEX_BUFFER_STRIP_CUT_VALUE>(b, bytes, &at) != nullptr; break;
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_PRIMITIVE_TOPOLOGY:
                if (auto* p = Part<D3D12_PRIMITIVE_TOPOLOGY_TYPE>(b, bytes, &at)) out->topology = static_cast<uint8_t>(*p); else ok = false;
                break;
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_RENDER_TARGET_FORMATS:
                if (auto* p = Part<D3D12_RT_FORMAT_ARRAY>(b, bytes, &at)) {
                    out->targets = static_cast<uint8_t>(p->NumRenderTargets);
                    out->rtv = p->RTFormats[0];
                } else ok = false;
                break;
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_DEPTH_STENCIL_FORMAT:
                if (auto* p = Part<DXGI_FORMAT>(b, bytes, &at)) out->dsv = *p; else ok = false;
                break;
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_SAMPLE_DESC: ok = Part<DXGI_SAMPLE_DESC>(b, bytes, &at) != nullptr; break;
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_NODE_MASK: ok = Part<UINT>(b, bytes, &at) != nullptr; break;
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_CACHED_PSO: ok = Part<D3D12_CACHED_PIPELINE_STATE>(b, bytes, &at) != nullptr; break;
            case D3D12_PIPELINE_STATE_SUBOBJECT_TYPE_FLAGS: ok = Part<D3D12_PIPELINE_STATE_FLAGS>(b, bytes, &at) != nullptr; break;
            default: return false;  // a newer part: its size is not known here
        }
        if (!ok) return false;
    }
    return true;
}

void Made(const D3D12_GRAPHICS_PIPELINE_STATE_DESC* d, void* pso) {
    if (!d || !Wanted()) return;
    Page p;
    p.rootSig = reinterpret_cast<uint64_t>(d->pRootSignature);
    Take(&p, d->VS, false);
    Take(&p, d->PS, true);
    p.geometry = d->GS.BytecodeLength != 0;
    Take(&p, d->BlendState);
    TakeDepth(&p, d->DepthStencilState);
    Take(&p, d->InputLayout);
    p.cull = static_cast<uint8_t>(d->RasterizerState.CullMode);
    p.topology = static_cast<uint8_t>(d->PrimitiveTopologyType);
    p.targets = static_cast<uint8_t>(d->NumRenderTargets);
    p.rtv = d->RTVFormats[0];
    p.dsv = d->DSVFormat;
    Put(p, pso);
}
void Made(const D3D12_COMPUTE_PIPELINE_STATE_DESC* d, void* pso) {
    if (!d || !Wanted()) return;
    Page p;
    p.rootSig = reinterpret_cast<uint64_t>(d->pRootSignature);
    p.compute = 1;
    Take(&p, d->CS, false);
    Put(p, pso);
}
void Made(const D3D12_PIPELINE_STATE_STREAM_DESC* d, void* pso) {
    if (!d || !Wanted()) return;
    Page p;
    ReadStream(d->pPipelineStateSubobjectStream, d->SizeInBytes, &p);
    Put(p, pso);
}

bool Find(uint64_t pso, Page* out) {
    AcquireSRWLockShared(&g_lock);
    const auto it = g_pages.find(pso);
    const bool there = it != g_pages.end();
    if (there) *out = it->second;
    ReleaseSRWLockShared(&g_lock);
    return there;
}
size_t Pages() {
    AcquireSRWLockShared(&g_lock);
    const size_t n = g_pages.size();
    ReleaseSRWLockShared(&g_lock);
    return n;
}

const char* BlendText(uint8_t b) {
    switch (b) {
        case D3D12_BLEND_ZERO: return "0";
        case D3D12_BLEND_ONE: return "1";
        case D3D12_BLEND_SRC_COLOR: return "src";
        case D3D12_BLEND_INV_SRC_COLOR: return "1-src";
        case D3D12_BLEND_SRC_ALPHA: return "srcA";
        case D3D12_BLEND_INV_SRC_ALPHA: return "1-srcA";
        case D3D12_BLEND_DEST_ALPHA: return "dstA";
        case D3D12_BLEND_INV_DEST_ALPHA: return "1-dstA";
        case D3D12_BLEND_DEST_COLOR: return "dst";
        case D3D12_BLEND_INV_DEST_COLOR: return "1-dst";
        case D3D12_BLEND_BLEND_FACTOR: return "factor";
        case D3D12_BLEND_INV_BLEND_FACTOR: return "1-factor";
        case D3D12_BLEND_SRC1_COLOR: return "src1";
        case D3D12_BLEND_INV_SRC1_COLOR: return "1-src1";
        default: return "?";
    }
}

}  // namespace rv::effect::book
