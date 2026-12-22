// The mod's sounds: the thread and Windows' output (sound/Player.h). WASAPI, shared mode, from Microsoft's
// documentation. Moved here from reload/ReloadSound.cpp (2026-12-22), which is now one of its sources.
#include "sound/Player.h"

#include <windows.h>

#include <mmreg.h>

#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstdio>

#include "common/Exiting.h"
#include "common/Log.h"
#include "sound/Mixer.h"

namespace rv::sound {
namespace {

using Microsoft::WRL::ComPtr;

constexpr uint64_t kPollMs = 1000;
constexpr uint64_t kRetryMs = 5000;  // no output: this long until the next try
constexpr uint64_t kIdleMs = 400;    // silent this long: the output stops (nothing runs between sounds)
constexpr REFERENCE_TIME kBuffer = 200000;  // 20 ms, in 100 ns
constexpr int kMostSources = 8;

std::atomic<bool> g_started{false};
std::atomic<Source*> g_source[kMostSources] = {};
std::atomic<int> g_sources{0};
std::atomic<HANDLE> g_kick{nullptr};
std::atomic<bool (*)(Where*)> g_where{nullptr};
std::atomic<bool (*)()> g_playing{nullptr};
std::atomic<void (*)(int, float, float, float)> g_vibrate{nullptr};
std::atomic<uint64_t> g_held[2] = {};  // GetTickCount64 until when another part has the hand

unsigned long Code(HRESULT hr) { return static_cast<unsigned long>(hr); }

// The player's thread only.
struct Part {
    Source* source = nullptr;
    bool ready = false, on = false, audible = false;
    uint64_t polledAt = 0;
};
Part g_part[kMostSources];
Limiter g_limiter;
Hands g_hands;

// The next samples of every source, limited.
void Render(float* out, int frames) {
    std::fill(out, out + 2 * static_cast<size_t>(frames), 0.0f);
    for (Part& p : g_part) {
        if (p.ready && p.audible) p.source->Render(out, frames);
    }
    g_limiter.Process(out, frames);
}

// ---- The output ----------------------------------------------------------------------------------------------------

class Output {
public:
    ~Output() { Close(); }

