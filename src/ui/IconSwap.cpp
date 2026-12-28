// Our button pictures in the game's own textures: see ui/IconSwap.h. The life of one of them:
//
//   Wait     made by the game, or written by it just now: the read-back waits until it has been left alone for some frames
//   Reading  its places are on their way back from the graphics card
//   Making   a thread of ours compares them with the numbers expected and draws our pictures
//   Ready    whatever is to stand there is copied at the next Present, when it is not there already
//   Rest     nothing in it was known: left alone until the game writes it again
//
// A texture is held (one reference) from the call that made it. When ours is the last one the game has let go of it, and so do we at the next
// Present; so no pointer here can be a dead one, and no notice of the end is needed.
#include "ui/IconSwap.h"

#include <windows.h>
#include <wrl/client.h>

#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "common/Exiting.h"
#include "common/Log.h"
#include "common/Switches.h"
#include "platform/RealDevice.h"
#include "render/ListMirror.h"
#include "ui/IconProbe.h"
#include "ui/IconTable.h"

namespace rv::icons {
namespace {

using Microsoft::WRL::ComPtr;

constexpr uint64_t kQuietFrames = 8;       // after the game's last write: its upload has run by then
constexpr uint64_t kUnseenFrames = 60;     // no write was seen at all: a first look all the same
constexpr int kTries = 6;                  // looks at a texture in which nothing is known, each twice as long after the one before
constexpr size_t kMostTextures = 32;

enum Picture : int { kGames = 0, kMenu, kPlay, kPictures };

struct Spot {
    Place place;
    Rect whole;
    uint32_t rowBytes = 0, rows = 0;  // the whole blocks', tight
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT back{}, up[kPictures]{};
    std::vector<uint8_t> bytes[kPictures];  // empty for kMenu, kPlay: no such picture, the game's stays
    uint64_t hash[kPictures] = {};
    bool known = false;
    int shown = -1;  // what stands in the texture (-1: not known)
};

enum class Phase { Wait, Reading, Making, Ready, Rest };

struct Live {
    ComPtr<ID3D12Resource> texture;
    uint64_t serial = 0;
    uint32_t format = 0;
    std::vector<Spot> spots;
    States state;
    Phase phase = Phase::Wait;
    uint64_t due = 0;
    int tries = 0;
    uint32_t written = 0;  // the game's writes seen: an answer from before the newest one is void
    uint32_t readAt = 0;   // ... when the read-back was sent
    ComPtr<ID3D12Resource> back, up;
    uint64_t busyUntil = 0;  // our newest list with this texture or its buffers (g_fence)
    buttonart::Family family = buttonart::Family::Touch;
};

struct Recorder {
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    uint64_t busyUntil = 0;
};

struct Retired {
    ComPtr<ID3D12Resource> what;
    uint64_t busyUntil = 0;
};

SRWLOCK g_setLock = SRWLOCK_INIT;
Settings* g_set = new Settings;  // leaked on purpose (no work in DllMain)
std::atomic<bool> g_on{false};
std::atomic<int> g_side{0};
std::atomic<int> g_family{-1};  // Settings::family
std::atomic<uint32_t> g_setTurn{0};

SRWLOCK g_lock = SRWLOCK_INIT;  // everything below
std::vector<std::unique_ptr<Live>>* g_live = new std::vector<std::unique_ptr<Live>>;
std::vector<Retired>* g_retired = new std::vector<Retired>;
Recorder* g_recorders = new Recorder[4];
ComPtr<ID3D12Fence>* g_fence = new ComPtr<ID3D12Fence>;
uint64_t g_fenceValue = 0, g_serial = 0, g_copies = 0;
std::atomic<uint64_t> g_present{0};
std::atomic<uint32_t> g_count{0};  // textures followed
// Which addresses are followed at all: a barrier of any other texture costs one look at these bits.
std::atomic<uint64_t> g_bits[16];

std::atomic<bool (*)()> g_playSource{nullptr};
std::atomic<buttonart::Family (*)()> g_familySource{nullptr};

thread_local int t_ours = 0;

struct Lock {
    Lock() { AcquireSRWLockExclusive(&g_lock); }
    ~Lock() { ReleaseSRWLockExclusive(&g_lock); }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
};

uint32_t BitOf(const void* p) { return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(p) * 0x9E3779B97F4A7C15ull >> 54); }
bool MayFollow(const void* p) {
    const uint32_t b = BitOf(p);
    return g_bits[b >> 6].load(std::memory_order_relaxed) >> (b & 63) & 1;
}
void Mark() {  // under the lock
    uint64_t bits[16] = {};
    for (const auto& l : *g_live) {
        const uint32_t b = BitOf(l->texture.Get());
        bits[b >> 6] |= 1ull << (b & 63);
    }
    for (int i = 0; i < 16; ++i) g_bits[i].store(bits[i], std::memory_order_release);
    g_count.store(static_cast<uint32_t>(g_live->size()), std::memory_order_release);
}

void Failed(const char* what, HRESULT hr) {
    static std::atomic<int> logged{0};
    if (logged.fetch_add(1) < 8) Log("icons: %s failed (0x%08X)", what, static_cast<unsigned>(hr));
}

Live* Find(const void* texture) {
    for (const auto& l : *g_live)
        if (l->texture.Get() == texture) return l.get();
    return nullptr;
}

void Written(Live& l) {
    ++l.written;
    l.tries = 0;
    l.due = g_present.load(std::memory_order_relaxed) + kQuietFrames;
    if (l.phase == Phase::Ready || l.phase == Phase::Rest) l.phase = Phase::Wait;
    for (Spot& s : l.spots) s.shown = -1;
}

bool Buffer(ID3D12Device* device, D3D12_HEAP_TYPE type, uint64_t bytes, ComPtr<ID3D12Resource>* out) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = type;
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes;
    d.Height = d.DepthOrArraySize = d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    const Ours ours;
    const HRESULT hr = device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &d, type == D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_GENERIC_READ,
                                                       nullptr, IID_PPV_ARGS(out->ReleaseAndGetAddressOf()));
    if (FAILED(hr)) Failed("a buffer of ours", hr);
    return SUCCEEDED(hr);
}

