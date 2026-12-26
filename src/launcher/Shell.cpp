// The launcher's window (Shell.h): Windows' messages turned into the kit's events, the page drawn into a picture and the
// picture shown, and what a page may ask of the window (Page.h's Host).
//
// From Genkō's launcher (endynamoo/tsushimavr, MIT, same author, src/launcher/Launcher.cpp): the dark title bar, every
// size through the screen's scaling, slow work on threads that report back with a message.
#include <windows.h>
#include <windowsx.h>

#include <dwmapi.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <memory>

#include "launcher/Canvas2D.h"
#include "launcher/Pages.h"
#include "launcher/Shell.h"
#include "launcher/ShellFrame.h"
#include "launcher/Start.h"
#include "mod_version.h"

namespace rv::ui {
namespace {

constexpr UINT kDoneMessage = WM_APP + 1;    // lParam: a Job whose work is done
constexpr UINT kRedrawMessage = WM_APP + 2;
constexpr UINT_PTR kTimer = 1;
constexpr UINT kTimerMs = 100;
constexpr int kNoteTicks = 50;               // the bottom line stays 5 s

struct Job {
    std::function<void()> work, done;
    HWND window = nullptr;
};

std::wstring VersionText() {
    const std::string v = RUBICONVR_VERSION;
    return std::wstring(v.begin(), v.end());
}

class Shell final : public Host {
public:
    explicit Shell(bool picture) : picture_(picture) {
        if (picture_) {
            places_ = {L"Rubicon Eyes\\", L"Game\\", L"Data\\"};  // no drive: the release check looks for the build PC's folders
        } else {
            places_.launcher = start::ExeDir();
            places_.data = start::DataDir();
            FindAgain();
        }
        Pages made = MakePages(*this, [this] {
            if (Page* page = frame.Current()) page->Leave();
        });
        frame.pages = std::move(made.all);
        home = made.home;
        frame.version = VersionText();
    }

    // --- Host ---
    void Redraw() override {
        if (window_) PostMessageW(window_, kRedrawMessage, 0, 0);
    }
    void Work(std::function<void()> work, std::function<void()> done) override {
        if (picture_) return;
        auto job = std::make_unique<Job>(Job{std::move(work), std::move(done), window_});
        HANDLE thread = CreateThread(
            nullptr, 0,
            [](void* p) -> DWORD {
                auto* held = static_cast<Job*>(p);
                held->work();
                // If the window is gone the program is ending: nobody wants the answer.
                if (!PostMessageW(held->window, kDoneMessage, 0, reinterpret_cast<LPARAM>(held))) delete held;
                return 0;
            },
            job.get(), 0, nullptr);
        if (thread) {
            CloseHandle(thread);
            job.release();
        } else {  // no thread to be had: do it here, late rather than never
            job->work();
            if (job->done) job->done();
        }
    }
    void Ask(Question question) override { asked_ = std::make_unique<Question>(std::move(question)), Redraw(); }
    void Say(std::wstring line) override { frame.note = std::move(line), noteTicks_ = kNoteTicks, Redraw(); }
    void Go(std::wstring_view page) override { frame.Go(page), Redraw(); }
    void Close() override {
        if (window_) PostMessageW(window_, WM_CLOSE, 0, 0);
    }
    void KeepOpen(std::wstring why) override { keepOpen_ = std::move(why); }
    const Places& Where() const override { return places_; }
    void FindAgain() override {
        if (!picture_) places_.game = start::FindGame().dir;
    }
    bool GameRunning() override { return !picture_ && start::GameRunning(); }
    bool Open(const std::wstring& what) override {
        if (picture_ || what.empty()) return false;
        const bool web = what.compare(0, 8, L"https://") == 0;
        if (!web && !start::Exists(what)) return false;
        return reinterpret_cast<INT_PTR>(ShellExecuteW(window_, L"open", what.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) > 32;
    }
    bool Copy(const std::wstring& text) override {
        if (picture_ || !OpenClipboard(window_)) return false;
        std::wstring lines;
        for (size_t i = 0; i < text.size(); ++i) {
            if (text[i] == L'\n' && (i == 0 || text[i - 1] != L'\r')) lines += L'\r';
            lines += text[i];
        }
        bool ok = false;
        const size_t bytes = (lines.size() + 1) * sizeof(wchar_t);
        if (HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
            if (void* to = GlobalLock(memory)) {
                memcpy(to, lines.c_str(), bytes);
                GlobalUnlock(memory);
                EmptyClipboard();
                ok = SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
            }
            if (!ok) GlobalFree(memory);
        }
        CloseClipboard();
        return ok;
    }
    std::wstring PickFolder(const std::wstring& title) override {
        using Microsoft::WRL::ComPtr;
        ComPtr<IFileOpenDialog> dialog;
        ComPtr<IShellItem> item;
        std::wstring out;
        DWORD options = 0;
        if (picture_ || FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return out;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        dialog->SetTitle(title.c_str());
        PWSTR path = nullptr;
        if (SUCCEEDED(dialog->Show(window_)) && SUCCEEDED(dialog->GetResult(&item)) &&
            SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
            out = path;
            if (!out.empty() && out.back() != L'\\') out += L'\\';
        }
        CoTaskMemFree(path);
        return out;
    }
    void Log(const std::string& line) override { start::Log("%s", line.c_str()); }
    bool Picture() const override { return picture_; }

    // --- Drawing ---
    // The page in a picture of that many pixels. The rows that stand in the middle know their width after the first run.
    bool Draw(int width, int height, float scale, int runs = 1) {
        frame.quiet = home && home->Quiet();
        const Size size{static_cast<float>(width) / scale, static_cast<float>(height) / scale};
        for (int i = 0; i < runs; ++i) {
            if (!canvas.Start(width, height, scale, look::kGround)) return false;
            kit.Run(canvas, size, Kit::Pass::Draw, {}, [&](Kit& k) { frame.Show(k, size); });
            if (!canvas.Finish()) return false;
        }
        return true;
    }

    // What was asked for while a page ran.
    void TakeUp() {
        frame.Settle(kit);
        if (asked_ && !frame.question) {
            frame.question = std::move(*asked_);
            asked_.reset();
            kit.DropFocus();
        }
    }

    // --- The window ---
    int Run(HINSTANCE instance, const std::wstring& page);

    ShellFrame frame;
    Kit kit;
    Canvas2D canvas;
    HomePage* home = nullptr;

private:
    static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM w, LPARAM l) {
        auto* shell = reinterpret_cast<Shell*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            shell = static_cast<Shell*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            shell->window_ = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(shell));
        }
        return shell ? shell->Message(message, w, l) : DefWindowProcW(window, message, w, l);
    }