    HRESULT Open() {
        Close();
        HRESULT hr = S_OK;
        if (!all_) hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all_));
        ComPtr<IMMDevice> device;
        if (SUCCEEDED(hr)) hr = all_->GetDefaultAudioEndpoint(eRender, eConsole, &device);
        if (SUCCEEDED(hr)) hr = IdOf(device.Get(), &id_);
        if (SUCCEEDED(hr)) hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client_);
        // Our format whatever the device's: Windows converts (AUTOCONVERTPCM). No session of our own: the
        // process's, so the volume mixer has one line for the game and us.
        WAVEFORMATEX f{};
        f.wFormatTag = WAVE_FORMAT_IEEE_FLOAT;
        f.nChannels = 2;
        f.nSamplesPerSec = synth::kRate;
        f.wBitsPerSample = 32;
        f.nBlockAlign = 8;
        f.nAvgBytesPerSec = synth::kRate * 8;
        constexpr DWORD kFlags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                 AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
        if (SUCCEEDED(hr)) hr = client_->Initialize(AUDCLNT_SHAREMODE_SHARED, kFlags, kBuffer, 0, &f, nullptr);
        if (SUCCEEDED(hr) && !tick_) {
            tick_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (!tick_) hr = HRESULT_FROM_WIN32(GetLastError());
        }
        if (SUCCEEDED(hr)) hr = client_->SetEventHandle(tick_);
        if (SUCCEEDED(hr)) hr = client_->GetBufferSize(&frames_);
        if (SUCCEEDED(hr)) hr = client_->GetService(IID_PPV_ARGS(&render_));
        if (SUCCEEDED(hr)) client_->GetService(IID_PPV_ARGS(&session_));  // only to say when it is muted
        if (FAILED(hr)) Close();
        return hr;
    }

    // The sources' next samples into what is free of the buffer.
    HRESULT Fill(bool silence = false) {
        UINT32 queued = 0;
        HRESULT hr = client_->GetCurrentPadding(&queued);
        if (FAILED(hr) || queued >= frames_) return hr;
        BYTE* to = nullptr;
        const UINT32 n = frames_ - queued;
        hr = render_->GetBuffer(n, &to);
        if (FAILED(hr)) return hr;
        if (!silence) Render(reinterpret_cast<float*>(to), static_cast<int>(n));
        return render_->ReleaseBuffer(n, silence ? AUDCLNT_BUFFERFLAGS_SILENT : 0);
    }

    // The first buffer is in before it starts.
    HRESULT Run() {
        g_limiter.Reset();
        HRESULT hr = Fill();
        if (SUCCEEDED(hr)) hr = client_->Start();
        running_ = SUCCEEDED(hr);
        if (running_ && !boost_) {
            DWORD task = 0;
            boost_ = AvSetMmThreadCharacteristicsW(L"Audio", &task);  // only while it plays
        }
        return hr;
    }
    void Stop() {
        if (running_) {
            client_->Stop();
            client_->Reset();
        }
        running_ = false;
        if (boost_) AvRevertMmThreadCharacteristics(boost_);
        boost_ = nullptr;
    }
    void Close() {
        Stop();
        session_.Reset();
        render_.Reset();
        client_.Reset();
        frames_ = 0;
    }
    // With COM's end: nothing of ours is left.
    void End() {
        Close();
        all_.Reset();
        if (tick_) CloseHandle(tick_);
        tick_ = nullptr;
    }

    // The default output is another one now.
    bool Moved() {
        ComPtr<IMMDevice> device;
        std::wstring id;
        if (FAILED(all_->GetDefaultAudioEndpoint(eRender, eConsole, &device)) || FAILED(IdOf(device.Get(), &id))) return true;
        return id != id_;
    }

    bool Muted() {
        BOOL mute = FALSE;
        float level = 1;
        if (!session_) return false;
        const bool read = SUCCEEDED(session_->GetMute(&mute)) && SUCCEEDED(session_->GetMasterVolume(&level));
        return read && (mute || level < 0.005f);
    }

    bool IsOpen() const { return client_ != nullptr; }
    bool Running() const { return running_; }
    HANDLE Tick() const { return tick_; }
    UINT32 Frames() const { return frames_; }

private:
    static HRESULT IdOf(IMMDevice* device, std::wstring* out) {
        wchar_t* id = nullptr;
        const HRESULT hr = device->GetId(&id);
        if (SUCCEEDED(hr) && id) *out = id;
        CoTaskMemFree(id);
        return hr;
    }

    ComPtr<IMMDeviceEnumerator> all_;
    ComPtr<IAudioClient> client_;
    ComPtr<IAudioRenderClient> render_;
    ComPtr<ISimpleAudioVolume> session_;
    std::wstring id_;
    HANDLE tick_ = nullptr, boost_ = nullptr;
    UINT32 frames_ = 0;
    bool running_ = false;
};

// ---- The thread ------------------------------------------------------------------------------------------------------------

// One line each time it changes: silence from the volume mixer looks like a bug otherwise.
void SayMuted(Output* out) {
    static bool said = false;
    const bool muted = out->Muted();
    if (muted == said) return;
    said = muted;
    if (muted) {
        Log("sound: MUTED: the game is muted (or at 0) in Windows' volume mixer, and our sounds are part of it: they play in "
            "silence until it is unmuted there");
    } else {
        Log("sound: no longer muted in Windows' volume mixer");
    }
}

