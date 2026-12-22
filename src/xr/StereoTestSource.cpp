#include "xr/StereoTestSource.h"

#include <windows.h>
#include <d3d12.h>
#include <wrl/client.h>

#include <cmath>
#include <vector>

#include "common/Log.h"
#include "xr/PanelFollow.h"
#include "xr/StereoKeying.h"

namespace rv::stereo {
namespace {

using Microsoft::WRL::ComPtr;

// Three pairs in flight. The pattern is drawn and copied on the same (XR) queue, in order, so a slot
// drawn again is never still being read: the ring needs no fence wait.
constexpr int kSlots = 3;
constexpr int64_t kFallbackFormat = 28;  // DXGI_FORMAT_R8G8B8A8_UNORM, before the game's image is known

class TestPatternSource final : public EyeSource {
public:
    explicit TestPatternSource(bool fixed) : fixed_(fixed) {}

    const char* Name() const override { return "test pattern"; }

    // The wall is a floating panel (xr/PanelFollow.h), as M1's screen: placed 2 m in front of the head
    // when the pattern starts and on recentre, then turned more than 30 deg away for 0.5 s it glides
    // round in front (2026-12-21: the owner found it behind them). rubiconvr_screen_fixed.txt: it stays.
    void Recentre() override { wall_.follow.Recentre(); }

    void Request(const EyeFrameRequest& req, const GpuContext& gpu) override {
        if (!gpu.device || !gpu.list || !req.width || !req.height || !req.frameId) return;
        const int64_t format = req.format ? req.format : kFallbackFormat;
        if (!Ensure(gpu.device, req.width, req.height, format)) return;
        if (!FollowWall(req)) return;  // looking straight up or down before it was placed: wait for a heading
        const panel::PanelPose a = wall_.follow.Anchor();
        const Pose anchor{{a.qx, a.qy, a.qz, a.qw}, {a.px, a.py, a.pz}};
        const int slot = static_cast<int>(req.frameId % kSlots);
        ID3D12GraphicsCommandList* list = gpu.list;
        D3D12_RESOURCE_BARRIER b[2]{};
        for (int e = 0; e < 2; ++e) {
            b[e].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b[e].Transition.pResource = tex_[slot][e].Get();
            b[e].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            b[e].Transition.StateBefore = D3D12_RESOURCE_STATE_COMMON;
            b[e].Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        }
        list->ResourceBarrier(2, b);
        const float background[4] = {0.06f, 0.07f, 0.10f, 1.0f};
        const float white[4] = {0.9f, 0.9f, 0.9f, 1.0f};
        const float yellow[4] = {1.0f, 0.85f, 0.1f, 1.0f};
        const float red[4] = {1.0f, 0.1f, 0.1f, 1.0f};
        const float blue[4] = {0.15f, 0.35f, 1.0f, 1.0f};
        for (int e = 0; e < 2; ++e) {
            const D3D12_CPU_DESCRIPTOR_HANDLE rtv = Rtv(slot, e);
            list->ClearRenderTargetView(rtv, background, 0, nullptr);
            const std::vector<PatternRect> rects = TestPattern(req.eye[e], e, width_, height_, anchor);
            std::vector<D3D12_RECT> dots, big, marker;
            for (const PatternRect& pr : rects) {
                const D3D12_RECT r{pr.r.left, pr.r.top, pr.r.right, pr.r.bottom};
                (pr.colour == PatternColour::Dot ? dots : pr.colour == PatternColour::BigDot ? big : marker).push_back(r);
            }
            if (!dots.empty()) list->ClearRenderTargetView(rtv, white, static_cast<UINT>(dots.size()), dots.data());
            if (!big.empty()) list->ClearRenderTargetView(rtv, yellow, static_cast<UINT>(big.size()), big.data());
            if (!marker.empty())
                list->ClearRenderTargetView(rtv, e == 0 ? red : blue, static_cast<UINT>(marker.size()), marker.data());
        }
        for (auto& x : b) std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
        list->ResourceBarrier(2, b);
        for (int e = 0; e < 2; ++e) {
            EyeRecord rec;
            rec.frameId = req.frameId;
            rec.view = req.eye[e];
            rec.slot = slot;
            book_.Add(e, rec);
        }
    }

    bool NewestPair(uint64_t shown, EyeImage out[2]) override {
        EyePair pair;
        if (!book_.Newest(shown, &pair)) return false;
        for (int e = 0; e < 2; ++e) {
            out[e].frameId = pair.frameId;
            out[e].view = pair.eye[e].view;
            out[e].texture = tex_[pair.eye[e].slot][e].Get();
            out[e].width = width_;
            out[e].height = height_;
            out[e].format = format_;
            out[e].slot = pair.eye[e].slot;
        }
        return true;
    }

    void DoneReading(const EyeImage pair[2], uint64_t) override {
        // Same queue, in order: nothing to wait for. Older and shown records go.
        book_.DropUpTo(pair[0].frameId, [](const EyeRecord&) {});
    }

