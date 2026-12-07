#pragma once
#include <bitset>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string_view>

namespace clean {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

enum class Phase { ready, preparing, locked, draining };
enum class End { timeout, shortcut };
enum class Issue {
    none,
    releaseInput,
    shortcutUnavailable,
    desktopUnavailable,
    keyboardHook,
    mouseHook,
    cursor,
    sessionChanged,
    powerChanged,
    displayChanged,
    timedOut,
    shortcutUnlock,
    cancelled,
    applicationExit,
    renderFailed
};

enum class RenderFailureStage : std::uint16_t {
    none = 0,
    hudDesktopPlacement = 1,
    veilPlacement = 2,
    frameRetirement = 3,
    frameRender = 4,
    hudVerify = 5,
    prepareTimeout = 6
};

inline constexpr std::uint32_t modAlt     = 0x0001u;
inline constexpr std::uint32_t modControl = 0x0002u;
inline constexpr std::uint32_t modShift   = 0x0004u;
inline constexpr std::uint32_t modAllAllowed = modAlt | modControl | modShift;

inline constexpr unsigned vkSpace        = 0x20u;
inline constexpr unsigned shortcutKey    = 0x4Bu; // Default 'K'
inline constexpr unsigned genericShift   = 0x10u;
inline constexpr unsigned genericControl = 0x11u;
inline constexpr unsigned genericAlt     = 0x12u;
inline constexpr unsigned leftWin        = 0x5Bu, rightWin     = 0x5Cu;
inline constexpr unsigned leftShift      = 0xA0u, rightShift   = 0xA1u;
inline constexpr unsigned leftControl    = 0xA2u, rightControl = 0xA3u;
inline constexpr unsigned leftAlt        = 0xA4u, rightAlt     = 0xA5u;
inline constexpr auto holdTime = 2s;
inline constexpr std::chrono::milliseconds kMinTestLockDuration{200};
inline constexpr std::chrono::milliseconds kMaxTestLockDuration{600000};

struct LockTargets {
    bool keyboard = true;
    bool pointer = true;

    [[nodiscard]] constexpr bool any() const { return keyboard || pointer; }
    [[nodiscard]] constexpr bool operator==(const LockTargets&) const = default;

    [[nodiscard]] constexpr std::uint32_t mask() const {
        return (keyboard ? 1u : 0u) | (pointer ? 2u : 0u);
    }

    static constexpr LockTargets fromMask(std::uint32_t m) {
        return {(m & 1u) != 0, (m & 2u) != 0};
    }

    static constexpr LockTargets both() { return {true, true}; }
    static constexpr LockTargets keyboardOnly() { return {true, false}; }
    static constexpr LockTargets pointerOnly() { return {false, true}; }
};

inline constexpr auto timeLimit(LockTargets targets) {
    return targets.pointer ? 60s : 600s;
}

inline constexpr bool showsVeil(LockTargets targets) {
    return targets.keyboard && targets.pointer;
}

inline constexpr bool allowsPointerUnlock(LockTargets targets) {
    return !targets.pointer;
}

inline constexpr std::wstring_view targetsSummary(LockTargets targets) {
    if (targets.keyboard && targets.pointer) return L"Keyboard, Trackpad & Mouse";
    if (targets.keyboard) return L"Keyboard";
    if (targets.pointer) return L"Trackpad & Mouse";
    return L"None";
}

struct Shortcut {
    std::uint32_t modifiers = modControl | modAlt | modShift;
    unsigned vk = shortcutKey;

    [[nodiscard]] constexpr bool operator==(const Shortcut&) const = default;

    static constexpr Shortcut defaultLock() {
        return {modControl | modAlt | modShift, shortcutKey};
    }

