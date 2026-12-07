#pragma once
#include "app_ui.hpp"
#include "cursor_lock.hpp"
#include "diagnostics.hpp"
#include "input_worker_schedule.hpp"
#include "session.hpp"
#include "settings.hpp"
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <thread>

namespace clean {
inline constexpr UINT inputStateMessage = WM_APP + 1;
inline constexpr UINT verifyHudForLockMessage = WM_APP + 13;

struct InputSnapshot {
    Phase phase = Phase::ready;
    LockTargets configuredTargets = LockTargets::both();
    LockTargets sessionTargets = LockTargets::both();
    Shortcut configuredShortcut = Shortcut::defaultLock();
    Shortcut sessionShortcut = Shortcut::defaultLock();
    Issue issue = Issue::none;
    int seconds = 0;
    int hold = 0;
    std::uint32_t sessionId = 0;
    HMONITOR sessionMonitor = nullptr;
    std::uint32_t sessionStartCancelToken = 0;
    std::uint32_t ackedCancelToken = 0;
    bool hudConfirmed = false;
    bool startShortcutAvailable = true;

    // Synchronized shortcut recording & commit state (owned by worker thread)
    bool recordingActive = false;
    std::uint32_t recordingPreviewMods = 0;
    std::uint32_t shortcutEventSeq = 0;
    ShortcutUpdateStatus shortcutStatus = ShortcutUpdateStatus::none;
    ShortcutValidation shortcutValidation = ShortcutValidation::ok;
    Shortcut shortcutCandidate = Shortcut::defaultLock();
    bool shortcutFromReset = false;
};

class InputWorker {
public:
    InputWorker(Diagnostics& diagnostics, SettingsStore& settingsStore)
        : diagnostics_(diagnostics), settingsStore_(settingsStore) {}
    ~InputWorker() { shutdown(); }
    bool launch(HWND window, AppSettings initialSettings = {},
                std::optional<std::chrono::milliseconds> testLockDuration = std::nullopt);
    void shutdown();
    void start(LockTargets targets, HMONITOR preferredMonitor = nullptr);
    void setTargets(LockTargets targets);
    void startRecordingShortcut();
    void stopRecordingShortcut();
    void resetShortcutToDefault();
    [[nodiscard]] bool cancel(Issue issue = Issue::none, std::uint32_t closeToken = 0);
    [[nodiscard]] bool cancelSession(std::uint32_t sessionId, Issue issue,
                                     RenderFailureStage stage = RenderFailureStage::none);
    void confirmHudRendered(std::uint32_t sessionId, std::uint32_t verifySeq);
    [[nodiscard]] InputSnapshot snapshot() const;

    // Called by acquire() on the hook thread.
    bool installKeyboard();
    bool installMouse();
    bool pinCursor() { return cursor_.acquire(limit_); }
    void releaseAll();

private:
    enum Message : UINT {
        startMessage = WM_APP + 10,
        targetsMessage,
        startRecordingMessage,
        stopRecordingMessage,
        resetShortcutMessage,
        cancelMessage,
        cancelSessionMessage,
        confirmUiMessage,
        wakeMessage,
        quitMessage
    };
    void run(HANDLE ready);
    void begin(LockTargets targets, HMONITOR preferredMonitor = nullptr);
    void end(bool drain = false);
    void tick();
    void publish(bool force = false);
    void publishAt(Clock::time_point now, bool force = false);
    void flushInputCounts(Clock::time_point now);
    void requestWake();
    void rearm();
    void unregisterHotkeys();
    void beginRecording();
    void endRecording();
    ShortcutUpdateStatus commitShortcut(Shortcut candidate, bool fromReset);
    void emitShortcutEvent(ShortcutUpdateStatus status, ShortcutValidation validation,
                           Shortcut candidate, bool fromReset);
    [[nodiscard]] WaitScheduleInput buildScheduleInput(Clock::time_point now) const;
    [[nodiscard]] DWORD nextWaitTimeoutMs() const;
    static LRESULT CALLBACK keyboardProc(int code, WPARAM message, LPARAM data);
    static LRESULT CALLBACK recordKeyboardProc(int code, WPARAM message, LPARAM data);
    static LRESULT CALLBACK mouseProc(int code, WPARAM message, LPARAM data);
    bool key(unsigned vk, bool down);
    bool recordKey(unsigned vk, bool down);

    static thread_local InputWorker* current_;
    Diagnostics& diagnostics_;
    SettingsStore& settingsStore_;
    HWND window_ = nullptr;
    std::thread thread_;
    DWORD threadId_ = 0;
    HHOOK keyboard_ = nullptr, mouse_ = nullptr, recordHook_ = nullptr;
    CursorLock cursor_;
    std::optional<Timeline> timeline_;
    std::bitset<256> tail_;
    Clock::time_point limit_{}, nextStartReg_{};
    std::optional<Clock::time_point> cursorWaitDeadline_;
    Phase phase_ = Phase::ready;
    Phase lastLoggedPhase_ = Phase::ready;
    ULONGLONG countStart_ = 0;
    std::optional<Clock::time_point> nextCountFlush_;
    std::optional<int> publishedLockedSeconds_;
    bool wakePending_ = false;
    InputCounts inputCounts_;
    LockTargets configuredTargets_ = LockTargets::both();
    LockTargets sessionTargets_ = LockTargets::both();
    Shortcut configuredShortcut_ = Shortcut::defaultLock();
    Shortcut sessionShortcut_ = Shortcut::defaultLock();
    HMONITOR sessionMonitor_ = nullptr;
    Issue issue_ = Issue::none;
    RenderFailureStage renderFailureStage_ = RenderFailureStage::none;
    int activeHotkeyId_ = 1;
    bool startRegistered_ = false;
    bool startConflict_ = false;

    // Recording state
    bool recordingActive_ = false;
    bool recordingPendingStop_ = false;
    unsigned recordingSwallowedVk_ = 0;
    Clock::time_point recordingSwallowDeadline_{};
    std::bitset<256> recordingPressed_;
    std::uint32_t recordingPreviewMods_ = 0;
    std::uint32_t shortcutEventSeq_ = 0;
    ShortcutUpdateStatus shortcutStatus_ = ShortcutUpdateStatus::none;
    ShortcutValidation shortcutValidation_ = ShortcutValidation::ok;
    Shortcut shortcutCandidate_ = Shortcut::defaultLock();
    bool shortcutFromReset_ = false;

    std::uint32_t nextSessionId_ = 0;
    std::uint32_t currentSessionId_ = 0;
    std::uint32_t sessionStartCancelToken_ = 0;
    std::uint32_t nextVerifySeq_ = 0;
    std::uint32_t pendingVerifySeq_ = 0;
    std::uint32_t confirmedVerifySeq_ = 0;
    std::uint32_t lastCancelToken_ = 0;
    std::optional<std::chrono::milliseconds> testLockDuration_;

    mutable std::mutex snapshotMutex_;
    InputSnapshot published_{};
    bool hasPublished_ = false;
};
}
