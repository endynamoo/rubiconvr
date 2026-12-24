#define DIRECTINPUT_VERSION 0x0800
#include "input/StickReader.h"

#include <windows.h>

#include <dinput.h>
#include <wrl/client.h>

#include <algorithm>
#include <cwctype>

namespace rv::sticks {
namespace {
using Microsoft::WRL::ComPtr;

constexpr LONG kFull = 10000;
const DWORD kAxisAt[kAxes] = {DIJOFS_X, DIJOFS_Y, DIJOFS_Z, DIJOFS_RX, DIJOFS_RY, DIJOFS_RZ, DIJOFS_SLIDER(0), DIJOFS_SLIDER(1)};

std::string Utf8(const wchar_t* w) {
    char t[MAX_PATH * 3]{};
    WideCharToMultiByte(CP_UTF8, 0, w, -1, t, sizeof(t) - 1, nullptr, nullptr);
    std::string s = t;
    // Some call themselves " VKBsim Gladiator EVO  R    "
    std::string out;
    for (const char c : s) {
        if (static_cast<unsigned char>(c) < 0x20) continue;
        if (c == ' ' && (out.empty() || out.back() == ' ')) continue;
        out += c;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out.substr(0, 60);
}

// Every HID on the PC, by its path: what changes when something is plugged in, and which of them are Xbox pads ("IG_" in the path, Microsoft's own advice).
std::vector<std::wstring> HidPaths() {
    std::vector<std::wstring> paths;
    UINT count = 0;
    if (GetRawInputDeviceList(nullptr, &count, sizeof(RAWINPUTDEVICELIST)) != 0 || !count) return paths;
    std::vector<RAWINPUTDEVICELIST> list(count + 8);
    count = static_cast<UINT>(list.size());
    const UINT got = GetRawInputDeviceList(list.data(), &count, sizeof(RAWINPUTDEVICELIST));
    if (got == static_cast<UINT>(-1)) return paths;
    for (UINT i = 0; i < got; ++i) {
        if (list[i].dwType != RIM_TYPEHID) continue;
        wchar_t name[512]{};
        UINT size = 511;
        if (GetRawInputDeviceInfoW(list[i].hDevice, RIDI_DEVICENAME, name, &size) == static_cast<UINT>(-1)) continue;
        std::wstring n = name;
        for (wchar_t& c : n) c = static_cast<wchar_t>(std::towupper(c));
        paths.push_back(std::move(n));
    }
    std::sort(paths.begin(), paths.end());
    return paths;
}
bool IsXboxPad(const std::vector<std::wstring>& paths, uint16_t vendor, uint16_t product) {
    wchar_t want[40];
    swprintf_s(want, L"VID_%04X&PID_%04X", vendor, product);
    return std::any_of(paths.begin(), paths.end(), [&](const std::wstring& p) { return p.find(L"IG_") != std::wstring::npos && p.find(want) != std::wstring::npos; });
}
}  // namespace

struct Reader::Parts {
    struct One {
        ComPtr<IDirectInputDevice8W> device;
        std::wstring path;
    };
    ComPtr<IDirectInput8W> input;
    HWND window = nullptr;  // DirectInput wants one; it is never seen, and gets no messages but its own
    bool tried = false, lost = false, looked = false;
    uint64_t reopened = 0;  // when a stick that could not be read made us open them all again
    std::vector<std::wstring> paths;
    std::vector<GUID> instances;  // every game controller Windows has, ours or not, as it lists them
    std::vector<One> open;
    std::vector<Live> live;

