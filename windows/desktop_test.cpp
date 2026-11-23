#include "app_ui.hpp"
#include <windows.h>
#include <chrono>
#include <array>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

namespace {
int keys = 0, clicks = 0, rolls = 0;
constexpr WORD probeKey = VK_F9;
constexpr WORD chord[]{VK_LCONTROL, VK_LMENU, VK_LSHIFT, 'K'};

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

LRESULT CALLBACK probeProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_KEYDOWN || message == WM_SYSKEYDOWN) {
        if (w == probeKey) ++keys;
        else if (w == VK_PROCESSKEY) std::cout << "The input method consumed a key." << std::endl;
    }
    if (message == WM_LBUTTONDOWN) ++clicks;
    if (message == WM_MOUSEWHEEL) ++rolls;
    return DefWindowProcW(window, message, w, l);
}

void pump() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

template<class F, class D>
bool until(F predicate, D duration) {
    const auto end = Clock::now() + duration;
    do {
        pump();
        if (predicate()) return true;
        std::this_thread::sleep_for(20ms);
    } while (Clock::now() < end);
    pump();
    return predicate();
}

void pause(std::chrono::milliseconds duration) { until([] { return false; }, duration); }

INPUT keyEvent(WORD code, bool up = false) {
    INPUT event{};
    event.type = INPUT_KEYBOARD;
    const auto scan = MapVirtualKeyW(code, MAPVK_VK_TO_VSC_EX);
    event.ki.wScan = static_cast<WORD>(scan & 0xff);
    event.ki.dwFlags = KEYEVENTF_SCANCODE | (up ? KEYEVENTF_KEYUP : 0);
    if (scan & 0xe000) event.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    return event;
}

void key(WORD code, bool up = false) {
    auto event = keyEvent(code, up);
    require(SendInput(1, &event, sizeof(event)) == 1, "SendInput keyboard failed");
}

void shortcut(bool down) {
    std::array<INPUT, 4> events{};
    for (size_t i = 0; i < events.size(); ++i) {
        events[i] = keyEvent(chord[down ? i : events.size() - i - 1], !down);
    }
    require(SendInput(static_cast<UINT>(events.size()), events.data(), sizeof(INPUT)) == events.size(),
            "SendInput shortcut failed");
}

void mouse(DWORD flags, LONG dx = 0, LONG dy = 0, DWORD data = 0) {
    INPUT event{};
    event.type = INPUT_MOUSE;
    event.mi.dx = dx;
    event.mi.dy = dy;
    event.mi.mouseData = data;
    event.mi.dwFlags = flags;
    require(SendInput(1, &event, sizeof(event)) == 1, "SendInput mouse failed");
}

bool hasText(HWND window, int id, const wchar_t* prefix) {
    wchar_t text[256]{};
    GetDlgItemTextW(window, id, text, static_cast<int>(std::size(text)));
    return std::wstring_view(text).starts_with(prefix);
}

bool locked(HWND window) {
    return IsWindow(window) && hasText(window, clean::timeText, L"Auto-unlocks in");
}

bool ready(HWND window) {
    return IsWindow(window) && hasText(window, clean::startButton, L"Start Cleaning")
        && IsWindowEnabled(GetDlgItem(window, clean::startButton));
}

void command(HWND window, int id) {
    DWORD_PTR ignored = 0;
    require(SendMessageTimeoutW(window, WM_COMMAND, id, 0, SMTO_ABORTIFHUNG, 2000, &ignored) != 0,
            "KeyboardClean did not answer its window command");
}

struct Child {
    HANDLE process = nullptr;
    HWND window = nullptr;
    explicit Child(const wchar_t* path) {
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION info{};
        require(CreateProcessW(path, nullptr, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &info),
                "Could not launch KeyboardClean.exe");
        CloseHandle(info.hThread);
        process = info.hProcess;
        if (!until([&] {
            HWND candidate = FindWindowW(clean::windowClass, nullptr);
            DWORD pid = 0;
            if (candidate) GetWindowThreadProcessId(candidate, &pid);
            if (pid == info.dwProcessId) window = candidate;
            return window != nullptr;
        }, 5s)) {
            TerminateProcess(process, 1);
            CloseHandle(process);
            process = nullptr;
            throw std::runtime_error("KeyboardClean window did not appear on this desktop");
        }
    }
    ~Child() {
        if (!process) return;
        if (IsWindow(window)) PostMessageW(window, WM_COMMAND, clean::trayExit, 0);
        if (WaitForSingleObject(process, 2500) == WAIT_TIMEOUT) TerminateProcess(process, 1);
        WaitForSingleObject(process, 2500);
        CloseHandle(process);
    }
};