// The next place in a buffer for a spot's bytes, as Direct3D wants it: rows of 256, starts of 512.
D3D12_PLACED_SUBRESOURCE_FOOTPRINT Next(const Spot& s, uint32_t format, uint64_t* end) {
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT f{};
    f.Offset = (*end + 511) & ~511ull;
    f.Footprint.Format = static_cast<DXGI_FORMAT>(format);
    f.Footprint.Width = s.whole.w;
    f.Footprint.Height = s.whole.h;
    f.Footprint.Depth = 1;
    f.Footprint.RowPitch = (s.rowBytes + 255) & ~255u;
    *end = f.Offset + static_cast<uint64_t>(f.Footprint.RowPitch) * s.rows;
    return f;
}

// ---- The thread that compares and draws ----------------------------------------------------------------------------------------------------

struct Job {
    uint64_t serial = 0;
    uint32_t written = 0, format = 0;
    uint32_t width = 0, height = 0;
    std::vector<Spot> spots;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12Resource> back;  // nullptr: the places are known, only the pictures are wanted again
    buttonart::Family family = buttonart::Family::Touch;
};

void Compare(Job& job) {
    const uint8_t* data = nullptr;
    if (FAILED(job.back->Map(0, nullptr, reinterpret_cast<void**>(const_cast<uint8_t**>(&data)))) || !data) return;
    for (Spot& s : job.spots) {
        const uint8_t* p = data + s.back.Offset;
        const uint64_t hash = HashRows(p, s.back.Footprint.RowPitch, s.rowBytes, s.rows);
        if (hash == s.place.hash) {
            s.shown = kGames;
            if (s.bytes[kGames].empty()) {
                s.bytes[kGames].resize(static_cast<size_t>(s.rowBytes) * s.rows);
                for (uint32_t y = 0; y < s.rows; ++y) std::memcpy(&s.bytes[kGames][static_cast<size_t>(y) * s.rowBytes], p + static_cast<size_t>(y) * s.back.Footprint.RowPitch, s.rowBytes);
                s.hash[kGames] = hash;
            }
            s.known = true;
            continue;
        }
        s.shown = -1;
        for (int k = kMenu; s.known && k < kPictures; ++k)
            if (!s.bytes[k].empty() && hash == s.hash[k]) s.shown = k;  // ours still stand there
        if (s.shown < 0) s.known = false;
    }
    const D3D12_RANGE none{0, 0};
    job.back->Unmap(0, &none);
}