    void Release() override {
        book_.Clear();
        // The wall keeps its place (Ensure releases on a new size or format; a new session makes a new
        // source, placed afresh).
        for (auto& s : tex_)
            for (auto& t : s) t.Reset();
        heap_.Reset();
        width_ = height_ = 0;
        format_ = 0;
    }

private:
    // The wall's place for this frame, from the head between the eyes. False: not placed yet.
    bool FollowWall(const EyeFrameRequest& req) {
        const Pose mid = MidPose(req.eye[0].pose, req.eye[1].pose);
        const panel::Head head = panel::HeadFromPose(mid.p.x, mid.p.y, mid.p.z, mid.q.x, mid.q.y, mid.q.z, mid.q.w);
        const float dt = (wallTime_ && req.displayTime > wallTime_)
                             ? static_cast<float>(static_cast<double>(req.displayTime - wallTime_) * 1e-9)
                             : 0.0f;
        wallTime_ = req.displayTime;
        panel::PanelFollow& f = wall_.follow;
        f.distanceM = kWallDistanceM;
        f.pinned = fixed_;
        wall_.widthM = wall_.heightM = (kWallDots - 1) * kWallSpacingM;
        const panel::Event e = wall_.Update(head, dt);
        if (e == panel::Event::Placed) {
            Log("xr stereo: test pattern: the wall of dots is 2 m ahead of the head (at %.2f %.2f %.2f, yaw %.0f deg)%s",
                static_cast<double>(f.ox), static_cast<double>(f.oy), static_cast<double>(f.oz),
                static_cast<double>(f.yaw / panel::kDeg), fixed_ ? "; it stays there (rubiconvr_screen_fixed.txt)" : "");
        } else if ((e == panel::Event::GlideStart || e == panel::Event::GlideEnd) &&
                   glideLog_.Allow(static_cast<double>(req.displayTime) * 1e-9)) {
            const int held = glideLog_.TakeHeld();
            if (e == panel::Event::GlideStart) {
                Log("xr stereo: test pattern: the head turned %.0f deg away from the wall: it glides round in front "
                    "(%d line(s) held)", static_cast<double>(f.glideFromDeg), held);
            } else {
                Log("xr stereo: test pattern: the wall is in front again: %.0f deg in %.2f s, %.1f deg off (glide %d; "
                    "%d line(s) held)", static_cast<double>(f.glideFromDeg), static_cast<double>(f.glideS),
                    static_cast<double>(f.glideEndDeg), f.glidesDone, held);
            }
        }
        return wall_.Placed();
    }

    bool Ensure(ID3D12Device* device, uint32_t w, uint32_t h, int64_t format) {
        if (heap_ && w == width_ && h == height_ && format == format_) return true;
        if (failed_ && w == width_ && h == height_ && format == format_) return false;
        Release();
        width_ = w;
        height_ = h;
        format_ = format;
        failed_ = true;
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        hd.NumDescriptors = kSlots * 2;
        HRESULT hr = device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&heap_));
        if (FAILED(hr)) {
            Log("xr stereo: test pattern: no RTV heap (0x%08X)", static_cast<unsigned>(hr));
            return false;
        }
        rtvSize_ = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = w;
        desc.Height = h;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = static_cast<DXGI_FORMAT>(format);
        desc.SampleDesc.Count = 1;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        for (int s = 0; s < kSlots; ++s) {
            for (int e = 0; e < 2; ++e) {
                hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON,
                                                     nullptr, IID_PPV_ARGS(&tex_[s][e]));
                if (FAILED(hr)) {
                    Log("xr stereo: test pattern: no %ux%u texture in format %lld (0x%08X)", w, h,
                        static_cast<long long>(format), static_cast<unsigned>(hr));
                    heap_.Reset();
                    return false;
                }
                device->CreateRenderTargetView(tex_[s][e].Get(), nullptr, Rtv(s, e));
            }
        }
        failed_ = false;
        Log("xr stereo: test pattern: %d pairs of %ux%u images in format %lld", kSlots, w, h,
            static_cast<long long>(format));
        return true;
    }

    D3D12_CPU_DESCRIPTOR_HANDLE Rtv(int slot, int eye) const {
        D3D12_CPU_DESCRIPTOR_HANDLE h = heap_->GetCPUDescriptorHandleForHeapStart();
        h.ptr += static_cast<SIZE_T>(slot * 2 + eye) * rtvSize_;
        return h;
    }

    ComPtr<ID3D12DescriptorHeap> heap_;
    ComPtr<ID3D12Resource> tex_[kSlots][2];
    UINT rtvSize_ = 0;
    uint32_t width_ = 0, height_ = 0;
    int64_t format_ = 0;
    bool failed_ = false;
    bool fixed_ = false;
    panel::FloatingPanel wall_;
    int64_t wallTime_ = 0;  // the display time of the wall's last update (0: none yet)
    panel::LogGate glideLog_;
    PairBook<kSlots> book_;
};

}  // namespace

std::unique_ptr<EyeSource> MakeTestPatternSource(bool fixed) { return std::make_unique<TestPatternSource>(fixed); }

}  // namespace rv::stereo
