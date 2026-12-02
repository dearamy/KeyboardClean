#include "app_ui.hpp"
#include "session.hpp"
#include "settings.hpp"
#include <windows.h>
#include <ole2.h>
#include <UIAutomation.h>
#include <array>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

namespace {
int keys = 0, clicks = 0, rolls = 0, leakedK = 0, conflictHotkeys = 0;
constexpr WORD probeKey = VK_F9;
constexpr WORD cleanChord[]{VK_LCONTROL, VK_LMENU, VK_LSHIFT, 'K'};
constexpr WORD customChord[]{VK_LCONTROL, VK_LSHIFT, 'L'};
constexpr WORD conflictChord[]{VK_LCONTROL, VK_LMENU, 'J'};

std::wstring gSettingsKey;

struct RunValueSnapshot {
    bool present = false;
    DWORD type = 0;
    std::vector<BYTE> data;
    bool operator==(const RunValueSnapshot&) const = default;
};

RunValueSnapshot snapshotRealRunValue() {
    RunValueSnapshot snap{};
    DWORD type = 0;
    DWORD bytes = 0;
    const LSTATUS st = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
        L"KeyboardClean",
        RRF_RT_ANY,
        &type,
        nullptr,
        &bytes);
    if (st != ERROR_SUCCESS) return snap;
    snap.present = true;
    snap.type = type;
    snap.data.resize(bytes);
    RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
        L"KeyboardClean",
        RRF_RT_ANY,
        &type,
        snap.data.data(),
        &bytes);
    return snap;
}

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

