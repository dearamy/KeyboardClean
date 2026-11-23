#include "app_ui.hpp"
#include "input_worker.hpp"
#include <commctrl.h>
#include <shellapi.h>
#include <wtsapi32.h>
#include <algorithm>
#include <cwchar>
#include <string>

#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace clean {
namespace {
constexpr UINT trayMessage = WM_APP + 2;
constexpr UINT trayId = 1;
constexpr wchar_t appName[] = L"KeyboardClean";
constexpr wchar_t preferences[] = L"Software\\KeyboardClean";
constexpr wchar_t instanceName[] = L"Local\\KeyboardClean.Instance";

const wchar_t* issueText(Issue issue) {
    switch (issue) {
    case Issue::releaseInput: return L"Release the shortcut and any mouse buttons, then try again.";
    case Issue::shortcutUnavailable: return L"The shortcut is in use. Start from this window or the tray.";
    case Issue::desktopUnavailable: return L"Open KeyboardClean on your active Windows desktop.";
    case Issue::keyboardHook: return L"Windows could not start the keyboard lock.";
    case Issue::mouseHook: return L"Windows could not start the mouse lock. Input is available.";
    case Issue::cursor: return L"Windows could not freeze the cursor. Input is available.";
    case Issue::sessionChanged: return L"Cleaning ended when the Windows session changed.";
    case Issue::powerChanged: return L"Cleaning ended when Windows went to sleep.";
    case Issue::displayChanged: return L"Cleaning ended when the display configuration changed.";
    case Issue::timedOut: return L"Timer finished. Input is available.";
    case Issue::shortcutUnlock: return L"Unlocked with Ctrl+Alt+Shift+K.";
    case Issue::cancelled: return L"Cleaning ended. Input is available.";
    default: return L"";
    }
}

class App {
public:
    explicit App(HINSTANCE instance) : instance_(instance) {
        DWORD value = 1, length = sizeof(value);
        if (RegGetValueW(HKEY_CURRENT_USER, preferences, L"LockPointer", RRF_RT_REG_DWORD,
                         nullptr, &value, &length) == ERROR_SUCCESS && value == 0) mode_ = Mode::keyboard;
    }
    int run();
private:
    static LRESULT CALLBACK dispatch(HWND, UINT, WPARAM, LPARAM);
    LRESULT message(UINT, WPARAM, LPARAM);
    HWND control(const wchar_t* type, const wchar_t* label, DWORD style, int id, int x, int y, int width, int height);
    void createControls();
    void redraw();
    void show(bool activate);
    void addTray();
    void trayMenu();
    void select(Mode mode);
    void redrawDiagnostics();
    void openDiagnostics();