DWORD WINAPI Work(void* param) {
    const exiting::ThreadScope scope("icons");
    const std::unique_ptr<Job> job(static_cast<Job*>(param));
    if (job->back) Compare(*job);
    size_t known = 0, drawn = 0;
    uint64_t bytes = 0;
    for (Spot& s : job->spots) {
        if (!s.known) continue;
        ++known;
        const uint64_t stands = s.shown > kGames ? s.hash[s.shown] : 0;
        for (int k = kMenu; k < kPictures; ++k) {
            s.bytes[k] = Paint(s.place, job->format, k == kMenu ? buttonart::Context::Menu : buttonart::Context::Play, job->family);
            s.hash[k] = Hash(s.bytes[k].data(), s.bytes[k].size());
            if (s.bytes[k].size() != s.bytes[kGames].size()) s.bytes[k].clear();
        }
        if (s.shown > kGames && s.hash[s.shown] != stands) s.shown = -1;  // other controllers, another picture
        drawn += !s.bytes[kMenu].empty() || !s.bytes[kPlay].empty();
        for (int k = 0; k < kPictures; ++k)
            if (!s.bytes[k].empty()) s.up[k] = Next(s, job->format, &bytes);
    }
    ComPtr<ID3D12Resource> up;
    bool good = known != 0 && Buffer(job->device.Get(), D3D12_HEAP_TYPE_UPLOAD, bytes, &up);
    uint8_t* to = nullptr;
    const D3D12_RANGE none{0, 0};
    if (good && SUCCEEDED(up->Map(0, &none, reinterpret_cast<void**>(&to))) && to) {
        for (const Spot& s : job->spots)
            for (int k = 0; s.known && k < kPictures; ++k)
                for (uint32_t y = 0; y < s.rows && !s.bytes[k].empty(); ++y)
                    std::memcpy(to + s.up[k].Offset + static_cast<size_t>(y) * s.up[k].Footprint.RowPitch, &s.bytes[k][static_cast<size_t>(y) * s.rowBytes], s.rowBytes);
        up->Unmap(0, nullptr);
    } else {
        good = false;
    }
    const size_t places = job->spots.size();
    bool told = false, rests = false;
    {
        const Lock lock;
        Live* l = nullptr;
        for (const auto& x : *g_live)
            if (x->serial == job->serial) l = x.get();
        if (l && l->phase == Phase::Making) {
            if (l->written != job->written) {
                l->phase = Phase::Wait;  // the game wrote it meanwhile: again, from the start
            } else {
                if (l->up) g_retired->push_back({l->up, l->busyUntil});
                l->up = up;
                l->spots = std::move(job->spots);
                l->family = job->family;
                if (good) {
                    told = l->phase != Phase::Ready;
                    l->phase = Phase::Ready;
                } else {
                    rests = ++l->tries >= kTries;
                    l->phase = rests ? Phase::Rest : Phase::Wait;
                    l->due = g_present.load(std::memory_order_relaxed) + (kUnseenFrames << l->tries);
                }
            }
        }
    }
    if (told) Log("icons: a texture of %ux%u %s: %zu of %zu places are the ones expected, %zu get a picture of ours (%s)", job->width, job->height, FormatOf(job->format).name, known, places, drawn, buttonart::FamilyName(job->family));
    if (rests) Log("icons: a texture of %ux%u %s: none of the %zu places holds the bytes expected (another version of the game's file?): left alone", job->width, job->height, FormatOf(job->format).name, places);
    return 0;
}

// Under the lock. False: no thread could be made.
bool Send(Live& l, bool compare, buttonart::Family family) {
    auto* job = new Job;
    job->serial = l.serial;
    job->written = l.written;
    job->format = l.format;
    const D3D12_RESOURCE_DESC d = l.texture->GetDesc();
    job->width = static_cast<uint32_t>(d.Width), job->height = d.Height;
    job->spots = l.spots;
    job->family = family;
    if (compare) job->back = l.back;
    HANDLE t = SUCCEEDED(realdevice::Of(l.texture, &job->device)) ? CreateThread(nullptr, 0, Work, job, CREATE_SUSPENDED, nullptr) : nullptr;
    if (!t) {
        delete job;
        return false;
    }
    SetThreadPriority(t, THREAD_PRIORITY_LOWEST);
    ResumeThread(t);
    CloseHandle(t);
    l.phase = Phase::Making;
    return true;
}