LRESULT CALLBACK probeProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_HOTKEY) {
        ++conflictHotkeys;
        return 0;
    }
    if (message == WM_KEYDOWN || message == WM_SYSKEYDOWN) {
        if (w == probeKey) ++keys;
        else if (w == 'K' || w == 'L') ++leakedK;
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

template<size_t N>
void sendChord(const WORD (&chord)[N], bool down) {
    std::array<INPUT, N> events{};
    for (size_t i = 0; i < N; ++i) {
        events[i] = keyEvent(chord[down ? i : N - i - 1], !down);
    }
    require(SendInput(static_cast<UINT>(N), events.data(), sizeof(INPUT)) == N, "SendInput chord failed");
}

void shortcut(bool down) { sendChord(cleanChord, down); }

void mouse(DWORD flags, LONG dx = 0, LONG dy = 0, DWORD data = 0) {
    INPUT event{};
    event.type = INPUT_MOUSE;
    event.mi.dx = dx;
    event.mi.dy = dy;
    event.mi.mouseData = data;
    event.mi.dwFlags = flags;
    require(SendInput(1, &event, sizeof(event)) == 1, "SendInput mouse failed");
}

std::wstring dlgText(HWND window, int id) {
    wchar_t text[256]{};
    GetDlgItemTextW(window, id, text, static_cast<int>(std::size(text)));
    return text;
}

bool hasText(HWND window, int id, const wchar_t* prefix) {
    return dlgText(window, id).starts_with(prefix);
}

bool isTopmost(HWND window) {
    return IsWindow(window) && ((GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0);
}

bool locked(HWND window) {
    return IsWindow(window) && hasText(window, clean::timeText, L"Auto-unlocks in");
}

bool ready(HWND window) {
    return IsWindow(window) && hasText(window, clean::startButton, L"Start Cleaning")
        && IsWindowEnabled(GetDlgItem(window, clean::startButton));
}

LRESULT queryState(HWND window, clean::TestStateQuery q) {
    DWORD_PTR result = 0;
    require(SendMessageTimeoutW(window, clean::queryTestStateMessage, q, 0,
                                SMTO_ABORTIFHUNG, 2000, &result) != 0,
            "KeyboardClean did not answer test state query");
    return static_cast<LRESULT>(result);
}

void sendMessageChecked(HWND window, UINT msg, WPARAM w, LPARAM l, const char* err) {
    DWORD_PTR ignored = 0;
    require(SendMessageTimeoutW(window, msg, w, l, SMTO_ABORTIFHUNG, 2000, &ignored) != 0, err);
}

void command(HWND window, int id) {
    sendMessageChecked(window, WM_COMMAND, static_cast<WPARAM>(id), 0,
                       "KeyboardClean did not answer its window command");
}

void setTargets(HWND window, clean::LockTargets desired) {
    const auto current = clean::LockTargets::fromMask(static_cast<std::uint32_t>(queryState(window, clean::queryLockTargetsMask)));
    if (current == desired) return;
    // Enable any target we want ON before disabling any target we want OFF (so we never hit empty-target guard)
    if (desired.keyboard && !current.keyboard) command(window, clean::toggleLockKeyboard);
    if (desired.pointer && !current.pointer) command(window, clean::toggleLockPointer);
    if (!desired.keyboard && current.keyboard) command(window, clean::toggleLockKeyboard);
    if (!desired.pointer && current.pointer) command(window, clean::toggleLockPointer);
    require(until([&] {
        return queryState(window, clean::queryLockTargetsMask) == static_cast<LRESULT>(desired.mask());
    }, 2s), "Could not switch lock targets");
}

struct PrimaryProcess {
    HANDLE process = nullptr;
    HWND window = nullptr;
    DWORD pid = 0;

    PrimaryProcess(const wchar_t* path, const std::wstring& extraArgs) {
        std::wstring cmd = L"\"" + std::wstring(path) + L"\" --no-autostart --settings-key \"" + gSettingsKey + L"\"";
        if (!extraArgs.empty()) cmd += L" " + extraArgs;
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION info{};
        require(CreateProcessW(path, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &info),
                "Could not launch KeyboardClean.exe");
        CloseHandle(info.hThread);
        process = info.hProcess;
        pid = info.dwProcessId;
        if (!until([&] {
            HWND candidate = FindWindowW(clean::windowClass, nullptr);
            DWORD wpid = 0;
            if (candidate) GetWindowThreadProcessId(candidate, &wpid);
            if (wpid == pid) window = candidate;
            return window != nullptr;
        }, 5s)) {
            TerminateProcess(process, 1);
            CloseHandle(process);
            process = nullptr;
            throw std::runtime_error("KeyboardClean primary window did not appear");
        }
    }

    ~PrimaryProcess() {
        if (!process) return;
        if (IsWindow(window)) PostMessageW(window, WM_COMMAND, clean::trayExit, 0);
        if (WaitForSingleObject(process, 2500) == WAIT_TIMEOUT) TerminateProcess(process, 1);
        WaitForSingleObject(process, 2500);
        CloseHandle(process);
    }
};

DWORD launchSecondInstance(const wchar_t* path, const std::wstring& extraArgs) {
    std::wstring cmd = L"\"" + std::wstring(path) + L"\" --no-autostart --settings-key \"" + gSettingsKey + L"\"";
    if (!extraArgs.empty()) cmd += L" " + extraArgs;
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION info{};
    require(CreateProcessW(path, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &info),
            "Could not launch second KeyboardClean.exe");
    CloseHandle(info.hThread);
    const DWORD wait = WaitForSingleObject(info.hProcess, 5000);
    DWORD exitCode = 999;
    if (wait != WAIT_OBJECT_0) {
        TerminateProcess(info.hProcess, 1);
        CloseHandle(info.hProcess);
        throw std::runtime_error("Second instance did not exit in time");
    }
    GetExitCodeProcess(info.hProcess, &exitCode);
    CloseHandle(info.hProcess);
    return exitCode;
}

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

IUIAutomationElement* findByAutomationId(IUIAutomation* uia, IUIAutomationElement* root, const wchar_t* id) {
    VARIANT v{};
    v.vt = VT_BSTR;
    v.bstrVal = SysAllocString(id);
    IUIAutomationCondition* cond = nullptr;
    require(SUCCEEDED(uia->CreatePropertyCondition(UIA_AutomationIdPropertyId, v, &cond)) && cond,
            "CreatePropertyCondition failed");
    VariantClear(&v);
    IUIAutomationElement* found = nullptr;
    const HRESULT hr = root->FindFirst(TreeScope_Descendants, cond, &found);
    cond->Release();
    return SUCCEEDED(hr) ? found : nullptr;
}

void invokeUiaElement(IUIAutomationElement* el, const char* errMsg) {
    IUIAutomationInvokePattern* inv = nullptr;
    require(SUCCEEDED(el->GetCurrentPatternAs(UIA_InvokePatternId, IID_IUIAutomationInvokePattern,
                                              reinterpret_cast<void**>(&inv))) && inv, errMsg);
    const HRESULT hr = inv->Invoke();
    inv->Release();
    require(SUCCEEDED(hr), errMsg);
}

void toggleUiaElement(IUIAutomationElement* el, const char* errMsg) {
    IUIAutomationTogglePattern* tog = nullptr;
    require(SUCCEEDED(el->GetCurrentPatternAs(UIA_TogglePatternId, IID_IUIAutomationTogglePattern,
                                              reinterpret_cast<void**>(&tog))) && tog, errMsg);
    const HRESULT hr = tog->Toggle();
    tog->Release();
    require(SUCCEEDED(hr), errMsg);
}

void testBackgroundAndSecondInstance(const wchar_t* exe, HWND probe) {
    focus(probe);
    {
        PrimaryProcess bg(exe, L"--background");
        pause(200ms);
        require(!IsWindowVisible(bg.window), "Background first launch unexpectedly showed window");
        require(GetForegroundWindow() == probe, "Background first launch changed foreground");
        require(queryState(bg.window, clean::queryRendererInitialized) == 0,
                "Background launch initialized renderer before first show");
        require(queryState(bg.window, clean::queryUsingGdiFallback) == 0,
                "Background launch triggered GDI fallback before first show");
        sendMessageChecked(bg.window, WM_PAINT, 0, 0, "Background window did not answer hidden WM_PAINT");
        require(queryState(bg.window, clean::queryRendererInitialized) == 0,
                "Hidden WM_PAINT unexpectedly initialized renderer");
        require(queryState(bg.window, clean::queryUsingGdiFallback) == 0,
                "Hidden WM_PAINT unexpectedly triggered GDI fallback");

        require(launchSecondInstance(exe, L"--background") == 0, "Background second instance did not exit 0");
        pause(150ms);
        require(!IsWindowVisible(bg.window), "Background second instance showed primary window");
        require(GetForegroundWindow() == probe, "Background second instance changed foreground");
        require(queryState(bg.window, clean::queryRendererInitialized) == 0,
                "Background second instance unexpectedly initialized renderer");

        require(launchSecondInstance(exe, L"") == 0, "Interactive second instance did not exit 0");
        require(until([&] { return IsWindowVisible(bg.window) != FALSE; }, 2s),
                "Interactive second instance did not show primary window");
        require(queryState(bg.window, clean::queryRendererInitialized) == 1,
                "First interactive show did not initialize renderer");

        PostMessageW(bg.window, WM_CLOSE, 0, 0);
        require(until([&] { return !IsWindowVisible(bg.window); }, 2s), "WM_CLOSE did not hide window");
        require(WaitForSingleObject(bg.process, 100) == WAIT_TIMEOUT, "WM_CLOSE terminated process");
        require(until([&] { return queryState(bg.window, clean::queryPendingCancelToken) == 0; }, 2s),
                "Close acknowledgement did not clear pendingCancelToken");

        // Genuine lock shortcut from hidden must show visible HUD and lock
        focus(probe);
        shortcut(true);
        shortcut(false);
        require(until([&] { return locked(bg.window) && IsWindowVisible(bg.window); }, 4s),
                "Lock shortcut from hidden did not produce visible locked HUD");

        PostMessageW(bg.window, WM_CLOSE, 0, 0);
        require(until([&] { return ready(bg.window) && !IsWindowVisible(bg.window); }, 3s),
                "WM_CLOSE while locked did not unlock and hide");
        pause(250ms);
        require(!IsWindowVisible(bg.window), "Window popped back up after closing while locked");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s),
            "Background test instance did not exit cleanly");

    // Never-shown --background instance must shut down cleanly without initializing GPU
    {
        PrimaryProcess bgExit(exe, L"--background");
        pause(150ms);
        require(!IsWindowVisible(bgExit.window), "Background-exit instance unexpectedly showed window");
        require(queryState(bgExit.window, clean::queryRendererInitialized) == 0,
                "Background-exit instance unexpectedly initialized renderer");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s),
            "Never-shown background instance did not exit cleanly");

    // Fresh --background instance whose first show is via lock shortcut, plus preparing/locked tray & settings guards
    focus(probe);
    {
        PrimaryProcess bgLock(exe, L"--background");
        pause(150ms);
        require(!IsWindowVisible(bgLock.window), "Background lock instance unexpectedly showed window");
        require(queryState(bgLock.window, clean::queryRendererInitialized) == 0,
                "Background lock instance initialized renderer before first show");

        struct ShortcutReleaseGuard {
            bool active = false;
            ~ShortcutReleaseGuard() {
                if (active) {
                    try { shortcut(false); } catch (...) {}
                }
            }
        } releaseGuard;

        shortcut(true);
        releaseGuard.active = true;
        require(until([&] {
            return IsWindowVisible(bgLock.window) && hasText(bgLock.window, clean::statusText, L"Release ");
        }, 2s), "Lock shortcut from fresh background did not enter preparing HUD");
        require(queryState(bgLock.window, clean::queryRendererInitialized) == 1,
                "Preparing HUD first show did not initialize renderer");
        require(isTopmost(bgLock.window) && GetForegroundWindow() == probe,
                "Preparing HUD did not stay non-activating topmost");

        command(bgLock.window, clean::openSettings);
        command(bgLock.window, clean::trayOpen);
        sendMessageChecked(bgLock.window, clean::trayMessage, 0, WM_LBUTTONUP,
                           "Preparing HUD did not answer tray left-click");
        require(queryState(bgLock.window, clean::querySettingsOpen) == 0,
                "openSettings opened Settings during preparing");
        require(isTopmost(bgLock.window) && GetForegroundWindow() == probe,
                "Tray/settings commands during preparing stole focus or dropped topmost");

        releaseGuard.active = false;
        shortcut(false);
        require(until([&] { return locked(bgLock.window) && IsWindowVisible(bgLock.window); }, 4s),
                "Fresh background preparing HUD did not transition to locked");
        require(isTopmost(bgLock.window) && GetForegroundWindow() == probe,
                "Locked HUD did not stay non-activating topmost");

        const auto targetsBefore = queryState(bgLock.window, clean::queryLockTargetsMask);
        command(bgLock.window, clean::openSettings);
        command(bgLock.window, clean::toggleLockKeyboard);
        command(bgLock.window, clean::toggleLockPointer);
        command(bgLock.window, clean::trayOpen);
        sendMessageChecked(bgLock.window, clean::trayMessage, 0, WM_LBUTTONUP,
                           "Locked HUD did not answer tray left-click");
        require(launchSecondInstance(exe, L"") == 0, "Second instance during lock did not exit 0");
        pause(150ms);
        require(locked(bgLock.window), "Tray/settings commands unexpectedly ended lock");
        require(queryState(bgLock.window, clean::querySettingsOpen) == 0,
                "openSettings opened Settings while locked");
        require(queryState(bgLock.window, clean::queryLockTargetsMask) == targetsBefore,
                "Lock target toggle mutated settings while locked");
        require(isTopmost(bgLock.window) && GetForegroundWindow() == probe,
                "Tray/second-instance/settings commands while locked stole focus or dropped topmost");

        PostMessageW(bgLock.window, WM_CLOSE, 0, 0);
        require(until([&] { return ready(bgLock.window) && !IsWindowVisible(bgLock.window); }, 3s),
                "WM_CLOSE while locked did not unlock and hide");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s),
            "Background lock test instance did not exit cleanly");
    std::cout << "PASS: background lazy init, second-instance handoff, preparing/locked tray guards, and close gate" << std::endl;
}