    HINSTANCE instance_;
    HWND window_ = nullptr, keyboard_ = nullptr, both_ = nullptr, title_ = nullptr, hint_ = nullptr,
         status_ = nullptr, time_ = nullptr, progress_ = nullptr, action_ = nullptr;
    HWND logButton_ = nullptr, diagnosticStatus_ = nullptr;
    HFONT font_ = nullptr, heading_ = nullptr;
    UINT taskbarCreated_ = 0;
    int dpi_ = 96;
    Mode mode_ = Mode::both;
    Phase phase_ = Phase::ready;
    Issue issue_ = Issue::none;
    int seconds_ = 0, hold_ = 0;
    Diagnostics diagnostics_;
    InputWorker worker_{diagnostics_};
};

int App::run() {
    INITCOMMONCONTROLSEX common{sizeof(common), ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&common);
    dpi_ = static_cast<int>(GetDpiForSystem());
    WNDCLASSEXW type{sizeof(type)};
    type.lpfnWndProc = dispatch;
    type.hInstance = instance_;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    type.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    type.lpszClassName = windowClass;
    if (!RegisterClassExW(&type)) return 1;
    constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rect{0, 0, MulDiv(448, dpi_, 96), MulDiv(360, dpi_, 96)};
    AdjustWindowRectEx(&rect, style, FALSE, 0);
    if (!CreateWindowExW(0, windowClass, appName, style, CW_USEDEFAULT, CW_USEDEFAULT,
                        rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, instance_, this))
        return 1;
    show(true);
    MSG item{};
    while (GetMessageW(&item, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(window_, &item)) {
            TranslateMessage(&item);
            DispatchMessageW(&item);
        }
    }
    return 0;
}

LRESULT CALLBACK App::dispatch(HWND window, UINT code, WPARAM w, LPARAM l) {
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (code == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(l);
        app = static_cast<App*>(create->lpCreateParams);
        app->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    return app ? app->message(code, w, l) : DefWindowProcW(window, code, w, l);
}

HWND App::control(const wchar_t* type, const wchar_t* label, DWORD style, int id, int x, int y, int width, int height) {
    HWND result = CreateWindowExW(0, type, label, WS_CHILD | WS_VISIBLE | style, MulDiv(x, dpi_, 96),
        MulDiv(y, dpi_, 96), MulDiv(width, dpi_, 96), MulDiv(height, dpi_, 96), window_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance_, nullptr);
    SendMessageW(result, WM_SETFONT, reinterpret_cast<WPARAM>(font_), TRUE);
    return result;
}

void App::createControls() {
    NONCLIENTMETRICSW metrics{sizeof(metrics)};
    if (SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0)) {
        font_ = CreateFontIndirectW(&metrics.lfMessageFont);
        metrics.lfMessageFont.lfHeight = MulDiv(-20, dpi_, 96);
        metrics.lfMessageFont.lfWeight = FW_SEMIBOLD;
        heading_ = CreateFontIndirectW(&metrics.lfMessageFont);
    }
    title_ = control(L"STATIC", L"Cleaning Mode", 0, 0, 24, 21, 400, 29);
    if (heading_) SendMessageW(title_, WM_SETFONT, reinterpret_cast<WPARAM>(heading_), TRUE);
    keyboard_ = control(L"BUTTON", modeName(Mode::keyboard).data(), BS_AUTORADIOBUTTON | WS_TABSTOP | WS_GROUP,
                        keyboardOnly, 24, 64, 400, 26);
    both_ = control(L"BUTTON", L"Keyboard, Trackpad && Mouse", BS_AUTORADIOBUTTON,
                    keyboardAndPointer, 24, 94, 400, 26);
    hint_ = control(L"STATIC", L"", WS_GROUP | SS_NOPREFIX, 0, 24, 133, 400, 36);
    status_ = control(L"STATIC", L"", 0, statusText, 24, 187, 400, 38);
    time_ = control(L"STATIC", L"", 0, timeText, 24, 63, 400, 32);
    progress_ = control(PROGRESS_CLASSW, L"", 0, 0, 24, 166, 400, 10);
    action_ = control(L"BUTTON", L"Start Cleaning", BS_DEFPUSHBUTTON | WS_TABSTOP, startButton, 24, 244, 400, 34);
    diagnosticStatus_ = control(L"STATIC", L"", 0, 0, 24, 288, 400, 22);
    logButton_ = control(L"BUTTON", L"View Last Cleaning Log", BS_PUSHBUTTON | WS_TABSTOP, openLog,
                         24, 316, 400, 30);
    redraw();
}

void App::redraw() {
    const bool ready = phase_ == Phase::ready || phase_ == Phase::draining;
    const bool locked = phase_ == Phase::locked;
    const bool pointer = mode_ == Mode::both;
    SetWindowTextW(title_, ready ? L"Cleaning Mode" : locked ? L"Cleaning in Progress" : L"Starting Cleaning");
    ShowWindow(keyboard_, ready ? SW_SHOW : SW_HIDE);
    ShowWindow(both_, ready ? SW_SHOW : SW_HIDE);
    EnableWindow(keyboard_, phase_ == Phase::ready);
    EnableWindow(both_, phase_ == Phase::ready);
    SendMessageW(keyboard_, BM_SETCHECK, pointer ? BST_UNCHECKED : BST_CHECKED, 0);
    SendMessageW(both_, BM_SETCHECK, pointer ? BST_CHECKED : BST_UNCHECKED, 0);
    ShowWindow(time_, locked ? SW_SHOW : SW_HIDE);
    ShowWindow(progress_, locked ? SW_SHOW : SW_HIDE);
    if (locked) {
        wchar_t elapsed[64]{};
        swprintf_s(elapsed, L"Auto-unlocks in %d:%02d", seconds_ / 60, seconds_ % 60);
        SetWindowTextW(time_, elapsed);
        SetWindowTextW(hint_, modeName(mode_).data());
        SendMessageW(progress_, PBM_SETPOS, hold_, 0);
    } else {
        SetWindowTextW(time_, L"");
        SetWindowTextW(hint_, pointer ? L"Pauses the trackpad and all connected mice. Auto-unlocks in 60 seconds."
                                      : L"Trackpad and mouse stay active. Auto-unlocks in 10 minutes.");
    }
    SetWindowTextW(status_, locked ? L"Hold Ctrl+Alt+Shift+K for 2 seconds to unlock."
        : !ready ? L"Release Ctrl+Alt+Shift+K and any mouse buttons."
        : issue_ != Issue::none ? issueText(issue_) : L"Press Ctrl+Alt+Shift+K, then release all four keys to start.");
    SetWindowTextW(action_, ready ? L"Start Cleaning" : locked ? L"Unlock Keyboard" : L"Cancel");
    ShowWindow(action_, locked && pointer ? SW_HIDE : SW_SHOW);
    EnableWindow(action_, phase_ != Phase::draining);
    redrawDiagnostics();
}

void App::redrawDiagnostics() {
    SetWindowTextW(diagnosticStatus_, diagnostics_.incomplete() ? L"Diagnostics incomplete." : L"");
    EnableWindow(logButton_, phase_ == Phase::ready && !diagnostics_.latestLog().empty());
}

void App::openDiagnostics() {
    if (phase_ != Phase::ready) return;
    const auto path = diagnostics_.latestLog();
    if (path.empty()) return;
    const auto arguments = L"\"" + path + L"\"";
    wchar_t system[MAX_PATH]{};
    if (const auto size = GetSystemDirectoryW(system, static_cast<UINT>(std::size(system))); size && size < std::size(system)) {
        const auto editor = std::wstring(system) + L"\\notepad.exe";
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(window_, L"open", editor.c_str(), arguments.c_str(),
                                                     nullptr, SW_SHOWNORMAL)) > 32) return;
    }
    MessageBoxW(window_, path.c_str(), L"Cleaning log location", MB_OK);
}