void focus(HWND window) {
    ShowWindow(window, SW_SHOWNORMAL);
    SetForegroundWindow(window);
    if (GetForegroundWindow() != window) {
        DWORD target = GetWindowThreadProcessId(window, nullptr);
        DWORD current = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
        if (target && current && current != target && AttachThreadInput(target, current, TRUE)) {
            SetForegroundWindow(window);
            AttachThreadInput(target, current, FALSE);
        }
    }
    require(until([&] { return GetForegroundWindow() == window; }, 1s),
            "Could not bring the controlled test window to the front. No input was sent.");
    if (GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId()) {
        SetFocus(window);
        require(GetFocus() == window, "The controlled test window did not have keyboard focus.");
    }
}

POINT position() {
    POINT point{};
    require(GetCursorPos(&point) != FALSE, "Cannot read cursor position");
    return point;
}

RECT clip() {
    RECT bounds{};
    require(GetClipCursor(&bounds) != FALSE, "Cannot read cursor bounds");
    return bounds;
}

void sendProbe(HWND probe) {
    require(GetForegroundWindow() == probe, "Test window lost focus. No typing was sent.");
    POINT click{85, 65};
    require(ClientToScreen(probe, &click) && SetCursorPos(click.x, click.y), "Could not target the mouse probe");
    mouse(MOUSEEVENTF_LEFTDOWN);
    pause(40ms);
    mouse(MOUSEEVENTF_LEFTUP);
    pause(45ms);
    mouse(MOUSEEVENTF_WHEEL, 0, 0, WHEEL_DELTA);
    pause(100ms);
    require(GetForegroundWindow() == probe, "Test window lost focus after mouse input.");
    SetFocus(probe);
    key(probeKey);
    pause(50ms);
    key(probeKey, true);
    pause(130ms);
}