    bool Ready() {
        if (input) return true;
        if (tried) return false;
        tried = true;
        HMODULE m = LoadLibraryExW(L"dinput8.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);  // Windows' own, whatever lies in the game's folder
        using Make = HRESULT(WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, LPUNKNOWN);
        const auto make = m ? reinterpret_cast<Make>(GetProcAddress(m, "DirectInput8Create")) : nullptr;
        if (!make || FAILED(make(GetModuleHandleW(nullptr), DIRECTINPUT_VERSION, IID_IDirectInput8W, reinterpret_cast<void**>(input.GetAddressOf()), nullptr))) return false;
        window = CreateWindowExW(0, L"STATIC", L"Rubicon Eyes sticks", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
        return true;
    }

    void Open(const DIDEVICEINSTANCEW& it) {
        const uint16_t vendor = LOWORD(it.guidProduct.Data1), product = HIWORD(it.guidProduct.Data1);
        if (IsXboxPad(paths, vendor, product) || open.size() >= 16) return;
        One o;
        if (FAILED(input->CreateDevice(it.guidInstance, o.device.GetAddressOf(), nullptr)) || FAILED(o.device->SetDataFormat(&c_dfDIJoystick2))) return;
        o.device->SetCooperativeLevel(window, DISCL_BACKGROUND | DISCL_NONEXCLUSIVE);
        DIPROPRANGE range{{sizeof(DIPROPRANGE), sizeof(DIPROPHEADER), 0, DIPH_DEVICE}, -kFull, kFull};
        o.device->SetProperty(DIPROP_RANGE, &range.diph);
        DIPROPDWORD dead{{sizeof(DIPROPDWORD), sizeof(DIPROPHEADER), 0, DIPH_DEVICE}, 0};
        o.device->SetProperty(DIPROP_DEADZONE, &dead.diph);  // ours is round and smaller
        DIPROPGUIDANDPATH where{{sizeof(DIPROPGUIDANDPATH), sizeof(DIPROPHEADER), 0, DIPH_DEVICE}, {}, {}};
        if (SUCCEEDED(o.device->GetProperty(DIPROP_GUIDANDPATH, &where.diph))) o.path = where.wszPath;
        Live l;
        l.device.id = {vendor, product, 0};
        l.device.name = Utf8(it.tszProductName);
        l.device.gamepad = (it.wUsagePage == 1 && it.wUsage == 5) || GET_DIDEVICE_TYPE(it.dwDevType) == DI8DEVTYPE_GAMEPAD;
        DIDEVCAPS caps{sizeof(DIDEVCAPS)};
        if (SUCCEEDED(o.device->GetCapabilities(&caps))) {
            l.device.buttons = static_cast<int>((std::min<DWORD>)(caps.dwButtons, kButtons));
            l.device.hats = static_cast<int>((std::min<DWORD>)(caps.dwPOVs, kHats));
        }
        for (int a = 0; a < kAxes; ++a) {
            DIDEVICEOBJECTINSTANCEW object{sizeof(DIDEVICEOBJECTINSTANCEW)};
            if (SUCCEEDED(o.device->GetObjectInfo(&object, kAxisAt[a], DIPH_BYOFFSET))) l.device.axes |= 1u << a;
        }
        o.device->Acquire();
        open.push_back(std::move(o));
        live.push_back(std::move(l));
    }

    void Close() {
        for (One& o : open)
            if (o.device) o.device->Unacquire();
        open.clear();
        live.clear();
    }

    // Two of the same make: the one at the lower path is the first, today and tomorrow, as long as they stay in their sockets
    void Number() {
        std::vector<size_t> order(open.size());
        for (size_t i = 0; i < order.size(); ++i) order[i] = i;
        std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            const Id &x = live[a].device.id, &y = live[b].device.id;
            return x.vendor != y.vendor ? x.vendor < y.vendor : x.product != y.product ? x.product < y.product : _wcsicmp(open[a].path.c_str(), open[b].path.c_str()) < 0;
        });
        std::vector<One> sortedOpen;
        std::vector<Live> sortedLive;
        for (const size_t i : order) {
            sortedOpen.push_back(std::move(open[i]));
            sortedLive.push_back(std::move(live[i]));
            Id& id = sortedLive.back().device.id;
            const size_t n = sortedLive.size();
            id.nth = n > 1 && sortedLive[n - 2].device.id.vendor == id.vendor && sortedLive[n - 2].device.id.product == id.product ? sortedLive[n - 2].device.id.nth + 1 : 1;
        }
        open = std::move(sortedOpen);
        live = std::move(sortedLive);
    }
};

Reader::Reader() : parts_(std::make_unique<Parts>()) {}
Reader::~Reader() {
    parts_->Close();
    if (parts_->window) DestroyWindow(parts_->window);
}

bool Reader::Look() {
    Parts& p = *parts_;
    std::vector<std::wstring> paths = HidPaths();
    // One that is there and cannot be read (a driver, another program) must not have all of them opened anew every second: once in ten
    const uint64_t t = GetTickCount64();
    const bool again = p.lost && (!p.reopened || t - p.reopened >= 10000);
    if (p.looked && !again && paths == p.paths) return false;
    if (p.looked && !again && p.input) {   // a mouse or a headset came or went: the sticks stay open, and nothing on them is let go
        std::vector<GUID> there;
        p.input->EnumDevices(
            DI8DEVCLASS_GAMECTRL,
            [](const DIDEVICEINSTANCEW* it, void* to) -> BOOL {
                static_cast<std::vector<GUID>*>(to)->push_back(it->guidInstance);
                return DIENUM_CONTINUE;
            },
            &there, DIEDFL_ATTACHEDONLY);
        const bool same = there.size() == p.instances.size() && std::equal(there.begin(), there.end(), p.instances.begin(), [](const GUID& a, const GUID& b) { return IsEqualGUID(a, b) != 0; });
        if (same) return p.paths = std::move(paths), false;
    }
    if (again) p.reopened = t;
    p.looked = true;
    p.lost = false;
    p.paths = std::move(paths);
    if (!p.Ready()) return false;
    const std::vector<Device> before = Devices();
    p.Close();
    p.instances.clear();
    p.input->EnumDevices(
        DI8DEVCLASS_GAMECTRL,
        [](const DIDEVICEINSTANCEW* it, void* self) -> BOOL {
            static_cast<Parts*>(self)->instances.push_back(it->guidInstance);
            static_cast<Parts*>(self)->Open(*it);
            return DIENUM_CONTINUE;
        },
        &p, DIEDFL_ATTACHEDONLY);
    p.Number();
    const std::vector<Device> now = Devices();
    return now.size() != before.size() || !std::equal(now.begin(), now.end(), before.begin(), [](const Device& a, const Device& b) { return a.id == b.id; });
}

std::vector<Device> Reader::Devices() const {
    std::vector<Device> all;
    for (const Live& l : parts_->live) all.push_back(l.device);
    return all;
}

const std::vector<Live>& Reader::Read() {
    Parts& p = *parts_;
    for (size_t i = 0; i < p.open.size(); ++i) {
        IDirectInputDevice8W* const d = p.open[i].device.Get();
        DIJOYSTATE2 s{};
        d->Poll();
        HRESULT r = d->GetDeviceState(sizeof(s), &s);
        if (r == DIERR_INPUTLOST || r == DIERR_NOTACQUIRED) {
            d->Acquire();
            d->Poll();
            r = d->GetDeviceState(sizeof(s), &s);
        }
        State now;
        if (FAILED(r)) {
            p.lost = true;
        } else {
            const LONG axes[kAxes] = {s.lX, s.lY, s.lZ, s.lRx, s.lRy, s.lRz, s.rglSlider[0], s.rglSlider[1]};
            for (int a = 0; a < kAxes; ++a) now.axis[a] = p.live[i].device.HasAxis(a) ? static_cast<float>(axes[a]) / static_cast<float>(kFull) : 0.0f;
            for (int h = 0; h < kHats; ++h) now.hat[h] = LOWORD(s.rgdwPOV[h]) == 0xFFFF ? -1 : static_cast<int>(s.rgdwPOV[h] % 36000);
            for (int b = 0; b < kButtons; ++b)
                if (s.rgbButtons[b] & 0x80) now.button[b / 64] |= 1ull << (b % 64);
        }
        p.live[i].now = now;
    }
    return p.live;
}

}  // namespace rv::sticks