    static constexpr bool isAllowedKey(unsigned key) {
        return (key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9') || key == vkSpace;
    }

    static constexpr int modifierCount(std::uint32_t mods) {
        int count = 0;
        if (mods & modControl) ++count;
        if (mods & modAlt) ++count;
        if (mods & modShift) ++count;
        return count;
    }

    [[nodiscard]] constexpr bool isValid() const {
        if ((modifiers & ~modAllAllowed) != 0) return false;
        if ((modifiers & modControl) == 0) return false;
        if (modifierCount(modifiers) < 2) return false;
        return isAllowedKey(vk);
    }

    [[nodiscard]] constexpr std::uint32_t pack() const {
        return ((modifiers & 0xFFFFu) << 16) | (vk & 0xFFFFu);
    }

    static constexpr Shortcut unpack(std::uint32_t packed) {
        return {(packed >> 16) & 0xFFFFu, packed & 0xFFFFu};
    }
};

inline constexpr bool isModifierVk(unsigned vk) {
    return vk == genericShift || vk == leftShift || vk == rightShift
        || vk == genericControl || vk == leftControl || vk == rightControl
        || vk == genericAlt || vk == leftAlt || vk == rightAlt
        || vk == leftWin || vk == rightWin;
}

// Monotonic close-token visibility gate shared between UI state handling and unit tests.
struct CloseGate {
    std::uint32_t cancelTokenSeq = 0;
    std::uint32_t pendingCancelToken = 0;

    std::uint32_t beginClose() {
        ++cancelTokenSeq;
        pendingCancelToken = cancelTokenSeq;
        return cancelTokenSeq;
    }

    void onWorkerAck(std::uint32_t ackedCancelToken) {
        if (pendingCancelToken != 0 && ackedCancelToken >= pendingCancelToken) {
            pendingCancelToken = 0;
        }
    }

    [[nodiscard]] bool allowsShowFromWorker(std::uint32_t ackedCancelToken) const {
        return pendingCancelToken == 0 || ackedCancelToken >= pendingCancelToken;
    }
};

enum class SessionEndWindowAction { dismissToTray, showNoticeWindow, keepHidden };

[[nodiscard]] constexpr SessionEndWindowAction sessionEndWindowAction(Issue issue) noexcept {
    switch (issue) {
    case Issue::timedOut:
    case Issue::shortcutUnlock:
    case Issue::cancelled:
    case Issue::sessionChanged:
    case Issue::powerChanged:
    case Issue::applicationExit:
        return SessionEndWindowAction::dismissToTray;
    case Issue::releaseInput:
    case Issue::keyboardHook:
    case Issue::mouseHook:
    case Issue::cursor:
    case Issue::displayChanged:
    case Issue::renderFailed:
        return SessionEndWindowAction::showNoticeWindow;
    case Issue::desktopUnavailable:
    case Issue::none:
    case Issue::shortcutUnavailable:
    default:
        return SessionEndWindowAction::keepHidden;
    }
}

[[nodiscard]] constexpr bool shouldAcceptSessionCancel(Phase phase,
                                                       std::uint32_t activeSessionId,
                                                       std::uint32_t requestedSessionId) noexcept {
    return requestedSessionId != 0
        && requestedSessionId == activeSessionId
        && (phase == Phase::preparing || phase == Phase::locked);
}

inline constexpr unsigned int kSessionCancelStageShift = 16;
inline constexpr std::uintptr_t kSessionCancelFieldMask = 0xFFFFu;

[[nodiscard]] constexpr std::uintptr_t packSessionCancelPayload(
    Issue issue, RenderFailureStage stage = RenderFailureStage::none) noexcept {
    return (static_cast<std::uintptr_t>(static_cast<std::uint16_t>(issue)) & kSessionCancelFieldMask)
        | ((static_cast<std::uintptr_t>(static_cast<std::uint16_t>(stage)) & kSessionCancelFieldMask)
           << kSessionCancelStageShift);
}

[[nodiscard]] constexpr Issue unpackSessionCancelIssue(std::uintptr_t payload) noexcept {
    return static_cast<Issue>(payload & kSessionCancelFieldMask);
}

[[nodiscard]] constexpr RenderFailureStage unpackSessionCancelStage(std::uintptr_t payload) noexcept {
    return static_cast<RenderFailureStage>((payload >> kSessionCancelStageShift) & kSessionCancelFieldMask);
}

enum class SnapshotSyncMode { normal, beforeExplicitOpen, beforeSettingsOpen, afterExplicitOpen };
enum class SessionWindowDecision { none, dismissToTray, stripHudWithoutHide, showNoticeWindow, dropTopmostOnly };

struct SessionWindowSnapshot {
    Phase phase = Phase::ready;
    Issue issue = Issue::none;
    std::uint32_t sessionId = 0;
    std::uint32_t sessionStartCancelToken = 0;
    std::uint32_t ackedCancelToken = 0;
};

struct SessionWindowTracker {
    std::uint32_t activeHudSessionId = 0;
    std::uint32_t lastHandledSessionEndId = 0;
    std::uint32_t lastObservedSessionId = 0;
    std::uint64_t explicitOpenSeq = 0;
    std::uint32_t explicitOpenSessionFloor = 0;
    bool userOpenedWindow = false;