void App::show(bool activate) {
    if (activate) {
        ShowWindow(window_, SW_RESTORE);
        SetForegroundWindow(window_);
    } else {
        if (IsIconic(window_)) ShowWindow(window_, SW_SHOWNOACTIVATE);
        SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

void App::select(Mode mode) {
    if (phase_ != Phase::ready || mode_ == mode) return;
    mode_ = mode;
    const DWORD value = mode == Mode::both ? 1 : 0;
    RegSetKeyValueW(HKEY_CURRENT_USER, preferences, L"LockPointer", REG_DWORD, &value, sizeof(value));
    worker_.select(mode);
    redraw();
}

void App::addTray() {
    NOTIFYICONDATAW item{sizeof(item)};
    item.hWnd = window_;
    item.uID = trayId;
    item.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    item.uCallbackMessage = trayMessage;
    item.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(item.szTip, appName);
    Shell_NotifyIconW(NIM_ADD, &item);
}

void App::trayMenu() {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, trayOpen, L"Open KeyboardClean");
    const auto menuLabel = [](Mode mode) { return mode == Mode::both ? L"Keyboard, Trackpad && Mouse" : L"Keyboard Only"; };
    std::wstring start = L"Clean " + std::wstring(menuLabel(mode_));
    AppendMenuW(menu, phase_ == Phase::draining ? MF_GRAYED : MF_STRING, trayStart,
                phase_ == Phase::ready ? start.c_str() : L"End Cleaning");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    for (auto mode : {Mode::keyboard, Mode::both}) {
        const auto flags = MF_STRING | (mode == mode_ ? MF_CHECKED : MF_UNCHECKED)
                         | (phase_ == Phase::ready ? MF_ENABLED : MF_GRAYED);
        AppendMenuW(menu, flags, mode == Mode::both ? keyboardAndPointer : keyboardOnly, menuLabel(mode));
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (phase_ == Phase::ready && !diagnostics_.latestLog().empty() ? 0 : MF_GRAYED),
                openLog, L"View Last Cleaning Log");
    AppendMenuW(menu, MF_STRING, trayExit, L"Exit");
    POINT pos{};
    GetCursorPos(&pos);
    SetForegroundWindow(window_);
    const auto choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pos.x, pos.y, 0, window_, nullptr);
    DestroyMenu(menu);
    if (choice) PostMessageW(window_, WM_COMMAND, choice, 0);
    PostMessageW(window_, WM_NULL, 0, 0);
}