// ---- The Present's half ----------------------------------------------------------------------------------------------------------------------

void Turn(ID3D12GraphicsCommandList* list, ID3D12Resource* r, uint32_t from, uint32_t to) {
    if (from == to || (to == kCopySource && (from & kCopySource))) return;
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition = {r, 0, static_cast<D3D12_RESOURCE_STATES>(from), static_cast<D3D12_RESOURCE_STATES>(to)};
    list->ResourceBarrier(1, &b);
}
void TurnBack(ID3D12GraphicsCommandList* list, ID3D12Resource* r, uint32_t was, uint32_t now) {
    if (was == now || (now == kCopySource && (was & kCopySource))) return;
    Turn(list, r, now, was);
}

int WantedOf(const Spot& s, bool on, bool play) {
    if (!on || !s.known) return kGames;
    const int side = g_side.load(std::memory_order_relaxed);
    const Side fixed = side ? static_cast<Side>(side) : s.place.side;
    const int k = fixed == Side::Play || (fixed == Side::Auto && play) ? kPlay : kMenu;
    return s.bytes[k].empty() ? kGames : k;
}

D3D12_TEXTURE_COPY_LOCATION InTexture(ID3D12Resource* r) {
    D3D12_TEXTURE_COPY_LOCATION l{};
    l.pResource = r;
    l.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    return l;
}
D3D12_TEXTURE_COPY_LOCATION InBuffer(ID3D12Resource* r, const D3D12_PLACED_SUBRESOURCE_FOOTPRINT& f) {
    D3D12_TEXTURE_COPY_LOCATION l{};
    l.pResource = r;
    l.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    l.PlacedFootprint = f;
    return l;
}

// The one list a Present may need, opened at the first use.
class Pass {
public:
    explicit Pass(ID3D12CommandQueue* queue) : queue_(queue) {}
    ID3D12GraphicsCommandList* List(ID3D12Device* device) {
        if (r_) return r_->list.Get();
        if (failed_) return nullptr;
        const uint64_t done = *g_fence ? (*g_fence)->GetCompletedValue() : 0;
        Recorder* r = nullptr;
        for (int i = 0; i < 4 && !r; ++i)
            if (g_recorders[i].busyUntil <= done) r = &g_recorders[i];
        failed_ = true;
        if (!r) return nullptr;  // four of ours still wait on the graphics card: the next Present
        HRESULT hr = S_OK;
        if (!*g_fence) hr = device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(g_fence->GetAddressOf()));
        if (SUCCEEDED(hr) && !r->allocator) hr = device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&r->allocator));
        if (SUCCEEDED(hr) && !r->list) {
            hr = device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, r->allocator.Get(), nullptr, IID_PPV_ARGS(&r->list));
            if (SUCCEEDED(hr)) hr = r->list->Close();
        }
        if (SUCCEEDED(hr)) hr = r->allocator->Reset();
        if (SUCCEEDED(hr)) hr = r->list->Reset(r->allocator.Get(), nullptr);
        if (FAILED(hr)) {
            Failed("a command list of ours", hr);
            return nullptr;
        }
        failed_ = false;
        r_ = r;
        return r->list.Get();
    }
    uint64_t Value() const { return g_fenceValue + 1; }  // what the fence shows once this list has run
    void Run() {
        if (!r_) return;
        const HRESULT hr = r_->list->Close();
        if (SUCCEEDED(hr)) {
            ID3D12CommandList* lists[] = {r_->list.Get()};
            queue_->ExecuteCommandLists(1, lists);
            ++g_copies;
        } else {
            Failed("closing a list of ours", hr);
        }
        queue_->Signal(g_fence->Get(), ++g_fenceValue);
        r_->busyUntil = g_fenceValue;
    }

private:
    ID3D12CommandQueue* queue_;
    Recorder* r_ = nullptr;
    bool failed_ = false;
};