    std::uint64_t onExplicitOpenReadyOrDraining(std::uint32_t currentSessionId) noexcept {
        ++explicitOpenSeq;
        userOpenedWindow = true;
        explicitOpenSessionFloor = currentSessionId;
        return explicitOpenSeq;
    }

    void onExplicitClose() noexcept {
        userOpenedWindow = false;
    }

    [[nodiscard]] SessionWindowDecision onSnapshot(const SessionWindowSnapshot& snap,
                                                   const CloseGate& closeGate,
                                                   SnapshotSyncMode mode) noexcept {
        if (snap.phase == Phase::preparing || snap.phase == Phase::locked) {
            if (snap.sessionId != 0) {
                activeHudSessionId = snap.sessionId;
                lastObservedSessionId = snap.sessionId;
                if (snap.sessionId > explicitOpenSessionFloor) {
                    userOpenedWindow = false;
                }
            }
            return SessionWindowDecision::none;
        }

        const bool hadTrackedHud = (activeHudSessionId != 0);
        const bool ended = snap.sessionId != 0
            && snap.sessionId != lastHandledSessionEndId
            && (activeHudSessionId == snap.sessionId
                || snap.sessionId != lastObservedSessionId
                || hadTrackedHud);
        if (snap.sessionId != 0) {
            lastObservedSessionId = snap.sessionId;
        }
        // Whenever the latest worker snapshot is ready/draining, no preparing/locked HUD session is active;
        // unconditionally clear any stale activeHudSessionId (e.g., if UI missed session A's end and observes ready(B)).
        activeHudSessionId = 0;
        if (!ended) {
            return SessionWindowDecision::none;
        }

        lastHandledSessionEndId = snap.sessionId;

        switch (sessionEndWindowAction(snap.issue)) {
        case SessionEndWindowAction::dismissToTray: {
            const bool explicitOpenAcceptsPhase =
                (mode == SnapshotSyncMode::beforeExplicitOpen)
                || (mode == SnapshotSyncMode::beforeSettingsOpen && snap.phase == Phase::ready);
            if (explicitOpenAcceptsPhase
                || (userOpenedWindow && snap.sessionId <= explicitOpenSessionFloor)) {
                return SessionWindowDecision::stripHudWithoutHide;
            }
            userOpenedWindow = false;
            return SessionWindowDecision::dismissToTray;
        }

        case SessionEndWindowAction::showNoticeWindow:
            if (!closeGate.allowsShowFromWorker(snap.ackedCancelToken)
                || snap.sessionStartCancelToken < closeGate.cancelTokenSeq) {
                return SessionWindowDecision::none;
            }
            userOpenedWindow = false;
            return SessionWindowDecision::showNoticeWindow;

        case SessionEndWindowAction::keepHidden:
        default:
            return SessionWindowDecision::dropTopmostOnly;
        }
    }