void test(const wchar_t* exe, HWND probe, bool recoveryOnly) {
    require(FindWindowW(clean::windowClass, nullptr) == nullptr, "Close any running KeyboardClean instance before testing");
    const RECT original = clip();
    constexpr int conflictId = 123;
    require(RegisterHotKey(probe, conflictId, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, 'K'),
            "The test could not temporarily reserve the global shortcut");
    Child app(exe);
    const bool reported = until([&] {
        return hasText(app.window, clean::statusText, L"The shortcut is in use");
    }, 3s);
    UnregisterHotKey(probe, conflictId);
    require(reported, "The app did not report the conflicting shortcut");
    require(until([&] {
        return hasText(app.window, clean::statusText, L"Press Ctrl+Alt+Shift+K");
    }, 3s), "The app did not recover when the shortcut became available");
    std::cout << "PASS: conflicting shortcut is reported and automatically rearmed" << std::endl;
    POINT click{85, 65};
    require(ClientToScreen(probe, &click), "Could not locate the mouse probe");
    const LONG x = click.x, y = click.y;
    if (!recoveryOnly) {
        command(app.window, clean::keyboardAndPointer);
        require(until([&] { return ready(app.window); }, 3s), "App did not reach the ready state");
        focus(probe);
        require(SetCursorPos(x, y), "Could not position the cursor on the probe");
        const POINT baseline = position();
        std::cout << "Probe baseline: at (" << baseline.x << ',' << baseline.y << ") target ("
                  << x << ',' << y << ") mouse over probe=" << (WindowFromPoint(baseline) == probe) << std::endl;
        sendProbe(probe);
        std::cout << "Probe baseline counts: keys=" << keys << " clicks=" << clicks << " wheel=" << rolls << std::endl;
        require(keys > 0 && clicks > 0 && rolls > 0, "Probe did not receive baseline input");

        shortcut(true);
        shortcut(false);
        require(until([&] { return locked(app.window); }, 4s), "Global shortcut did not start the combined lock");
        const auto pinned = position();
        const RECT restricted = clip();
        require(restricted.right - restricted.left == 1 && restricted.bottom - restricted.top == 1,
                "Cursor was not confined to a single pixel");
        const int initialKeys = keys, initialClicks = clicks, initialRolls = rolls;
        mouse(MOUSEEVENTF_MOVE, 80, 60);
        sendProbe(probe);
        const auto after = position();
        require(pinned.x == after.x && pinned.y == after.y, "Cursor moved during combined lock");
        require(keys == initialKeys && clicks == initialClicks && rolls == initialRolls,
                "Combined lock leaked keys, clicks, or scroll");
        std::cout << "PASS: global shortcut, keyboard, mouse, scroll and cursor confinement" << std::endl;

        shortcut(true);
        pause(500ms);
        shortcut(false);
        require(locked(app.window), "Short hold unexpectedly unlocked");
        pause(130ms);
        shortcut(true);
        const bool held = until([&] { return ready(app.window) || !locked(app.window); }, 3s);
        shortcut(false);
        require(held && until([&] { return ready(app.window); }, 2s), "Two-second hold did not unlock");
        const RECT restored = clip();
        require(EqualRect(&original, &restored), "Cursor bounds were not restored");
        SetCursorPos(x, y);
        sendProbe(probe);
        require(keys > initialKeys && clicks > initialClicks && rolls > initialRolls, "Combined input did not resume");
        std::cout << "PASS: short hold ignored; two-second hold and input recovery" << std::endl;

        command(app.window, clean::startButton);
        require(until([&] { return locked(app.window); }, 4s), "Could not start the timer test");
        const auto timerStart = Clock::now();
        require(until([&] { return ready(app.window); }, 65s), "The combined mode did not auto-unlock");
        require(IsWindow(app.window), "App exited before timeout verification");
        const double elapsed = std::chrono::duration<double>(Clock::now() - timerStart).count();
        if (elapsed < 59.5 || elapsed > 61.5 || !hasText(app.window, clean::statusText, L"Timer finished")) {
            wchar_t status[256]{};
            GetDlgItemTextW(app.window, clean::statusText, status, static_cast<int>(std::size(status)));
            std::wcerr << L"Timer ended at " << elapsed << L" seconds. " << status << std::endl;
            throw std::runtime_error("Combined timeout was not 60 seconds");
        }
        require(until([&] { return ready(app.window); }, 2s), "App did not become ready after timeout");
        SetCursorPos(x, y);
        const int timedKeys = keys, timedClicks = clicks;
        sendProbe(probe);
        require(keys > timedKeys && clicks > timedClicks, "Input did not resume after timeout");
        std::cout << "PASS: automatic unlock and input recovery after " << elapsed << " seconds" << std::endl;
    }

    command(app.window, clean::keyboardOnly);
    command(app.window, clean::startButton);
    require(until([&] { return locked(app.window); }, 4s), "Could not start keyboard-only mode");
    const RECT keyboardClip = clip();
    require(EqualRect(&original, &keyboardClip), "Keyboard-only mode confined the cursor");
    focus(probe);
    const int keyboardKeys = keys, keyboardClicks = clicks;
    sendProbe(probe);
    require(keys == keyboardKeys && clicks > keyboardClicks, "Keyboard-only mode filtered the wrong input");
    focus(app.window);
    RECT button{};
    GetWindowRect(GetDlgItem(app.window, clean::startButton), &button);
    SetCursorPos((button.left + button.right) / 2, (button.top + button.bottom) / 2);
    mouse(MOUSEEVENTF_LEFTDOWN);
    mouse(MOUSEEVENTF_LEFTUP);
    require(until([&] { return ready(app.window); }, 3s), "The mouse Unlock Keyboard button did not work");
    std::cout << "PASS: keyboard-only lock preserves mouse clicks and click-to-unlock" << std::endl;

    command(app.window, clean::keyboardAndPointer);
    command(app.window, clean::startButton);
    require(until([&] { return locked(app.window); }, 4s), "Could not start forced-exit test");
    require(TerminateProcess(app.process, 0), "Could not stop controlled test process");
    require(until([&] {
        const RECT current = clip();
        return EqualRect(&original, &current) != FALSE;
    }, 5s), "Forced exit left the cursor confined");
    focus(probe);
    SetCursorPos(x, y);
    const int crashKeys = keys, crashClicks = clicks;
    sendProbe(probe);
    require(keys > crashKeys && clicks > crashClicks, "Input did not resume after forced exit");
    std::cout << "PASS: forced exit restores cursor bounds and input" << std::endl;
}
}

int wmain(int argc, wchar_t** argv) {
    const bool recoveryOnly = argc == 3 && std::wstring_view(argv[2]) == L"--recovery-only";
    if (argc != 2 && !recoveryOnly) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
    auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW type{};
    type.hInstance = instance;
    type.lpszClassName = L"KeyboardClean.DesktopTest";
    type.lpfnWndProc = probeProc;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    if (!RegisterClassW(&type)) return 2;
    auto probe = CreateWindowExW(WS_EX_TOPMOST, type.lpszClassName, L"KeyboardClean input verification",
        WS_OVERLAPPEDWINDOW, 20, 50, 320, 210, nullptr, nullptr, instance, nullptr);
    if (!probe) return 2;
    try {
        test(argv[1], probe, recoveryOnly);
        DestroyWindow(probe);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << std::endl;
        DestroyWindow(probe);
        return 1;
    }
}
