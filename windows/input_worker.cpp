#include "input_worker.hpp"
#include <algorithm>
#include <initializer_list>

namespace clean {
namespace {
static_assert(kWaitInfiniteMs == INFINITE);

constexpr auto kPrepareInputTimeout = 3s;
constexpr auto kCursorWatchTimeout = 5s;

bool hasInputCounts(const InputCounts& counts) {
    return counts.keyboard || counts.media || counts.system || counts.pointer;
}

bool keyDown(int vk) {
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

bool anyPressed(std::initializer_list<int> keys) {
    for (auto key : keys) if (keyDown(key)) return true;
    return false;
}

bool allStartInputReleased(const Shortcut& shortcut) {
    return !anyPressed({VK_SHIFT, VK_CONTROL, VK_MENU, VK_LWIN, VK_RWIN,
                        VK_RETURN, VK_SPACE, static_cast<int>(shortcut.vk)});
}

bool shortcutKeysPressed(const Shortcut& shortcut) {
    if (keyDown(static_cast<int>(shortcut.vk))) return true;
    if ((shortcut.modifiers & modControl) && keyDown(VK_CONTROL)) return true;
    if ((shortcut.modifiers & modAlt) && keyDown(VK_MENU)) return true;
    if ((shortcut.modifiers & modShift) && keyDown(VK_SHIFT)) return true;
    return false;
}

std::uint32_t logicalModsFromBitset(const std::bitset<256>& keys) {
    std::uint32_t mods = 0;
    if (keys[leftControl] || keys[rightControl] || keys[genericControl]) mods |= modControl;
    if (keys[leftAlt] || keys[rightAlt] || keys[genericAlt]) mods |= modAlt;
    if (keys[leftShift] || keys[rightShift] || keys[genericShift]) mods |= modShift;
    return mods;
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

bool snapshotsEqual(const InputSnapshot& a, const InputSnapshot& b) {
    return a.phase == b.phase
        && a.configuredTargets == b.configuredTargets
        && a.sessionTargets == b.sessionTargets
        && a.configuredShortcut == b.configuredShortcut
        && a.sessionShortcut == b.sessionShortcut
        && a.issue == b.issue && a.seconds == b.seconds && a.hold == b.hold
        && a.sessionId == b.sessionId && a.sessionMonitor == b.sessionMonitor
        && a.sessionStartCancelToken == b.sessionStartCancelToken
        && a.ackedCancelToken == b.ackedCancelToken
        && a.hudConfirmed == b.hudConfirmed
        && a.startShortcutAvailable == b.startShortcutAvailable
        && a.recordingActive == b.recordingActive
        && a.recordingPreviewMods == b.recordingPreviewMods
        && a.shortcutEventSeq == b.shortcutEventSeq
        && a.shortcutStatus == b.shortcutStatus
        && a.shortcutValidation == b.shortcutValidation
        && a.shortcutCandidate == b.shortcutCandidate
        && a.shortcutFromReset == b.shortcutFromReset;
}
}

thread_local InputWorker* InputWorker::current_ = nullptr;

bool InputWorker::launch(HWND window, AppSettings initialSettings,
                         std::optional<std::chrono::milliseconds> testLockDuration) {
    window_ = window;
    configuredTargets_ = initialSettings.targets.any() ? initialSettings.targets : LockTargets::both();
    sessionTargets_ = configuredTargets_;
    configuredShortcut_ = initialSettings.lockShortcut.isValid() ? initialSettings.lockShortcut : Shortcut::defaultLock();
    sessionShortcut_ = configuredShortcut_;
    if (testLockDuration) {
        testLockDuration_ = std::clamp(*testLockDuration, kMinTestLockDuration, kMaxTestLockDuration);
    } else {
        testLockDuration_.reset();
    }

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

InputSnapshot InputWorker::snapshot() const {
    std::lock_guard lock(snapshotMutex_);
    return published_;
}

WaitScheduleInput InputWorker::buildScheduleInput(Clock::time_point now) const {
    if (phase_ == Phase::locked && timeline_) {
        return makeLockedScheduleInput(*timeline_, now, hasInputCounts(inputCounts_),
                                       nextCountFlush_, publishedLockedSeconds_);
    }
    WaitScheduleInput s{};
    s.phase = phase_;
    s.recordingActive = recordingActive_;
    s.recordingPendingStop = recordingPendingStop_;
    s.recordingHasSwallowedKey = recordingSwallowedVk_ != 0;
    s.recordingSwallowDeadline = recordingSwallowDeadline_;
    s.startRegistered = startRegistered_;
    if (phase_ == Phase::ready && !recordingActive_ && !startRegistered_) {
        s.shortcutKeysPressed = shortcutKeysPressed(configuredShortcut_);
    }
    s.nextStartReg = nextStartReg_;
    s.phaseDeadline = cursorWaitDeadline_.value_or(limit_);
    s.drainTailEmpty = tail_.none();
    return s;
}

DWORD InputWorker::nextWaitTimeoutMs() const {
    const auto now = Clock::now();
    return static_cast<DWORD>(computeWaitTimeoutMs(buildScheduleInput(now), now));
}

void InputWorker::requestWake() {
    if (wakePending_ || threadId_ == 0) return;
    if (PostThreadMessageW(threadId_, wakeMessage, 0, 0) != FALSE) {
        wakePending_ = true;
    }
}

void InputWorker::run(HANDLE ready) {
    current_ = this;
    wakePending_ = false;
    MSG message{};
    PeekMessageW(&message, nullptr, WM_APP, WM_APP, PM_NOREMOVE);
    threadId_ = GetCurrentThreadId();
    SetEvent(ready);
    rearm();
    publish(true);
    bool done = false;
    while (!done) {
        const DWORD waitMs = nextWaitTimeoutMs();
        MsgWaitForMultipleObjectsEx(0, nullptr, waitMs, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        bool queueDrained = false;
        for (int i = 0; i < 32; ++i) {
            if (!PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                queueDrained = true;
                break;
            }
            switch (message.message) {
            case WM_HOTKEY:
                if (static_cast<int>(message.wParam) == activeHotkeyId_) {
                    if (!recordingActive_) {
                        begin(configuredTargets_, nullptr);
                    }
                }
                break;
            case startMessage: {
                const LockTargets t = LockTargets::fromMask(static_cast<std::uint32_t>(message.wParam));
                const HMONITOR preferredMonitor = reinterpret_cast<HMONITOR>(message.lParam);
                begin(t.any() ? t : configuredTargets_, preferredMonitor);
                break;
            }
            case targetsMessage: {
                // Always record next-session targets even if a session is currently preparing/locked.
                const LockTargets t = LockTargets::fromMask(static_cast<std::uint32_t>(message.wParam));
                if (t.any()) {
                    configuredTargets_ = t;
                    if (phase_ == Phase::ready) sessionTargets_ = t;
                    publish();
                }
                break;
            }
            case startRecordingMessage:
                beginRecording();
                break;
            case stopRecordingMessage:
                endRecording();
                break;
            case resetShortcutMessage:
                if (phase_ == Phase::ready && !recordingActive_) {
                    commitShortcut(Shortcut::defaultLock(), true);
                }
                break;
            case confirmUiMessage: {
                const auto sid = static_cast<std::uint32_t>(message.wParam);
                const auto seq = static_cast<std::uint32_t>(message.lParam);
                if (sid != 0 && sid == currentSessionId_ && seq != 0 && seq == pendingVerifySeq_) {
                    confirmedVerifySeq_ = seq;
                }
                break;
            }
            case cancelSessionMessage: {
                const auto sid = static_cast<std::uint32_t>(message.wParam);
                const auto payload = static_cast<std::uintptr_t>(message.lParam);
                const auto issue = unpackSessionCancelIssue(payload);
                const auto stage = unpackSessionCancelStage(payload);
                if (shouldAcceptSessionCancel(phase_, currentSessionId_, sid)) {
                    issue_ = (issue == Issue::none) ? Issue::cancelled : issue;
                    renderFailureStage_ = (issue_ == Issue::renderFailed) ? stage : RenderFailureStage::none;
                    end(phase_ == Phase::locked);
                }
                break;
            }
            case cancelMessage: {
                const auto issue = static_cast<Issue>(message.wParam);
                const auto token = static_cast<std::uint32_t>(message.lParam);
                if (token != 0 && token > lastCancelToken_) lastCancelToken_ = token;
                if (recordingActive_) endRecording();
                if (phase_ == Phase::locked) {
                    issue_ = issue == Issue::none ? Issue::cancelled : issue;
                    renderFailureStage_ = RenderFailureStage::none;
                    end(true);
                } else if (phase_ == Phase::preparing) {
                    issue_ = issue == Issue::none ? Issue::cancelled : issue;
                    renderFailureStage_ = RenderFailureStage::none;
                    end(false);
                }
                publish(true);
                break;
            }
            case wakeMessage:
                wakePending_ = false;
                break;
            case quitMessage:
            case WM_QUIT:
                done = true;
                break;
            default:
                TranslateMessage(&message);
                DispatchMessageW(&message);
                break;
            }
            if (done) break;
        }
        if (queueDrained) wakePending_ = false;
        if (!done) tick();
    }
    if (recordingActive_) endRecording();
    if (phase_ != Phase::ready) {
        if (phase_ != Phase::draining) {
            issue_ = Issue::applicationExit;
            renderFailureStage_ = RenderFailureStage::none;
        }
        end(false);
    }
    unregisterHotkeys();
    releaseAll();
    wakePending_ = false;
    current_ = nullptr;
}

void InputWorker::shutdown() {
    if (!thread_.joinable()) return;
    PostThreadMessageW(threadId_, quitMessage, 0, 0);
    thread_.join();
}

void InputWorker::start(LockTargets targets, HMONITOR preferredMonitor) {
    if (threadId_) {
        PostThreadMessageW(threadId_, startMessage, static_cast<WPARAM>(targets.mask()),
                           reinterpret_cast<LPARAM>(preferredMonitor));
    }
}

void InputWorker::setTargets(LockTargets targets) {
    if (threadId_ && targets.any()) {
        PostThreadMessageW(threadId_, targetsMessage, static_cast<WPARAM>(targets.mask()), 0);
    }
}

void InputWorker::startRecordingShortcut() {
    if (threadId_) PostThreadMessageW(threadId_, startRecordingMessage, 0, 0);
}

void InputWorker::stopRecordingShortcut() {
    if (threadId_) PostThreadMessageW(threadId_, stopRecordingMessage, 0, 0);
}

void InputWorker::resetShortcutToDefault() {
    if (threadId_) PostThreadMessageW(threadId_, resetShortcutMessage, 0, 0);
}

bool InputWorker::cancel(Issue issue, std::uint32_t closeToken) {
    if (!threadId_) return false;
    return PostThreadMessageW(threadId_, cancelMessage,
                              static_cast<WPARAM>(issue), static_cast<LPARAM>(closeToken)) != FALSE;
}

bool InputWorker::cancelSession(std::uint32_t sessionId, Issue issue, RenderFailureStage stage) {
    if (!threadId_ || sessionId == 0) return false;
    const auto payload = packSessionCancelPayload(issue, stage);
    return PostThreadMessageW(threadId_, cancelSessionMessage,
                              static_cast<WPARAM>(sessionId), static_cast<LPARAM>(payload)) != FALSE;
}

void InputWorker::confirmHudRendered(std::uint32_t sessionId, std::uint32_t verifySeq) {
    if (threadId_ && sessionId != 0 && verifySeq != 0) {
        PostThreadMessageW(threadId_, confirmUiMessage,
                           static_cast<WPARAM>(sessionId), static_cast<LPARAM>(verifySeq));
    }
}

void InputWorker::emitShortcutEvent(ShortcutUpdateStatus status, ShortcutValidation validation,
                                    Shortcut candidate, bool fromReset) {
    ++shortcutEventSeq_;
    shortcutStatus_ = status;
    shortcutValidation_ = validation;
    shortcutCandidate_ = candidate;
    shortcutFromReset_ = fromReset;
    publish(true);
}

void InputWorker::beginRecording() {
    if (phase_ != Phase::ready) return;
    if (recordingActive_) {
        recordingPendingStop_ = false;
        publish(true);
        return;
    }
    recordHook_ = SetWindowsHookExW(WH_KEYBOARD_LL, recordKeyboardProc, GetModuleHandleW(nullptr), 0);
    if (!recordHook_) {
        emitShortcutEvent(ShortcutUpdateStatus::hookFailed, ShortcutValidation::ok, configuredShortcut_, false);
        return;
    }
    recordingActive_ = true;
    recordingPendingStop_ = false;
    recordingSwallowedVk_ = 0;
    recordingPressed_.reset();
    // Seed modifier keys that may already be down when recording begins.
    for (unsigned vk : {leftControl, rightControl, leftAlt, rightAlt, leftShift, rightShift, leftWin, rightWin}) {
        if (keyDown(static_cast<int>(vk))) recordingPressed_.set(vk, true);
    }
    recordingPreviewMods_ = logicalModsFromBitset(recordingPressed_);
    publish(true);
}

void InputWorker::endRecording() {
    if (recordHook_) {
        UnhookWindowsHookEx(recordHook_);
        recordHook_ = nullptr;
    }
    recordingActive_ = false;
    recordingPendingStop_ = false;
    recordingSwallowedVk_ = 0;
    recordingPressed_.reset();
    recordingPreviewMods_ = 0;
    publish(true);
}

ShortcutUpdateStatus InputWorker::commitShortcut(Shortcut candidate, bool fromReset) {
    if (phase_ != Phase::ready || !candidate.isValid()) {
        emitShortcutEvent(ShortcutUpdateStatus::invalid, ShortcutValidation::unsupportedKey, candidate, fromReset);
        return ShortcutUpdateStatus::invalid;
    }

    if (candidate == configuredShortcut_ && startRegistered_) {
        // Ensure persisted even if an earlier legacy load defaulted to it.
        if (!settingsStore_.saveShortcut(candidate)) {
            emitShortcutEvent(ShortcutUpdateStatus::saveFailed, ShortcutValidation::ok, candidate, fromReset);
            return ShortcutUpdateStatus::saveFailed;
        }
        emitShortcutEvent(ShortcutUpdateStatus::kept, ShortcutValidation::ok, candidate, fromReset);
        return ShortcutUpdateStatus::kept;
    }

    // Step 1: Probe-register with alternate ID while preserving existing active registration!
    const int probeId = (activeHotkeyId_ == 1) ? 2 : 1;
    const UINT mods = toWin32Modifiers(candidate.modifiers) | MOD_NOREPEAT;
    if (!RegisterHotKey(nullptr, probeId, mods, candidate.vk)) {
        emitShortcutEvent(ShortcutUpdateStatus::inUse, ShortcutValidation::ok, candidate, fromReset);
        return ShortcutUpdateStatus::inUse;
    }

    // Step 2: Persist BEFORE dropping the old hotkey so save failure rolls back cleanly!
    if (!settingsStore_.saveShortcut(candidate)) {
        UnregisterHotKey(nullptr, probeId);
        emitShortcutEvent(ShortcutUpdateStatus::saveFailed, ShortcutValidation::ok, candidate, fromReset);
        return ShortcutUpdateStatus::saveFailed;
    }

    // Step 3: Commit atomically.
    if (startRegistered_) {
        UnregisterHotKey(nullptr, activeHotkeyId_);
    }
    activeHotkeyId_ = probeId;
    configuredShortcut_ = candidate;
    sessionShortcut_ = candidate;
    startRegistered_ = true;
    startConflict_ = false;
    if (issue_ == Issue::shortcutUnavailable) issue_ = Issue::none;
    emitShortcutEvent(ShortcutUpdateStatus::applied, ShortcutValidation::ok, candidate, fromReset);
    return ShortcutUpdateStatus::applied;
}

void InputWorker::begin(LockTargets targets, HMONITOR preferredMonitor) {
    if (phase_ != Phase::ready || !targets.any()) return;
    if (recordingActive_) endRecording();
    sessionTargets_ = targets;
    sessionShortcut_ = configuredShortcut_;
    sessionMonitor_ = preferredMonitor;
    issue_ = Issue::none;
    renderFailureStage_ = RenderFailureStage::none;
    phase_ = Phase::preparing;
    currentSessionId_ = ++nextSessionId_;
    if (currentSessionId_ == 0) currentSessionId_ = ++nextSessionId_;
    sessionStartCancelToken_ = lastCancelToken_;
    pendingVerifySeq_ = 0;
    confirmedVerifySeq_ = 0;
    limit_ = Clock::now() + kPrepareInputTimeout;
    if (sessionTargets_.pointer) cursor_.prepare();
    publish(true);
}

void InputWorker::tick() {
    auto now = Clock::now();
    if (recordingActive_) {
        if (GetForegroundWindow() != window_) {
            endRecording();
        } else if (recordingPendingStop_) {
            if (recordingSwallowedVk_ == 0 || now >= recordingSwallowDeadline_) {
                endRecording();
            }
        } else if (recordingSwallowedVk_ != 0 && now >= recordingSwallowDeadline_) {
            recordingSwallowedVk_ = 0;
        }
    }

    switch (phase_) {
    case Phase::ready:
        if (!recordingActive_) rearm();
        break;
    case Phase::preparing: {
        if (cursorWaitDeadline_) {
            const auto preparation = cursor_.preparation();
            if (now >= *cursorWaitDeadline_ || preparation == CursorLock::Preparation::failed) {
                issue_ = Issue::cursor;
                renderFailureStage_ = RenderFailureStage::none;
                end(false);
                break;
            }
            if (preparation == CursorLock::Preparation::pending) break;

            // Recheck released input and ask the UI for a fresh frame before installing hooks.
            cursorWaitDeadline_.reset();
            limit_ = now + kPrepareInputTimeout;
        }
        const auto isStartInputHeld = [&]() -> bool {
            return !allStartInputReleased(sessionShortcut_)
                || (sessionTargets_.pointer && anyPressed({VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2}));
        };
        const bool inputHeld = isStartInputHeld();
        // Enforce 3-second preparation deadline FIRST so an expired request can never lock!
        if (now >= limit_) {
            issue_ = inputHeld ? Issue::releaseInput : Issue::renderFailed;
            renderFailureStage_ = (issue_ == Issue::renderFailed)
                ? RenderFailureStage::prepareTimeout
                : RenderFailureStage::none;
            end(false);
            break;
        }
        if (inputHeld) {
            // Retire any active verification sequence immediately while input is held so a delayed
            // reply from an earlier release can NEVER be accepted after input was pressed again!
            pendingVerifySeq_ = 0;
            confirmedVerifySeq_ = 0;
            break;
        }
        if (pendingVerifySeq_ == 0) {
            // Issue exactly ONE verification sequence per release (never churn/invalidate slow replies!).
            if (++nextVerifySeq_ == 0) ++nextVerifySeq_;
            pendingVerifySeq_ = nextVerifySeq_;
            confirmedVerifySeq_ = 0;
            PostMessageW(window_, verifyHudForLockMessage,
                         static_cast<WPARAM>(currentSessionId_),
                         static_cast<LPARAM>(pendingVerifySeq_));
            break;
        }
        if (confirmedVerifySeq_ != pendingVerifySeq_) {
            break;
        }
        if (sessionTargets_.pointer) {
            const auto preparation = cursor_.preparation();
            if (preparation == CursorLock::Preparation::failed) {
                issue_ = Issue::cursor;
                renderFailureStage_ = RenderFailureStage::none;
                end(false);
                break;
            }
            if (preparation == CursorLock::Preparation::pending) {
                cursorWaitDeadline_ = now + kCursorWatchTimeout;
                pendingVerifySeq_ = 0;
                confirmedVerifySeq_ = 0;
                break;
            }
        }
        const bool onDefaultDesktop = defaultInputDesktop();
        const bool heldAfterDesktop = isStartInputHeld();
        // Check deadline AFTER both defaultInputDesktop() and key-state read!
        if (Clock::now() >= limit_) {
            issue_ = heldAfterDesktop ? Issue::releaseInput : Issue::renderFailed;
            renderFailureStage_ = (issue_ == Issue::renderFailed)
                ? RenderFailureStage::prepareTimeout
                : RenderFailureStage::none;
            end(false);
            break;
        }
        if (heldAfterDesktop) {
            pendingVerifySeq_ = 0;
            confirmedVerifySeq_ = 0;
            break;
        }
        unregisterHotkeys();
        // Recheck key state FIRST, then check deadline AFTER key-state read immediately before hooks!
        const bool heldAfterUnreg = isStartInputHeld();
        if (Clock::now() >= limit_) {
            issue_ = heldAfterUnreg ? Issue::releaseInput : Issue::renderFailed;
            renderFailureStage_ = (issue_ == Issue::renderFailed)
                ? RenderFailureStage::prepareTimeout
                : RenderFailureStage::none;
            end(false);
            break;
        }
        if (heldAfterUnreg) {
            pendingVerifySeq_ = 0;
            confirmedVerifySeq_ = 0;
            break;
        }
        issue_ = onDefaultDesktop
            ? acquire(sessionTargets_, *this, [&]() { return Clock::now() < limit_; }, Issue::renderFailed)
            : Issue::desktopUnavailable;
        if (issue_ != Issue::none) {
            renderFailureStage_ = (issue_ == Issue::renderFailed)
                ? RenderFailureStage::prepareTimeout
                : RenderFailureStage::none;
            end(false);
            break;
        }
        const auto lockNow = Clock::now();
        if (lockNow >= limit_) {
            issue_ = Issue::renderFailed;
            renderFailureStage_ = RenderFailureStage::prepareTimeout;
            end(false);
            break;
        }
        timeline_.emplace(sessionTargets_, sessionShortcut_, lockNow, testLockDuration_);
        phase_ = Phase::locked;
        nextCountFlush_ = nextCountFlushBoundary(*timeline_, lockNow);
        SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
        now = lockNow;
        break;
    }
    case Phase::locked:
        if (nextCountFlush_ && now >= *nextCountFlush_) flushInputCounts(now);
        if (auto reason = timeline_->ended(now)) {
            issue_ = *reason == End::timeout ? Issue::timedOut : Issue::shortcutUnlock;
            renderFailureStage_ = RenderFailureStage::none;
            end(true);
        }
        break;
    case Phase::draining:
        // Activity-based watchdog: auto-repeats of swallowed keys refresh limit_ inside key();
        // ends immediately when all swallowed keys receive WM_KEYUP, or after 1.5s of silence.
        if (tail_.none() || now >= limit_) {
            end(false);
        }
        break;
    }
    publishAt(now);
}

void InputWorker::end(bool drain) {
    if (phase_ == Phase::ready) return;
    if (phase_ == Phase::locked) flushInputCounts(Clock::now());
    pendingVerifySeq_ = 0;
    confirmedVerifySeq_ = 0;
    cursorWaitDeadline_.reset();
    SetThreadExecutionState(ES_CONTINUOUS);
    if (drain && timeline_ && timeline_->suppressed().any()) {
        tail_ = timeline_->suppressed();
        phase_ = Phase::draining;
        limit_ = Clock::now() + kDrainInactivityTimeout;
        cursor_.release();
        if (mouse_) { UnhookWindowsHookEx(mouse_); mouse_ = nullptr; }
    } else {
        releaseAll();
        phase_ = Phase::ready;
        sessionTargets_ = configuredTargets_;
        sessionShortcut_ = configuredShortcut_;
        sessionMonitor_ = nullptr;
        tail_.reset();
        rearm();
    }
    timeline_.reset();
    nextCountFlush_.reset();
    publish(true);
}

void InputWorker::rearm() {
    const auto now = Clock::now();
    if (!startRegistered_ && !shortcutKeysPressed(configuredShortcut_) && now >= nextStartReg_) {
        const UINT mods = toWin32Modifiers(configuredShortcut_.modifiers) | MOD_NOREPEAT;
        startRegistered_ = RegisterHotKey(nullptr, activeHotkeyId_, mods, configuredShortcut_.vk) != FALSE;
        startConflict_ = !startRegistered_;
        nextStartReg_ = now + 1s;
    }
}

void InputWorker::unregisterHotkeys() {
    if (startRegistered_) UnregisterHotKey(nullptr, activeHotkeyId_);
    startRegistered_ = false;
}

void InputWorker::publish(bool force) {
    publishAt(Clock::now(), force);
}

void InputWorker::publishAt(Clock::time_point now, bool force) {
    const auto reportedIssue = (issue_ == Issue::none && phase_ == Phase::ready && startConflict_)
        ? Issue::shortcutUnavailable : issue_;
    InputSnapshot next{};
    next.phase = phase_;
    next.configuredTargets = configuredTargets_;
    next.sessionTargets = (phase_ == Phase::ready) ? configuredTargets_ : sessionTargets_;
    next.configuredShortcut = configuredShortcut_;
    next.sessionShortcut = (phase_ == Phase::ready) ? configuredShortcut_ : sessionShortcut_;
    next.issue = reportedIssue;
    next.seconds = timeline_ ? timeline_->seconds(now) : 0;
    next.hold = timeline_ ? timeline_->progress(now) : 0;
    next.sessionId = currentSessionId_;
    next.sessionMonitor = (phase_ == Phase::ready) ? nullptr : sessionMonitor_;
    next.sessionStartCancelToken = sessionStartCancelToken_;
    next.ackedCancelToken = lastCancelToken_;
    next.hudConfirmed = (phase_ == Phase::preparing && pendingVerifySeq_ != 0 && confirmedVerifySeq_ == pendingVerifySeq_);
    next.startShortcutAvailable = !startConflict_;
    next.recordingActive = recordingActive_ && !recordingPendingStop_;
    next.recordingPreviewMods = recordingPreviewMods_;
    next.shortcutEventSeq = shortcutEventSeq_;
    next.shortcutStatus = shortcutStatus_;
    next.shortcutValidation = shortcutValidation_;
    next.shortcutCandidate = shortcutCandidate_;
    next.shortcutFromReset = shortcutFromReset_;

    if (lastLoggedPhase_ != phase_) {
        lastLoggedPhase_ = phase_;
        diagnostics_.transition(phase_, sessionTargets_, issue_, renderFailureStage_, currentSessionId_);
        if (phase_ == Phase::locked) {
            countStart_ = GetTickCount64();
        } else if (phase_ == Phase::ready) {
            renderFailureStage_ = RenderFailureStage::none;
        }
    }

    if (next.phase == Phase::locked) {
        publishedLockedSeconds_ = next.seconds;
    } else {
        publishedLockedSeconds_.reset();
    }

    bool changed = force;
    {
        std::lock_guard lock(snapshotMutex_);
        if (!hasPublished_ || !snapshotsEqual(published_, next)) {
            published_ = next;
            hasPublished_ = true;
            changed = true;
        }
    }
    if (!changed) return;
    PostMessageW(window_, inputStateMessage, static_cast<WPARAM>(next.ackedCancelToken),
                 static_cast<LPARAM>(next.sessionId));
}

void InputWorker::flushInputCounts(Clock::time_point now) {
    const auto tickNow = GetTickCount64();
    if (hasInputCounts(inputCounts_)) {
        diagnostics_.counted(countStart_, tickNow, inputCounts_);
    }
    countStart_ = tickNow;
    inputCounts_ = {};
    if (timeline_) {
        nextCountFlush_ = nextCountFlushBoundary(*timeline_, now);
    } else {
        nextCountFlush_.reset();
    }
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
    if (phase_ == Phase::locked && timeline_) {
        const auto now = Clock::now();
        const bool wasHolding = timeline_->holding();
        const bool suppress = timeline_->key(vk, down, now);
        const bool isHolding = timeline_->holding();
        const bool isEnded = timeline_->ended(now).has_value();
        if (suppress) {
            if (vk == VK_SLEEP) ++inputCounts_.system;
            else if (vk >= VK_BROWSER_BACK && vk <= VK_LAUNCH_APP2) ++inputCounts_.media;
            else ++inputCounts_.keyboard;
        }
        if (shouldWakeLockedKeyTransition(wasHolding, isHolding, isEnded)) {
            requestWake();
        }
        return suppress;
    }
    if (phase_ == Phase::draining && vk < tail_.size() && tail_[vk]) {
        if (!down) {
            tail_.reset(vk);
            if (tail_.none()) {
                requestWake();
            }
        } else {
            // Active repeat of a still-held swallowed key extends the safety watchdog.
            limit_ = Clock::now() + kDrainInactivityTimeout;
            requestWake();
        }
        return true;
    }
    return false;
}

bool InputWorker::recordKey(unsigned vk, bool down) {
    if (!recordingActive_ || vk >= recordingPressed_.size()) return false;
    if (GetForegroundWindow() != window_) {
        endRecording();
        requestWake();
        return false;
    }

    recordingPressed_.set(vk, down);

    if (recordingPendingStop_) {
        if (vk == recordingSwallowedVk_) {
            if (!down) {
                recordingSwallowedVk_ = 0;
                endRecording();
            } else {
                recordingSwallowDeadline_ = Clock::now() + kDrainInactivityTimeout;
            }
            requestWake();
            return true;
        }
        return false;
    }

    if (vk == recordingSwallowedVk_) {
        if (!down) {
            recordingSwallowedVk_ = 0;
        } else {
            recordingSwallowDeadline_ = Clock::now() + kDrainInactivityTimeout;
        }
        requestWake();
        return true;
    }

    const std::uint32_t mods = logicalModsFromBitset(recordingPressed_);
    const bool hasWin = recordingPressed_[leftWin] || recordingPressed_[rightWin];

    if (isModifierVk(vk)) {
        recordingPreviewMods_ = mods;
        if (down && hasWin) {
            emitShortcutEvent(ShortcutUpdateStatus::invalid, ShortcutValidation::disallowedModifier,
                              configuredShortcut_, false);
        } else {
            publish();
        }
        return false; // Always pass modifiers through so OS modifier state stays consistent.
    }

    if (!down) return false;

    if (vk == VK_ESCAPE) {
        recordingSwallowedVk_ = VK_ESCAPE;
        recordingPendingStop_ = true;
        recordingSwallowDeadline_ = Clock::now() + kDrainInactivityTimeout;
        emitShortcutEvent(ShortcutUpdateStatus::cancelled, ShortcutValidation::ok, configuredShortcut_, false);
        requestWake();
        return true;
    }

    // Swallow the candidate key down (and its repeats/key-up) BEFORE RegisterHotKey can dispatch
    // it to either KeyboardClean or another application!
    recordingSwallowedVk_ = vk;
    recordingSwallowDeadline_ = Clock::now() + kDrainInactivityTimeout;

    const ShortcutValidation validation = validateShortcut(mods, vk, hasWin, true);
    if (validation != ShortcutValidation::ok) {
        emitShortcutEvent(ShortcutUpdateStatus::invalid, validation, Shortcut{mods, vk}, false);
        requestWake();
        return true;
    }

    const Shortcut candidate{mods, vk};
    const auto status = commitShortcut(candidate, false);
    if (status == ShortcutUpdateStatus::applied || status == ShortcutUpdateStatus::kept) {
        recordingPendingStop_ = true;
        publish(true);
    }
    requestWake();
    return true;
}

LRESULT CALLBACK InputWorker::keyboardProc(int code, WPARAM message, LPARAM data) {
    if (code == HC_ACTION && current_) {
        const auto& event = *reinterpret_cast<const KBDLLHOOKSTRUCT*>(data);
        const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
        if ((down || message == WM_KEYUP || message == WM_SYSKEYUP) && current_->key(event.vkCode, down)) return 1;
    }
    return CallNextHookEx(nullptr, code, message, data);
}

LRESULT CALLBACK InputWorker::recordKeyboardProc(int code, WPARAM message, LPARAM data) {
    if (code == HC_ACTION && current_) {
        const auto& event = *reinterpret_cast<const KBDLLHOOKSTRUCT*>(data);
        const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
        if ((down || message == WM_KEYUP || message == WM_SYSKEYUP) && current_->recordKey(event.vkCode, down)) return 1;
    }
    return CallNextHookEx(nullptr, code, message, data);
}

LRESULT CALLBACK InputWorker::mouseProc(int code, WPARAM message, LPARAM data) {
    if (code == HC_ACTION && current_ && current_->phase_ == Phase::locked) {
        ++current_->inputCounts_.pointer;
        return 1;
    }
    return CallNextHookEx(nullptr, code, message, data);
}
}