    [[nodiscard]] bool canRevealInteractive(std::uint64_t entryOpenSeq,
                                            std::uint32_t entryCloseSeq,
                                            const CloseGate& closeGate,
                                            Phase currentPhase) const noexcept {
        return userOpenedWindow
            && explicitOpenSeq == entryOpenSeq
            && closeGate.cancelTokenSeq == entryCloseSeq
            && (currentPhase == Phase::ready || currentPhase == Phase::draining)
            && activeHudSessionId == 0;
    }

    [[nodiscard]] bool canRevealHud(std::uint32_t expectedSessionId,
                                    std::uint32_t entryCloseSeq,
                                    const CloseGate& closeGate,
                                    std::uint32_t lastAckedCancelToken,
                                    Phase currentPhase,
                                    std::uint32_t currentSessionId) const noexcept {
        return closeGate.cancelTokenSeq == entryCloseSeq
            && closeGate.allowsShowFromWorker(lastAckedCancelToken)
            && (currentPhase == Phase::preparing || currentPhase == Phase::locked)
            && (expectedSessionId == 0 || currentSessionId == expectedSessionId);
    }
};

struct StashedHudVerify {
    bool active = false;
    std::uint32_t sessionId = 0;
    std::uint32_t verifySeq = 0;
    std::uint32_t closeTokenSeq = 0;

    void clear() noexcept {
        active = false;
        sessionId = 0;
        verifySeq = 0;
        closeTokenSeq = 0;
    }

    void stash(std::uint32_t sid, std::uint32_t seq, std::uint32_t closeSeq) noexcept {
        if (sid == 0 || seq == 0) return;
        if (active && sessionId == sid && closeTokenSeq == closeSeq && seq < verifySeq) {
            return;
        }
        active = true;
        sessionId = sid;
        verifySeq = seq;
        closeTokenSeq = closeSeq;
    }

    void prune(Phase currentPhase, std::uint32_t currentSid, std::uint32_t currentCloseSeq) noexcept {
        if (!active) return;
        if (currentPhase != Phase::preparing || currentSid != sessionId || currentCloseSeq != closeTokenSeq) {
            clear();
        }
    }

    [[nodiscard]] bool matches(std::uint32_t sid, std::uint32_t closeSeq) const noexcept {
        return active && sessionId != 0 && sessionId == sid && closeTokenSeq == closeSeq && verifySeq != 0;
    }

    [[nodiscard]] bool consume(std::uint32_t sid, std::uint32_t closeSeq, std::uint32_t& outVerifySeq) noexcept {
        if (!matches(sid, closeSeq)) return false;
        outVerifySeq = verifySeq;
        clear();
        return true;
    }
};

struct PreparingHudRecoveryTracker {
    std::uint32_t sessionId = 0;
    std::uint32_t closeSeq = 0;
    int attempts = 0;
    bool hadRetry = false;

    [[nodiscard]] bool tryConsume(std::uint32_t sid, std::uint32_t cSeq, int maxAttempts) noexcept {
        if (sid == 0 || maxAttempts <= 0) {
            return false;
        }
        if (sessionId != sid || closeSeq != cSeq) {
            sessionId = sid;
            closeSeq = cSeq;
            attempts = 0;
            hadRetry = false;
        }
        if (attempts >= maxAttempts) {
            return false;
        }
        ++attempts;
        hadRetry = true;
        return true;
    }

    [[nodiscard]] bool consumeHadRetry(std::uint32_t sid, std::uint32_t cSeq) noexcept {
        if (sid == 0 || sessionId != sid || closeSeq != cSeq || !hadRetry) {
            return false;
        }
        hadRetry = false;
        return true;
    }

    [[nodiscard]] int attemptsFor(std::uint32_t sid, std::uint32_t cSeq) const noexcept {
        return (sid != 0 && sessionId == sid && closeSeq == cSeq) ? attempts : 0;
    }

