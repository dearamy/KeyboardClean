#include "input_worker.hpp"
#include <initializer_list>

namespace clean {
namespace {
constexpr int hotkeyId = 1;
constexpr auto chordModifiers = MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT;

bool anyPressed(std::initializer_list<int> keys) {
    for (auto key : keys) if (GetAsyncKeyState(key) & 0x8000) return true;
    return false;
}

bool shortcutPressed() {
    return anyPressed({VK_SHIFT, VK_CONTROL, VK_MENU, shortcutKey, VK_LWIN, VK_RWIN});
}

bool defaultInputDesktop() {
    HDESK desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (!desktop) return false;
    wchar_t name[64]{};
    const bool ok = GetUserObjectInformationW(desktop, UOI_NAME, name, sizeof(name), nullptr)
        && CompareStringOrdinal(name, -1, L"Default", -1, TRUE) == CSTR_EQUAL;
    CloseDesktop(desktop);
    return ok;
}
}

thread_local InputWorker* InputWorker::current_ = nullptr;

bool InputWorker::launch(HWND window) {
    window_ = window;
    HANDLE ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!ready) return false;
    try {
        thread_ = std::thread([this, ready] { run(ready); });
    } catch (...) {
        CloseHandle(ready);
        return false;
    }
    WaitForSingleObject(ready, INFINITE);
    CloseHandle(ready);
    return true;
}

void InputWorker::run(HANDLE ready) {
    current_ = this;
    MSG message{};
    PeekMessageW(&message, nullptr, WM_APP, WM_APP, PM_NOREMOVE);
    threadId_ = GetCurrentThreadId();
    SetEvent(ready);
    publish();
    bool done = false;
    while (!done) {
        // A bounded batch leaves time for the deadline even while the user is wiping the keyboard.
        MsgWaitForMultipleObjectsEx(0, nullptr, 25, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        for (int i = 0; i < 32 && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE); ++i) {
            switch (message.message) {
            case WM_HOTKEY: if (message.wParam == hotkeyId) begin(mode_); break;
            case startMessage: begin(static_cast<Mode>(message.wParam)); break;
            case modeMessage: if (phase_ == Phase::ready) mode_ = static_cast<Mode>(message.wParam); break;
            case cancelMessage:
                if (phase_ != Phase::ready) {
                    const auto issue = static_cast<Issue>(message.wParam);
                    issue_ = issue == Issue::none ? Issue::cancelled : issue;
                    end();
                }
                break;
            case quitMessage: case WM_QUIT: done = true; break;
            default: TranslateMessage(&message); DispatchMessageW(&message); break;
            }
            if (done) break;
        }
        if (!done) tick();
    }
    if (phase_ != Phase::ready) {
        issue_ = Issue::applicationExit;
        end();
    }
    unregisterStart();
    releaseAll();
    current_ = nullptr;
}

void InputWorker::shutdown() {
    if (!thread_.joinable()) return;
    PostThreadMessageW(threadId_, quitMessage, 0, 0);
    thread_.join();
}

void InputWorker::start(Mode mode) {
    if (threadId_) PostThreadMessageW(threadId_, startMessage, static_cast<WPARAM>(mode), 0);
}

void InputWorker::select(Mode mode) {
    if (threadId_) PostThreadMessageW(threadId_, modeMessage, static_cast<WPARAM>(mode), 0);
}

void InputWorker::cancel(Issue issue) {
    if (threadId_) PostThreadMessageW(threadId_, cancelMessage, static_cast<WPARAM>(issue), 0);
}

void InputWorker::begin(Mode mode) {
    if (phase_ != Phase::ready) return;
    mode_ = mode;
    issue_ = Issue::none;
    phase_ = Phase::preparing;
    limit_ = Clock::now() + 3s;
    publish();
}

void InputWorker::tick() {
    const auto now = Clock::now();
    switch (phase_) {
    case Phase::ready:
        rearm();
        break;
    case Phase::preparing:
        if (shortcutPressed() || (mode_ == Mode::both && anyPressed(
                {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2}))) {
            if (now >= limit_) { issue_ = Issue::releaseInput; end(); }
            break;
        }
        unregisterStart();
        issue_ = defaultInputDesktop() ? acquire(mode_, *this) : Issue::desktopUnavailable;
        if (issue_ != Issue::none) { end(); break; }
        timeline_.emplace(mode_, Clock::now());
        phase_ = Phase::locked;
        SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
        break;
    case Phase::locked:
        if (GetTickCount64() - countStart_ >= 1000) flushInputCounts();
        if (auto reason = timeline_->ended(now)) {
            issue_ = *reason == End::timeout ? Issue::timedOut : Issue::shortcutUnlock;
            end(true);
        }
        break;
    case Phase::draining:
        if (tail_.none() || now >= limit_) end();
        break;
    }
    publish();
}

