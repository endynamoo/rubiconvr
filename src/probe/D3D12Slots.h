#pragma once

// M2 step P1: the vtable slots of the D3D12 methods the probe hooks, computed by the compiler from
// the Windows SDK's own C interface tables (D3D12Slots.c: offsetof(ID3D12...Vtbl, Method)), so no
// slot number is typed by hand. ns_slots_selftest checks them against the documented order.

#ifdef __cplusplus
extern "C" {
#endif

struct RvD3D12Slots {
    // ID3D12Device (and its later versions: one table)
    unsigned deviceCreateCommandQueue;
    unsigned deviceCreateRenderTargetView;
    unsigned deviceCreateDepthStencilView;
    unsigned deviceCopyDescriptorsSimple;
    unsigned deviceCreateCommittedResource;
    unsigned deviceCreatePlacedResource;
    unsigned device4CreateCommittedResource1;
    unsigned device8CreateCommittedResource2;
    unsigned device8CreatePlacedResource1;
    unsigned device10CreateCommittedResource3;
    unsigned device10CreatePlacedResource2;
    // ID3D12CommandQueue
    unsigned queueExecuteCommandLists;
    unsigned queueSignal;
    unsigned queueWait;
    // ID3D12GraphicsCommandList
    unsigned listReset;
    unsigned listDrawInstanced;
    unsigned listDrawIndexedInstanced;
    unsigned listDispatch;
    unsigned listRSSetViewports;
    unsigned listResourceBarrier;
    unsigned listSetGraphicsRootDescriptorTable;
    unsigned listSetGraphicsRoot32BitConstants;
    unsigned listSetComputeRootConstantBufferView;
    unsigned listSetGraphicsRootConstantBufferView;
    unsigned listOMSetRenderTargets;
    unsigned listClearDepthStencilView;
    unsigned listClearRenderTargetView;
    unsigned listBeginEvent;
    unsigned listExecuteIndirect;
    // Native stereo step 1 (the view-constant search): the CBVs the game makes
    unsigned deviceCreateConstantBufferView;
    // Native stereo: which fences the CPU watches (ID3D12Fence)
    unsigned fenceGetCompletedValue;
    unsigned fenceSetEventOnCompletion;
    // Native stereo: descriptor tables resolved to constant buffers
    unsigned deviceCreateDescriptorHeap;
    unsigned deviceCopyDescriptors;
    // The AC's bone palettes: descriptor tables resolved to buffers a shader reads or writes (render/Palette.h)
    unsigned deviceCreateShaderResourceView;
    unsigned deviceCreateUnorderedAccessView;
    // Native stereo: which descriptors of a table are constant buffers (render/RootSignatures.h)
    unsigned deviceCreateRootSignature;
    // Pipelines made while playing (render/ShaderWatch.h)
    unsigned deviceCreateGraphicsPipelineState;
    unsigned deviceCreateComputePipelineState;
    unsigned device2CreatePipelineState;
    // The same out of a library (effect/PipelineBook.h)
    unsigned device1CreatePipelineLibrary;
    unsigned libraryLoadGraphicsPipeline;
    unsigned libraryLoadComputePipeline;
    unsigned library1LoadPipeline;
};

extern const struct RvD3D12Slots rv_d3d12_slots;

#ifdef __cplusplus
}
#endif