// The settings of one source at most: each once a second, the first time all of them.
void PollSettings(uint64_t now) {
    for (Part& p : g_part) {
        if (!p.source) continue;
        const bool first = !p.polledAt;
        if (!first && now - p.polledAt < kPollMs) continue;
        p.polledAt = now;
        p.source->Settings();
        const bool on = p.source->On(), audible = on && p.source->Audible();
        if ((p.on && !on) || (p.audible && !audible)) p.source->Silence();
        p.on = on;
        p.audible = audible;
        if (on && p.source->Lacks()) p.ready = false;
        if (!first) return;
    }
}

// One sound a turn at the lowest priority, with a rest between: the game keeps its cores. False: nothing to make.
bool MakeOne() {
    for (Part& p : g_part) {
        if (!p.on || p.ready) continue;
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
        p.ready = !p.source->MakeOne();
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
        return true;
    }
    return false;
}

double Seconds() {
    static LARGE_INTEGER hz{};
    if (!hz.QuadPart) QueryPerformanceFrequency(&hz);
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) / static_cast<double>(hz.QuadPart);
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("sound");
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const HANDLE kick = g_kick.load(std::memory_order_acquire);
    Output out;
    Where where;
    Shoulders shoulders;
    uint64_t retryAt = 0, quietSince = 0, lookedAt = 0;
    double last = Seconds();
    bool saidNone = false;
    int missed = 0;
    auto silence = [&] {
        for (Part& p : g_part) {
            if (p.source) p.source->Silence();
        }
    };
    // The output lost or not there: one line until it is back.
    auto lost = [&](const char* what, HRESULT hr) {
        out.Close();
        silence();
        retryAt = GetTickCount64() + kRetryMs;
        if (!saidNone) Log("sound: quiet: %s (0x%08lX); tried again every %llu s", what, Code(hr), kRetryMs / 1000);
        saidNone = true;
    };
    while (!exiting::Leaving()) {
        const uint64_t now = GetTickCount64();
        for (int i = 0; i < kMostSources; ++i) {
            if (!g_part[i].source) g_part[i].source = g_source[i].load(std::memory_order_acquire);
        }
        PollSettings(now);
        bool on = false, audible = false;
        for (const Part& p : g_part) {
            on = on || p.on;
            audible = audible || p.audible;
        }
        if (!audible) {
            out.Close();
            retryAt = 0;
        }
        if (!on) {
            g_hands.Stop();
            WaitForSingleObject(kick, 250);  // short: ExitProcess waits for us
            last = Seconds();
            continue;
        }
        const bool making = !out.Running() && MakeOne();
        if (audible && !making && !out.IsOpen() && now >= retryAt) {
            const HRESULT hr = out.Open();
            if (FAILED(hr)) {
                lost(hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND) ? "no sound output on this PC" : "the output could not be opened", hr);
            } else {
                Log("sound: the default output is open, a buffer of %u frames%s", out.Frames(), saidNone ? " (it is back)" : "");
                saidNone = false;
                SayMuted(&out);
            }
        }

        // The turn.
        const double t = Seconds();
        Turn turn;
        turn.now = now;
        turn.dt = static_cast<float>(std::clamp(t - last, 0.0, 1.0));
        last = t;
        const auto playing = g_playing.load(std::memory_order_acquire);
        turn.playing = !exiting::Quiet() && (!playing || playing());
        turn.output = out.IsOpen();
        const auto read = g_where.load(std::memory_order_acquire);
        if (!read || !read(&where)) where = Where{};
        if (where.head) shoulders.Step(where.headPose, turn.dt);
        else shoulders.Reset();
        turn.where = &where;
        turn.shoulders = &shoulders;
        turn.hands = &g_hands;
        for (int hand = 0; hand < 2; ++hand) g_hands.Hold(hand, g_held[hand].load(std::memory_order_relaxed));
        bool busy = false;
        uint32_t rest = 250;
        for (Part& p : g_part) {
            if (!p.on || !p.ready) continue;
            busy = p.source->Step(turn) || busy;
            rest = std::min(rest, p.source->RestMs());
        }
        if (making) rest = 4;
        const auto give = g_vibrate.load(std::memory_order_acquire);
        if (!turn.playing) g_hands.Stop();
        for (int hand = 0; hand < 2; ++hand) {
            Pulse pulse;
            if (g_hands.Next(hand, now, &pulse) && give) give(hand, pulse.strength, pulse.ms, pulse.hz);
        }

        // The samples.
        if (out.Running() && now - lookedAt >= 1000) {
            lookedAt = now;
            SayMuted(&out);
            // A headset put on while something hums: its output is the default now.
            if (out.Moved()) {
                HRESULT hr = out.Open();
                if (SUCCEEDED(hr)) hr = out.Run();
                if (FAILED(hr)) {
                    lost("the output went away", hr);
                    continue;
                }
            }
        }
        if (out.Running()) {
            const HRESULT hr = out.Fill();
            if (FAILED(hr)) {
                lost("the output went away", hr);
                continue;
            }
            if (busy) quietSince = now;
            else if (now - quietSince > kIdleMs) out.Stop();
        } else if (busy && out.IsOpen()) {
            HRESULT hr = out.Moved() ? out.Open() : S_OK;
            if (SUCCEEDED(hr)) hr = out.Run();
            if (FAILED(hr)) {
                lost("the output went away", hr);
                continue;
            }
            quietSince = lookedAt = now;
            missed = 0;
            SayMuted(&out);
        }
        if (!out.Running()) {
            WaitForSingleObject(kick, rest);
        } else if (WaitForSingleObject(out.Tick(), 100) == WAIT_OBJECT_0) {
            missed = 0;
        } else if (++missed >= 10) {
            missed = 0;
            lost("the output stopped asking for sound", AUDCLNT_E_DEVICE_INVALIDATED);
        }
    }
    silence();
    out.End();
    if (SUCCEEDED(com)) CoUninitialize();
    return 0;
}

}  // namespace

