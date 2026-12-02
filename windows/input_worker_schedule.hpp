#pragma once
#include "session.hpp"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>

namespace clean {

inline constexpr std::uint32_t kWaitInfiniteMs = 0xFFFFFFFFu;
inline constexpr auto kActivePollInterval = 25ms;
inline constexpr auto kDrainInactivityTimeout = 1500ms;
inline constexpr auto kDiagnosticsFlushInterval = 1s;

struct WaitScheduleInput {
    Phase phase = Phase::ready;

    bool recordingActive = false;
    bool recordingPendingStop = false;
    bool recordingHasSwallowedKey = false;
    Clock::time_point recordingSwallowDeadline{};

    bool startRegistered = false;
    bool shortcutKeysPressed = false;
    Clock::time_point nextStartReg{};

    Clock::time_point phaseDeadline{};
    bool drainTailEmpty = false;

    bool lockEnded = false;
    std::optional<Clock::time_point> lockDeadline;
    std::optional<Clock::time_point> nextSecondBoundary;
    std::optional<Clock::time_point> holdDeadline;
    bool hasPendingInputCounts = false;
    std::optional<Clock::time_point> nextCountFlush;
    bool displaySecondsStale = false;
};

[[nodiscard]] inline std::uint32_t remainingWaitMs(Clock::time_point target, Clock::time_point now) {
    if (target <= now) return 0u;
    const auto ms = std::chrono::ceil<std::chrono::milliseconds>(target - now).count();
    constexpr long long maxFiniteMs = static_cast<long long>(kWaitInfiniteMs - 1u);
    return static_cast<std::uint32_t>(std::clamp<long long>(ms, 1, maxFiniteMs));
}

[[nodiscard]] inline Clock::time_point nextCountFlushBoundary(const Timeline& timeline, Clock::time_point now) {
    return timeline.nextSecondBoundary(now).value_or(now + kDiagnosticsFlushInterval);
}

[[nodiscard]] inline bool shouldWakeLockedKeyTransition(bool wasHolding, bool isHolding, bool isEnded) {
    return wasHolding != isHolding || isEnded;
}

[[nodiscard]] inline WaitScheduleInput makeLockedScheduleInput(
    const Timeline& timeline,
    Clock::time_point now,
    bool hasPendingInputCounts = false,
    std::optional<Clock::time_point> nextCountFlush = std::nullopt,
    std::optional<int> publishedSeconds = std::nullopt) {
    WaitScheduleInput s{};
    s.phase = Phase::locked;
    s.lockEnded = timeline.ended(now).has_value();
    s.lockDeadline = timeline.deadline();
    s.nextSecondBoundary = timeline.nextSecondBoundary(now);
    s.holdDeadline = timeline.holdDeadline();
    s.hasPendingInputCounts = hasPendingInputCounts;
    s.nextCountFlush = nextCountFlush;
    if (publishedSeconds.has_value()) {
        s.displaySecondsStale = (*publishedSeconds != timeline.seconds(now));
    }
    return s;
}

[[nodiscard]] inline std::uint32_t computeWaitTimeoutMs(const WaitScheduleInput& s, Clock::time_point now) {
    std::optional<Clock::time_point> earliest;
    const auto includeDeadline = [&](Clock::time_point deadline) {
        if (!earliest || deadline < *earliest) earliest = deadline;
    };

    if (s.recordingActive) {
        if (s.recordingPendingStop && !s.recordingHasSwallowedKey) {
            return 0u;
        }
        includeDeadline(now + kActivePollInterval);
        if (s.recordingHasSwallowedKey) {
            includeDeadline(s.recordingSwallowDeadline);
        }
    }

    switch (s.phase) {
    case Phase::ready:
        if (!s.recordingActive) {
            if (s.startRegistered) {
                return kWaitInfiniteMs;
            }
            if (s.shortcutKeysPressed) {
                includeDeadline(now + kActivePollInterval);
            } else {
                includeDeadline(s.nextStartReg);
            }
        }
        break;

    case Phase::preparing:
        includeDeadline(now + kActivePollInterval);
        includeDeadline(s.phaseDeadline);
        break;

    case Phase::locked:
        if (s.lockEnded || s.displaySecondsStale) {
            return 0u;
        }
        if (s.lockDeadline) {
            includeDeadline(*s.lockDeadline);
        }
        if (s.nextSecondBoundary) {
            includeDeadline(*s.nextSecondBoundary);
        }
        if (s.holdDeadline) {
            includeDeadline(now + kActivePollInterval);
            includeDeadline(*s.holdDeadline);
        }
        if (s.hasPendingInputCounts && s.nextCountFlush) {
            includeDeadline(*s.nextCountFlush);
        }
        if (!earliest) {
            return 0u;
        }
        break;

    case Phase::draining:
        if (s.drainTailEmpty) {
            return 0u;
        }
        includeDeadline(s.phaseDeadline);
        break;
    }

    if (!earliest) return kWaitInfiniteMs;
    return remainingWaitMs(*earliest, now);
}

}