    void clear() noexcept {
        sessionId = 0;
        closeSeq = 0;
        attempts = 0;
        hadRetry = false;
    }
};

enum class PendingCancelKind { none, hudSession, closeAll };

struct PendingCancelDelivery {
    PendingCancelKind kind = PendingCancelKind::none;
    std::uint32_t sessionId = 0;
    std::uint32_t closeSeq = 0;
    Issue issue = Issue::none;
    RenderFailureStage stage = RenderFailureStage::none;
    std::uint32_t closeToken = 0;

    [[nodiscard]] constexpr bool active() const noexcept {
        return kind != PendingCancelKind::none;
    }
    [[nodiscard]] constexpr bool matchesHudSession(std::uint32_t sid, std::uint32_t cSeq) const noexcept {
        return kind == PendingCancelKind::hudSession && sid != 0 && sessionId == sid && closeSeq == cSeq;
    }
    constexpr void armHudSession(std::uint32_t sid, std::uint32_t cSeq, RenderFailureStage s) noexcept {
        if (sid == 0 || kind == PendingCancelKind::closeAll) {
            return;
        }
        kind = PendingCancelKind::hudSession;
        sessionId = sid;
        closeSeq = cSeq;
        issue = Issue::renderFailed;
        stage = s;
        closeToken = 0;
    }
    constexpr void armCloseAll(Issue iss, std::uint32_t token) noexcept {
        kind = PendingCancelKind::closeAll;
        sessionId = 0;
        closeSeq = 0;
        issue = iss;
        stage = RenderFailureStage::none;
        closeToken = token;
    }
    constexpr void clearHudSessionOnly() noexcept {
        if (kind == PendingCancelKind::hudSession) {
            *this = {};
        }
    }
    constexpr void clear() noexcept {
        *this = {};
    }
};

class Timeline {
public:
    Timeline(LockTargets targets, Shortcut shortcut, Clock::time_point now,
             std::optional<std::chrono::milliseconds> durationOverride = std::nullopt)
        : targets_(targets),
          shortcut_(shortcut.isValid() ? shortcut : Shortcut::defaultLock()),
          deadline_(now + ((durationOverride && *durationOverride > std::chrono::milliseconds::zero())
                           ? *durationOverride
                           : std::chrono::duration_cast<std::chrono::milliseconds>(timeLimit(targets)))) {}

    // Returns true if this key event should be suppressed (swallowed) by the hook.
    bool key(unsigned vk, bool down, Clock::time_point now) {
        if (vk >= pressed_.size()) return targets_.keyboard;
        if (auto reason = ended(now)) finished_ = reason;

        const bool wasDown = pressed_[vk];
        pressed_.set(vk, down);

        if (vk == shortcut_.vk && down && !wasDown && chordExact()) {
            heldSince_ = now;
        } else if (!chordExact() || (down && !wasDown)) {
            heldSince_.reset();
        }

        if (targets_.keyboard) {
            if (down) suppressed_.set(vk, true);
            else suppressed_.set(vk, false);
            return true;
        }

        // Pointer-only mode: pass through normal typing & modifiers; suppress only the
        // primary unlock key while it participates in a hold chord (including repeats & key-up).
        if (vk == shortcut_.vk) {
            if (down) {
                if (!wasDown && heldSince_.has_value()) {
                    suppressed_.set(vk, true);
                    return true;
                }
                if (suppressed_[vk]) {
                    return true;
                }
                return false;
            }
            if (suppressed_[vk]) {
                suppressed_.set(vk, false);
                return true;
            }
            return false;
        }
        return false;
    }

    [[nodiscard]] std::optional<End> ended(Clock::time_point now) const {
        if (finished_) return finished_;
        if (now >= deadline_) return End::timeout;
        if (heldSince_ && now - *heldSince_ >= holdTime) return End::shortcut;
        return {};
    }

