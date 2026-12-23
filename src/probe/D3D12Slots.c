// M2 step P1: vtable slots from the SDK's C interface tables (see D3D12Slots.h).
#define CINTERFACE
#define COBJMACROS
#include <stddef.h>
#include <windows.h>
#include <d3d12.h>

#include "probe/D3D12Slots.h"

#define RV_SLOT(iface, method) ((unsigned)(offsetof(iface##Vtbl, method) / sizeof(void*)))

const struct RvD3D12Slots rv_d3d12_slots = {
    RV_SLOT(ID3D12Device, CreateCommandQueue),
    RV_SLOT(ID3D12Device, CreateRenderTargetView),
    RV_SLOT(ID3D12Device, CreateDepthStencilView),
    RV_SLOT(ID3D12Device, CopyDescriptorsSimple),
    RV_SLOT(ID3D12Device, CreateCommittedResource),
    RV_SLOT(ID3D12Device, CreatePlacedResource),
    RV_SLOT(ID3D12Device4, CreateCommittedResource1),
    RV_SLOT(ID3D12Device8, CreateCommittedResource2),
    RV_SLOT(ID3D12Device8, CreatePlacedResource1),
    RV_SLOT(ID3D12Device10, CreateCommittedResource3),
    RV_SLOT(ID3D12Device10, CreatePlacedResource2),
    RV_SLOT(ID3D12CommandQueue, ExecuteCommandLists),
    RV_SLOT(ID3D12CommandQueue, Signal),
    RV_SLOT(ID3D12CommandQueue, Wait),
    RV_SLOT(ID3D12GraphicsCommandList, Reset),
    RV_SLOT(ID3D12GraphicsCommandList, DrawInstanced),
    RV_SLOT(ID3D12GraphicsCommandList, DrawIndexedInstanced),
    RV_SLOT(ID3D12GraphicsCommandList, Dispatch),
    RV_SLOT(ID3D12GraphicsCommandList, RSSetViewports),
    RV_SLOT(ID3D12GraphicsCommandList, ResourceBarrier),
    RV_SLOT(ID3D12GraphicsCommandList, SetGraphicsRootDescriptorTable),
    RV_SLOT(ID3D12GraphicsCommandList, SetGraphicsRoot32BitConstants),
    RV_SLOT(ID3D12GraphicsCommandList, SetComputeRootConstantBufferView),
    RV_SLOT(ID3D12GraphicsCommandList, SetGraphicsRootConstantBufferView),
    RV_SLOT(ID3D12GraphicsCommandList, OMSetRenderTargets),
    RV_SLOT(ID3D12GraphicsCommandList, ClearDepthStencilView),
    RV_SLOT(ID3D12GraphicsCommandList, ClearRenderTargetView),
    RV_SLOT(ID3D12GraphicsCommandList, BeginEvent),
    RV_SLOT(ID3D12GraphicsCommandList, ExecuteIndirect),
    RV_SLOT(ID3D12Device, CreateConstantBufferView),
    RV_SLOT(ID3D12Fence, GetCompletedValue),
    RV_SLOT(ID3D12Fence, SetEventOnCompletion),
    RV_SLOT(ID3D12Device, CreateDescriptorHeap),
    RV_SLOT(ID3D12Device, CopyDescriptors),
    RV_SLOT(ID3D12Device, CreateShaderResourceView),
    RV_SLOT(ID3D12Device, CreateUnorderedAccessView),
    RV_SLOT(ID3D12Device, CreateRootSignature),
    RV_SLOT(ID3D12Device, CreateGraphicsPipelineState),
    RV_SLOT(ID3D12Device, CreateComputePipelineState),
    RV_SLOT(ID3D12Device2, CreatePipelineState),
    RV_SLOT(ID3D12Device1, CreatePipelineLibrary),
    RV_SLOT(ID3D12PipelineLibrary, LoadGraphicsPipeline),
    RV_SLOT(ID3D12PipelineLibrary, LoadComputePipeline),
    RV_SLOT(ID3D12PipelineLibrary1, LoadPipeline),
};