void testRenderFailureAndDeviceLoss(const wchar_t* exe) {
    const RECT original = clip();
    {
        PrimaryProcess app(exe, L"--test-fail-render-preparing");
        require(until([&] { return ready(app.window); }, 3s), "Preparing-fail app did not reach ready");
        setTargets(app.window, clean::LockTargets::both());
        command(app.window, clean::startButton);
        require(until([&] {
            return hasText(app.window, clean::statusText, L"KeyboardClean could not display")
                && ready(app.window);
        }, 4s), "Preparing render failure did not abort cleanly before lock");
        const RECT afterClip = clip();
        require(EqualRect(&original, &afterClip), "Preparing render failure left cursor confined");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s), "Cleanup wait failed");

    {
        PrimaryProcess app(exe, L"--test-fail-render-locked");
        require(until([&] { return ready(app.window); }, 3s), "Locked-fail app did not reach ready");
        setTargets(app.window, clean::LockTargets::both());
        command(app.window, clean::startButton);
        require(until([&] {
            return hasText(app.window, clean::statusText, L"KeyboardClean could not display")
                && ready(app.window);
        }, 4s), "Locked render failure did not cancel lock immediately");
        const RECT afterClip = clip();
        require(EqualRect(&original, &afterClip), "Locked render failure left cursor confined");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s), "Cleanup wait failed");

    {
        PrimaryProcess app(exe, L"--test-simulate-device-loss");
        require(until([&] { return ready(app.window); }, 3s), "Device-loss app did not reach ready");
        setTargets(app.window, clean::LockTargets::keyboardOnly());
        command(app.window, clean::startButton);
        require(until([&] { return locked(app.window); }, 4s), "Device-loss test did not lock");
        require(until([&] {
            return queryState(app.window, clean::queryGpuRecoveryCount) > 0
                || queryState(app.window, clean::queryUsingGdiFallback) != 0;
        }, 3s), "Simulated device loss did not trigger recovery or GDI fallback");
        command(app.window, clean::startButton);
        require(until([&] { return ready(app.window); }, 3s), "Could not unlock after device-loss recovery");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s), "Cleanup wait failed");

    {
        PrimaryProcess app(exe, L"--test-simulate-device-loss-gdi");
        require(until([&] { return ready(app.window); }, 3s), "GDI-fallback app did not reach ready");
        setTargets(app.window, clean::LockTargets::keyboardOnly());
        command(app.window, clean::startButton);
        require(until([&] { return locked(app.window); }, 4s), "GDI-fallback test did not lock");
        require(until([&] { return queryState(app.window, clean::queryUsingGdiFallback) != 0; }, 3s),
                "Forced GDI fallback did not engage");
        command(app.window, clean::startButton);
        require(until([&] { return ready(app.window); }, 3s), "Could not unlock in GDI fallback");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s), "Cleanup wait failed");
    std::cout << "PASS: render failure gate (preparing & locked) and device-loss recovery/GDI fallback" << std::endl;
}