    float Scale() const { return static_cast<float>(GetDpiForWindow(window_)) / 96.0f; }
    Size Units() const {
        RECT client{};
        GetClientRect(window_, &client);
        return {static_cast<float>(client.right) / Scale(), static_cast<float>(client.bottom) / Scale()};
    }
    Point At(LPARAM l) const { return {static_cast<float>(GET_X_LPARAM(l)) / Scale(), static_cast<float>(GET_Y_LPARAM(l)) / Scale()}; }

    void Event(const Input& input) {
        const Size size = Units();
        if (size.w <= 0 || size.h <= 0) return;
        if (!frame.Press(input)) kit.Run(canvas, size, Kit::Pass::Event, input, [&](Kit& k) { frame.Show(k, size); });
        Settle();
    }
    void Settle() {
        TakeUp();
        InvalidateRect(window_, nullptr, FALSE);
    }

    void Paint() {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window_, &paint);
        RECT client{};
        GetClientRect(window_, &client);
        const int width = client.right, height = client.bottom;
        if (width > 0 && height > 0) {
            if (Draw(width, height, Scale())) {
                BITMAPINFO info{};
                info.bmiHeader.biSize = sizeof(info.bmiHeader);
                info.bmiHeader.biWidth = width, info.bmiHeader.biHeight = -height;  // the top line first
                info.bmiHeader.biPlanes = 1, info.bmiHeader.biBitCount = 32, info.bmiHeader.biCompression = BI_RGB;
                SetDIBitsToDevice(dc, 0, 0, static_cast<DWORD>(width), static_cast<DWORD>(height), 0, 0, 0, static_cast<UINT>(height),
                                  canvas.Pixels(), &info, DIB_RGB_COLORS);
            } else {
                FillRect(dc, &client, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
            }
        }
        EndPaint(window_, &paint);
    }

    void Tick() {
        if (IsIconic(window_)) return;
        kit.Beat();
        bool again = false;
        if (Page* page = frame.Current()) again = page->Tick();
        if (home && frame.Current() != home) again = home->Background() || again;
        if (!frame.note.empty() && --noteTicks_ <= 0) frame.note.clear(), again = true;
        if (again) Settle();
    }