    [[nodiscard]] int seconds(Clock::time_point now) const {
        return now >= deadline_ ? 0 : static_cast<int>(std::chrono::ceil<std::chrono::seconds>(deadline_ - now).count());
    }

    [[nodiscard]] int progress(Clock::time_point now) const {
        if (!heldSince_) return 0;
        const auto percent = std::chrono::duration_cast<std::chrono::milliseconds>(now - *heldSince_).count() / 20;
        return static_cast<int>(percent < 100 ? percent : 100);
    }

    [[nodiscard]] LockTargets targets() const { return targets_; }
    [[nodiscard]] Shortcut shortcut() const { return shortcut_; }
    [[nodiscard]] Clock::time_point deadline() const { return deadline_; }
    [[nodiscard]] std::optional<Clock::time_point> nextSecondBoundary(Clock::time_point now) const {
        const int s = seconds(now);
        if (s <= 0) return std::nullopt;
        return deadline_ - std::chrono::seconds(s - 1);
    }
    [[nodiscard]] bool holding() const { return heldSince_.has_value(); }
    [[nodiscard]] std::optional<Clock::time_point> holdDeadline() const {
        if (!heldSince_) return std::nullopt;
        return *heldSince_ + holdTime;
    }
    [[nodiscard]] const std::bitset<256>& pressed() const { return pressed_; }
    [[nodiscard]] const std::bitset<256>& suppressed() const { return suppressed_; }

private:
    [[nodiscard]] std::uint32_t logicalModifiers() const {
        std::uint32_t mods = 0;
        if (pressed_[leftControl] || pressed_[rightControl] || pressed_[genericControl]) mods |= modControl;
        if (pressed_[leftAlt] || pressed_[rightAlt] || pressed_[genericAlt]) mods |= modAlt;
        if (pressed_[leftShift] || pressed_[rightShift] || pressed_[genericShift]) mods |= modShift;
        return mods;
    }

    [[nodiscard]] bool hasWinPressed() const {
        return pressed_[leftWin] || pressed_[rightWin];
    }

    [[nodiscard]] std::size_t nonModifierCount() const {
        std::size_t count = 0;
        for (unsigned vk = 0; vk < pressed_.size(); ++vk) {
            if (pressed_[vk] && !isModifierVk(vk)) ++count;
        }
        return count;
    }

    [[nodiscard]] bool chordExact() const {
        return !hasWinPressed()
            && logicalModifiers() == shortcut_.modifiers
            && pressed_[shortcut_.vk]
            && nonModifierCount() == 1;
    }

    LockTargets targets_;
    Shortcut shortcut_;
    Clock::time_point deadline_;
    std::bitset<256> pressed_;
    std::bitset<256> suppressed_;
    std::optional<Clock::time_point> heldSince_;
    std::optional<End> finished_;
};

template<class Platform, class CanContinue>
Issue acquire(LockTargets targets, Platform& input, CanContinue&& canContinue,
              Issue expiredIssue = Issue::renderFailed) {
    if (!targets.any()) return Issue::none;
    if (!canContinue()) return expiredIssue;
    // Always install the keyboard hook so hold-to-unlock works in both full and pointer-only locks.
    if (!input.installKeyboard()) return Issue::keyboardHook;
    if (!canContinue()) {
        input.releaseAll();
        return expiredIssue;
    }
    if (!targets.pointer) return Issue::none;
    if (!input.installMouse()) {
        input.releaseAll();
        return Issue::mouseHook;
    }
    if (!canContinue()) {
        input.releaseAll();
        return expiredIssue;
    }
    if (!input.pinCursor()) {
        input.releaseAll();
        return !canContinue() ? expiredIssue : Issue::cursor;
    }
    if (!canContinue()) {
        input.releaseAll();
        return expiredIssue;
    }
    return Issue::none;
}

template<class Platform>
Issue acquire(LockTargets targets, Platform& input) {
    return acquire(targets, input, []() { return true; });
}
}
