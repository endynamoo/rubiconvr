// M2 P1: the D3D12 vtable slots the probe hooks (src/probe/D3D12Slots.c, from the SDK's C tables),
// against the documented method order (Device5 adds 8 methods, CreateStateObject among them). Run:
//   build\bin\ns_slots_selftest.exe
#include <cstdio>

#include "probe/D3D12Slots.h"

namespace {
int g_failures = 0;
void Check(unsigned got, unsigned want, const char* what) {
    const bool ok = got == want;
    std::printf("%s: %s = %u (expected %u)\n", ok ? "ok  " : "FAIL", what, got, want);
    if (!ok) ++g_failures;
}
}  // namespace

int main() {
    const auto& s = rv_d3d12_slots;
    Check(s.deviceCreateCommandQueue, 8, "ID3D12Device::CreateCommandQueue");
    Check(s.deviceCreateRenderTargetView, 20, "ID3D12Device::CreateRenderTargetView");
    Check(s.deviceCreateDepthStencilView, 21, "ID3D12Device::CreateDepthStencilView");
    Check(s.deviceCopyDescriptorsSimple, 24, "ID3D12Device::CopyDescriptorsSimple");
    Check(s.deviceCreateCommittedResource, 27, "ID3D12Device::CreateCommittedResource");
    Check(s.deviceCreatePlacedResource, 29, "ID3D12Device::CreatePlacedResource");
    Check(s.device4CreateCommittedResource1, 53, "ID3D12Device4::CreateCommittedResource1");
    Check(s.device8CreateCommittedResource2, 69, "ID3D12Device8::CreateCommittedResource2");
    Check(s.device8CreatePlacedResource1, 70, "ID3D12Device8::CreatePlacedResource1");
    Check(s.device10CreateCommittedResource3, 76, "ID3D12Device10::CreateCommittedResource3");
    Check(s.device10CreatePlacedResource2, 77, "ID3D12Device10::CreatePlacedResource2");
    Check(s.queueExecuteCommandLists, 10, "ID3D12CommandQueue::ExecuteCommandLists");
    Check(s.queueSignal, 14, "ID3D12CommandQueue::Signal");
    Check(s.queueWait, 15, "ID3D12CommandQueue::Wait");
    Check(s.listReset, 10, "List::Reset");
    Check(s.listDrawInstanced, 12, "List::DrawInstanced");
    Check(s.listDrawIndexedInstanced, 13, "List::DrawIndexedInstanced");
    Check(s.listDispatch, 14, "List::Dispatch");
    Check(s.listRSSetViewports, 21, "List::RSSetViewports");
    Check(s.listResourceBarrier, 26, "List::ResourceBarrier");
    Check(s.listSetGraphicsRootDescriptorTable, 32, "List::SetGraphicsRootDescriptorTable");
    Check(s.listSetGraphicsRoot32BitConstants, 36, "List::SetGraphicsRoot32BitConstants");
    Check(s.listSetComputeRootConstantBufferView, 37, "List::SetComputeRootConstantBufferView");
    Check(s.listSetGraphicsRootConstantBufferView, 38, "List::SetGraphicsRootConstantBufferView");
    Check(s.listOMSetRenderTargets, 46, "List::OMSetRenderTargets");
    Check(s.listClearDepthStencilView, 47, "List::ClearDepthStencilView");
    Check(s.listClearRenderTargetView, 48, "List::ClearRenderTargetView");
    Check(s.listBeginEvent, 57, "List::BeginEvent");
    Check(s.listExecuteIndirect, 59, "List::ExecuteIndirect");
    Check(s.deviceCreateConstantBufferView, 17, "ID3D12Device::CreateConstantBufferView");
    Check(s.fenceGetCompletedValue, 8, "ID3D12Fence::GetCompletedValue");
    Check(s.fenceSetEventOnCompletion, 9, "ID3D12Fence::SetEventOnCompletion");
    Check(s.deviceCreateDescriptorHeap, 14, "ID3D12Device::CreateDescriptorHeap");
    Check(s.deviceCopyDescriptors, 23, "ID3D12Device::CopyDescriptors");
    Check(s.deviceCreateShaderResourceView, 18, "ID3D12Device::CreateShaderResourceView");
    Check(s.deviceCreateUnorderedAccessView, 19, "ID3D12Device::CreateUnorderedAccessView");
    Check(s.deviceCreateRootSignature, 16, "ID3D12Device::CreateRootSignature");
    Check(s.deviceCreateGraphicsPipelineState, 10, "ID3D12Device::CreateGraphicsPipelineState");
    Check(s.deviceCreateComputePipelineState, 11, "ID3D12Device::CreateComputePipelineState");
    Check(s.device2CreatePipelineState, 47, "ID3D12Device2::CreatePipelineState");
    Check(s.device1CreatePipelineLibrary, 44, "ID3D12Device1::CreatePipelineLibrary");
    Check(s.libraryLoadGraphicsPipeline, 9, "ID3D12PipelineLibrary::LoadGraphicsPipeline");
    Check(s.libraryLoadComputePipeline, 10, "ID3D12PipelineLibrary::LoadComputePipeline");
    Check(s.library1LoadPipeline, 13, "ID3D12PipelineLibrary1::LoadPipeline");
    std::printf("ns_slots_selftest: %d failure(s)\n", g_failures);
    return g_failures == 0 ? 0 : 1;
}