void testUiAutomationAndSettings(const wchar_t* exe, HWND probe) {
    IUIAutomation* uia = nullptr;
    require(SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_IUIAutomation, reinterpret_cast<void**>(&uia))) && uia,
            "Could not create IUIAutomation");
    IUIAutomationElement* retainedStart = nullptr;
    {
        PrimaryProcess app(exe, L"");
        require(until([&] { return IsWindowVisible(app.window) && ready(app.window); }, 3s),
                "UIA app did not become visible & ready");
        setTargets(app.window, clean::LockTargets::both());

        IUIAutomationElement* root = nullptr;
        require(SUCCEEDED(uia->ElementFromHandle(app.window, &root)) && root, "UIA ElementFromHandle failed");

        retainedStart = findByAutomationId(uia, root, L"PrimaryActionButton");
        require(retainedStart != nullptr, "Could not find PrimaryActionButton in UIA tree");

        IUIAutomationElement* settingsBtn = findByAutomationId(uia, root, L"SettingsButton");
        require(settingsBtn != nullptr, "Could not find SettingsButton in UIA tree");
        invokeUiaElement(settingsBtn, "Could not invoke SettingsButton");
        settingsBtn->Release();
        require(until([&] { return queryState(app.window, clean::querySettingsOpen) == 1; }, 2s),
                "Settings page did not open via UIA");

        // Retained Start button must reject invoke while hidden on Settings page
        IUIAutomationInvokePattern* hiddenInv = nullptr;
        if (SUCCEEDED(retainedStart->GetCurrentPatternAs(UIA_InvokePatternId, IID_IUIAutomationInvokePattern,
                                                         reinterpret_cast<void**>(&hiddenInv))) && hiddenInv) {
            const HRESULT hr = hiddenInv->Invoke();
            hiddenInv->Release();
            require(FAILED(hr), "Retained Start fragment invoked while hidden on Settings page");
        }

        // Toggle Keyboard OFF -> pointerOnly (mask 2), verify guard blocks turning Pointer OFF too
        IUIAutomationElement* kbTog = findByAutomationId(uia, root, L"LockKeyboardToggle");
        IUIAutomationElement* ptrTog = findByAutomationId(uia, root, L"LockPointerToggle");
        require(kbTog && ptrTog, "Could not find lock target toggles in Settings UIA tree");
        toggleUiaElement(kbTog, "Could not toggle LockKeyboardToggle");
        require(until([&] { return queryState(app.window, clean::queryLockTargetsMask) == 2; }, 2s),
                "LockKeyboardToggle did not switch to pointerOnly");
        toggleUiaElement(ptrTog, "Could not invoke LockPointerToggle");
        pause(120ms);
        require(queryState(app.window, clean::queryLockTargetsMask) == 2,
                "Empty lock targets guard failed to keep last target enabled");
        toggleUiaElement(kbTog, "Could not re-enable LockKeyboardToggle");
        require(until([&] { return queryState(app.window, clean::queryLockTargetsMask) == 3; }, 2s),
                "LockKeyboardToggle did not restore both");
        kbTog->Release();
        ptrTog->Release();

        // Record custom shortcut Ctrl+Shift+L via UIA + real keyboard input
        IUIAutomationElement* recBtn = findByAutomationId(uia, root, L"ShortcutRecordButton");
        require(recBtn != nullptr, "Could not find ShortcutRecordButton");
        focus(app.window);
        invokeUiaElement(recBtn, "Could not start shortcut recording");
        require(until([&] { return queryState(app.window, clean::queryRecordingShortcut) == 1; }, 2s),
                "Shortcut recording did not activate");
        sendChord(customChord, true);
        pause(40ms);
        sendChord(customChord, false);
        const auto expectedCustom = clean::Shortcut{clean::modControl | clean::modShift, 'L'}.pack();
        require(until([&] {
            return queryState(app.window, clean::queryLockShortcutPacked) == static_cast<LRESULT>(expectedCustom)
                && queryState(app.window, clean::queryRecordingShortcut) == 0;
        }, 3s), "Custom shortcut Ctrl+Shift+L was not recorded and saved");

        // Conflict test: reserve Ctrl+Alt+J on probe, try recording it -> must reject without triggering probe!
        constexpr int conflictId = 555;
        require(RegisterHotKey(probe, conflictId, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'J'),
                "Could not reserve Ctrl+Alt+J for conflict test");
        const int hotkeysBefore = conflictHotkeys;
        focus(app.window);
        invokeUiaElement(recBtn, "Could not restart shortcut recording");
        require(until([&] { return queryState(app.window, clean::queryRecordingShortcut) == 1; }, 2s),
                "Shortcut recording did not reactivate");
        sendChord(conflictChord, true);
        pause(40ms);
        sendChord(conflictChord, false);
        require(until([&] {
            return queryState(app.window, clean::queryLastShortcutStatus)
                == static_cast<LRESULT>(clean::ShortcutUpdateStatus::inUse);
        }, 2s), "Conflicting shortcut did not report inUse status");
        require(conflictHotkeys == hotkeysBefore,
                "Recording a conflicting shortcut triggered another app's WM_HOTKEY");
        require(queryState(app.window, clean::queryLockShortcutPacked) == static_cast<LRESULT>(expectedCustom),
                "Conflicting shortcut unexpectedly replaced working shortcut");
        UnregisterHotKey(probe, conflictId);
        // Cancel recording with Escape
        key(VK_ESCAPE);
        pause(30ms);
        key(VK_ESCAPE, true);
        require(until([&] { return queryState(app.window, clean::queryRecordingShortcut) == 0; }, 2s),
                "Escape did not cancel shortcut recording");
        recBtn->Release();

        // Stale focus check: focus a Settings toggle, hide to tray, verify Space does not toggle hidden control
        IUIAutomationElement* autoTog = findByAutomationId(uia, root, L"LaunchAtLoginToggle");
        require(autoTog != nullptr, "Could not find LaunchAtLoginToggle");
        require(SUCCEEDED(autoTog->SetFocus()), "Could not focus LaunchAtLoginToggle");
        autoTog->Release();
        PostMessageW(app.window, WM_CLOSE, 0, 0);
        require(until([&] { return !IsWindowVisible(app.window); }, 2s), "Hide from settings failed");
        SendMessageW(app.window, WM_KEYDOWN, VK_SPACE, 0);
        pause(120ms);
        require(!locked(app.window), "Stale keyboard activation while hidden started cleaning");
        command(app.window, clean::trayOpen);
        require(until([&] { return IsWindowVisible(app.window) != FALSE && queryState(app.window, clean::querySettingsOpen) == 0; }, 2s),
                "Reopen to Main View after hiding from Settings failed");

        // Test new custom shortcut Ctrl+Shift+L locks and 2s-holds to unlock!
        focus(probe);
        sendChord(customChord, true);
        sendChord(customChord, false);
        require(until([&] { return locked(app.window); }, 4s), "Custom shortcut Ctrl+Shift+L did not start cleaning");
        sendChord(customChord, true);
        const bool customUnlocked = until([&] { return ready(app.window); }, 3s);
        sendChord(customChord, false);
        require(customUnlocked && until([&] { return ready(app.window); }, 2s),
                "Custom shortcut 2s hold did not unlock");

        // Reset shortcut back to default
        command(app.window, clean::resetShortcut);
        require(until([&] {
            return queryState(app.window, clean::queryLockShortcutPacked)
                == static_cast<LRESULT>(clean::Shortcut::defaultLock().pack());
        }, 3s), "Reset shortcut did not restore default");

        // Hide to tray -> invoking retained Start fragment must fail
        PostMessageW(app.window, WM_CLOSE, 0, 0);
        require(until([&] { return !IsWindowVisible(app.window); }, 2s), "UIA hide-to-tray failed");
        IUIAutomationInvokePattern* inv = nullptr;
        if (SUCCEEDED(retainedStart->GetCurrentPatternAs(UIA_InvokePatternId, IID_IUIAutomationInvokePattern,
                                                         reinterpret_cast<void**>(&inv))) && inv) {
            const HRESULT hr = inv->Invoke();
            inv->Release();
            require(FAILED(hr), "Retained Start fragment unexpectedly invoked while hidden");
        }
        pause(150ms);
        require(!locked(app.window), "Hidden retained Start fragment triggered lock");

        command(app.window, clean::trayOpen);
        require(until([&] { return IsWindowVisible(app.window) != FALSE; }, 2s), "Reopen failed");
        BSTR name = nullptr;
        require(SUCCEEDED(retainedStart->get_CurrentName(&name)) && name, "Retained fragment unusable after reopen");
        SysFreeString(name);
        root->Release();
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s), "UIA exit wait failed");

    BSTR deadName = nullptr;
    const HRESULT postExitHr = retainedStart->get_CurrentName(&deadName);
    if (deadName) SysFreeString(deadName);
    require(FAILED(postExitHr), "Retained UIA element unexpectedly succeeded after exit");
    retainedStart->Release();
    uia->Release();
    std::cout << "PASS: UIA Settings toggles, empty-target guard, custom shortcut record/conflict/unlock, and lifecycle" << std::endl;
}

