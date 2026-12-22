// The reload's sounds: the thread, the settings file and Windows' output (reload/ReloadSound.h). WASAPI, shared
// mode, from Microsoft's documentation; the sounds and the mixing are pure (ReloadSynth.h, ReloadSoundLogic.h).
#include "reload/ReloadSound.h"

#include <windows.h>

#include <mmreg.h>

#include <audioclient.h>
#include <avrt.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdio>
#include <string>
#include <vector>

#include "common/Exiting.h"
#include "common/Log.h"
#include "reload/ReloadSoundLogic.h"

namespace rv::reloadsound {
namespace {

using Microsoft::WRL::ComPtr;
using namespace rv::reload;

constexpr const wchar_t* kFile = L"rubiconvr_reload.txt";
constexpr uint64_t kPollMs = 1000;
constexpr uint64_t kRetryMs = 5000;    // no output: this long until the next try
constexpr uint32_t kStaleMs = 300;     // a sound this late would be a lie: left out
constexpr uint64_t kIdleMs = 400;      // silent this long: the output stops (nothing runs between reloads)
constexpr REFERENCE_TIME kBuffer = 200000;  // 20 ms, in 100 ns

std::atomic<bool> g_started{false};
std::atomic<bool> g_on{false};  // the file is there, its volume is not 0 and the sounds are made
AskRing g_ring;
HANDLE g_kick = nullptr;

// The player's thread only, from here on.
std::vector<float> g_sound[kEvents][kWeights][synth::kTakes];
bool g_made = false;
Mixer g_mixer;
Takes g_takes;
float g_volume = 0;
std::wstring g_path;
std::string g_text;
bool g_hadFile = false;
uint32_t g_late = 0;

unsigned long Code(HRESULT hr) { return static_cast<unsigned long>(hr); }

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

    // The mixer's next samples into what is free of the buffer.
    HRESULT Fill(Mixer* mixer, float volume) {
        UINT32 queued = 0;
        HRESULT hr = client_->GetCurrentPadding(&queued);
        if (FAILED(hr) || queued >= frames_) return hr;
        BYTE* to = nullptr;
        const UINT32 n = frames_ - queued;
        hr = render_->GetBuffer(n, &to);
        if (FAILED(hr)) return hr;
        if (mixer) mixer->Render(reinterpret_cast<float*>(to), static_cast<int>(n), volume);
        return render_->ReleaseBuffer(n, mixer ? 0 : AUDCLNT_BUFFERFLAGS_SILENT);
    }