void Add(Source* s) {
    const int i = g_sources.fetch_add(1, std::memory_order_acq_rel);
    if (i < kMostSources) g_source[i].store(s, std::memory_order_release);
}

void Start() {
    if (g_started.exchange(true)) return;
    const HANDLE kick = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!kick) return;
    g_kick.store(kick, std::memory_order_release);
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
}

void Kick() {
    if (const HANDLE kick = g_kick.load(std::memory_order_acquire)) SetEvent(kick);
}

void ConnectWhere(bool (*read)(Where*)) { g_where.store(read, std::memory_order_release); }
void ConnectPlaying(bool (*playing)()) { g_playing.store(playing, std::memory_order_release); }
void ConnectVibration(void (*give)(int, float, float, float)) { g_vibrate.store(give, std::memory_order_release); }

void HoldHand(int hand, uint32_t ms) {
    if (hand == 0 || hand == 1) g_held[hand].store(GetTickCount64() + ms, std::memory_order_relaxed);
}

bool ReadSettings(const wchar_t* name, std::string* out) {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    std::wstring full = path;
    const size_t slash = full.find_last_of(L"\\/");
    full.resize(slash == std::wstring::npos ? 0 : slash + 1);
    full += name;
    HANDLE f = CreateFileW(full.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    char buf[4096];
    DWORD got = 0;
    const BOOL ok = ReadFile(f, buf, sizeof(buf), &got, nullptr);
    CloseHandle(f);
    if (ok) out->assign(buf, got);
    return ok != FALSE;
}

bool TryOutput(char* text, size_t size) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool ok = false;
    {
        Output out;
        HRESULT hr = out.Open();
        const UINT32 frames = out.Frames();
        const bool muted = SUCCEEDED(hr) && out.Muted();
        if (SUCCEEDED(hr)) hr = out.Fill(true);
        ok = SUCCEEDED(hr);
        std::snprintf(text, size, "0x%08lX, a buffer of %u frames%s", Code(hr), frames, muted ? ", muted in the volume mixer" : "");
        out.End();
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return ok;
}

}  // namespace rv::sound