    static Key KeyOf(WPARAM w) {
        switch (w) {
            case VK_TAB: return Key::Tab;
            case VK_RETURN: return Key::Enter;
            case VK_SPACE: return Key::Space;
            case VK_ESCAPE: return Key::Escape;
            case VK_LEFT: return Key::Left;
            case VK_RIGHT: return Key::Right;
            case VK_UP: return Key::Up;
            case VK_DOWN: return Key::Down;
            case VK_PRIOR: return Key::PageUp;
            case VK_NEXT: return Key::PageDown;
            case VK_HOME: return Key::Home;
            case VK_END: return Key::End;
            default: return Key::None;
        }
    }

    LRESULT Message(UINT message, WPARAM w, LPARAM l) {
        Input input;
        switch (message) {
            case WM_PAINT: Paint(); return 0;
            case WM_ERASEBKGND: return 1;
            case WM_SIZE: InvalidateRect(window_, nullptr, FALSE); return 0;
            case WM_GETMINMAXINFO: {
                const UINT dpi = GetDpiForWindow(window_);
                RECT least{0, 0, MulDiv(static_cast<int>(look::kWindowMinW), static_cast<int>(dpi), 96),
                           MulDiv(static_cast<int>(look::kWindowMinH), static_cast<int>(dpi), 96)};
                AdjustWindowRectExForDpi(&least, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
                // On a small screen with a large scaling the least window must still fit it.
                MONITORINFO monitor{sizeof(monitor)};
                GetMonitorInfoW(MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST), &monitor);
                auto* limits = reinterpret_cast<MINMAXINFO*>(l);
                limits->ptMinTrackSize.x = std::min(least.right - least.left, monitor.rcWork.right - monitor.rcWork.left);
                limits->ptMinTrackSize.y = std::min(least.bottom - least.top, monitor.rcWork.bottom - monitor.rcWork.top);
                return 0;
            }
            case WM_DPICHANGED: {
                const RECT* r = reinterpret_cast<const RECT*>(l);
                SetWindowPos(window_, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
                InvalidateRect(window_, nullptr, FALSE);
                return 0;
            }
            case WM_MOUSEMOVE: {
                if (!tracking_) {
                    TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window_, 0};
                    tracking_ = TrackMouseEvent(&track) != FALSE;
                }
                input.kind = Input::Move, input.at = At(l);
                Event(input);
                return 0;
            }
            case WM_MOUSELEAVE:
                tracking_ = false;
                input.kind = Input::Leave;
                Event(input);
                return 0;
            case WM_LBUTTONDOWN:
                SetCapture(window_);
                input.kind = Input::Down, input.at = At(l);
                Event(input);
                return 0;
            case WM_LBUTTONUP:
                input.kind = Input::Up, input.at = At(l);
                Event(input);
                ReleaseCapture();
                return 0;
            case WM_MOUSEWHEEL: {
                POINT at{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
                ScreenToClient(window_, &at);
                input.kind = Input::Wheel;
                input.at = {static_cast<float>(at.x) / Scale(), static_cast<float>(at.y) / Scale()};
                input.wheel = static_cast<float>(GET_WHEEL_DELTA_WPARAM(w)) / WHEEL_DELTA;
                Event(input);
                return 0;
            }
            case WM_KEYDOWN:
                input.kind = Input::KeyDown, input.key = KeyOf(w), input.shift = GetKeyState(VK_SHIFT) < 0;
                if (input.key == Key::None) break;
                // Held down, Enter and Space press once.
                if ((l & (1 << 30)) && (input.key == Key::Enter || input.key == Key::Space)) return 0;
                Event(input);
                return 0;
            case WM_ACTIVATE:
                // Back from Steam or the headset's program: things may be different now.
                if (LOWORD(w) != WA_INACTIVE && shown_ && home && frame.Current() == home) home->Look();
                break;
            case WM_TIMER: Tick(); return 0;
            case kRedrawMessage: Settle(); return 0;
            case kDoneMessage: {
                std::unique_ptr<Job> job(reinterpret_cast<Job*>(l));
                if (job->done) job->done();
                Settle();
                return 0;
            }
            case WM_COPYDATA: {  // a second launcher was started: this one comes to the front, on the page it was given
                const auto* data = reinterpret_cast<const COPYDATASTRUCT*>(l);
                if (!data || data->dwData != kComeForward || data->cbData % sizeof(wchar_t) != 0 || data->cbData > 256) return FALSE;
                const std::wstring page(static_cast<const wchar_t*>(data->lpData), data->cbData / sizeof(wchar_t));
                if (IsIconic(window_)) ShowWindow(window_, SW_RESTORE);
                SetForegroundWindow(window_);
                Go(page);
                return TRUE;
            }
            case WM_CLOSE:
                if (!keepOpen_.empty()) {
                    Say(keepOpen_);
                    return 0;
                }
                if (Page* page = frame.Current()) page->Leave();
                DestroyWindow(window_);
                return 0;
            case WM_DESTROY: PostQuitMessage(0); return 0;
            default: break;
        }
        return DefWindowProcW(window_, message, w, l);
    }

    static constexpr ULONG_PTR kComeForward = 0x52454631;  // "REF1"
    // One name for each copy of the launcher, so a second start finds only the same copy's window.
    static std::wstring ClassName() {
        uint64_t hash = 1469598103934665603ull;
        for (wchar_t c : start::ExeDir()) hash = (hash ^ static_cast<uint64_t>(towlower(c))) * 1099511628211ull;
        return L"RubiconVRLauncher-" + std::to_wstring(hash);
    }

    const bool picture_;
    HWND window_ = nullptr;
    Places places_;
    std::unique_ptr<Question> asked_;
    std::wstring keepOpen_;
    int noteTicks_ = 0;
    bool tracking_ = false, shown_ = false;
};

int Shell::Run(HINSTANCE instance, const std::wstring& page) {
    const std::wstring name = ClassName();
    if (HWND other = FindWindowW(name.c_str(), nullptr)) {
        COPYDATASTRUCT data{kComeForward, static_cast<DWORD>(page.size() * sizeof(wchar_t)), const_cast<wchar_t*>(page.data())};
        DWORD process = 0;
        GetWindowThreadProcessId(other, &process);
        AllowSetForegroundWindow(process);
        DWORD_PTR came = 0;
        if (SendMessageTimeoutW(other, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&data), SMTO_ABORTIFHUNG, 3000, &came) && came) return 0;
    }
    if (!canvas.Ready()) {
        start::Log("window: Direct2D or DirectWrite is missing");
        MessageBoxW(nullptr, L"This PC has no Direct2D, which this window is drawn with. Install the newest Windows updates, then try again.",
                    L"Rubicon Eyes", MB_ICONINFORMATION);
        return 1;
    }