void Read(Live& l, Pass& pass) {
    ComPtr<ID3D12Device> device;
    if (FAILED(realdevice::Of(l.texture, &device))) return;
    uint64_t bytes = 0;
    for (Spot& s : l.spots) s.back = Next(s, l.format, &bytes);
    if (!l.back && !Buffer(device.Get(), D3D12_HEAP_TYPE_READBACK, bytes, &l.back)) {
        l.phase = Phase::Rest;
        return;
    }
    ID3D12GraphicsCommandList* list = pass.List(device.Get());
    if (!list) return;
    const uint32_t was = l.state.Resting();
    Turn(list, l.texture.Get(), was, kCopySource);
    const D3D12_TEXTURE_COPY_LOCATION from = InTexture(l.texture.Get());
    for (const Spot& s : l.spots) {
        const D3D12_TEXTURE_COPY_LOCATION to = InBuffer(l.back.Get(), s.back);
        const D3D12_BOX box{s.whole.x, s.whole.y, 0, s.whole.x + s.whole.w, s.whole.y + s.whole.h, 1};
        list->CopyTextureRegion(&to, 0, 0, 0, &from, &box);
    }
    TurnBack(list, l.texture.Get(), was, kCopySource);
    l.busyUntil = pass.Value();
    l.readAt = l.written;
    l.phase = Phase::Reading;
}

void Write(Live& l, Pass& pass, bool on, bool play) {
    bool any = false;
    for (const Spot& s : l.spots) any |= s.known && s.shown != WantedOf(s, on, play);
    if (!any) return;
    ComPtr<ID3D12Device> device;
    if (FAILED(realdevice::Of(l.texture, &device))) return;
    ID3D12GraphicsCommandList* list = nullptr;
    const D3D12_TEXTURE_COPY_LOCATION to = InTexture(l.texture.Get());
    const uint32_t was = l.state.Resting();
    for (Spot& s : l.spots) {
        const int want = WantedOf(s, on, play);
        if (!s.known || s.shown == want) continue;
        if (s.shown >= 0 && s.hash[s.shown] == s.hash[want]) {  // the same picture either way
            s.shown = want;
            continue;
        }
        if (!list) {
            list = pass.List(device.Get());
            if (!list) return;
            Turn(list, l.texture.Get(), was, kCopyDest);
        }
        const D3D12_TEXTURE_COPY_LOCATION from = InBuffer(l.up.Get(), s.up[want]);
        list->CopyTextureRegion(&to, s.whole.x, s.whole.y, 0, &from, nullptr);
        s.shown = want;
    }
    if (!list) return;
    TurnBack(list, l.texture.Get(), was, kCopyDest);
    l.busyUntil = pass.Value();
}

std::wstring g_path;  // set once in Start

DWORD WINAPI FileThread(void*) {
    const exiting::ThreadScope scope("icons file");
    WIN32_FILE_ATTRIBUTE_DATA d{};
    FILETIME last{};
    if (switches::Attributes(g_path, &d)) last = d.ftLastWriteTime;
    while (!exiting::Leaving()) {
        Sleep(500);
        d = {};
        std::string text;
        switches::Attributes(g_path, &d);  // not there any more, and nothing ships: no words, so off
        if (CompareFileTime(&d.ftLastWriteTime, &last) == 0) continue;
        if (!switches::Read(g_path, &text) && switches::There(g_path)) continue;  // being saved just now
        last = d.ftLastWriteTime;
        const Settings s = ParseSettings(text);
        Log("icons: %ls changed: %s%s, buttons %s", kFile, s.on ? "on" : "off", s.probe ? (s.dump ? ", probe dump" : ", probe") : "",
            s.family < 0 ? "as OpenXR says" : buttonart::FamilyName(static_cast<buttonart::Family>(s.family)));
        Use(s);
        iconprobe::OnFileSaved();
    }
    return 0;
}

void Tell(const Settings& s) {
    size_t places = 0;
    for (const Atlas& a : s.atlases) places += a.places.size();
    Log("icons: %ls%s: %s%s; %zu places in %zu textures are known%s", kFile, GetFileAttributesW(g_path.c_str()) == INVALID_FILE_ATTRIBUTES ? " is not next to the game, so what ships" : " is next to the game", s.on ? "on" : "off", s.probe ? (s.dump ? ", probe dump" : ", probe") : "", places,
        s.atlases.size(), places ? "" : ": nothing is replaced before the probe has been run (docs/BUTTON-ICONS.md)");
    if (s.family >= 0) Log("icons: the buttons are drawn as %s, as picked, whatever controllers there are", buttonart::FamilyName(static_cast<buttonart::Family>(s.family)));
    for (const std::string& u : s.unknown) Log("icons: not understood: %s", u.c_str());
}

}  // namespace