void testMainFlows(const wchar_t* exe, HWND probe, bool recoveryOnly) {
    const RECT original = clip();

    // Startup shortcut conflict & recovery
    constexpr int conflictK = 123;
    require(RegisterHotKey(probe, conflictK, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, 'K'),
            "The test could not temporarily reserve K");
    PrimaryProcess app(exe, L"");
    require(until([&] {
        return hasText(app.window, clean::statusText, L"The shortcut is in use")
            && queryState(app.window, clean::queryShortcutAvailable) == 0;
    }, 3s), "The app did not report the conflicting K shortcut");
    UnregisterHotKey(probe, conflictK);
    require(until([&] {
        return hasText(app.window, clean::statusText, L"Press Ctrl+Alt+Shift+K")
            && queryState(app.window, clean::queryShortcutAvailable) == 1;
    }, 3s), "The app did not recover when K became available");
    std::cout << "PASS: conflicting shortcut reported and rearmed" << std::endl;

    POINT click{85, 65};
    require(ClientToScreen(probe, &click), "Could not locate the mouse probe");
    const LONG x = click.x, y = click.y;

    if (!recoveryOnly) {
        // 1. Both (Keyboard + Pointer)
        setTargets(app.window, clean::LockTargets::both());
        require(until([&] { return ready(app.window); }, 3s), "App did not reach ready");
        focus(probe);
        require(SetCursorPos(x, y), "Could not position cursor on probe");
        sendProbe(probe);
        require(keys > 0 && clicks > 0 && rolls > 0, "Probe did not receive baseline input");

        shortcut(true);
        shortcut(false);
        require(until([&] { return locked(app.window); }, 4s), "Global shortcut did not start full lock");
        require(queryState(app.window, clean::queryVeilVisible) == 1, "Ambient veil did not appear in full lock");
        const auto pinned = position();
        const RECT restricted = clip();
        require(restricted.right - restricted.left == 1 && restricted.bottom - restricted.top == 1,
                "Cursor was not confined to a single pixel");
        const int initialKeys = keys, initialClicks = clicks, initialRolls = rolls;
        mouse(MOUSEEVENTF_MOVE, 80, 60);
        sendProbe(probe);
        const auto after = position();
        require(pinned.x == after.x && pinned.y == after.y, "Cursor moved during full lock");
        require(keys == initialKeys && clicks == initialClicks && rolls == initialRolls,
                "Full lock leaked keys, clicks, or scroll");

        // Steady locked countdown ticks and hold progress must update timeText without recomputing layout or churning veil
        pause(200ms);
        const std::wstring timeBefore = dlgText(app.window, clean::timeText);
        const LRESULT layoutsBeforeTick = queryState(app.window, clean::queryLayoutRecomputeCount);
        const LRESULT veilPosBeforeTick = queryState(app.window, clean::queryVeilSetWindowPosCount);
        require(until([&] { return dlgText(app.window, clean::timeText) != timeBefore; }, 2s),
                "Locked countdown tick did not update timeText");
        require(queryState(app.window, clean::queryLayoutRecomputeCount) == layoutsBeforeTick,
                "Locked countdown tick unexpectedly recomputed layout");
        require(queryState(app.window, clean::queryVeilSetWindowPosCount) == veilPosBeforeTick,
                "Locked countdown tick unexpectedly called veil SetWindowPos");
        std::cout << "PASS: full lock (veil, keyboard, mouse, scroll, cursor confinement, tick fast-path)" << std::endl;

        // Short hold ignored; 2s hold + holding past unlock (>1.2s of repeats) does not leak K
        const LRESULT layoutsBeforeHold = queryState(app.window, clean::queryLayoutRecomputeCount);
        const LRESULT veilPosBeforeHold = queryState(app.window, clean::queryVeilSetWindowPosCount);
        shortcut(true);
        pause(500ms);
        shortcut(false);
        require(locked(app.window), "Short hold unexpectedly unlocked");
        require(queryState(app.window, clean::queryLayoutRecomputeCount) == layoutsBeforeHold,
                "Locked hold progress unexpectedly recomputed layout");
        require(queryState(app.window, clean::queryVeilSetWindowPosCount) == veilPosBeforeHold,
                "Locked hold progress unexpectedly called veil SetWindowPos");
        pause(130ms);
        const int leakBefore = leakedK;
        shortcut(true);
        const bool held = until([&] { return !locked(app.window); }, 3s);
        // Simulate holding primary key with repeats for 1.3s past unlock (beyond old 1s cap)
        for (int r = 0; r < 13; ++r) {
            pause(100ms);
            key('K', false);
        }
        shortcut(false);
        require(held && until([&] { return ready(app.window); }, 2s), "Two-second hold did not unlock");
        require(leakedK == leakBefore, "Holding unlock key past threshold leaked K to foreground");
        require(queryState(app.window, clean::queryVeilVisible) == 0, "Ambient veil stayed visible after unlock");
        const RECT restored = clip();
        require(EqualRect(&original, &restored), "Cursor bounds were not restored");
        SetCursorPos(x, y);
        sendProbe(probe);
        require(keys > initialKeys && clicks > initialClicks && rolls > initialRolls, "Input did not resume");
        std::cout << "PASS: short hold ignored, 2s hold with tail drain, and input recovery" << std::endl;

        // 2. Pointer-only lock: pointer frozen & blocked, NO veil, keyboard STILL types into probe, 2s hold unlocks without leaking K!
        setTargets(app.window, clean::LockTargets::pointerOnly());
        focus(probe);
        require(SetCursorPos(x, y), "Could not position cursor for pointer-only");
        shortcut(true);
        shortcut(false);
        require(until([&] { return locked(app.window); }, 4s), "Pointer-only lock did not start");
        require(queryState(app.window, clean::queryVeilVisible) == 0, "Pointer-only must NOT show ambient veil");
        const auto ptrPinned = position();
        const int ptrKeysBefore = keys, ptrClicksBefore = clicks, ptrRollsBefore = rolls, ptrLeakBefore = leakedK;
        mouse(MOUSEEVENTF_MOVE, 60, 40);
        sendProbe(probe);
        const auto ptrAfter = position();
        require(ptrPinned.x == ptrAfter.x && ptrPinned.y == ptrAfter.y, "Cursor moved during pointer-only lock");
        require(clicks == ptrClicksBefore && rolls == ptrRollsBefore, "Pointer-only lock leaked clicks or scroll");
        require(keys > ptrKeysBefore, "Pointer-only lock unexpectedly blocked normal typing!");

        shortcut(true);
        const bool ptrUnlocked = until([&] { return !locked(app.window); }, 3s);
        pause(200ms);
        shortcut(false);
        require(ptrUnlocked && until([&] { return ready(app.window); }, 2s), "Pointer-only 2s hold did not unlock");
        require(leakedK == ptrLeakBefore, "Pointer-only unlock leaked K into foreground editor!");
        std::cout << "PASS: pointer-only lock blocks mouse/cursor, allows typing, hides veil, and unlocks cleanly" << std::endl;

        // 3. 60-second automatic timeout
        setTargets(app.window, clean::LockTargets::both());
        command(app.window, clean::startButton);
        require(until([&] { return locked(app.window); }, 4s), "Could not start the timer test");
        const auto timerStart = Clock::now();
        require(until([&] { return ready(app.window); }, 65s), "Lock did not auto-unlock after 60s");
        require(IsWindow(app.window), "App exited before timeout verification");
        const double elapsed = std::chrono::duration<double>(Clock::now() - timerStart).count();
        if (elapsed < 59.5 || elapsed > 61.5 || !hasText(app.window, clean::statusText, L"Timer finished")) {
            wchar_t status[256]{};
            GetDlgItemTextW(app.window, clean::statusText, status, static_cast<int>(std::size(status)));
            std::wcerr << L"Timer ended at " << elapsed << L" seconds. " << status << std::endl;
            throw std::runtime_error("Pointer-enabled timeout was not 60 seconds");
        }
        SetCursorPos(x, y);
        const int timedKeys = keys, timedClicks = clicks;
        sendProbe(probe);
        require(keys > timedKeys && clicks > timedClicks, "Input did not resume after timeout");
        std::cout << "PASS: automatic unlock and input recovery after " << elapsed << " seconds" << std::endl;
    }

    // 4. Keyboard-only target + non-activating click-to-unlock
    setTargets(app.window, clean::LockTargets::keyboardOnly());
    command(app.window, clean::startButton);
    require(until([&] { return locked(app.window); }, 4s), "Could not start keyboard-only lock");
    require(queryState(app.window, clean::queryVeilVisible) == 0, "Veil should stay hidden in keyboard-only lock");
    const RECT keyboardClip = clip();
    require(EqualRect(&original, &keyboardClip), "Keyboard-only lock confined the cursor");
    focus(probe);
    const int keyboardKeys = keys, keyboardClicks = clicks;
    sendProbe(probe);
    require(keys == keyboardKeys && clicks > keyboardClicks, "Keyboard-only lock filtered the wrong input");

    RECT button{};
    GetWindowRect(GetDlgItem(app.window, clean::startButton), &button);
    SetCursorPos((button.left + button.right) / 2, (button.top + button.bottom) / 2);
    mouse(MOUSEEVENTF_LEFTDOWN);
    mouse(MOUSEEVENTF_LEFTUP);
    require(until([&] { return ready(app.window); }, 3s), "The mouse End Cleaning button did not work");
    require(GetForegroundWindow() == probe, "End Cleaning click stole foreground focus from probe");
    std::cout << "PASS: keyboard-only lock preserves mouse clicks and non-activating click-to-unlock" << std::endl;

    // 5. Forced exit restores cursor bounds and input
    setTargets(app.window, clean::LockTargets::both());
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

void runAll(const wchar_t* exe, HWND probe, bool recoveryOnly) {
    require(FindWindowW(clean::windowClass, nullptr) == nullptr,
            "Close any running KeyboardClean instance before testing");
    const auto runBefore = snapshotRealRunValue();
    testBackgroundAndSecondInstance(exe, probe);
    testRenderFailureAndDeviceLoss(exe);
    testUiAutomationAndSettings(exe, probe);
    testMainFlows(exe, probe, recoveryOnly);
    const auto runAfter = snapshotRealRunValue();
    require(runBefore == runAfter, "Isolated --settings-key test modified real HKCU Run key");
}
}

