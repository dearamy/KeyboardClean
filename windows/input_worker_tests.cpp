#include "input_worker_schedule.hpp"
#include <chrono>
#include <cstdint>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

using namespace clean;

namespace {

void expect(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void pressDefaultChord(Timeline& timeline, Clock::time_point now) {
    for (unsigned vk : {leftControl, rightAlt, leftShift, shortcutKey}) {
        timeline.key(vk, true, now);
    }
}

void testSubMillisecondNoBusySpin() {
    const Clock::time_point base{};

    // Positive sub-millisecond durations must always round up to 1ms (never busy-spin at 0).
    expect(remainingWaitMs(base + 1ns, base) == 1u, "1ns remaining must return 1ms");
    expect(remainingWaitMs(base + 1us, base) == 1u, "1us remaining must return 1ms");
    expect(remainingWaitMs(base + 500us, base) == 1u, "500us remaining must return 1ms");
    expect(remainingWaitMs(base + 999us, base) == 1u, "999us remaining must return 1ms");
    expect(remainingWaitMs(base + 999'999ns, base) == 1u, "999999ns remaining must return 1ms");

    // Exact millisecond boundaries and ceiling behavior.
    expect(remainingWaitMs(base + 1ms, base) == 1u, "Exact 1ms remaining must return 1ms");
    expect(remainingWaitMs(base + 1ms + 1ns, base) == 2u, "1ms + 1ns must ceil to 2ms");
    expect(remainingWaitMs(base + 25ms, base) == 25u, "Exact 25ms remaining must return 25ms");
    expect(remainingWaitMs(base + 1000ms, base) == 1000u, "Exact 1000ms remaining must return 1000ms");

    // Only already-due or past deadlines may return 0.
    expect(remainingWaitMs(base, base) == 0u, "Due deadline (0ns) must return 0ms");
    expect(remainingWaitMs(base - 1ns, base) == 0u, "Past deadline (-1ns) must return 0ms");
    expect(remainingWaitMs(base - 50ms, base) == 0u, "Past deadline (-50ms) must return 0ms");

    // Huge finite durations must never alias INFINITE.
    const auto hugeTarget = base + std::chrono::hours(24 * 365 * 200);
    expect(remainingWaitMs(hugeTarget, base) == kWaitInfiniteMs - 1u,
           "Finite wait must clamp below INFINITE");
}

void testSecondBoundariesAndLockedNoHold() {
    const Clock::time_point start{};
    const Shortcut def = Shortcut::defaultLock();

    for (const auto targets : {LockTargets::both(), LockTargets::pointerOnly(), LockTargets::keyboardOnly()}) {
        const auto duration = timeLimit(targets);
        const int totalSeconds = static_cast<int>(duration.count());
        Timeline timeline(targets, def, start);

        expect(timeline.deadline() == start + duration, "Timeline deadline must match timeLimit");
        expect(timeline.seconds(start) == totalSeconds, "Starting seconds mismatch");
        expect(timeline.nextSecondBoundary(start) == start + 1s,
               "First second boundary must be deadline - (s - 1)s == start + 1s");

        // Just after lock start: seconds is still totalSeconds, boundary still start + 1s.
        const auto after1ns = start + 1ns;
        expect(timeline.seconds(after1ns) == totalSeconds, "1ns after start must still ceil to full seconds");
        expect(timeline.nextSecondBoundary(after1ns) == start + 1s,
               "Next boundary 1ns after start must still be start + 1s");
        expect(computeWaitTimeoutMs(makeLockedScheduleInput(timeline, after1ns), after1ns) == 1000u,
               "999.999999ms to next second edge must ceil to 1000ms");

        // Mid-second: wait is exact remaining ms until next display edge (no 25ms polling!).
        const auto mid = start + 250ms;
        expect(computeWaitTimeoutMs(makeLockedScheduleInput(timeline, mid), mid) == 750u,
               "Steady locked must sleep directly to next second boundary");

        // Sub-millisecond before edge: must return 1ms (no busy-spin).
        const auto nearEdge = start + 999ms + 500us;
        expect(timeline.seconds(nearEdge) == totalSeconds, "500us before edge must not drop second early");
        expect(computeWaitTimeoutMs(makeLockedScheduleInput(timeline, nearEdge), nearEdge) == 1u,
               "500us before second edge must wait 1ms");

        // Exact edge: seconds decrements and boundary advances by 1s.
        const auto atEdge = start + 1s;
        expect(timeline.seconds(atEdge) == totalSeconds - 1, "Exact 1s edge must decrement seconds");
        expect(timeline.nextSecondBoundary(atEdge) == start + 2s,
               "Exact 1s edge must advance next boundary to start + 2s");
        expect(computeWaitTimeoutMs(
                   makeLockedScheduleInput(timeline, atEdge, false, std::nullopt, totalSeconds - 1),
                   atEdge) == 1000u,
               "Steady locked at 1s edge with synced UI must wait 1000ms");

        // If published display second fell behind (crossed boundary between publish and wait), return 0.
        expect(computeWaitTimeoutMs(
                   makeLockedScheduleInput(timeline, atEdge, false, std::nullopt, totalSeconds),
                   atEdge) == 0u,
               "Stale published display second must wake immediately (0ms)");

        // Final second and exact timeout.
        const auto lastSecondStart = start + duration - 1s;
        expect(timeline.seconds(lastSecondStart) == 1, "Final second must report 1");
        expect(timeline.nextSecondBoundary(lastSecondStart) == timeline.deadline(),
               "Final second boundary must equal exact lock deadline");
        expect(computeWaitTimeoutMs(makeLockedScheduleInput(timeline, lastSecondStart), lastSecondStart) == 1000u,
               "Final second must wait 1000ms to exact deadline");

        const auto subMsBeforeTimeout = timeline.deadline() - 400us;
        expect(!timeline.ended(subMsBeforeTimeout).has_value(), "Lock must not end 400us early");
        expect(computeWaitTimeoutMs(makeLockedScheduleInput(timeline, subMsBeforeTimeout), subMsBeforeTimeout) == 1u,
               "400us before timeout must wait 1ms without busy-spin");

        expect(timeline.seconds(timeline.deadline()) == 0, "At deadline seconds must be 0");
        expect(!timeline.nextSecondBoundary(timeline.deadline()).has_value(),
               "At deadline nextSecondBoundary must be empty");
        expect(timeline.ended(timeline.deadline()) == End::timeout, "At deadline timeline must end with timeout");
        expect(computeWaitTimeoutMs(makeLockedScheduleInput(timeline, timeline.deadline()), timeline.deadline()) == 0u,
               "Expired lock deadline must return 0ms");
    }
}

void testDiagnosticsFlushCoalescingAndPendingCounts() {
    const Clock::time_point start{};
    Timeline timeline(LockTargets::both(), Shortcut::defaultLock(), start);

    // At lock startup, diagnostics flush aligns with the first display second edge (no twin wakes).
    const auto firstFlush = nextCountFlushBoundary(timeline, start);
    expect(firstFlush == start + 1s, "Initial diagnostics flush must align with first second edge");
    expect(firstFlush == timeline.nextSecondBoundary(start),
           "Initial diagnostics flush must coalesce with display second edge");

    // Without pending input counts, an offset flush deadline must NOT cause an extra nearby wake.
    const auto noInput = makeLockedScheduleInput(timeline, start, false, start + 5ms, 60);
    expect(computeWaitTimeoutMs(noInput, start) == 1000u,
           "With no pending input counts, scheduler must coalesce with display second edge");

    // With pending input counts, an earlier flush deadline must be honored without delay.
    const auto withInput = makeLockedScheduleInput(timeline, start, true, start + 400ms, 60);
    expect(computeWaitTimeoutMs(withInput, start) == 400u,
           "With pending input counts, earlier steady_clock flush deadline must be honored");

    // Sub-ms pending flush must not busy-spin; expired pending flush returns 0.
    const auto subMsFlush = makeLockedScheduleInput(timeline, start, true, start + 300us, 60);
    expect(computeWaitTimeoutMs(subMsFlush, start) == 1u,
           "Sub-ms pending diagnostics flush must return 1ms");

    const auto dueFlush = makeLockedScheduleInput(timeline, start, true, start, 60);
    expect(computeWaitTimeoutMs(dueFlush, start) == 0u,
           "Already-due pending diagnostics flush must return 0ms");
}

void testHoldTwoSecondDeadlineAndWakePredicate() {
    const Clock::time_point start{};
    Timeline timeline(LockTargets::both(), Shortcut::defaultLock(), start);

    // Normal non-hold key press/release must NOT trigger a wake message.
    expect(!timeline.holding(), "Timeline must not start in hold state");
    const bool wasHolding0 = timeline.holding();
    timeline.key('A', true, start + 100ms);
    expect(!shouldWakeLockedKeyTransition(wasHolding0, timeline.holding(), timeline.ended(start + 100ms).has_value()),
           "Ordinary key down must not request a wake");
    timeline.key('A', false, start + 150ms);
    expect(!shouldWakeLockedKeyTransition(false, timeline.holding(), timeline.ended(start + 150ms).has_value()),
           "Ordinary key up must not request a wake");

    // Starting the unlock chord must wake and switch from ~1s sleep to <= 25ms hold cadence.
    const auto holdStart = start + 10s + 100ms;
    const bool beforeChord = timeline.holding();
    pressDefaultChord(timeline, holdStart);
    expect(timeline.holding(), "Unlock chord must start hold");
    expect(timeline.holdDeadline() == holdStart + holdTime, "Hold deadline must be holdStart + 2s");
    expect(shouldWakeLockedKeyTransition(beforeChord, timeline.holding(), timeline.ended(holdStart).has_value()),
           "Hold start must request a wake");
    expect(computeWaitTimeoutMs(makeLockedScheduleInput(timeline, holdStart), holdStart) == 25u,
           "Active hold must cap wait at 25ms");

    // Auto-repeat while hold < 2s must NOT post extra wake messages.
    timeline.key(shortcutKey, true, holdStart + 500ms);
    expect(!shouldWakeLockedKeyTransition(true, timeline.holding(), timeline.ended(holdStart + 500ms).has_value()),
           "Hold auto-repeat before 2s threshold must not request extra wake");

    // Near display second edge during hold: must wake right on the second edge (10ms < 25ms).
    const auto nearSecondEdge = start + 10s + 990ms;
    expect(computeWaitTimeoutMs(makeLockedScheduleInput(timeline, nearSecondEdge), nearSecondEdge) == 10u,
           "Active hold must still respect earlier display second boundary");

    // Approaching exact 2s hold deadline: must NOT overshoot holdDeadline.
    const auto nearHoldEnd = holdStart + 1985ms;
    expect(computeWaitTimeoutMs(makeLockedScheduleInput(timeline, nearHoldEnd), nearHoldEnd) == 15u,
           "Active hold must clamp to exact 2s hold deadline");

    const auto subMsBeforeHoldEnd = holdStart + holdTime - 400us;
    expect(!timeline.ended(subMsBeforeHoldEnd).has_value(), "Hold must not complete 400us early");
    expect(computeWaitTimeoutMs(makeLockedScheduleInput(timeline, subMsBeforeHoldEnd), subMsBeforeHoldEnd) == 1u,
           "400us before 2s hold completion must return 1ms");

    // Exact 2s hold completion returns 0ms.
    const auto exactHoldEnd = holdStart + holdTime;
    expect(timeline.ended(exactHoldEnd) == End::shortcut, "Hold must complete at exact 2s");
    expect(computeWaitTimeoutMs(makeLockedScheduleInput(timeline, exactHoldEnd), exactHoldEnd) == 0u,
           "Completed hold must return 0ms");

    // Auto-repeat arriving at/after 2s threshold must wake even though holding stays true.
    expect(shouldWakeLockedKeyTransition(true, timeline.holding(), timeline.ended(exactHoldEnd).has_value()),
           "Hold reaching threshold on repeat must request wake");

    // Releasing key right after threshold before tick runs must latch finished_, trigger wake, and return 0ms.
    Timeline releaseAfterThreshold(LockTargets::both(), Shortcut::defaultLock(), start);
    pressDefaultChord(releaseAfterThreshold, start + 5s);
    const auto releaseAt = start + 7s + 1ms;
    const bool wasHoldRel = releaseAfterThreshold.holding();
    releaseAfterThreshold.key(shortcutKey, false, releaseAt);
    expect(!releaseAfterThreshold.holding(), "Key release clears active hold");
    expect(releaseAfterThreshold.ended(releaseAt) == End::shortcut, "Latched end reason must be shortcut");
    expect(shouldWakeLockedKeyTransition(wasHoldRel, releaseAfterThreshold.holding(),
                                         releaseAfterThreshold.ended(releaseAt).has_value()),
           "Key release after meeting threshold must request wake");
    expect(computeWaitTimeoutMs(makeLockedScheduleInput(releaseAfterThreshold, releaseAt), releaseAt) == 0u,
           "Latched completed hold must return 0ms");

    // Cancelling hold before 2s must wake and immediately return to ~1s boundary cadence.
    Timeline cancelledHold(LockTargets::both(), Shortcut::defaultLock(), start);
    pressDefaultChord(cancelledHold, start + 2s);
    const bool wasHoldCancel = cancelledHold.holding();
    cancelledHold.key(rightAlt, false, start + 2s + 200ms);
    expect(!cancelledHold.holding(), "Releasing modifier cancels hold");
    expect(shouldWakeLockedKeyTransition(wasHoldCancel, cancelledHold.holding(),
                                         cancelledHold.ended(start + 2s + 200ms).has_value()),
           "Hold cancel must request wake");
    expect(computeWaitTimeoutMs(makeLockedScheduleInput(cancelledHold, start + 2s + 200ms), start + 2s + 200ms) == 800u,
           "After hold cancel, wait must immediately return to next second boundary");

    // Hold started near 60s timeout must never delay the 60s timeout.
    Timeline nearTimeoutHold(LockTargets::both(), Shortcut::defaultLock(), start);
    pressDefaultChord(nearTimeoutHold, start + 59s);
    const auto beforeTimeout = start + 59s + 990ms;
    expect(computeWaitTimeoutMs(makeLockedScheduleInput(nearTimeoutHold, beforeTimeout), beforeTimeout) == 10u,
           "Hold must not delay lock session timeout");
}

void testPreparingThreeSecondDeadline() {
    const Clock::time_point start{};
    WaitScheduleInput s{};
    s.phase = Phase::preparing;
    s.phaseDeadline = start + 3s;

    expect(computeWaitTimeoutMs(s, start) == 25u,
           "Preparing phase must poll at <= 25ms for key and pointer release");
    expect(computeWaitTimeoutMs(s, start + 2975ms) == 25u,
           "Preparing with 25ms remaining must wait 25ms");
    expect(computeWaitTimeoutMs(s, start + 2985ms) == 15u,
           "Preparing must not overshoot 3s deadline");
    expect(computeWaitTimeoutMs(s, start + 2999ms + 200us) == 1u,
           "Preparing 800us before 3s deadline must wait 1ms (no busy-spin)");
    expect(computeWaitTimeoutMs(s, start + 3s) == 0u,
           "Preparing at exact 3s deadline must return 0ms");
    expect(computeWaitTimeoutMs(s, start + 3s + 10ms) == 0u,
           "Preparing past 3s deadline must return 0ms");
}

void testDrainingWatchdogRenewalAndTailRelease() {
    const Clock::time_point start{};
    WaitScheduleInput s{};
    s.phase = Phase::draining;
    s.drainTailEmpty = false;
    s.phaseDeadline = start + kDrainInactivityTimeout;

    // Steady draining sleeps directly to the 1.5s inactivity watchdog (no 25ms polling).
    expect(computeWaitTimeoutMs(s, start) == 1500u,
           "Draining with held tail key must wait full 1500ms watchdog");

    // Swallowed key auto-repeat at +500ms renews deadline by 1.5s.
    const auto repeatAt = start + 500ms;
    s.phaseDeadline = repeatAt + kDrainInactivityTimeout;
    expect(computeWaitTimeoutMs(s, repeatAt) == 1500u,
           "Draining repeat renewal must extend wait to new 1500ms deadline");
    expect(computeWaitTimeoutMs(s, repeatAt + 1490ms) == 10u,
           "Draining must wake at exact watchdog expiry");
    expect(computeWaitTimeoutMs(s, repeatAt + 1499ms + 400us) == 1u,
           "Draining 600us before watchdog expiry must wait 1ms");
    expect(computeWaitTimeoutMs(s, repeatAt + kDrainInactivityTimeout) == 0u,
           "Draining at 1.5s silence expiry must return 0ms");

    // Releasing the last swallowed tail key ends draining immediately regardless of deadline.
    s.drainTailEmpty = true;
    expect(computeWaitTimeoutMs(s, repeatAt + 100ms) == 0u,
           "Draining with all tail keys released must return 0ms immediately");
}

void testReadyIdleInfiniteReleaseWaitAndConflictRetry() {
    const Clock::time_point start{};

    // Ready & hotkey registered: sleep INFINITE.
    {
        WaitScheduleInput s{};
        s.phase = Phase::ready;
        s.startRegistered = true;
        expect(computeWaitTimeoutMs(s, start) == kWaitInfiniteMs,
               "Ready with registered start shortcut must wait INFINITE");
    }

    // Ready & waiting for user to release shortcut keys: 25ms.
    {
        WaitScheduleInput s{};
        s.phase = Phase::ready;
        s.startRegistered = false;
        s.shortcutKeysPressed = true;
        s.nextStartReg = start + 1s;
        expect(computeWaitTimeoutMs(s, start) == 25u,
               "Ready waiting for shortcut key release must wait 25ms");
    }

    // Ready & hotkey conflict retry: exact nextStartReg (no artificial 25ms floor).
    {
        WaitScheduleInput s{};
        s.phase = Phase::ready;
        s.startRegistered = false;
        s.shortcutKeysPressed = false;

        s.nextStartReg = start + 1s;
        expect(computeWaitTimeoutMs(s, start) == 1000u,
               "Conflict retry 1s away must wait 1000ms");

        s.nextStartReg = start + 10ms;
        expect(computeWaitTimeoutMs(s, start) == 10u,
               "Conflict retry 10ms away must wait 10ms");

        s.nextStartReg = start + 250us;
        expect(computeWaitTimeoutMs(s, start) == 1u,
               "Conflict retry 250us away must wait 1ms (no busy-spin)");

        s.nextStartReg = start;
        expect(computeWaitTimeoutMs(s, start) == 0u,
               "Due conflict retry must return 0ms");

        s.nextStartReg = start - 5ms;
        expect(computeWaitTimeoutMs(s, start) == 0u,
               "Overdue conflict retry must return 0ms");
    }
}

void testRecordingFocusAndSwallowDeadline() {
    const Clock::time_point start{};
    WaitScheduleInput s{};
    s.phase = Phase::ready;
    s.startRegistered = true;
    s.recordingActive = true;

    // Active recording without swallowed key: <= 25ms focus-loss check.
    expect(computeWaitTimeoutMs(s, start) == 25u,
           "Active recording must poll <= 25ms for focus loss");

    // Active recording with swallowed key far from deadline: still <= 25ms for focus loss.
    s.recordingHasSwallowedKey = true;
    s.recordingSwallowDeadline = start + kDrainInactivityTimeout;
    expect(computeWaitTimeoutMs(s, start) == 25u,
           "Active recording with distant swallow deadline must stay <= 25ms");

    // Near swallow deadline: respects deadline without overshooting.
    s.recordingSwallowDeadline = start + 12ms;
    expect(computeWaitTimeoutMs(s, start) == 12u,
           "Active recording must respect swallow deadline when < 25ms");

    s.recordingSwallowDeadline = start + 300us;
    expect(computeWaitTimeoutMs(s, start) == 1u,
           "Active recording 300us before swallow deadline must return 1ms");

    s.recordingSwallowDeadline = start;
    expect(computeWaitTimeoutMs(s, start) == 0u,
           "Active recording with expired swallow deadline must return 0ms");

    // Pending stop with swallowed key still held respects deadline; once released returns 0ms immediately.
    s.recordingPendingStop = true;
    s.recordingHasSwallowedKey = true;
    s.recordingSwallowDeadline = start + 9ms;
    expect(computeWaitTimeoutMs(s, start) == 9u,
           "Recording pending stop with swallowed key must respect swallow deadline");

    s.recordingHasSwallowedKey = false;
    expect(computeWaitTimeoutMs(s, start) == 0u,
           "Recording pending stop with no swallowed key must return 0ms immediately");
}

void testSimulatedSteady60sAnd600sWakeCounts() {
    const Clock::time_point start{};
    const Shortcut def = Shortcut::defaultLock();

    // 1. Exact timer wakes over a 60s steady locked session (no input, no hold): ~1 Hz (60 wakes).
    {
        Timeline timeline(LockTargets::both(), def, start);
        Clock::time_point now = start;
        Clock::time_point nextFlush = nextCountFlushBoundary(timeline, now);
        int publishedSeconds = timeline.seconds(now);
        int wakes = 0;
        int flushes = 0;
        std::vector<int> observedSeconds{publishedSeconds};

        while (!timeline.ended(now).has_value()) {
            const auto waitMs = computeWaitTimeoutMs(
                makeLockedScheduleInput(timeline, now, false, nextFlush, publishedSeconds), now);
            expect(waitMs > 0u && waitMs <= 1000u, "Steady 60s loop must not spin or exceed 1s");
            now += std::chrono::milliseconds(waitMs);
            ++wakes;
            if (now >= nextFlush) {
                ++flushes;
                nextFlush = nextCountFlushBoundary(timeline, now);
            }
            const int sec = timeline.seconds(now);
            if (sec != publishedSeconds) {
                publishedSeconds = sec;
                observedSeconds.push_back(sec);
            }
            expect(wakes <= 120, "Steady 60s wake count exceeded safety bound");
        }

        expect(timeline.ended(now) == End::timeout, "Simulated 60s lock must end by timeout");
        expect(now == start + 60s, "Exact-clock 60s simulation must end at exact 60s");
        expect(wakes == 60, "Exact-clock 60s steady lock must take exactly 60 wakes (1 Hz)");
        expect(flushes == 60, "Steady 60s lock must coalesce 60 diagnostics flush ticks");
        expect(observedSeconds.size() == 61 && observedSeconds.front() == 60 && observedSeconds.back() == 0,
               "Every countdown second 60..0 must be observed without skips");
    }

    // 2. Realistic +3ms OS wakeup overshoot per wait: still exactly 60 wakes with zero drift accumulation.
    {
        Timeline timeline(LockTargets::both(), def, start);
        Clock::time_point now = start;
        Clock::time_point nextFlush = nextCountFlushBoundary(timeline, now);
        int publishedSeconds = timeline.seconds(now);
        int wakes = 0;

        while (!timeline.ended(now).has_value()) {
            const auto waitMs = computeWaitTimeoutMs(
                makeLockedScheduleInput(timeline, now, false, nextFlush, publishedSeconds), now);
            expect(waitMs > 0u, "Overshoot simulation must never busy-spin");
            now += std::chrono::milliseconds(waitMs) + 3ms;
            ++wakes;
            if (now >= nextFlush) {
                nextFlush = nextCountFlushBoundary(timeline, now);
            }
            publishedSeconds = timeline.seconds(now);
        }

        expect(wakes == 60, "60s lock with +3ms timer jitter must still take exactly 60 wakes");
        expect(now == start + 60s + 3ms, "Boundary anchoring must prevent cumulative timer drift");
    }

    // 3. Occasional sub-ms early wake (400us before every 5th boundary): sleeps 1ms (no busy-spin), completes cleanly.
    {
        Timeline timeline(LockTargets::both(), def, start);
        Clock::time_point now = start;
        Clock::time_point nextFlush = nextCountFlushBoundary(timeline, now);
        int publishedSeconds = timeline.seconds(now);
        int wakes = 0;
        int earlyWakes = 0;
        bool expectOneMsFollowUp = false;

        while (!timeline.ended(now).has_value()) {
            const auto boundary = timeline.nextSecondBoundary(now);
            const auto waitMs = computeWaitTimeoutMs(
                makeLockedScheduleInput(timeline, now, false, nextFlush, publishedSeconds), now);
            expect(waitMs > 0u, "Early-wake simulation must never busy-spin");
            if (expectOneMsFollowUp) {
                expect(waitMs == 1u, "400us early wake must schedule exactly 1ms follow-up");
                expectOneMsFollowUp = false;
            }
            ++wakes;
            if (boundary && waitMs >= 100u && (wakes % 5) == 0) {
                now = *boundary - 400us;
                ++earlyWakes;
                expectOneMsFollowUp = true;
            } else {
                now += std::chrono::milliseconds(waitMs);
            }
            if (now >= nextFlush) {
                nextFlush = nextCountFlushBoundary(timeline, now);
            }
            publishedSeconds = timeline.seconds(now);
            expect(wakes <= 120, "Early-wake 60s simulation exceeded wake bound");
        }

        expect(earlyWakes > 0, "Early-wake test must actually exercise sub-ms early wakes");
        expect(wakes == 60 + earlyWakes,
               "Each sub-ms early wake must resolve in one 1ms wait without busy-spinning");
    }

    // 4. Keyboard-only 600s steady lock: 600 wakes (1 Hz).
    {
        Timeline timeline(LockTargets::keyboardOnly(), def, start);
        Clock::time_point now = start;
        Clock::time_point nextFlush = nextCountFlushBoundary(timeline, now);
        int publishedSeconds = timeline.seconds(now);
        int wakes = 0;

        while (!timeline.ended(now).has_value()) {
            const auto waitMs = computeWaitTimeoutMs(
                makeLockedScheduleInput(timeline, now, false, nextFlush, publishedSeconds), now);
            expect(waitMs == 1000u, "Exact-clock 600s lock must wait 1000ms each second");
            now += std::chrono::milliseconds(waitMs);
            ++wakes;
            if (now >= nextFlush) {
                nextFlush = nextCountFlushBoundary(timeline, now);
            }
            publishedSeconds = timeline.seconds(now);
        }

        expect(wakes == 600, "Steady 600s keyboard-only lock must take exactly 600 wakes");
    }
}

void testShouldAcceptSessionCancel() {
    static_assert(!shouldAcceptSessionCancel(Phase::ready, 5, 5));
    static_assert(shouldAcceptSessionCancel(Phase::preparing, 5, 5));
    static_assert(shouldAcceptSessionCancel(Phase::locked, 5, 5));
    static_assert(!shouldAcceptSessionCancel(Phase::draining, 5, 5));
    static_assert(!shouldAcceptSessionCancel(Phase::locked, 0, 0));
    static_assert(!shouldAcceptSessionCancel(Phase::locked, 5, 0));
    static_assert(!shouldAcceptSessionCancel(Phase::locked, 5, 4));

    const Phase phases[] = {Phase::ready, Phase::preparing, Phase::locked, Phase::draining};
    const std::uint32_t activeIds[] = {0u, 1u, 5u};
    const std::uint32_t requestedIds[] = {0u, 1u, 4u, 5u, 6u};

    for (Phase phase : phases) {
        for (std::uint32_t activeId : activeIds) {
            for (std::uint32_t requestedId : requestedIds) {
                const bool expected = requestedId != 0u
                    && requestedId == activeId
                    && (phase == Phase::preparing || phase == Phase::locked);
                expect(shouldAcceptSessionCancel(phase, activeId, requestedId) == expected,
                       "shouldAcceptSessionCancel mismatch across phase/sessionId matrix");
            }
        }
    }

    // Verify cancel payload packing/unpacking for renderFailed stages used across worker/UI boundaries.
    constexpr std::uintptr_t kVeilPlacementPayload =
        packSessionCancelPayload(Issue::renderFailed, RenderFailureStage::veilPlacement);
    constexpr std::uintptr_t kPrepareTimeoutPayload =
        packSessionCancelPayload(Issue::renderFailed, RenderFailureStage::prepareTimeout);
    static_assert(unpackSessionCancelIssue(kVeilPlacementPayload) == Issue::renderFailed);
    static_assert(unpackSessionCancelStage(kVeilPlacementPayload) == RenderFailureStage::veilPlacement);
    static_assert(unpackSessionCancelIssue(kPrepareTimeoutPayload) == Issue::renderFailed);
    static_assert(unpackSessionCancelStage(kPrepareTimeoutPayload) == RenderFailureStage::prepareTimeout);

    constexpr RenderFailureStage kRenderStages[] = {
        RenderFailureStage::none,
        RenderFailureStage::hudDesktopPlacement,
        RenderFailureStage::veilPlacement,
        RenderFailureStage::frameRetirement,
        RenderFailureStage::frameRender,
        RenderFailureStage::hudVerify,
        RenderFailureStage::prepareTimeout
    };
    for (const RenderFailureStage stage : kRenderStages) {
        const std::uintptr_t payload = packSessionCancelPayload(Issue::renderFailed, stage);
        expect(unpackSessionCancelIssue(payload) == Issue::renderFailed
               && unpackSessionCancelStage(payload) == stage,
               "packSessionCancelPayload(Issue::renderFailed, stage) roundtrip mismatch");
    }
}

void testCustomTestLockDurationOverride() {
    static_assert(kMinTestLockDuration == 200ms);
    static_assert(kMaxTestLockDuration == 600000ms);

    const Clock::time_point start{};
    const Shortcut def = Shortcut::defaultLock();

    // Custom 2000ms duration override expires at exact 2000ms with exact 1 Hz wakes across all target modes.
    for (const auto targets : {LockTargets::both(), LockTargets::pointerOnly(), LockTargets::keyboardOnly()}) {
        Timeline timeline(targets, def, start, 2000ms);
        expect(timeline.deadline() == start + 2000ms, "Custom 2000ms override deadline mismatch");
        expect(timeline.seconds(start) == 2, "Custom 2000ms override must start at 2 seconds");
        expect(timeline.nextSecondBoundary(start) == start + 1s,
               "Custom 2000ms override first second boundary must be start + 1s");
        expect(!timeline.ended(start + 1999ms).has_value(), "Custom 2000ms lock must not end at 1999ms");
        expect(!timeline.ended(start + 2000ms - 1ns).has_value(), "Custom 2000ms lock must not end 1ns early");
        expect(timeline.ended(start + 2000ms) == End::timeout, "Custom 2000ms lock must expire at exact 2000ms");

        Clock::time_point now = start;
        Clock::time_point nextFlush = nextCountFlushBoundary(timeline, now);
        int publishedSeconds = timeline.seconds(now);
        int wakes = 0;
        int flushes = 0;
        std::vector<int> observedSeconds{publishedSeconds};

        while (!timeline.ended(now).has_value()) {
            const auto waitMs = computeWaitTimeoutMs(
                makeLockedScheduleInput(timeline, now, false, nextFlush, publishedSeconds), now);
            expect(waitMs == 1000u, "Custom 2000ms lock must schedule exact 1 Hz (1000ms) wakes");
            now += std::chrono::milliseconds(waitMs);
            ++wakes;
            if (now >= nextFlush) {
                ++flushes;
                nextFlush = nextCountFlushBoundary(timeline, now);
            }
            const int sec = timeline.seconds(now);
            if (sec != publishedSeconds) {
                publishedSeconds = sec;
                observedSeconds.push_back(sec);
            }
            expect(wakes <= 10, "Custom 2000ms lock wake count exceeded safety bound");
        }

        expect(timeline.ended(now) == End::timeout, "Custom 2000ms simulation must end with timeout");
        expect(now == start + 2000ms, "Custom 2000ms simulation must end at exact 2000ms");
        expect(wakes == 2, "Custom 2000ms lock must take exactly 2 wakes (1 Hz)");
        expect(flushes == 2, "Custom 2000ms lock must coalesce exactly 2 diagnostics flush ticks");
        expect((observedSeconds == std::vector<int>{2, 1, 0}),
               "Custom 2000ms lock must observe countdown sequence 2 -> 1 -> 0");
    }

    // Sub-second kMinTestLockDuration (200ms) expires cleanly in a single 200ms wait.
    {
        Timeline minTimeline(LockTargets::both(), def, start, kMinTestLockDuration);
        expect(minTimeline.deadline() == start + 200ms, "Min test lock deadline mismatch");
        expect(minTimeline.seconds(start) == 1, "200ms timeline must report ceil 1s");
        expect(minTimeline.nextSecondBoundary(start) == start + 200ms,
               "200ms timeline nextSecondBoundary must equal exact deadline");
        expect(computeWaitTimeoutMs(makeLockedScheduleInput(minTimeline, start), start) == 200u,
               "200ms timeline must wait exact 200ms");
        expect(!minTimeline.ended(start + 199ms).has_value(), "200ms timeline must not expire early");
        expect(minTimeline.ended(start + 200ms) == End::timeout, "200ms timeline must expire at exact 200ms");
    }

    // Fractional duration (2500ms) aligns second boundaries to deadline (500ms, 1500ms, 2500ms).
    {
        Timeline fracTimeline(LockTargets::both(), def, start, 2500ms);
        expect(fracTimeline.seconds(start) == 3, "2500ms timeline must report ceil 3s");
        expect(fracTimeline.nextSecondBoundary(start) == start + 500ms,
               "2500ms timeline first boundary must be +500ms");
        expect(fracTimeline.seconds(start + 500ms) == 2, "2500ms timeline at +500ms must report 2s");
        expect(fracTimeline.nextSecondBoundary(start + 500ms) == start + 1500ms,
               "2500ms timeline second boundary must be +1500ms");
        expect(fracTimeline.seconds(start + 1500ms) == 1, "2500ms timeline at +1500ms must report 1s");
        expect(fracTimeline.nextSecondBoundary(start + 1500ms) == start + 2500ms,
               "2500ms timeline final boundary must equal exact 2500ms deadline");
        expect(fracTimeline.ended(start + 2500ms) == End::timeout, "2500ms timeline must expire at exact 2500ms");
    }

    // Non-positive overrides safely fall back to default timeLimit(targets).
    {
        Timeline zeroOverride(LockTargets::both(), def, start, 0ms);
        expect(zeroOverride.deadline() == start + timeLimit(LockTargets::both()),
               "0ms override must fall back to default timeLimit");
        Timeline negativeOverride(LockTargets::keyboardOnly(), def, start, -500ms);
        expect(negativeOverride.deadline() == start + timeLimit(LockTargets::keyboardOnly()),
               "Negative override must fall back to default timeLimit");
    }
}

}

int main() {
    try {
        testSubMillisecondNoBusySpin();
        testSecondBoundariesAndLockedNoHold();
        testDiagnosticsFlushCoalescingAndPendingCounts();
        testHoldTwoSecondDeadlineAndWakePredicate();
        testPreparingThreeSecondDeadline();
        testDrainingWatchdogRenewalAndTailRelease();
        testReadyIdleInfiniteReleaseWaitAndConflictRetry();
        testRecordingFocusAndSwallowDeadline();
        testSimulatedSteady60sAnd600sWakeCounts();
        testShouldAcceptSessionCancel();
        testCustomTestLockDurationOverride();
        std::cout << "All KeyboardClean input worker scheduling tests passed.\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Test failed: " << error.what() << "\n";
        return 1;
    }
}