Ours::Ours() { ++t_ours; }
Ours::~Ours() { --t_ours; }
bool Ours::Here() { return t_ours > 0; }

void SetSources(bool (*play)(), buttonart::Family (*family)()) {
    g_playSource.store(play, std::memory_order_release);
    g_familySource.store(family, std::memory_order_release);
}

bool PlayNow() {
    const auto play = g_playSource.load(std::memory_order_acquire);
    return play && play();
}

void Use(const Settings& words) {
    Settings s = words;
    if (s.atlases.empty()) s.atlases = ParseSettings(kPlaces).atlases;
    AcquireSRWLockExclusive(&g_setLock);
    // The places stay as they were at the start: textures are recognised as the game makes them.
    if (g_setTurn.load(std::memory_order_relaxed)) s.atlases = g_set->atlases;
    *g_set = s;
    ReleaseSRWLockExclusive(&g_setLock);
    g_setTurn.fetch_add(1, std::memory_order_relaxed);
    g_side.store(static_cast<int>(s.side), std::memory_order_relaxed);
    g_family.store(s.family, std::memory_order_relaxed);
    g_on.store(s.on, std::memory_order_release);
}

Settings Now() {
    AcquireSRWLockShared(&g_setLock);
    Settings s = *g_set;
    ReleaseSRWLockShared(&g_setLock);
    return s;
}

void StartWith(const Settings& s) {
    Use(s);
    listmirror::SetTextureWritten(&OnTextureWritten);
    g_armed.store(true, std::memory_order_release);
}

void Start() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_path = path;
    if (const size_t slash = g_path.find_last_of(L"\\/"); slash != std::wstring::npos) g_path.resize(slash + 1);
    const std::wstring dir = g_path;
    g_path += kFile;
    std::string text;
    if (!switches::Read(g_path, &text)) return;
    const Settings s = ParseSettings(text);
    if (!s.on && !s.probe) {
        Log("icons: off (%ls)", kFile);
        return;
    }
    StartWith(s);
    Tell(Now());
    iconprobe::Start(dir);
    if (HANDLE t = CreateThread(nullptr, 0, FileThread, nullptr, 0, nullptr)) CloseHandle(t);
}

void OnResourceMade(IUnknown* made, uint32_t state) {
    if (Ours::Here() || !made) return;
    ComPtr<ID3D12Resource> r;
    if (FAILED(made->QueryInterface(IID_PPV_ARGS(&r))) || !r) return;
    iconprobe::OnResource(r.Get(), state);
    const D3D12_RESOURCE_DESC d = r->GetDesc();
    if (d.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D || d.DepthOrArraySize != 1 || d.SampleDesc.Count != 1 ||
        (d.Flags & (D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL)))
        return;
    auto l = std::make_unique<Live>();
    const uint32_t format = static_cast<uint32_t>(d.Format);
    const Format f = FormatOf(format);
    AcquireSRWLockShared(&g_setLock);
    for (const Atlas& a : g_set->atlases) {
        if (f.code == Code::None || !Fits(a, d.Width, d.Height, format)) continue;
        for (const Place& p : a.places) {  // two versions of one texture may stand in the table: whichever bytes match
            Spot s;
            s.place = p;
            s.whole = Whole(p.at, f.block);
            s.rowBytes = s.whole.w / f.block * f.bytes;
            s.rows = s.whole.h / f.block;
            l->spots.push_back(std::move(s));
        }
    }
    ReleaseSRWLockShared(&g_setLock);
    if (l->spots.empty()) return;
    l->texture = r;
    l->format = format;
    l->state = States(state);
    l->due = g_present.load(std::memory_order_relaxed) + kUnseenFrames;
    const Lock lock;
    if (Find(r.Get()) || g_live->size() >= kMostTextures) return;  // one call of the game's may come through two hooks
    l->serial = ++g_serial;
    g_live->push_back(std::move(l));
    Mark();
}