    // The first buffer is in before it starts.
    HRESULT Run(Mixer* mixer, float volume) {
        HRESULT hr = Fill(mixer, volume);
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

// ---- The settings ------------------------------------------------------------------------------------------------------

bool ReadFileText(std::string* out) {
    HANDLE f = CreateFileW(g_path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    char buf[4096];
    DWORD got = 0;
    const BOOL ok = ReadFile(f, buf, sizeof(buf), &got, nullptr);
    CloseHandle(f);
    if (ok) out->assign(buf, got);
    return ok != FALSE;
}

void PollFile() {
    std::string text;
    const bool has = ReadFileText(&text);
    if (has == g_hadFile && text == g_text) return;
    const float was = g_volume;
    const bool had = g_hadFile;
    g_hadFile = has;
    g_text = text;
    const SoundWord w = ParseSoundWord(text);
    g_volume = has ? w.volume : 0;
    if (!w.error.empty()) Log("reload sound: %ls: %s", kFile, w.error.c_str());
    if (g_volume == was && has == had) return;  // another part's word changed
    if (!has) Log("reload sound: off (%ls is gone)", kFile);
    else if (g_volume <= 0) Log("reload sound: off (%ls says sound 0)", kFile);
    else Log("reload sound: on, volume %.2f%s", g_volume, w.seen ? "" : " (no `sound` word in the file: the default)");
}

// One sound a turn at the lowest priority, with a rest between: the game keeps its cores. False: all are made.
bool MakeOne() {
    static int next = 0;
    static uint64_t began = 0;
    if (next == 0) {
        began = GetTickCount64();
        next = kWeights * synth::kTakes;  // Event::None has none
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    }
    const int e = next / (kWeights * synth::kTakes), w = next / synth::kTakes % kWeights, take = next % synth::kTakes;
    if (e < kEvents) {
        g_sound[e][w][take] = synth::Render(static_cast<Event>(e), static_cast<Weight>(w), take);
        ++next;
        return true;
    }
    size_t samples = 0;
    for (const auto& event : g_sound) {
        for (const auto& weight : event) {
            for (const auto& take_ : weight) samples += take_.size();
        }
    }
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
    Log("reload sound: %d sounds made in %llu ms, %.1f MB", (kEvents - 1) * kWeights * synth::kTakes,
        GetTickCount64() - began, static_cast<double>(samples * sizeof(float)) / 1e6);
    return false;
}

// ---- The thread ------------------------------------------------------------------------------------------------------------

void Hear(const Ask& a, uint64_t now) {
    if (AgeOf(a, now) > kStaleMs) {
        ++g_late;
        return;
    }
    const std::vector<float>& pcm = g_sound[static_cast<int>(a.event)][static_cast<int>(a.weight)][g_takes.Next(a.event)];
    g_mixer.Play(pcm, a.event, a.side, g_takes.Rate());
}

// One line each time it changes: silence from the volume mixer looks like a bug otherwise.
void SayMuted(Output* out) {
    static bool said = false;
    const bool muted = out->Muted();
    if (muted == said) return;
    said = muted;
    if (muted) {
        Log("reload sound: MUTED: the game is muted (or at 0) in Windows' volume mixer, and our sounds are part of it: they "
            "play in silence until it is unmuted there");
    } else {
        Log("reload sound: no longer muted in Windows' volume mixer");
    }
}

DWORD WINAPI Thread(void*) {
    const exiting::ThreadScope scope("reload sound");
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Output out;
    uint64_t lastPoll = 0, retryAt = 0, quietSince = 0;
    bool saidNone = false;
    int missed = 0;
    // The output lost or not there: one line until it is back.
    auto lost = [&](const char* what, HRESULT hr) {
        out.Close();
        g_mixer.Clear();
        retryAt = GetTickCount64() + kRetryMs;
        if (!saidNone) Log("reload sound: quiet: %s (0x%08lX); tried again every %llu s", what, Code(hr), kRetryMs / 1000);
        saidNone = true;
    };
    while (!exiting::Leaving()) {
        const uint64_t now = GetTickCount64();
        if (!out.Running() && (!lastPoll || now - lastPoll >= kPollMs)) {
            lastPoll = now;
            PollFile();
        }
        if (g_volume <= 0) {
            g_on.store(false, std::memory_order_release);
            out.Close();
            g_mixer.Clear();
            retryAt = 0;
            WaitForSingleObject(g_kick, 250);  // short: ExitProcess waits for us
            continue;
        }
        if (!g_made) {
            g_made = !MakeOne();
            Sleep(4);
            continue;
        }
        g_on.store(true, std::memory_order_release);
        if (!out.IsOpen() && now >= retryAt) {
            const HRESULT hr = out.Open();
            if (FAILED(hr)) {
                lost(hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND) ? "no sound output on this PC" : "the output could not be opened", hr);
            } else {
                Log("reload sound: the default output is open, a buffer of %u frames%s", out.Frames(), saidNone ? " (it is back)" : "");
                saidNone = false;
                SayMuted(&out);
            }
        }
        Ask a;
        while (g_ring.Take(&a)) {
            if (out.IsOpen()) Hear(a, now);
        }
        if (out.Running()) {
            const HRESULT hr = out.Fill(&g_mixer, g_volume);
            if (FAILED(hr)) {
                lost("the output went away", hr);
                continue;
            }
            if (g_mixer.Busy()) quietSince = now;
            else if (now - quietSince > kIdleMs) out.Stop();
        } else if (g_mixer.Busy()) {
            // A headset put on since the last reload: its output is the default now.
            HRESULT hr = out.Moved() ? out.Open() : S_OK;
            if (SUCCEEDED(hr)) hr = out.Run(&g_mixer, g_volume);
            if (FAILED(hr)) {
                lost("the output went away", hr);
                continue;
            }
            quietSince = now;
            missed = 0;
            SayMuted(&out);
        }
        if (!out.Running()) {
            WaitForSingleObject(g_kick, 250);
        } else if (WaitForSingleObject(out.Tick(), 100) == WAIT_OBJECT_0) {
            missed = 0;
        } else if (++missed >= 10) {
            missed = 0;
            lost("the output stopped asking for sound", AUDCLNT_E_DEVICE_INVALIDATED);
        }
    }
    g_on.store(false, std::memory_order_release);
    out.End();
    if (g_late || g_ring.Lost()) Log("reload sound: %u asked for too late, %u written over", g_late, g_ring.Lost());
    if (SUCCEEDED(com)) CoUninitialize();
    return 0;
}

}  // namespace

void Start() {
    if (g_started.exchange(true)) return;
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    g_path = path;
    const size_t slash = g_path.find_last_of(L"\\/");
    g_path.resize(slash == std::wstring::npos ? 0 : slash + 1);
    g_path += kFile;
    g_kick = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_kick) return;
    if (HANDLE t = CreateThread(nullptr, 0, Thread, nullptr, 0, nullptr)) CloseHandle(t);
}

void Play(Event event, Arm side, const Ammo& weapon) {
    if (event == Event::None || event >= Event::Count || !g_on.load(std::memory_order_acquire) || exiting::Quiet()) return;
    g_ring.Post({event, side, WeightOf(weapon), static_cast<uint32_t>(GetTickCount64()) & kAskMs});
    SetEvent(g_kick);
}

bool TryOutput(char* text, size_t size) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    bool ok = false;
    {
        Output out;
        HRESULT hr = out.Open();
        const UINT32 frames = out.Frames();
        const bool muted = SUCCEEDED(hr) && out.Muted();
        if (SUCCEEDED(hr)) hr = out.Fill(nullptr, 0);
        ok = SUCCEEDED(hr);
        std::snprintf(text, size, "0x%08lX, a buffer of %u frames%s", Code(hr), frames, muted ? ", muted in the volume mixer" : "");
        out.End();
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return ok;
}

}  // namespace rv::reloadsound