LRESULT App::message(UINT code, WPARAM w, LPARAM l) {
    if (taskbarCreated_ && code == taskbarCreated_) { addTray(); return 0; }
    switch (code) {
    case WM_CREATE:
        createControls();
        taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
        addTray();
        WTSRegisterSessionNotification(window_, NOTIFY_FOR_THIS_SESSION);
        diagnostics_.launch(window_);
        if (!worker_.launch(window_)) return -1;
        worker_.select(mode_);
        return 0;
    case inputStateMessage: {
        const auto last = phase_;
        phase_ = static_cast<Phase>(w & 0xff);
        // The selected preference belongs to the UI while idle. The worker reports the actual
        // session mode once a start request has been accepted.
        if (phase_ == Phase::locked || phase_ == Phase::preparing) mode_ = static_cast<Mode>((w >> 8) & 0xff);
        issue_ = static_cast<Issue>((w >> 16) & 0xff);
        seconds_ = LOWORD(l);
        hold_ = HIWORD(l);
        redraw();
        if (last != phase_) {
            if (phase_ == Phase::locked || phase_ == Phase::preparing) {
                show(false);
            } else if (last == Phase::locked || last == Phase::preparing) {
                SetWindowPos(window_, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            }
        }
        return 0;
    }
    case diagnosticsChangedMessage: redrawDiagnostics(); return 0;
    case WM_INPUT:
        diagnostics_.rawInput(reinterpret_cast<HRAWINPUT>(l));
        break;
    case WM_COMMAND:
        switch (LOWORD(w)) {
        case keyboardOnly: select(Mode::keyboard); return 0;
        case keyboardAndPointer: select(Mode::both); return 0;
        case startButton: case trayStart:
            if (phase_ == Phase::ready) worker_.start(mode_);
            else if (phase_ != Phase::draining) worker_.cancel();
            return 0;
        case trayOpen: show(true); return 0;
        case trayExit: DestroyWindow(window_); return 0;
        case openLog: openDiagnostics(); return 0;
        }
        break;
    case trayMessage:
        if (l == WM_LBUTTONUP) show(true);
        else if (l == WM_RBUTTONUP) trayMenu();
        return 0;
    case WM_CLOSE:
        worker_.cancel();
        ShowWindow(window_, SW_HIDE);
        return 0;
    case WM_WTSSESSION_CHANGE:
        if (w == WTS_SESSION_LOCK || w == WTS_SESSION_LOGOFF || w == WTS_CONSOLE_DISCONNECT
             || w == WTS_REMOTE_DISCONNECT) worker_.cancel(Issue::sessionChanged);
        return 0;
    case WM_POWERBROADCAST:
        if (w == PBT_APMSUSPEND || w == PBT_APMRESUMEAUTOMATIC) worker_.cancel(Issue::powerChanged);
        return TRUE;
    case WM_DISPLAYCHANGE:
        worker_.cancel(Issue::displayChanged);
        return 0;
    case WM_QUERYENDSESSION:
        worker_.cancel();
        return TRUE;
    case WM_ENDSESSION:
        if (w) worker_.shutdown();
        return 0;
    case WM_DESTROY: {
        worker_.shutdown();
        diagnostics_.shutdown();
        WTSUnRegisterSessionNotification(window_);
        NOTIFYICONDATAW icon{sizeof(icon)};
        icon.hWnd = window_;
        icon.uID = trayId;
        Shell_NotifyIconW(NIM_DELETE, &icon);
        if (font_) DeleteObject(font_);
        if (heading_) DeleteObject(heading_);
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(window_, code, w, l);
}
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, wchar_t* args, int) {
    constexpr auto watch = std::wstring_view{L"--cursor-watch "};
    if (std::wstring_view(args).starts_with(watch)) return clean::CursorLock::watch(args + watch.size());
    DWORD session = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &session) || session == 0) return 2;
    HANDLE only = CreateMutexW(nullptr, FALSE, clean::instanceName);
    if (!only) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND window = FindWindowW(clean::windowClass, nullptr))
            PostMessageW(window, WM_COMMAND, clean::trayOpen, 0);
        CloseHandle(only);
        return 0;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
    const auto status = clean::App(instance).run();
    CloseHandle(only);
    return status;
}