void InputWorker::end(bool drain) {
    if (phase_ == Phase::ready) return;
    if (phase_ == Phase::locked) flushInputCounts();
    SetThreadExecutionState(ES_CONTINUOUS);
    if (drain && timeline_ && timeline_->pressed().any()) {
        tail_ = timeline_->pressed();
        phase_ = Phase::draining;
        limit_ = Clock::now() + 1s;
        cursor_.release();
        if (mouse_) { UnhookWindowsHookEx(mouse_); mouse_ = nullptr; }
    } else {
        releaseAll();
        phase_ = Phase::ready;
        tail_.reset();
    }
    timeline_.reset();
    publish();
}

void InputWorker::rearm() {
    if (registered_ || shortcutPressed() || Clock::now() < nextRegistration_) return;
    registered_ = RegisterHotKey(nullptr, hotkeyId, chordModifiers, shortcutKey) != FALSE;
    registrationFailed_ = !registered_;
    nextRegistration_ = Clock::now() + 1s;
}

void InputWorker::unregisterStart() {
    if (registered_) UnregisterHotKey(nullptr, hotkeyId);
    registered_ = false;
}

void InputWorker::publish() {
    const auto issue = issue_ == Issue::none && phase_ == Phase::ready && registrationFailed_
        ? Issue::shortcutUnavailable : issue_;
    const WPARAM status = static_cast<WPARAM>(phase_) | (static_cast<WPARAM>(mode_) << 8)
        | (static_cast<WPARAM>(issue) << 16);
    const auto now = Clock::now();
    const LPARAM time = timeline_ ? MAKELPARAM(timeline_->seconds(now), timeline_->progress(now)) : 0;
    if (lastLoggedPhase_ != phase_) {
        lastLoggedPhase_ = phase_;
        diagnostics_.transition(phase_, mode_, issue_);
        if (phase_ == Phase::locked) countStart_ = GetTickCount64();
    }
    if (lastStatus_ == status && lastTime_ == time) return;
    lastStatus_ = status;
    lastTime_ = time;
    PostMessageW(window_, inputStateMessage, status, time);
}

void InputWorker::flushInputCounts() {
    const auto now = GetTickCount64();
    diagnostics_.counted(countStart_, now, inputCounts_);
    countStart_ = now;
    inputCounts_ = {};
}

bool InputWorker::installKeyboard() {
    keyboard_ = SetWindowsHookExW(WH_KEYBOARD_LL, keyboardProc, GetModuleHandleW(nullptr), 0);
    return keyboard_ != nullptr;
}

bool InputWorker::installMouse() {
    mouse_ = SetWindowsHookExW(WH_MOUSE_LL, mouseProc, GetModuleHandleW(nullptr), 0);
    return mouse_ != nullptr;
}

void InputWorker::releaseAll() {
    cursor_.release();
    if (mouse_) { UnhookWindowsHookEx(mouse_); mouse_ = nullptr; }
    if (keyboard_) { UnhookWindowsHookEx(keyboard_); keyboard_ = nullptr; }
}

bool InputWorker::key(unsigned vk, bool down) {
    if (phase_ == Phase::locked) {
        if (vk == VK_SLEEP) ++inputCounts_.system;
        else if (vk >= VK_BROWSER_BACK && vk <= VK_LAUNCH_APP2) ++inputCounts_.media;
        else ++inputCounts_.keyboard;
        timeline_->key(vk, down, Clock::now());
        return true;
    }
    if (phase_ == Phase::draining && vk < tail_.size() && tail_[vk]) {
        if (!down) tail_.reset(vk);
        return true;
    }
    return false;
}

LRESULT CALLBACK InputWorker::keyboardProc(int code, WPARAM message, LPARAM data) {
    if (code == HC_ACTION && current_) {
        const auto& event = *reinterpret_cast<const KBDLLHOOKSTRUCT*>(data);
        const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
        if ((down || message == WM_KEYUP || message == WM_SYSKEYUP) && current_->key(event.vkCode, down)) return 1;
    }
    return CallNextHookEx(nullptr, code, message, data);
}

LRESULT CALLBACK InputWorker::mouseProc(int code, WPARAM message, LPARAM data) {
    if (code == HC_ACTION && current_ && current_->phase_ == Phase::locked) return 1;
    return CallNextHookEx(nullptr, code, message, data);
}
}
