#pragma once
#include "cursor_lock.hpp"
#include "diagnostics.hpp"
#include "session.hpp"
#include <thread>

namespace clean {
inline constexpr UINT inputStateMessage = WM_APP + 1;

class InputWorker {
public:
    explicit InputWorker(Diagnostics& diagnostics) : diagnostics_(diagnostics) {}
    ~InputWorker() { shutdown(); }
    bool launch(HWND window);
    void shutdown();
    void start(Mode mode);
    void select(Mode mode);
    void cancel(Issue issue = Issue::none);
    // Called by acquire() on the hook thread.
    bool installKeyboard();
    bool installMouse();
    bool pinCursor() { return cursor_.acquire(); }
    void releaseAll();

private:
    enum Message : UINT { startMessage = WM_APP + 10, modeMessage, cancelMessage, quitMessage };
    void run(HANDLE ready);
    void begin(Mode mode);
    void end(bool drain = false);
    void tick();
    void publish();
    void flushInputCounts();
    void rearm();
    void unregisterStart();
    static LRESULT CALLBACK keyboardProc(int code, WPARAM message, LPARAM data);
    static LRESULT CALLBACK mouseProc(int code, WPARAM message, LPARAM data);
    bool key(unsigned vk, bool down);

    static thread_local InputWorker* current_;
    Diagnostics& diagnostics_;
    HWND window_ = nullptr;
    std::thread thread_;
    DWORD threadId_ = 0;
    HHOOK keyboard_ = nullptr, mouse_ = nullptr;
    CursorLock cursor_;
    std::optional<Timeline> timeline_;
    std::bitset<256> tail_;
    Clock::time_point limit_{}, nextRegistration_{};
    Phase phase_ = Phase::ready;
    Phase lastLoggedPhase_ = Phase::ready;
    ULONGLONG countStart_ = 0;
    InputCounts inputCounts_;
    Mode mode_ = Mode::both;
    Issue issue_ = Issue::none;
    bool registered_ = false, registrationFailed_ = false;
    WPARAM lastStatus_ = static_cast<WPARAM>(-1);
    LPARAM lastTime_ = -1;
};
}