    WNDCLASSW wc{};
    wc.lpfnWndProc = Proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));  // Launcher.rc
    wc.lpszClassName = name.c_str();
    RegisterClassW(&wc);

    // In the middle of the screen the pointer is on, never larger than its free part.
    POINT pointer{};
    GetCursorPos(&pointer);
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromPoint(pointer, MONITOR_DEFAULTTOPRIMARY), &monitor);
    const RECT& free = monitor.rcWork;
    if (!CreateWindowExW(0, name.c_str(), L"Rubicon Eyes", WS_OVERLAPPEDWINDOW, free.left, free.top, 100, 100, nullptr, nullptr, instance, this)) {
        start::Log("window: CreateWindowExW failed (error %lu)", GetLastError());
        return 1;
    }
    const int dpi = static_cast<int>(GetDpiForWindow(window_));
    RECT size{0, 0, MulDiv(static_cast<int>(look::kWindowW), dpi, 96), MulDiv(static_cast<int>(look::kWindowH), dpi, 96)};
    AdjustWindowRectExForDpi(&size, WS_OVERLAPPEDWINDOW, FALSE, 0, static_cast<UINT>(dpi));
    const int width = std::min<int>(size.right - size.left, free.right - free.left);
    const int height = std::min<int>(size.bottom - size.top, free.bottom - free.top);
    SetWindowPos(window_, nullptr, free.left + (free.right - free.left - width) / 2, free.top + (free.bottom - free.top - height) / 2,
                 width, height, SWP_NOZORDER | SWP_NOACTIVATE);
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(window_, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    const COLORREF night = RGB(0x0D, 0x0C, 0x0B);  // look::kNight; Windows 11 only, elsewhere it does nothing
    DwmSetWindowAttribute(window_, DWMWA_CAPTION_COLOR, &night, sizeof(night));

    if (frame.Find(page) > 0) {
        frame.Go(page);  // Settle opens it
    } else if (frame.Current()) {
        frame.Current()->Open();
    }
    Settle();
    ShowWindow(window_, SW_SHOWNORMAL);
    shown_ = true;
    SetTimer(window_, kTimer, kTimerMs, nullptr);

    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}