void OnBarriers(UINT n, const D3D12_RESOURCE_BARRIER* b) {
    if (!b || Ours::Here()) return;
    iconprobe::OnBarriers(n, b);
    if (!g_count.load(std::memory_order_relaxed)) return;
    for (UINT i = 0; i < n; ++i) {
        if (b[i].Type != D3D12_RESOURCE_BARRIER_TYPE_TRANSITION || (b[i].Flags & D3D12_RESOURCE_BARRIER_FLAG_BEGIN_ONLY)) continue;
        const auto& t = b[i].Transition;
        if (!MayFollow(t.pResource)) continue;
        const Lock lock;
        if (Live* l = Find(t.pResource)) {
            l->state.Set(t.Subresource, static_cast<uint32_t>(t.StateAfter));
            if (t.StateAfter & D3D12_RESOURCE_STATE_COPY_DEST) Written(*l);
        }
    }
}

void OnTextureWritten(void* texture) {
    if (Ours::Here()) return;
    iconprobe::OnTextureWritten(texture);
    if (!g_count.load(std::memory_order_relaxed) || !MayFollow(texture)) return;
    const Lock lock;
    if (Live* l = Find(texture)) Written(*l);
}

void OnPresent(ID3D12Resource* backbuffer, ID3D12CommandQueue* queue) {
    if (!Armed() || !queue) return;
    const uint64_t now = g_present.fetch_add(1, std::memory_order_relaxed) + 1;
    iconprobe::OnPresent(backbuffer, queue);
    if (!g_count.load(std::memory_order_relaxed)) return;
    const bool on = g_on.load(std::memory_order_acquire);
    const auto familySource = g_familySource.load(std::memory_order_acquire);
    const bool play = PlayNow();
    const int picked = g_family.load(std::memory_order_relaxed);  // `buttons`: the player's word goes before OpenXR's
    const buttonart::Family family = picked >= 0 ? static_cast<buttonart::Family>(picked) : familySource ? familySource() : buttonart::Family::Touch;
    std::vector<std::unique_ptr<Live>> gone;  // let go of after the lock
    std::vector<Retired> old;
    const Ours ours;
    const listmirror::OwnLists own;  // our list is neither mirrored nor taken for the game's
    {
        const Lock lock;
        const uint64_t done = *g_fence ? (*g_fence)->GetCompletedValue() : 0;
        for (size_t i = g_live->size(); i-- > 0;) {
            Live& l = *(*g_live)[i];
            l.texture->AddRef();
            if (l.texture->Release() > 1) continue;
            l.phase = Phase::Rest;  // the game has let go of it: nothing more is written
            if (l.busyUntil > done) continue;
            gone.push_back(std::move((*g_live)[i]));
            g_live->erase(g_live->begin() + static_cast<ptrdiff_t>(i));
            Mark();
        }
        for (size_t i = g_retired->size(); i-- > 0;) {
            if ((*g_retired)[i].busyUntil > done) continue;
            old.push_back(std::move((*g_retired)[i]));
            g_retired->erase(g_retired->begin() + static_cast<ptrdiff_t>(i));
        }
        Pass pass(queue);
        for (const auto& p : *g_live) {
            Live& l = *p;
            switch (l.phase) {
                case Phase::Wait:
                    if (on && now >= l.due) Read(l, pass);
                    break;
                case Phase::Reading:
                    if (l.busyUntil > done) break;
                    if (l.readAt != l.written) l.phase = Phase::Wait;  // the game wrote it since: once more
                    else if (!Send(l, true, family)) l.phase = Phase::Rest;
                    break;
                case Phase::Ready:
                    if (l.family != family && on && Send(l, false, family)) break;
                    Write(l, pass, on, play);
                    break;
                default: break;
            }
        }
        pass.Run();
    }
}

Stats GetStats() {
    Stats s;
    const Lock lock;
    s.textures = static_cast<uint32_t>(g_live->size());
    s.copies = g_copies;
    for (const auto& l : *g_live)
        for (const Spot& x : l->spots) {
            s.known += x.known;
            s.shown += x.known && x.shown > kGames;
        }
    return s;
}

}  // namespace rv::icons