int wmain(int argc, wchar_t** argv) {
    const bool recoveryOnly = argc == 3 && std::wstring_view(argv[2]) == L"--recovery-only";
    if (argc != 2 && !recoveryOnly) return 2;
    gSettingsKey = L"Software\\KeyboardClean\\DesktopTest_" + std::to_wstring(GetCurrentProcessId());
    RegDeleteTreeW(HKEY_CURRENT_USER, gSettingsKey.c_str());

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW type{};
    type.hInstance = instance;
    type.lpszClassName = L"KeyboardClean.DesktopTest";
    type.lpfnWndProc = probeProc;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    if (!RegisterClassW(&type)) {
        if (SUCCEEDED(comHr)) CoUninitialize();
        RegDeleteTreeW(HKEY_CURRENT_USER, gSettingsKey.c_str());
        return 2;
    }
    auto probe = CreateWindowExW(WS_EX_TOPMOST, type.lpszClassName, L"KeyboardClean input verification",
        WS_OVERLAPPEDWINDOW, 20, 50, 320, 210, nullptr, nullptr, instance, nullptr);
    if (!probe) {
        if (SUCCEEDED(comHr)) CoUninitialize();
        RegDeleteTreeW(HKEY_CURRENT_USER, gSettingsKey.c_str());
        return 2;
    }
    int status = 0;
    try {
        runAll(argv[1], probe, recoveryOnly);
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << std::endl;
        status = 1;
    }
    DestroyWindow(probe);
    if (SUCCEEDED(comHr)) CoUninitialize();
    RegDeleteTreeW(HKEY_CURRENT_USER, gSettingsKey.c_str());
    return status;
}