// One page in a file: what is wrong with it, or nothing.
std::wstring ShotOne(Shell& shell, const std::wstring& page, const std::wstring& file, const ShellWords& words, int percent) {
    const bool tall = words.tall;
    std::wstring name = page, stage, press;
    if (const size_t plus = name.find(L'+'); plus != std::wstring::npos) press = name.substr(plus + 1), name.resize(plus);
    if (const size_t dot = name.find(L'.'); dot != std::wstring::npos) stage = name.substr(dot + 1), name.resize(dot);
    if (shell.frame.Find(name) < 0) return L"There is no page \"" + name + L"\".";
    shell.kit.DropFocus();  // nothing of the picture before
    shell.frame.question.reset();
    constexpr const wchar_t* kStages[] = {L"Looking", L"NoGame", L"NotInstalled", L"Installing", L"Ready", L"UpdateThere", L"GameRunning", L"Wrong"};
    int at = stage.empty() ? static_cast<int>(Stage::Ready) : -1;
    for (int i = 0; i < static_cast<int>(std::size(kStages)); ++i) {
        if (_wcsicmp(stage.c_str(), kStages[i]) == 0) at = i;
    }
    if (at < 0 && shell.frame.pages[static_cast<size_t>(shell.frame.Find(name))]->Example(stage)) at = static_cast<int>(Stage::Ready);
    if (at < 0) return L"There is no stage \"" + stage + L"\".";
    shell.home->Example(static_cast<Stage>(at));
    shell.frame.Go(name);
    shell.TakeUp();

    percent = std::clamp(percent, 50, 400);
    const float scale = static_cast<float>(percent) / 100;
    const float wide = words.width > 0 ? std::clamp(static_cast<float>(words.width), look::kWindowMinW, 4000.0f) : look::kWindowW;
    const float high = words.height > 0 ? std::clamp(static_cast<float>(words.height), look::kWindowMinH, 4000.0f) : look::kWindowH;
    const int width = static_cast<int>(wide * scale);
    int height = static_cast<int>(high * scale);
    if (!press.empty()) {
        const Size size{wide, high};
        if (!shell.kit.Press(shell.canvas, size, press, [&](Kit& k) { shell.frame.Show(k, size); })) return L"There is no \"" + press + L"\" to press.";
        shell.TakeUp();
    }
    if (!shell.Draw(width, height, scale, 2)) return L"The picture could not be drawn.";
    if (tall) {
        height = std::clamp(static_cast<int>(shell.kit.ContentHeight(L"page") * scale) + 1, height, 12000);
        if (!shell.Draw(width, height, scale)) return L"The picture could not be drawn.";
    }
    if (!shell.canvas.Save(file)) return L"The picture could not be written: " + file;
    std::wstring said;
    for (const std::wstring& text : shell.kit.cut()) said += L"Cut off on " + page + L" at " + std::to_wstring(percent) + L" %: " + text + L"\n";
    return said;
}

}  // namespace

int RunShell(HINSTANCE instance, const ShellWords& words) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(com)) start::Log("window: CoInitializeEx failed (0x%08lX)", static_cast<unsigned long>(com));
    auto* shell = new Shell(false);
    const int code = shell->Run(instance, words.page);
    // A headset's runtime that hangs may still hold one of our threads: end without waiting for it, and without
    // taking apart what it might touch.
    ExitProcess(static_cast<UINT>(code));
}

std::wstring ShotPage(const ShellWords& words) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return L"COM did not start.";
    Shell shell(true);
    if (!shell.canvas.Ready()) return L"Direct2D or DirectWrite is missing.";
    if (_wcsicmp(words.page.c_str(), L"all") != 0) return ShotOne(shell, words.page, words.picture, words, words.percent);
    std::wstring folder = words.picture, said;
    if (folder.back() != L'\\') folder += L'\\';
    CreateDirectoryW(folder.c_str(), nullptr);
    std::vector<std::wstring> names;
    for (const auto& page : shell.frame.pages) names.push_back(page->Name());
    for (const wchar_t* stage : {L"Looking", L"NoGame", L"NotInstalled", L"Installing", L"UpdateThere", L"GameRunning", L"Wrong", L"Nvidia+Upscaling", L"Other+Upscaling", L"Fsr",
                                 L"Asking", L"Getting", L"Waiting", L"Failed", L"Missing", L"Dlss"}) {
        names.push_back(std::wstring(L"Home.") + stage);
    }
    names.push_back(L"Controls.Index"), names.push_back(L"Controls.Frame");
    names.push_back(L"Comfort.Strong"), names.push_back(L"Comfort.Mix");
    for (const std::wstring& name : names) {
        for (int percent : {100, 150, 200}) {
            said += ShotOne(shell, name, folder + name + L"-" + std::to_wstring(percent) + L".png", words, percent);
        }
    }
    return said;
}

}  // namespace rv::ui
