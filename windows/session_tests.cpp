#include "autostart.hpp"
#include "backdrop_capture_utils.hpp"
#include "bluetooth_keyboards.hpp"
#include "diagnostics.hpp"
#include "glass_theme.hpp"
#include "liquid_glass_bytecode.hpp"
#include "liquid_glass_shader.hpp"
#include "session.hpp"
#include "settings.hpp"
#include "text_fit.hpp"
#include "window_placement.hpp"
#include <d3d11.h>
#include <dwrite.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace clean;

namespace {
void expect(bool result, const char* message) {
    if (!result) throw std::runtime_error(message);
}

void testBluetoothKeyboardNotices() {
    BluetoothKeyboards keyboards;
    const BluetoothKeyboard bt1{L"BTHLE\\DEV_D1010173329A\\peer-bt1", L"IQUNIX Q101 BT1"};
    const BluetoothKeyboard bt2{L"bthle\\dev_d2000173329a\\peer-bt2", L"IQUNIX Q101 BT2"};
    const BluetoothKeyboard anotherQ101{L"BTHLE\\DEV_D200017332B1\\another-unit", L"IQUNIX Q101 BT2"};
    const BluetoothKeyboard other{L"peer-other", L"Other Keyboard BT3"};
    const auto start = BluetoothKeyboards::Clock::time_point{};
    const auto noticeDelay = BluetoothKeyboards::noticeDelay;

    keyboards.connected(L"keyboard-bt1", bt1);
    expect(!keyboards.disconnected(L"keyboard-bt1", start), "Disconnect while idle must not show a notice");
    keyboards.connected(L"keyboard-bt1", bt1);
    keyboards.connected(L"keyboard-bt1-nkro", bt1);
    keyboards.connected(L"keyboard-q101-other", anotherQ101);
    keyboards.connected(L"keyboard-unknown-model", other);
    keyboards.setLockedSession(10);

    expect(!keyboards.disconnected(L"KEYBOARD-BT1", start) && !keyboards.hasNotice(),
           "One remaining interface must keep a Bluetooth keyboard connected");
    expect(!keyboards.disconnected(L"unknown-interface", start), "Untracked interfaces must not show a notice");
    expect(keyboards.disconnected(L"keyboard-bt1-nkro", start), "The last interface must schedule a notice");
    expect(keyboards.nextNoticeDeadline() == start + noticeDelay && !keyboards.hasNotice()
           && !keyboards.advanceNotices(start + noticeDelay - 1ms), "Brief interface churn must not show a notice");
    expect(keyboards.advanceNotices(start + noticeDelay), "A sustained disconnect must show a notice");
    expect(keyboards.notice().title == L"IQUNIX Q101 BT1 disconnected"
           && keyboards.notice().reconnect == L"Tap Fn + 1 to reconnect", "The original slot must determine the shortcut");

    expect(keyboards.connected(L"keyboard-bt2", bt2) && !keyboards.hasNotice(),
           "The same keyboard on another slot must clear the old slot notice");
    const auto switchedBack = start + 1s;
    expect(keyboards.disconnected(L"keyboard-bt2", switchedBack) && !keyboards.hasNotice(),
           "The departing slot must first settle");
    expect(keyboards.connected(L"new-keyboard-bt1", bt1) && !keyboards.hasNotice()
           && !keyboards.advanceNotices(switchedBack + noticeDelay),
           "Going back to BT1 must prevent a delayed BT2 hint");

    keyboards.connected(L"keyboard-bt2", bt2);
    expect(!keyboards.disconnected(L"keyboard-bt2", start + 2s) && !keyboards.hasNotice(),
           "A late removal for the old slot must not report a connected keyboard as disconnected");
    expect(keyboards.disconnected(L"keyboard-q101-other", start + 2s)
           && keyboards.advanceNotices(start + 2s + noticeDelay)
           && keyboards.notice().reconnect == L"Tap Fn + 2 to reconnect",
           "An independent Q101 must still report a disconnect while the first is connected");
    expect(!keyboards.connected(L"keyboard-bt2", bt2) && keyboards.hasNotice(),
           "Reconnecting the first Q101 must not clear the second keyboard's notice");
    expect(keyboards.disconnected(L"keyboard-unknown-model", start + 3s)
           && keyboards.advanceNotices(start + 3s + noticeDelay)
           && keyboards.notice().title.ends_with(L"(+1 more)"), "Both unavailable keyboards must be reported");
    expect(keyboards.connected(L"other-q101-return", anotherQ101) && keyboards.hasNotice(),
           "Reconnect must clear only the corresponding keyboard");
    expect(keyboards.notice().title == L"Other Keyboard BT3 disconnected"
           && keyboards.notice().reconnect == L"Switch the keyboard back to this PC",
           "An unknown model must not infer a shortcut from its slot suffix");
    expect(keyboards.connected(L"keyboard-unknown-model", other) && !keyboards.hasNotice(),
           "Reconnect must clear the last notice");

    expect(!keyboards.disconnected(L"new-keyboard-bt1", start + 4s)
           && !keyboards.hasNotice() && !keyboards.nextNoticeDeadline(),
           "A keyboard remains connected until all of its slots leave");
    expect(keyboards.disconnected(L"keyboard-bt2", start + 4s), "A later drop must schedule another notice");
    keyboards.setLockedSession(0);
    keyboards.setLockedSession(11);
    expect(!keyboards.advanceNotices(start + 4s + noticeDelay) && !keyboards.hasNotice()
           && !keyboards.nextNoticeDeadline(), "Notices must not carry over into the next cleaning session");
}

void pressDefaultChord(Timeline& timeline, Clock::time_point now) {
    for (unsigned key : {leftControl, rightAlt, leftShift, shortcutKey}) timeline.key(key, true, now);
}

struct FakeInput {
    bool keyboardWorks = true, mouseWorks = true, cursorWorks = true;
    bool keyboard = false, mouse = false, cursor = false;
    bool installKeyboard() { return keyboard = keyboardWorks; }
    bool installMouse() { return mouse = mouseWorks; }
    bool pinCursor() { return cursor = cursorWorks; }
    void releaseAll() { keyboard = mouse = cursor = false; }
};

void testSession() {
    Clock::time_point start{};
    const Shortcut def = Shortcut::defaultLock();

    for (auto targets : {LockTargets::keyboardOnly(), LockTargets::pointerOnly(), LockTargets::both()}) {
        Timeline session(targets, def, start);
        const auto duration = targets.pointer ? 60s : 600s;
        expect(session.seconds(start) == duration.count(), "Wrong starting time");
        expect(!session.ended(start + duration - 1ms), "Timer ended early");
        expect(session.ended(start + duration) == End::timeout, "Timer did not end");
    }

    expect(showsVeil(LockTargets::both()), "Both targets should show veil");
    expect(!showsVeil(LockTargets::keyboardOnly()), "Keyboard-only should not show veil");
    expect(!showsVeil(LockTargets::pointerOnly()), "Pointer-only should not show veil");
    expect(allowsPointerUnlock(LockTargets::keyboardOnly()), "Keyboard-only should allow pointer unlock");
    expect(!allowsPointerUnlock(LockTargets::pointerOnly()), "Pointer-only must not allow pointer unlock");
    expect(!allowsPointerUnlock(LockTargets::both()), "Both must not allow pointer unlock");

    // Default 3-modifier chord hold + repeat + release between ticks
    Timeline held(LockTargets::both(), def, start);
    pressDefaultChord(held, start);
    expect(held.key(shortcutKey, true, start + 1s), "Keyboard-locked key must suppress");
    expect(held.progress(start + 1s) == 50, "Repeated key reset hold progress");
    expect(!held.ended(start + 1999ms), "Shortcut triggered early");
    held.key(shortcutKey, false, start + 2001ms);
    expect(held.ended(start + 2002ms) == End::shortcut, "Release between ticks lost the completed hold");

    // Releasing modifier cancels hold
    Timeline released(LockTargets::both(), def, start);
    pressDefaultChord(released, start);
    released.key(rightAlt, false, start + 1s);
    expect(!released.ended(start + 3s), "Releasing Alt should cancel the hold");

    // Stray key cancels hold and repeats cannot restart it
    Timeline stray(LockTargets::both(), def, start);
    pressDefaultChord(stray, start);
    stray.key('J', true, start + 500ms);
    stray.key('J', false, start + 750ms);
    stray.key(shortcutKey, true, start + 1s);
    expect(!stray.ended(start + 3s), "A stray key or repeat should not unlock");
    stray.key(shortcutKey, false, start + 3s);
    stray.key(shortcutKey, true, start + 3s);
    expect(stray.ended(start + 5s) == End::shortcut, "A new hold should unlock");

    // Custom 2-modifier shortcut (Ctrl+Alt+L): both sides of Ctrl count as 1 logical modifier, extra Shift rejected
    const Shortcut custom{modControl | modAlt, 'L'};
    expect(custom.isValid(), "Ctrl+Alt+L should be valid");
    Timeline customTl(LockTargets::both(), custom, start);
    customTl.key(leftControl, true, start);
    customTl.key(rightControl, true, start);
    customTl.key(leftAlt, true, start);
    customTl.key('L', true, start);
    expect(customTl.ended(start + 2s) == End::shortcut, "Both-sides Ctrl + Alt + L should unlock");

    Timeline extraMod(LockTargets::both(), custom, start);
    extraMod.key(leftControl, true, start);
    extraMod.key(leftAlt, true, start);
    extraMod.key(leftShift, true, start);
    extraMod.key('L', true, start);
    expect(!extraMod.ended(start + 3s), "Extra Shift modifier must not unlock Ctrl+Alt+L");

    // Pointer-only observer mode: normal typing & modifiers pass through; only matched unlock primary key is swallowed
    Timeline ptrOnly(LockTargets::pointerOnly(), custom, start);
    expect(!ptrOnly.key('A', true, start + 10ms), "Normal key down must pass through in pointer-only");
    expect(!ptrOnly.key('A', false, start + 20ms), "Normal key up must pass through in pointer-only");
    expect(!ptrOnly.key('L', true, start + 30ms), "Unmodified primary key must pass through in pointer-only");
    expect(!ptrOnly.key('L', false, start + 40ms), "Unmodified primary key up must pass through in pointer-only");
    expect(!ptrOnly.key(leftControl, true, start + 50ms), "Ctrl down must pass through in pointer-only");
    expect(!ptrOnly.key('C', true, start + 60ms), "Ctrl+C must pass through in pointer-only");
    expect(!ptrOnly.key('C', false, start + 70ms), "Ctrl+C up must pass through in pointer-only");
    expect(!ptrOnly.key(leftAlt, true, start + 80ms), "Alt down must pass through in pointer-only");
    expect(ptrOnly.key('L', true, start + 100ms), "Exact unlock primary key down must be swallowed");
    expect(ptrOnly.key('L', true, start + 500ms), "Swallowed unlock key repeat must stay swallowed");
    expect(ptrOnly.suppressed()['L'] && !ptrOnly.suppressed()[leftControl] && !ptrOnly.suppressed()[leftAlt],
           "Pointer-only suppressed set must contain ONLY the primary key, not modifiers");

    // Stray key cancels hold, yet already-swallowed L repeats & key-up remain swallowed cleanly
    expect(!ptrOnly.key('X', true, start + 600ms), "Stray key passes through in pointer-only");
    expect(!ptrOnly.key('X', false, start + 650ms), "Stray key up passes through in pointer-only");
    expect(ptrOnly.key('L', true, start + 700ms), "Repeat of already-swallowed L stays swallowed after cancel");
    expect(ptrOnly.key('L', false, start + 800ms), "Release of swallowed L must be swallowed");
    expect(!ptrOnly.suppressed().any(), "Suppressed set should be empty after L release");
    expect(!ptrOnly.ended(start + 3s), "Cancelled hold must not unlock");

    // Fresh hold unlocks cleanly
    expect(ptrOnly.key('L', true, start + 1000ms), "Fresh unlock chord must swallow L");
    expect(ptrOnly.ended(start + 3000ms) == End::shortcut, "Pointer-only 2s hold should unlock");
    expect(ptrOnly.suppressed()['L'] && ptrOnly.suppressed().count() == 1,
           "Draining set after pointer-only unlock must contain only L");

    // Pressing L BEFORE modifiers must not swallow or trigger unlock
    Timeline wrongOrder(LockTargets::pointerOnly(), custom, start);
    expect(!wrongOrder.key('L', true, start), "Early L down passes through");
    expect(!wrongOrder.key(leftControl, true, start + 10ms), "Ctrl after L passes through");
    expect(!wrongOrder.key(leftAlt, true, start + 20ms), "Alt after L passes through");
    expect(!wrongOrder.key('L', true, start + 100ms), "Repeat of unswallowed L passes through");
    expect(!wrongOrder.ended(start + 3s), "Wrong key order must not unlock");
    expect(!wrongOrder.key('L', false, start + 3100ms), "Unswallowed L up passes through");

    // acquire() behavior across all 3 target combinations & failure rollback
    FakeInput input;
    expect(acquire(LockTargets::keyboardOnly(), input) == Issue::none && input.keyboard && !input.mouse && !input.cursor,
           "Keyboard-only lock touched the pointer");
    input.releaseAll();
    expect(acquire(LockTargets::pointerOnly(), input) == Issue::none && input.keyboard && input.mouse && input.cursor,
           "Pointer-only lock must install keyboard observer hook plus mouse hook & cursor pin");
    input.releaseAll();
    input.keyboardWorks = false;
    expect(acquire(LockTargets::both(), input) == Issue::keyboardHook && !input.mouse && !input.cursor,
           "Keyboard hook failure should abort the lock");
    input.keyboardWorks = true;
    input.mouseWorks = false;
    expect(acquire(LockTargets::both(), input) == Issue::mouseHook && !input.keyboard && !input.mouse && !input.cursor,
           "Mouse hook failure left the keyboard locked");
    input.mouseWorks = true;
    input.cursorWorks = false;
    expect(acquire(LockTargets::both(), input) == Issue::cursor && !input.keyboard && !input.mouse && !input.cursor,
           "Cursor failure left input locked");
}

void testSettings() {
    // Validation rules
    expect(validateShortcut(modControl | modAlt | modShift, 'K', false, false) == ShortcutValidation::ok,
           "Default Ctrl+Alt+Shift+K must validate");
    expect(validateShortcut(modControl | modShift, vkSpace, false, false) == ShortcutValidation::ok,
           "Ctrl+Shift+Space must validate");
    expect(validateShortcut(modControl | modAlt, '9', false, false) == ShortcutValidation::ok,
           "Ctrl+Alt+9 must validate");
    expect(validateShortcut(modAlt | modShift, 'K', false, false) == ShortcutValidation::needsCtrl,
           "Alt+Shift+K without Ctrl must be rejected");
    expect(validateShortcut(modControl, 'K', false, false) == ShortcutValidation::needsTwoModifiers,
           "Single-modifier Ctrl+K must be rejected");
    expect(validateShortcut(modControl | modAlt, 'K', true, false) == ShortcutValidation::disallowedModifier,
           "Win modifier must be rejected");
    expect(validateShortcut(modControl | modAlt, VK_ESCAPE, false, false) == ShortcutValidation::unsupportedKey,
           "Escape main key must be rejected");
    expect(validateShortcut(modControl | modAlt, VK_F12, false, false) == ShortcutValidation::unsupportedKey,
           "F12 main key must be rejected");

    // Pack / unpack / formatting
    const Shortcut custom{modControl | modShift, vkSpace};
    expect(Shortcut::unpack(custom.pack()) == custom, "Shortcut pack/unpack round-trip failed");
    expect(formatShortcut(custom) == L"Ctrl+Shift+Space", "formatShortcut mismatch");
    expect(formatShortcutParts(custom).size() == 3, "formatShortcutParts count mismatch");
    expect(formatModifierParts(modControl | modAlt).size() == 2, "formatModifierParts count mismatch");

    // AltGr check must not reject non-Ctrl+Alt combinations, and must handle Shift/Space without crashing
    const HKL currentLayout = GetKeyboardLayout(0);
    expect(!isAltGrConflictOnLayout(modControl | modShift, 'E', currentLayout),
           "Ctrl+Shift must never be flagged as AltGr conflict");
    expect(!isAltGrConflictOnLayout(modControl | modShift, vkSpace, currentLayout),
           "Ctrl+Shift+Space must never be flagged as AltGr conflict");
    // Exercise Shift + Ctrl + Alt and Space paths on active layout (including dead keys if present)
    (void)isAltGrConflictOnLayout(modControl | modAlt | modShift, 'E', currentLayout);
    (void)isAltGrConflictOnLayout(modControl | modAlt, vkSpace, currentLayout);

    // Isolated HKCU registry round-trip + legacy LockPointer migration + corruption fallback
    const std::wstring testKey = L"Software\\KeyboardClean\\UnitTestSettings_" + std::to_wstring(GetCurrentProcessId());
    const auto cleanup = [&]() { RegDeleteTreeW(HKEY_CURRENT_USER, testKey.c_str()); };
    cleanup();
    try {
        SettingsStore store(testKey);

        // Fresh install defaults
        auto s = store.load();
        expect(s.targets == LockTargets::both() && s.lockShortcut == Shortcut::defaultLock(),
               "Fresh install defaults mismatch");

        // Legacy migration: LockPointer=0 -> keyboardOnly
        DWORD legacyZero = 0;
        RegSetKeyValueW(HKEY_CURRENT_USER, testKey.c_str(), L"LockPointer", REG_DWORD, &legacyZero, sizeof(legacyZero));
        s = store.load();
        expect(s.targets == LockTargets::keyboardOnly(), "Legacy LockPointer=0 should migrate to keyboardOnly");

        // Legacy migration: LockPointer=1 -> both
        DWORD legacyOne = 1;
        RegSetKeyValueW(HKEY_CURRENT_USER, testKey.c_str(), L"LockPointer", REG_DWORD, &legacyOne, sizeof(legacyOne));
        s = store.load();
        expect(s.targets == LockTargets::both(), "Legacy LockPointer=1 should migrate to both");

        // Save pointerOnly + custom shortcut
        expect(store.saveTargets(LockTargets::pointerOnly()), "saveTargets(pointerOnly) failed");
        expect(store.saveShortcut(custom), "saveShortcut(custom) failed");
        s = store.load();
        expect(s.targets == LockTargets::pointerOnly() && s.lockShortcut == custom,
               "Saved settings did not round-trip");

        // Reject invalid writes
        expect(!store.saveTargets(LockTargets{false, false}), "Empty LockTargets write must fail");
        expect(!store.saveShortcut(Shortcut{modControl, 'K'}), "Invalid Shortcut write must fail");

        // Corrupt registry values safely fall back to defaults
        DWORD zero = 0;
        DWORD badShortcut = 0x0002001B; // Ctrl + Escape
        RegSetKeyValueW(HKEY_CURRENT_USER, testKey.c_str(), L"LockTargetsMask", REG_DWORD, &zero, sizeof(zero));
        RegSetKeyValueW(HKEY_CURRENT_USER, testKey.c_str(), L"LockShortcut", REG_DWORD, &badShortcut, sizeof(badShortcut));
        s = store.load();
        expect(s.targets == LockTargets::both() && s.lockShortcut == Shortcut::defaultLock(),
               "Corrupt registry values did not fall back to safe defaults");
    } catch (...) {
        cleanup();
        throw;
    }
    cleanup();
}

void testCloseGate() {
    CloseGate gate{};
    expect(gate.allowsShowFromWorker(0), "Initial worker show should be allowed");

    for (int i = 0; i < 40; ++i) gate.onWorkerAck(gate.beginClose());
    const auto tok41 = gate.beginClose();
    expect(tok41 == 41 && gate.pendingCancelToken == 41, "Close token did not advance to 41");
    expect(!gate.allowsShowFromWorker(40), "Pre-close snapshot should be suppressed");

    gate.onWorkerAck(41);
    expect(gate.pendingCancelToken == 0, "Pending cancel token should clear on ack 41");
    expect(gate.allowsShowFromWorker(41), "Genuine show 41 should pass");
}

void testSessionEndWindowActionsAndTracker() {
    // 1. Exhaustive sessionEndWindowAction mapping for every single Issue enum value.
    static_assert(sessionEndWindowAction(Issue::timedOut) == SessionEndWindowAction::dismissToTray);
    static_assert(sessionEndWindowAction(Issue::shortcutUnlock) == SessionEndWindowAction::dismissToTray);
    static_assert(sessionEndWindowAction(Issue::cancelled) == SessionEndWindowAction::dismissToTray);
    static_assert(sessionEndWindowAction(Issue::sessionChanged) == SessionEndWindowAction::dismissToTray);
    static_assert(sessionEndWindowAction(Issue::powerChanged) == SessionEndWindowAction::dismissToTray);
    static_assert(sessionEndWindowAction(Issue::applicationExit) == SessionEndWindowAction::dismissToTray);

    static_assert(sessionEndWindowAction(Issue::releaseInput) == SessionEndWindowAction::showNoticeWindow);
    static_assert(sessionEndWindowAction(Issue::keyboardHook) == SessionEndWindowAction::showNoticeWindow);
    static_assert(sessionEndWindowAction(Issue::mouseHook) == SessionEndWindowAction::showNoticeWindow);
    static_assert(sessionEndWindowAction(Issue::cursor) == SessionEndWindowAction::showNoticeWindow);
    static_assert(sessionEndWindowAction(Issue::displayChanged) == SessionEndWindowAction::showNoticeWindow);
    static_assert(sessionEndWindowAction(Issue::renderFailed) == SessionEndWindowAction::showNoticeWindow);

    static_assert(sessionEndWindowAction(Issue::desktopUnavailable) == SessionEndWindowAction::keepHidden);
    static_assert(sessionEndWindowAction(Issue::none) == SessionEndWindowAction::keepHidden);
    static_assert(sessionEndWindowAction(Issue::shortcutUnavailable) == SessionEndWindowAction::keepHidden);

    expect(sessionEndWindowAction(Issue::none) == SessionEndWindowAction::keepHidden, "none action mismatch");
    expect(sessionEndWindowAction(Issue::releaseInput) == SessionEndWindowAction::showNoticeWindow, "releaseInput action mismatch");
    expect(sessionEndWindowAction(Issue::shortcutUnavailable) == SessionEndWindowAction::keepHidden, "shortcutUnavailable action mismatch");
    expect(sessionEndWindowAction(Issue::desktopUnavailable) == SessionEndWindowAction::keepHidden, "desktopUnavailable action mismatch");
    expect(sessionEndWindowAction(Issue::keyboardHook) == SessionEndWindowAction::showNoticeWindow, "keyboardHook action mismatch");
    expect(sessionEndWindowAction(Issue::mouseHook) == SessionEndWindowAction::showNoticeWindow, "mouseHook action mismatch");
    expect(sessionEndWindowAction(Issue::cursor) == SessionEndWindowAction::showNoticeWindow, "cursor action mismatch");
    expect(sessionEndWindowAction(Issue::sessionChanged) == SessionEndWindowAction::dismissToTray, "sessionChanged action mismatch");
    expect(sessionEndWindowAction(Issue::powerChanged) == SessionEndWindowAction::dismissToTray, "powerChanged action mismatch");
    expect(sessionEndWindowAction(Issue::displayChanged) == SessionEndWindowAction::showNoticeWindow, "displayChanged action mismatch");
    expect(sessionEndWindowAction(Issue::timedOut) == SessionEndWindowAction::dismissToTray, "timedOut action mismatch");
    expect(sessionEndWindowAction(Issue::shortcutUnlock) == SessionEndWindowAction::dismissToTray, "shortcutUnlock action mismatch");
    expect(sessionEndWindowAction(Issue::cancelled) == SessionEndWindowAction::dismissToTray, "cancelled action mismatch");
    expect(sessionEndWindowAction(Issue::applicationExit) == SessionEndWindowAction::dismissToTray, "applicationExit action mismatch");
    expect(sessionEndWindowAction(Issue::renderFailed) == SessionEndWindowAction::showNoticeWindow, "renderFailed action mismatch");

    // 2. Normal session end transitions: single dismissal on draining, no double-dismiss on ready.
    {
        CloseGate gate{};
        SessionWindowTracker tracker{};

        // Initial idle ready snapshot with sessionId=0 produces no decision.
        expect(tracker.onSnapshot({Phase::ready, Issue::none, 0, 0, 0}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::none,
               "Idle sessionId=0 ready snapshot must return none");

        // preparing -> locked -> draining(shortcutUnlock) -> ready(shortcutUnlock)
        expect(tracker.onSnapshot({Phase::preparing, Issue::none, 1, 0, 0}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::none,
               "preparing snapshot must return none");
        expect(tracker.activeHudSessionId == 1, "activeHudSessionId must track active session");
        expect(tracker.onSnapshot({Phase::locked, Issue::none, 1, 0, 0}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::none,
               "locked snapshot must return none");
        expect(tracker.onSnapshot({Phase::draining, Issue::shortcutUnlock, 1, 0, 0}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::dismissToTray,
               "Normal shortcutUnlock entering draining must dismissToTray");
        expect(tracker.activeHudSessionId == 0 && tracker.lastHandledSessionEndId == 1,
               "draining end must clear activeHudSessionId and record lastHandledSessionEndId");
        expect(tracker.onSnapshot({Phase::ready, Issue::shortcutUnlock, 1, 0, 0}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::none,
               "Subsequent draining -> ready for same session must NOT double-dismiss");
        expect(tracker.onSnapshot({Phase::ready, Issue::shortcutUnlock, 1, 0, 0}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::none,
               "Repeated ready snapshot for same session must return none");

        // All other dismissToTray end issues.
        std::uint32_t sid = 10;
        for (const Issue endIssue : {Issue::timedOut, Issue::cancelled, Issue::sessionChanged,
                                     Issue::powerChanged, Issue::applicationExit}) {
            ++sid;
            expect(tracker.onSnapshot({Phase::locked, Issue::none, sid, 0, 0}, gate, SnapshotSyncMode::normal)
                       == SessionWindowDecision::none,
                   "Active locked snapshot must return none");
            expect(tracker.onSnapshot({Phase::draining, endIssue, sid, 0, 0}, gate, SnapshotSyncMode::normal)
                       == SessionWindowDecision::dismissToTray,
                   "Dismissible session end must return dismissToTray");
            expect(tracker.onSnapshot({Phase::ready, endIssue, sid, 0, 0}, gate, SnapshotSyncMode::normal)
                       == SessionWindowDecision::none,
                   "Follow-up ready after dismissible end must return none");
        }

        // keepHidden issues -> dropTopmostOnly (never double-fires).
        for (const Issue hiddenIssue : {Issue::desktopUnavailable, Issue::none, Issue::shortcutUnavailable}) {
            ++sid;
            expect(tracker.onSnapshot({Phase::preparing, Issue::none, sid, 0, 0}, gate, SnapshotSyncMode::normal)
                       == SessionWindowDecision::none,
                   "Preparing before keepHidden end must return none");
            expect(tracker.onSnapshot({Phase::ready, hiddenIssue, sid, 0, 0}, gate, SnapshotSyncMode::normal)
                       == SessionWindowDecision::dropTopmostOnly,
                   "keepHidden session end must return dropTopmostOnly");
            expect(tracker.onSnapshot({Phase::ready, hiddenIssue, sid, 0, 0}, gate, SnapshotSyncMode::normal)
                       == SessionWindowDecision::none,
                   "Repeated ready after dropTopmostOnly must return none");
        }

        // Normal error notice issues without intervening close -> showNoticeWindow.
        for (const Issue noticeIssue : {Issue::releaseInput, Issue::keyboardHook, Issue::mouseHook,
                                        Issue::cursor, Issue::displayChanged, Issue::renderFailed}) {
            ++sid;
            expect(tracker.onSnapshot({Phase::preparing, Issue::none, sid, 0, 0}, gate, SnapshotSyncMode::normal)
                       == SessionWindowDecision::none,
                   "Preparing before notice end must return none");
            expect(tracker.onSnapshot({Phase::ready, noticeIssue, sid, 0, 0}, gate, SnapshotSyncMode::normal)
                       == SessionWindowDecision::showNoticeWindow,
                   "Error issue without intervening close must return showNoticeWindow");
            expect(tracker.onSnapshot({Phase::ready, noticeIssue, sid, 0, 0}, gate, SnapshotSyncMode::normal)
                       == SessionWindowDecision::none,
                   "Repeated ready after showNoticeWindow must return none");
        }
    }

    // 3. Race A: Explicit reopen during/after draining vs queued completion.
    {
        CloseGate gate{};
        SessionWindowTracker tracker{};

        expect(tracker.onSnapshot({Phase::preparing, Issue::none, 5, 0, 0}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::none,
               "Race A preparing sid=5 must return none");
        expect(tracker.onSnapshot({Phase::locked, Issue::none, 5, 0, 0}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::none,
               "Race A locked sid=5 must return none");

        // openFromTray syncs beforeExplicitOpen when worker already entered draining (sid=5, shortcutUnlock).
        expect(tracker.onSnapshot({Phase::draining, Issue::shortcutUnlock, 5, 0, 0}, gate,
                                  SnapshotSyncMode::beforeExplicitOpen)
                   == SessionWindowDecision::stripHudWithoutHide,
               "Race A beforeExplicitOpen on draining sid=5 must return stripHudWithoutHide");
        const auto openSeq = tracker.onExplicitOpenReadyOrDraining(5);
        expect(openSeq == 1 && tracker.userOpenedWindow && tracker.explicitOpenSessionFloor == 5,
               "Race A onExplicitOpenReadyOrDraining(5) must record open floor and userOpenedWindow");
        expect(tracker.canRevealInteractive(openSeq, gate.cancelTokenSeq, gate, Phase::draining),
               "Race A explicit reopen during draining must be allowed to reveal interactive window");

        // Queued afterExplicitOpen (draining, sid=5) and later normal (ready, sid=5) must BOTH return none.
        expect(tracker.onSnapshot({Phase::draining, Issue::shortcutUnlock, 5, 0, 0}, gate,
                                  SnapshotSyncMode::afterExplicitOpen)
                   == SessionWindowDecision::none,
               "Race A queued afterExplicitOpen(draining, sid=5) must return none");
        expect(tracker.onSnapshot({Phase::ready, Issue::shortcutUnlock, 5, 0, 0}, gate,
                                  SnapshotSyncMode::normal)
                   == SessionWindowDecision::none,
               "Race A later normal(ready, sid=5) must return none");
        expect(tracker.userOpenedWindow, "Race A window must remain marked user-opened after sid=5 drains");

        // Also verify floor protection when a dismissible end for sid <= explicitOpenSessionFloor arrives in normal mode.
        {
            SessionWindowTracker floorTracker{};
            floorTracker.activeHudSessionId = 5;
            floorTracker.lastObservedSessionId = 5;
            (void)floorTracker.onExplicitOpenReadyOrDraining(5);
            expect(floorTracker.onSnapshot({Phase::draining, Issue::shortcutUnlock, 5, 0, 0}, gate,
                                           SnapshotSyncMode::normal)
                       == SessionWindowDecision::stripHudWithoutHide,
                   "Race A normal end at or below explicitOpenSessionFloor must stripHudWithoutHide");
            expect(floorTracker.userOpenedWindow, "Race A stripHudWithoutHide must keep userOpenedWindow true");
        }

        // Next session sid=6 clears userOpenedWindow and ends with dismissToTray.
        expect(tracker.onSnapshot({Phase::preparing, Issue::none, 6, 0, 0}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::none,
               "Race A next session sid=6 preparing must return none");
        expect(!tracker.userOpenedWindow && tracker.activeHudSessionId == 6,
               "Race A new session sid=6 > floor(5) must clear userOpenedWindow");
        expect(tracker.onSnapshot({Phase::ready, Issue::timedOut, 6, 0, 0}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::dismissToTray,
               "Race A normal end of next session sid=6 must return dismissToTray");
    }

    // 4. Race B: Coalesced renderFailed + WM_CLOSE ack suppresses stale session, allows subsequent fast-fail session.
    {
        CloseGate gate{};
        SessionWindowTracker tracker{};

        // sid=5 starts at sessionStartCancelToken=0.
        expect(tracker.onSnapshot({Phase::preparing, Issue::none, 5, 0, 0}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::none,
               "Race B sid=5 preparing must return none");

        // User closes window (WM_CLOSE).
        const auto closeTok = gate.beginClose();
        expect(closeTok == 1 && gate.cancelTokenSeq == 1 && gate.pendingCancelToken == 1,
               "Race B beginClose must advance cancelTokenSeq and pendingCancelToken to 1");
        tracker.onExplicitClose();

        // Pre-ack unacked renderFailed snapshot must also be suppressed.
        {
            SessionWindowTracker unackedTracker = tracker;
            expect(unackedTracker.onSnapshot({Phase::ready, Issue::renderFailed, 5, 0, 0}, gate,
                                             SnapshotSyncMode::normal)
                       == SessionWindowDecision::none,
                   "Race B unacked renderFailed snapshot must be suppressed");
        }

        // Coalesced snapshot arrives carrying renderFailed for sid=5 (started at token 0) AND ackedCancelToken=1.
        gate.onWorkerAck(1);
        expect(gate.pendingCancelToken == 0 && gate.allowsShowFromWorker(1),
               "Race B onWorkerAck(1) must clear pendingCancelToken");
        expect(tracker.onSnapshot({Phase::ready, Issue::renderFailed, 5, 0, 1}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::none,
               "Race B coalesced renderFailed for pre-close sid=5 must NOT reopen closed window");
        expect(tracker.lastHandledSessionEndId == 5 && tracker.activeHudSessionId == 0,
               "Race B suppressed sid=5 end must still retire sid=5");

        // Subsequent NEW session sid=6 starts AFTER close (sessionStartCancelToken=1) and fast-fails
        // (coalescing preparing->ready before UI ever saw preparing).
        expect(tracker.onSnapshot({Phase::ready, Issue::renderFailed, 6, 1, 1}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::showNoticeWindow,
               "Race B post-close fast-fail sid=6 must return showNoticeWindow");
        expect(tracker.onSnapshot({Phase::ready, Issue::renderFailed, 6, 1, 1}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::none,
               "Race B duplicate fast-fail sid=6 snapshot must return none");
    }

    // 5. Race C: Nested lock HUD arrives during show(true) (R3 Blocker 2) + canRevealHud guards.
    {
        CloseGate gate{};
        SessionWindowTracker tracker{};

        // Previous sid=5 finished cleanly.
        (void)tracker.onSnapshot({Phase::preparing, Issue::none, 5, 0, 0}, gate, SnapshotSyncMode::normal);
        expect(tracker.onSnapshot({Phase::ready, Issue::timedOut, 5, 0, 0}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::dismissToTray,
               "Race C setup sid=5 must dismissToTray");

        // openFromTray records entry tokens before entering show(true).
        const auto openSeq = tracker.onExplicitOpenReadyOrDraining(5);
        const auto closeSeq = gate.cancelTokenSeq;
        expect(tracker.canRevealInteractive(openSeq, closeSeq, gate, Phase::ready),
               "Race C interactive reveal should be allowed before nested HUD arrives");
        expect(tracker.canRevealInteractive(openSeq, closeSeq, gate, Phase::draining),
               "Race C interactive reveal should also be allowed in draining phase");

        // Before reveal completes, nested snapshot {preparing, sid=6} arrives.
        expect(tracker.onSnapshot({Phase::preparing, Issue::none, 6, 0, 0}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::none,
               "Race C nested preparing sid=6 must return none");
        expect(!tracker.canRevealInteractive(openSeq, closeSeq, gate, Phase::preparing),
               "Race C canRevealInteractive must return false once nested preparing sid=6 arrives");
        expect(!tracker.canRevealInteractive(openSeq, closeSeq, gate, Phase::ready),
               "Race C canRevealInteractive must remain false even with stale Phase::ready");

        // Even if sid=6 also completes (timedOut) before show(true) resumes, userOpenedWindow stays false.
        expect(tracker.onSnapshot({Phase::ready, Issue::timedOut, 6, 0, 0}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::dismissToTray,
               "Race C nested sid=6 timedOut must return dismissToTray");
        expect(!tracker.userOpenedWindow, "Race C userOpenedWindow must remain false after sid=6 completes");
        expect(!tracker.canRevealInteractive(openSeq, closeSeq, gate, Phase::ready),
               "Race C canRevealInteractive must STILL return false after sid=6 completes");

        // Additional canRevealInteractive rejection checks: superseded openSeq, closeGate bump, explicit close, locked phase.
        const auto openSeq2 = tracker.onExplicitOpenReadyOrDraining(6);
        const auto openSeq3 = tracker.onExplicitOpenReadyOrDraining(6);
        expect(!tracker.canRevealInteractive(openSeq2, closeSeq, gate, Phase::ready),
               "Superseded entryOpenSeq must be rejected by canRevealInteractive");
        expect(!tracker.canRevealInteractive(openSeq3, closeSeq, gate, Phase::locked),
               "Phase::locked must be rejected by canRevealInteractive");
        expect(tracker.canRevealInteractive(openSeq3, closeSeq, gate, Phase::ready),
               "Latest entryOpenSeq in Phase::ready must be accepted");
        tracker.onExplicitClose();
        expect(!tracker.canRevealInteractive(openSeq3, closeSeq, gate, Phase::ready),
               "Explicit close must reject canRevealInteractive");
        const auto openSeq4 = tracker.onExplicitOpenReadyOrDraining(6);
        const auto closeSeq4 = gate.cancelTokenSeq;
        (void)gate.beginClose();
        expect(!tracker.canRevealInteractive(openSeq4, closeSeq4, gate, Phase::ready),
               "Changed closeGate.cancelTokenSeq must reject canRevealInteractive");
        gate.onWorkerAck(gate.cancelTokenSeq);

        // canRevealHud guard checks.
        const auto hudCloseSeq = gate.cancelTokenSeq;
        const auto acked = gate.cancelTokenSeq;
        expect(tracker.canRevealHud(7, hudCloseSeq, gate, acked, Phase::preparing, 7),
               "canRevealHud must allow matching preparing session");
        expect(tracker.canRevealHud(7, hudCloseSeq, gate, acked, Phase::locked, 7),
               "canRevealHud must allow matching locked session");
        expect(tracker.canRevealHud(0, hudCloseSeq, gate, acked, Phase::locked, 7),
               "canRevealHud must allow wildcard expectedSessionId=0");
        expect(!tracker.canRevealHud(7, hudCloseSeq, gate, acked, Phase::locked, 8),
               "canRevealHud must reject stale expectedSessionId (7 != 8)");
        expect(!tracker.canRevealHud(7, hudCloseSeq, gate, acked, Phase::locked, 0),
               "canRevealHud must reject mismatched currentSessionId=0");
        expect(!tracker.canRevealHud(7, hudCloseSeq, gate, acked, Phase::ready, 7),
               "canRevealHud must reject Phase::ready");
        expect(!tracker.canRevealHud(7, hudCloseSeq, gate, acked, Phase::draining, 7),
               "canRevealHud must reject Phase::draining");

        // CloseGate bump rejects both old entryCloseSeq and unacked new entryCloseSeq.
        const auto newCloseTok = gate.beginClose();
        expect(!tracker.canRevealHud(7, hudCloseSeq, gate, newCloseTok, Phase::locked, 7),
               "canRevealHud must reject changed entryCloseSeq even if token acked");
        expect(!tracker.canRevealHud(7, newCloseTok, gate, newCloseTok - 1, Phase::locked, 7),
               "canRevealHud must reject unacked CloseGate");
        gate.onWorkerAck(newCloseTok);
        expect(!tracker.canRevealHud(7, hudCloseSeq, gate, newCloseTok, Phase::locked, 7),
               "canRevealHud must still reject stale entryCloseSeq after ack");
        expect(tracker.canRevealHud(7, newCloseTok, gate, newCloseTok, Phase::locked, 7),
               "canRevealHud must allow after matching entryCloseSeq is acked");
    }

    // 6. Missed-session recovery (R2 Blocker 1): UI misses end of session A and start of B, then observes ready(B).
    {
        CloseGate gate{};
        SessionWindowTracker tracker{};

        // Locked session 5 -> UI misses end of 5 and start of 6 -> receives ready(6, renderFailed).
        expect(tracker.onSnapshot({Phase::locked, Issue::none, 5, 0, 0}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::none,
               "Missed-session setup locked(5) must return none");
        expect(tracker.activeHudSessionId == 5, "activeHudSessionId must track locked(5)");

        expect(tracker.onSnapshot({Phase::ready, Issue::renderFailed, 6, 0, 0}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::showNoticeWindow,
               "Missed-session ready(6, renderFailed) must return showNoticeWindow");
        expect(tracker.activeHudSessionId == 0 && tracker.lastHandledSessionEndId == 6,
               "Missed-session ready(6, renderFailed) must clear stale activeHudSessionId and handle sid=6");
        const auto openSeq1 = tracker.onExplicitOpenReadyOrDraining(6);
        expect(tracker.canRevealInteractive(openSeq1, gate.cancelTokenSeq, gate, Phase::ready),
               "Interactive reveal must succeed immediately after missed-session renderFailed recovery");

        // Repeat: locked(6) -> UI misses end of 6 and start of 7 -> receives ready(7, timedOut).
        expect(tracker.onSnapshot({Phase::locked, Issue::none, 6, 0, 0}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::none,
               "Missed-session setup locked(6) must return none");
        expect(tracker.activeHudSessionId == 6, "activeHudSessionId must track locked(6)");

        expect(tracker.onSnapshot({Phase::ready, Issue::timedOut, 7, 0, 0}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::dismissToTray,
               "Missed-session ready(7, timedOut) must return dismissToTray");
        expect(tracker.activeHudSessionId == 0 && tracker.lastHandledSessionEndId == 7,
               "Missed-session ready(7, timedOut) must clear stale activeHudSessionId and handle sid=7");
        const auto openSeq2 = tracker.onExplicitOpenReadyOrDraining(7);
        expect(tracker.canRevealInteractive(openSeq2, gate.cancelTokenSeq, gate, Phase::ready),
               "Subsequent tray reopen / Settings open must succeed after missed-session timedOut recovery");
        expect(tracker.canRevealInteractive(openSeq2, gate.cancelTokenSeq, gate, Phase::draining),
               "Subsequent tray reopen during draining must also succeed when activeHudSessionId is cleared");
    }

    // 7. Queued openSettings during draining vs ready (R2 Blocker 2).
    {
        CloseGate gate{};
        SessionWindowTracker tracker{};

        // locked(10) -> beforeSettingsOpen observes draining(10, shortcutUnlock) -> must dismissToTray (NOT stripHudWithoutHide).
        expect(tracker.onSnapshot({Phase::locked, Issue::none, 10, 0, 0}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::none,
               "beforeSettingsOpen draining setup locked(10) must return none");
        expect(tracker.onSnapshot({Phase::draining, Issue::shortcutUnlock, 10, 0, 0}, gate,
                                  SnapshotSyncMode::beforeSettingsOpen)
                   == SessionWindowDecision::dismissToTray,
               "beforeSettingsOpen on draining(10, shortcutUnlock) must return dismissToTray");
        expect(tracker.activeHudSessionId == 0 && tracker.lastHandledSessionEndId == 10,
               "beforeSettingsOpen draining(10) must clear activeHudSessionId and retire sid=10");
        expect(tracker.onSnapshot({Phase::ready, Issue::shortcutUnlock, 10, 0, 0}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::none,
               "Follow-up ready(10) after beforeSettingsOpen dismissToTray must return none");

        // locked(11) -> beforeSettingsOpen observes ready(11, timedOut) -> must stripHudWithoutHide so Settings opens cleanly.
        expect(tracker.onSnapshot({Phase::locked, Issue::none, 11, 0, 0}, gate, SnapshotSyncMode::normal)
                   == SessionWindowDecision::none,
               "beforeSettingsOpen ready setup locked(11) must return none");
        expect(tracker.onSnapshot({Phase::ready, Issue::timedOut, 11, 0, 0}, gate,
                                  SnapshotSyncMode::beforeSettingsOpen)
                   == SessionWindowDecision::stripHudWithoutHide,
               "beforeSettingsOpen on ready(11, timedOut) must return stripHudWithoutHide");
        expect(tracker.activeHudSessionId == 0 && tracker.lastHandledSessionEndId == 11,
               "beforeSettingsOpen ready(11) must clear activeHudSessionId and retire sid=11");
        const auto openSeq = tracker.onExplicitOpenReadyOrDraining(11);
        expect(tracker.canRevealInteractive(openSeq, gate.cancelTokenSeq, gate, Phase::ready),
               "Settings reveal after beforeSettingsOpen ready(11) must succeed");
    }
}

void testAutoStart() {
    AutoStartError err = AutoStartError::none;
    const auto simple = AutoStart::formatCommand(L"E:\\pica\\键盘 清洁\\KeyboardClean.exe", &err);
    expect(err == AutoStartError::none && simple == L"\"E:\\pica\\键盘 清洁\\KeyboardClean.exe\" --background",
           "Unicode/space command formatting failed");
    expect(AutoStart::commandMatchesCurrentExe(simple, L"e:/pica/键盘 清洁/KeyboardClean.exe"),
           "Case-insensitive/slash-normalized command match failed");
    expect(!AutoStart::commandMatchesCurrentExe(L"\"E:\\pica\\键盘 清洁\\KeyboardClean.exe\"",
                                                L"E:\\pica\\键盘 清洁\\KeyboardClean.exe"),
           "Command without --background must not match");
    expect(!AutoStart::commandMatchesCurrentExe(L"\"E:\\other\\KeyboardClean.exe\" --background",
                                                L"E:\\pica\\键盘 清洁\\KeyboardClean.exe"),
           "Different executable path must not match");

    const auto badQuote = AutoStart::formatCommand(L"C:\\bad\"path\\app.exe", &err);
    expect(badQuote.empty() && err == AutoStartError::invalidPath, "Embedded quote should be rejected");

    std::wstring path245 = L"C:\\" + std::wstring(242, L'a');
    const auto cmd260 = AutoStart::formatCommand(path245, &err);
    expect(cmd260.size() == 260 && err == AutoStartError::none, "260-char command should succeed");
    std::wstring path246 = L"C:\\" + std::wstring(243, L'a');
    const auto cmd261 = AutoStart::formatCommand(path246, &err);
    expect(cmd261.empty() && err == AutoStartError::pathTooLong, "261-char command must fail with pathTooLong");

    BYTE approvedOn[12]{0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    BYTE approvedOff[12]{0x03, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    BYTE approvedWeird[12]{0x99, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    BYTE approvedShort[4]{0x02, 0, 0, 0};
    expect(AutoStart::decodeStartupApproved(ERROR_FILE_NOT_FOUND, 0, nullptr, 0) == ApprovalState::enabled,
           "Missing StartupApproved should default enabled");
    expect(AutoStart::decodeStartupApproved(ERROR_SUCCESS, REG_BINARY, approvedOn, 12) == ApprovalState::enabled,
           "0x02 StartupApproved should decode enabled");
    expect(AutoStart::decodeStartupApproved(ERROR_SUCCESS, REG_BINARY, approvedOff, 12) == ApprovalState::disabledByWindows,
           "0x03 StartupApproved should decode disabledByWindows");
    expect(AutoStart::decodeStartupApproved(ERROR_SUCCESS, REG_BINARY, approvedWeird, 12) == ApprovalState::unknown,
           "Unrecognized byte must decode unknown");
    expect(AutoStart::decodeStartupApproved(ERROR_SUCCESS, REG_BINARY, approvedShort, 4) == ApprovalState::unknown,
           "Non-12-byte StartupApproved must decode unknown");
    expect(AutoStart::decodeStartupApproved(ERROR_ACCESS_DENIED, REG_BINARY, approvedOn, 12) == ApprovalState::unknown,
           "Access denied StartupApproved must decode unknown");

    const std::wstring baseKey = L"Software\\KeyboardClean\\UnitTest_" + std::to_wstring(GetCurrentProcessId());
    AutoStartPaths paths{};
    paths.runKey = baseKey + L"\\Run";
    paths.approvedKey = baseKey + L"\\StartupApproved";
    paths.prefKey = baseKey + L"\\Pref";
    paths.valueName = L"KeyboardClean";
    paths.prefValueName = L"AutoStart";

    const auto cleanup = [&]() { RegDeleteTreeW(HKEY_CURRENT_USER, baseKey.c_str()); };
    cleanup();
    try {
        const std::wstring exeA = L"C:\\Apps\\Keyboard Clean\\KeyboardClean.exe";
        const std::wstring exeB = L"D:\\Moved\\测试目录\\KeyboardClean.exe";
        AutoStart mgrA(exeA, paths);

        auto s = mgrA.syncOnInteractiveLaunch();
        expect(s.visualState() == AutoStartVisualState::on && s.runEntryPresent && s.runEntryMatchesCommand,
               "First-run interactive sync should enable Launch at Login");

        s = mgrA.setEnabled(false);
        expect(s.visualState() == AutoStartVisualState::off && !s.runEntryPresent && s.savedPreference == false,
               "Disable should remove Run value and persist preference=0");

        s = mgrA.syncOnInteractiveLaunch();
        expect(s.visualState() == AutoStartVisualState::off && !s.runEntryPresent,
               "Interactive launch must not re-enable after user disabled");

        s = mgrA.setEnabled(true);
        expect(s.visualState() == AutoStartVisualState::on, "Re-enable failed");
        AutoStart mgrB(exeB, paths);
        s = mgrB.query();
        expect(s.visualState() == AutoStartVisualState::indeterminate && !s.runEntryMatchesCommand,
               "Mismatched exe must report indeterminate");

        RegSetKeyValueW(HKEY_CURRENT_USER, paths.approvedKey.c_str(), paths.valueName.c_str(),
                        REG_BINARY, approvedWeird, sizeof(approvedWeird));
        s = mgrB.syncOnInteractiveLaunch();
        expect(s.visualState() == AutoStartVisualState::indeterminate && !s.runEntryMatchesCommand,
               "Unknown approval must defer automatic path repair");

        RegSetKeyValueW(HKEY_CURRENT_USER, paths.approvedKey.c_str(), paths.valueName.c_str(),
                        REG_BINARY, approvedOn, sizeof(approvedOn));
        s = mgrB.syncOnInteractiveLaunch();
        expect(s.visualState() == AutoStartVisualState::on && s.runEntryMatchesCommand,
               "Interactive sync should repair moved exe when approval is enabled");

        RegSetKeyValueW(HKEY_CURRENT_USER, paths.approvedKey.c_str(), paths.valueName.c_str(),
                        REG_BINARY, approvedOff, sizeof(approvedOff));
        s = mgrB.query();
        expect(s.visualState() == AutoStartVisualState::disabledByWindows && s.needsStartupSettingsLink(),
               "Disabled StartupApproved must report disabledByWindows");

        const DWORD badType = 12345;
        RegSetKeyValueW(HKEY_CURRENT_USER, paths.runKey.c_str(), paths.valueName.c_str(),
                        REG_DWORD, &badType, sizeof(badType));
        RegDeleteKeyValueW(HKEY_CURRENT_USER, paths.approvedKey.c_str(), paths.valueName.c_str());
        s = mgrB.query();
        expect(s.runReadFailed && s.visualState() == AutoStartVisualState::indeterminate,
               "Unreadable Run value must report indeterminate, never off");
        auto afterSync = mgrB.syncOnInteractiveLaunch();
        expect(afterSync.runReadFailed && afterSync.visualState() == AutoStartVisualState::indeterminate,
               "Interactive sync must defer automatic writes when Run read fails");
    } catch (...) {
        cleanup();
        throw;
    }
    cleanup();
}

struct Rgb8 {
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;

    static constexpr Rgb8 fromHex(std::uint32_t rgb) noexcept {
        return {
            static_cast<std::uint8_t>((rgb >> 16) & 0xFFu),
            static_cast<std::uint8_t>((rgb >> 8) & 0xFFu),
            static_cast<std::uint8_t>(rgb & 0xFFu)
        };
    }

    [[nodiscard]] constexpr std::uint32_t packedRgb() const noexcept {
        return (static_cast<std::uint32_t>(r) << 16)
             | (static_cast<std::uint32_t>(g) << 8)
             | static_cast<std::uint32_t>(b);
    }

    [[nodiscard]] constexpr std::uint32_t packedBgraOpaque() const noexcept {
        constexpr std::uint32_t kOpaqueAlphaMask = 0xFF000000u;
        return kOpaqueAlphaMask
             | (static_cast<std::uint32_t>(r) << 16)
             | (static_cast<std::uint32_t>(g) << 8)
             | static_cast<std::uint32_t>(b);
    }

    [[nodiscard]] constexpr ColorRgba toColorRgba() const noexcept {
        constexpr float kChannelMax = 255.0f;
        return {
            static_cast<float>(r) / kChannelMax,
            static_cast<float>(g) / kChannelMax,
            static_cast<float>(b) / kChannelMax,
            1.0f
        };
    }
};

struct ColorSweepResult {
    std::size_t rawCount = 0;
    std::vector<Rgb8> uniqueColors;
};

ColorSweepResult buildExhaustiveColorSweep() {
    constexpr int kGrayscaleLevelCount = 256;
    constexpr std::uint8_t kRgbCubeLevels[] = {0u, 64u, 128u, 192u, 255u};
    constexpr std::size_t kExpectedRawSampleCount = 381u;
    constexpr std::size_t kExpectedUniqueColorCount = 376u;

    ColorSweepResult out{};
    std::vector<std::uint32_t> seenPacked;
    seenPacked.reserve(kExpectedUniqueColorCount);
    out.uniqueColors.reserve(kExpectedUniqueColorCount);

    const auto addSample = [&](std::uint8_t r, std::uint8_t g, std::uint8_t b) {
        ++out.rawCount;
        const Rgb8 color{r, g, b};
        const std::uint32_t packed = color.packedRgb();
        if (std::find(seenPacked.begin(), seenPacked.end(), packed) == seenPacked.end()) {
            seenPacked.push_back(packed);
            out.uniqueColors.push_back(color);
        }
    };

    for (int level = 0; level < kGrayscaleLevelCount; ++level) {
        const auto byteVal = static_cast<std::uint8_t>(level);
        addSample(byteVal, byteVal, byteVal);
    }
    for (std::uint8_t r : kRgbCubeLevels) {
        for (std::uint8_t g : kRgbCubeLevels) {
            for (std::uint8_t b : kRgbCubeLevels) {
                addSample(r, g, b);
            }
        }
    }

    expect(out.rawCount == kExpectedRawSampleCount && out.uniqueColors.size() == kExpectedUniqueColorCount,
           "Exhaustive color sweep must produce 381 raw samples deduplicated to 376 unique colors");
    return out;
}

[[nodiscard]] float sdRoundedBoxDip(float px, float py, const DipRect& rect, float radius) noexcept {
    constexpr float kHalf = 0.5f;
    const float cx = kHalf * (rect.left + rect.right);
    const float cy = kHalf * (rect.top + rect.bottom);
    const float bx = std::max(kHalf, kHalf * (rect.right - rect.left));
    const float by = std::max(kHalf, kHalf * (rect.bottom - rect.top));
    const float rr = std::min(radius, std::min(bx, by));
    const float qx = std::fabs(px - cx) - (bx - rr);
    const float qy = std::fabs(py - cy) - (by - rr);
    const float ox = std::max(qx, 0.0f);
    const float oy = std::max(qy, 0.0f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - rr;
}

void testLayoutAndContrast() {
    const auto s1080 = GlassLayout::windowSizeForWorkArea({0, 0, 1920, 1040}, 96);
    expect(s1080.width == 680.0f && s1080.height == 588.0f, "1080p@100% should use nominal 680x588");

    const auto s768_150 = GlassLayout::windowSizeForWorkArea({0, 0, 1366, 720}, 144);
    expect(dipToPx(s768_150.height, 144) <= 720 && s768_150.height == 432.0f, "1366x768@150% must fit rcWork");

    const auto s720_200 = GlassLayout::windowSizeForWorkArea({0, 0, 1366, 720}, 192);
    expect(s720_200.height == 336.0f && dipToPx(s720_200.height, 192) <= 720,
           "720px@200% (360 DIP work area) must yield 336 DIP and fit strictly inside rcWork");

    const auto sTiny = GlassLayout::windowSizeForWorkArea({0, 0, 150, 150}, 96);
    expect(sTiny.width <= 150.0f && sTiny.height <= 150.0f,
           "150 DIP work area must not be exceeded by any floor");

    const DipSize sizes[] = {s1080, s768_150, s720_200, sTiny};
    for (const auto& sz : sizes) {
        // Main View
        auto Lm = GlassLayout::compute(sz.width, sz.height, Phase::ready, LockTargets::both(), AppPage::main, true, true);
        expect(!Lm.slabRect.empty() && Lm.slabRect.inside(sz.width, sz.height), "Crystal slab invalid");
        expect(!Lm.lockSummaryRect.empty() && Lm.lockSummaryRect.inside(sz.width, sz.height),
               "Lock summary card empty or out of bounds");
        expect(!Lm.primaryActionRect.empty() && Lm.primaryActionRect.inside(sz.width, sz.height),
               "Primary CTA empty or out of bounds");
        expect(!Lm.settingsButtonRect.empty() && Lm.settingsButtonRect.inside(sz.width, sz.height),
               "Settings gear empty or out of bounds");
        expect(!Lm.closeButtonRect.empty() && Lm.closeButtonRect.inside(sz.width, sz.height),
               "Close button empty or out of bounds");
        expect(!Lm.lockSummaryRect.overlaps(Lm.primaryActionRect), "Summary overlaps CTA");
        expect(!Lm.settingsButtonRect.overlaps(Lm.closeButtonRect), "Settings gear overlaps Close button");
        expect(Lm.hitTest(Lm.primaryActionRect.centerX(), Lm.primaryActionRect.centerY(),
                          Phase::ready, LockTargets::both(), AppPage::main, true, true, false) == HitTarget::primaryAction,
               "Main CTA hit-test failed");
        expect(Lm.hitTest(Lm.settingsButtonRect.centerX(), Lm.settingsButtonRect.centerY(),
                          Phase::ready, LockTargets::both(), AppPage::main, true, true, false) == HitTarget::settingsButton,
               "Main Settings gear hit-test failed");

        // Settings View
        auto Ls = GlassLayout::compute(sz.width, sz.height, Phase::ready, LockTargets::both(), AppPage::settings, true, true);
        expect(!Ls.backButtonRect.empty() && Ls.backButtonRect.inside(sz.width, sz.height),
               "Settings back button invalid");
        expect(!Ls.lockCardRect.overlaps(Ls.shortcutCardRect), "Lock card overlaps shortcut card");
        expect(!Ls.shortcutCardRect.overlaps(Ls.autoStartCardRect), "Shortcut card overlaps auto-start card");
        expect(!Ls.lockKeyboardSwitchRect.overlaps(Ls.lockPointerSwitchRect), "Lock target switches overlap");
        expect(Ls.hitTest(Ls.backButtonRect.centerX(), Ls.backButtonRect.centerY(),
                          Phase::ready, LockTargets::both(), AppPage::settings, true, true, true) == HitTarget::backButton,
               "Settings back button hit-test failed");

        // Locked Keyboard-only View
        auto Lk = GlassLayout::compute(sz.width, sz.height, Phase::locked, LockTargets::keyboardOnly(), AppPage::main, false, false);
        expect(!Lk.dialAreaRect.empty() && Lk.dialAreaRect.inside(sz.width, sz.height),
               "Liquid sphere out of bounds");
        expect(!Lk.primaryActionRect.empty() && Lk.primaryActionRect.inside(sz.width, sz.height)
               && !Lk.closeButtonRect.empty() && Lk.closeButtonRect.inside(sz.width, sz.height),
               "Locked keyboard-only controls empty or out of bounds");
        expect(!Lk.dialAreaRect.overlaps(Lk.primaryActionRect), "Sphere overlaps End Cleaning button");
        expect(!Lk.holdSectionRect.overlaps(Lk.primaryActionRect), "Hold bar overlaps End Cleaning button");
        expect(Lk.hitTest(Lk.primaryActionRect.centerX(), Lk.primaryActionRect.centerY(),
                          Phase::locked, LockTargets::keyboardOnly(), AppPage::main, false, false, false) == HitTarget::primaryAction,
               "Locked End Cleaning hit-test failed");

        for (const auto targets : {LockTargets::keyboardOnly(), LockTargets::both()}) {
            const auto warning = GlassLayout::compute(sz.width, sz.height, Phase::locked, targets,
                                                      AppPage::main, false, false, 0.0f, true);
            expect(!warning.bluetoothNoticeTitleRect.empty() && !warning.bluetoothNoticeHintRect.empty()
                   && warning.bluetoothNoticeTitleRect.inside(sz.width, sz.height)
                   && warning.bluetoothNoticeHintRect.inside(sz.width, sz.height),
                   "Bluetooth warning text does not fit inside the locked window");
            expect(!warning.bluetoothNoticeTitleRect.overlaps(warning.dialAreaRect)
                   && !warning.bluetoothNoticeHintRect.overlaps(warning.holdBarRect)
                   && !warning.bluetoothNoticeHintRect.overlaps(warning.primaryActionRect),
                   "Bluetooth warning overlaps a cleaning control");
        }

        // Locked Pointer-only View hides clickable unlock, close button, and Bluetooth keyboard notice
        auto Lp = GlassLayout::compute(sz.width, sz.height, Phase::locked, LockTargets::pointerOnly(),
                                       AppPage::main, false, false, 0.0f, true);
        expect(Lp.primaryActionRect.empty() && Lp.closeButtonRect.empty(),
               "Locked pointer-only must hide clickable unlock and close button");
        expect(Lp.bluetoothNoticeTitleRect.empty(), "Pointer-only lock must not show a Bluetooth keyboard notice");
    }

    // Nominal Settings fits without scroll on 1080p@100%
    auto Ls1080 = GlassLayout::compute(s1080.width, s1080.height, Phase::ready, LockTargets::both(), AppPage::settings, true, true);
    expect(Ls1080.settingsMaxScroll == 0.0f, "Settings should fit without scroll at 680x588");
    expect(Ls1080.lockKeyboardSwitchRect.inside(s1080.width, s1080.height)
           && Ls1080.shortcutRecordRect.inside(s1080.width, s1080.height)
           && Ls1080.autoStartSwitchRect.inside(s1080.width, s1080.height),
           "Settings controls out of bounds at 680x588");
    expect(Ls1080.hitTest(Ls1080.lockKeyboardSwitchRect.centerX(), Ls1080.lockKeyboardSwitchRect.centerY(),
                          Phase::ready, LockTargets::both(), AppPage::settings, true, true, true) == HitTarget::lockKeyboardSwitch,
           "Settings keyboard switch hit-test failed");
    expect(Ls1080.hitTest(Ls1080.shortcutRecordRect.centerX(), Ls1080.shortcutRecordRect.centerY(),
                          Phase::ready, LockTargets::both(), AppPage::settings, true, true, true) == HitTarget::shortcutRecordButton,
           "Settings shortcut record hit-test failed");

    // These keyboard layouts reserve space for both Bluetooth notice lines.
    auto L432 = GlassLayout::compute(s768_150.width, s768_150.height, Phase::locked, LockTargets::keyboardOnly(), AppPage::main, false, false);
    expect(L432.dialOuterRadius * 2.0f == 260.0f, "432h keyboard sphere should be 260 DIP");
    auto L336 = GlassLayout::compute(s720_200.width, s720_200.height, Phase::locked, LockTargets::keyboardOnly(), AppPage::main, false, false);
    expect(L336.dialOuterRadius * 2.0f == 164.0f, "336h keyboard sphere should be 164 DIP");
    auto L150 = GlassLayout::compute(sTiny.width, sTiny.height, Phase::locked, LockTargets::keyboardOnly(), AppPage::main, false, false);
    expect(L150.dialOuterRadius * 2.0f == 40.0f, "150h micro keyboard sphere should be 40 DIP");

    // Contrast & optical transparency verification (direct legibility, zero artificial textBackplate reliance)
    constexpr double kMinCtaScrimStartContrast = 7.5;
    constexpr double kMinCtaScrimEndContrast = 9.0;
    constexpr double kMinDarkPrimaryContrast = 5.0;
    constexpr double kMinLightPrimaryContrast = 7.0;
    constexpr double kMinSecondaryContrast = 4.5;
    constexpr double kMinOrbCountdownContrast = 6.0;
    constexpr double kMinOrbSubtitleContrast = 4.5;
    constexpr float kMinProgressArcAlpha = 0.90f;
    constexpr float kMinGuardedSlabPassThrough = 0.70f;
    constexpr float kOpaqueAlpha = 1.0f;
    constexpr float kAlphaEpsilon = 1e-5f;

    const auto darkGuarded = GlassPalette::make(true, true, false, true);
    const auto lightGuarded = GlassPalette::make(false, true, false, true);
    const auto darkFallback = GlassPalette::make(true, true, false, false);
    const auto lightFallback = GlassPalette::make(false, true, false, false);
    const auto darkOpaque = GlassPalette::make(true, false, false, false);
    const auto lightOpaque = GlassPalette::make(false, false, false, false);
    const ColorRgba white{1.0f, 1.0f, 1.0f, 1.0f};

    expect(darkGuarded.luminosityGuarded && lightGuarded.luminosityGuarded,
           "Guarded translucent palettes must set luminosityGuarded == true");
    expect(!darkFallback.luminosityGuarded && !lightFallback.luminosityGuarded,
           "Fail-closed unguarded palettes must set luminosityGuarded == false");
    expect(!darkOpaque.transparent && !lightOpaque.transparent
           && !darkOpaque.luminosityGuarded && !lightOpaque.luminosityGuarded,
           "Opaque palettes must disable transparency and luminosityGuarded");

    expect(std::fabs(darkGuarded.slabWashMid.a - kDarkSlabGuardedWashAlpha) < kAlphaEpsilon
           && std::fabs(lightGuarded.slabWashMid.a - kLightSlabGuardedWashAlpha) < kAlphaEpsilon,
           "Guarded translucent slab wash alpha must match kDarkSlabGuardedWashAlpha / kLightSlabGuardedWashAlpha");
    expect(std::fabs(darkFallback.slabWashMid.a - kDarkSlabFallbackWashAlpha) < kAlphaEpsilon
           && std::fabs(lightFallback.slabWashMid.a - kLightSlabFallbackWashAlpha) < kAlphaEpsilon,
           "Fail-closed unguarded slab wash alpha must match kDarkSlabFallbackWashAlpha / kLightSlabFallbackWashAlpha");
    expect((kOpaqueAlpha - darkGuarded.slabWashMid.a) >= kMinGuardedSlabPassThrough
           && (kOpaqueAlpha - lightGuarded.slabWashMid.a) >= kMinGuardedSlabPassThrough,
           "Guarded translucent slab must preserve >= 70% live frosted backdrop pass-through");

    expect(std::fabs(darkOpaque.slabWashTopLeft.a - kOpaqueAlpha) < kAlphaEpsilon
           && std::fabs(darkOpaque.slabWashMid.a - kOpaqueAlpha) < kAlphaEpsilon
           && std::fabs(darkOpaque.slabWashBottomRight.a - kOpaqueAlpha) < kAlphaEpsilon
           && std::fabs(lightOpaque.slabWashTopLeft.a - kOpaqueAlpha) < kAlphaEpsilon
           && std::fabs(lightOpaque.slabWashMid.a - kOpaqueAlpha) < kAlphaEpsilon
           && std::fabs(lightOpaque.slabWashBottomRight.a - kOpaqueAlpha) < kAlphaEpsilon,
           "Opaque palettes must keep all slabWash*.a stops equal to 1.0");
    expect(std::fabs(darkOpaque.veilTint.a - kDarkOpaqueVeilAlpha) < kAlphaEpsilon,
           "Opaque dark palette veilTint.a must equal kDarkOpaqueVeilAlpha");
    expect(std::fabs(darkGuarded.veilTint.a - kDarkTransparentVeilAlpha) < kAlphaEpsilon
           && std::fabs(darkFallback.veilTint.a - kDarkTransparentVeilAlpha) < kAlphaEpsilon,
           "Transparent dark palettes must use kDarkTransparentVeilAlpha for veilTint.a");
    expect(std::fabs(lightGuarded.veilTint.a - kLightVeilAlpha) < kAlphaEpsilon
           && std::fabs(lightFallback.veilTint.a - kLightVeilAlpha) < kAlphaEpsilon
           && std::fabs(lightOpaque.veilTint.a - kLightVeilAlpha) < kAlphaEpsilon,
           "Light palettes must use kLightVeilAlpha for veilTint.a");

    for (const auto* pal : {&darkGuarded, &lightGuarded, &darkFallback, &lightFallback}) {
        expect(contrastRatio(pal->textOnAccent, compositeOver(pal->ctaTextScrimStart, white)) >= kMinCtaScrimStartContrast,
               "CTA scrim start contrast below 7.5:1");
        expect(contrastRatio(pal->textOnAccent, compositeOver(pal->ctaTextScrimEnd, white)) >= kMinCtaScrimEndContrast,
               "CTA scrim end contrast below 9.0:1");
        expect(pal->progressArcNormal.a >= kMinProgressArcAlpha && pal->progressArcUrgent.a >= kMinProgressArcAlpha,
               "Progress arc semantic tokens must remain crisp and opaque (>= 0.90 alpha)");
    }

    struct CardStateCase {
        bool hovered;
        bool pressed;
        bool accent;
    };
    constexpr CardStateCase kCardStates[] = {
        {false, false, false}, // idle
        {false, false, true},  // accent
        {true,  false, false}, // control hover
        {true,  false, true},  // accent hover
        {false, true,  false}, // control pressed
        {false, true,  true}   // accent pressed
    };

    // Independent literal assertions on transparent Settings keycap fill tokens
    // (must NOT reference kLightKeycapFillAlpha / kDarkKeycapFillAlpha).
    constexpr float kExpectedLightKeycapR = 1.0f;
    constexpr float kExpectedLightKeycapG = 1.0f;
    constexpr float kExpectedLightKeycapB = 1.0f;
    constexpr float kExpectedLightKeycapAlpha = 0.56f;
    constexpr float kExpectedDarkKeycapR = 16.0f / 255.0f;
    constexpr float kExpectedDarkKeycapG = 21.0f / 255.0f;
    constexpr float kExpectedDarkKeycapB = 32.0f / 255.0f;
    constexpr float kExpectedDarkKeycapAlpha = 0.30f;
    constexpr float kKeycapAlphaTolerance = 1e-4f;
    constexpr float kLightKeycapRgbTolerance = 1e-4f;
    constexpr float kDarkKeycapRgbTolerance = 1e-3f;

    for (const auto* pal : {&lightGuarded, &lightFallback}) {
        expect(std::fabs(pal->keycapFill.r - kExpectedLightKeycapR) < kLightKeycapRgbTolerance
               && std::fabs(pal->keycapFill.g - kExpectedLightKeycapG) < kLightKeycapRgbTolerance
               && std::fabs(pal->keycapFill.b - kExpectedLightKeycapB) < kLightKeycapRgbTolerance
               && std::fabs(pal->keycapFill.a - kExpectedLightKeycapAlpha) < kKeycapAlphaTolerance,
               "Light transparent Settings keycapFill must be #FFFFFF at alpha 0.56");
    }
    for (const auto* pal : {&darkGuarded, &darkFallback}) {
        expect(std::fabs(pal->keycapFill.r - kExpectedDarkKeycapR) < kDarkKeycapRgbTolerance
               && std::fabs(pal->keycapFill.g - kExpectedDarkKeycapG) < kDarkKeycapRgbTolerance
               && std::fabs(pal->keycapFill.b - kExpectedDarkKeycapB) < kDarkKeycapRgbTolerance
               && std::fabs(pal->keycapFill.a - kExpectedDarkKeycapAlpha) < kKeycapAlphaTolerance,
               "Dark transparent Settings keycapFill must be #101520 at alpha 0.30");
    }

    // Exhaustive 376-unique-color sweep for BOTH guarded (over applyFrostedBackdropTransfer)
    // and fail-closed unguarded (over raw backdrop) palettes without any textBackplate.
    const ColorSweepResult sweep = buildExhaustiveColorSweep();
    const auto verifyFullPaletteSweep = [&](const GlassPalette& p, bool isDark, bool guarded) {
        const double minPrimary = isDark ? kMinDarkPrimaryContrast : kMinLightPrimaryContrast;
        const ColorRgba hoverCard = cardFillForState(p, true, false, true);
        const ColorRgba idlePill = cardFillForState(p, false, false, false);
        const ColorRgba idleCard = cardFillForState(p, false, false, false);
        const ColorRgba hoverWell = cardFillForState(p, true, false, false);

        for (const auto& sample : sweep.uniqueColors) {
            const ColorRgba rawBg = sample.toColorRgba();
            const ColorRgba effectiveBg = guarded ? applyFrostedBackdropTransfer(rawBg, isDark) : rawBg;
            const ColorRgba slab = compositeOver(p.slabWashMid, effectiveBg);

            expect(contrastRatio(p.textPrimary, slab) >= minPrimary,
                   guarded
                       ? (isDark ? "Guarded Dark slab direct primary contrast fell below 5.0:1 in 376-color sweep"
                                 : "Guarded Light slab direct primary contrast fell below 7.0:1 in 376-color sweep")
                       : (isDark ? "Fail-closed Dark slab direct primary contrast fell below 5.0:1 in 376-color sweep"
                                 : "Fail-closed Light slab direct primary contrast fell below 7.0:1 in 376-color sweep"));
            expect(contrastRatio(p.textSecondary, slab) >= kMinSecondaryContrast,
                   guarded
                       ? (isDark ? "Guarded Dark slab direct secondary contrast fell below 4.5:1 in 376-color sweep"
                                 : "Guarded Light slab direct secondary contrast fell below 4.5:1 in 376-color sweep")
                       : (isDark ? "Fail-closed Dark slab direct secondary contrast fell below 4.5:1 in 376-color sweep"
                                 : "Fail-closed Light slab direct secondary contrast fell below 4.5:1 in 376-color sweep"));

            for (const auto& cs : kCardStates) {
                const ColorRgba cardBg = compositeOver(cardFillForState(p, cs.hovered, cs.pressed, cs.accent), slab);
                expect(contrastRatio(p.textPrimary, cardBg) >= minPrimary,
                       guarded
                           ? (isDark ? "Guarded Dark card direct primary contrast fell below 5.0:1 in 376-color sweep"
                                     : "Guarded Light card direct primary contrast fell below 7.0:1 in 376-color sweep")
                           : (isDark ? "Fail-closed Dark card direct primary contrast fell below 5.0:1 in 376-color sweep"
                                     : "Fail-closed Light card direct primary contrast fell below 7.0:1 in 376-color sweep"));
                expect(contrastRatio(p.textSecondary, cardBg) >= kMinSecondaryContrast,
                       guarded
                           ? (isDark ? "Guarded Dark card direct secondary contrast fell below 4.5:1 in 376-color sweep"
                                     : "Guarded Light card direct secondary contrast fell below 4.5:1 in 376-color sweep")
                           : (isDark ? "Fail-closed Dark card direct secondary contrast fell below 4.5:1 in 376-color sweep"
                                     : "Fail-closed Light card direct secondary contrast fell below 4.5:1 in 376-color sweep"));
            }

            // Stacked Hovered Summary Card + Nested Idle Duration Pill
            const ColorRgba stackedSummaryPillBg = compositeOver(idlePill, compositeOver(hoverCard, slab));
            expect(contrastRatio(p.textPrimary, stackedSummaryPillBg) >= minPrimary,
                   guarded
                       ? (isDark ? "Guarded Dark hovered summary + idle duration pill primary contrast fell below 5.0:1"
                                 : "Guarded Light hovered summary + idle duration pill primary contrast fell below 7.0:1")
                       : (isDark ? "Fail-closed Dark hovered summary + idle duration pill primary contrast fell below 5.0:1"
                                 : "Fail-closed Light hovered summary + idle duration pill primary contrast fell below 7.0:1"));
            expect(contrastRatio(p.textSecondary, stackedSummaryPillBg) >= kMinSecondaryContrast,
                   guarded
                       ? (isDark ? "Guarded Dark hovered summary + idle duration pill secondary contrast fell below 4.5:1"
                                 : "Guarded Light hovered summary + idle duration pill secondary contrast fell below 4.5:1")
                       : (isDark ? "Fail-closed Dark hovered summary + idle duration pill secondary contrast fell below 4.5:1"
                                 : "Fail-closed Light hovered summary + idle duration pill secondary contrast fell below 4.5:1"));

            // 3-Layer Settings Shortcut Stack: idle card -> hovered shortcut well -> D2D keycap
            const ColorRgba settingsKeycapBg =
                compositeOver(p.keycapFill, compositeOver(hoverWell, compositeOver(idleCard, slab)));
            expect(contrastRatio(p.textPrimary, settingsKeycapBg) >= minPrimary,
                   guarded
                       ? (isDark ? "Guarded Dark 3-layer Settings shortcut keycap contrast fell below 5.0:1"
                                 : "Guarded Light 3-layer Settings shortcut keycap contrast fell below 7.0:1")
                       : (isDark ? "Fail-closed Dark 3-layer Settings shortcut keycap contrast fell below 5.0:1"
                                 : "Fail-closed Light 3-layer Settings shortcut keycap contrast fell below 7.0:1"));

            // Orb direct contrast without textBackplate
            const ColorRgba cavity = compositeOver(p.sphereCavity, slab);
            expect(contrastRatio(p.textPrimary, cavity) >= kMinOrbCountdownContrast,
                   guarded
                       ? (isDark ? "Guarded Dark direct orb countdown contrast fell below 6.0:1"
                                 : "Guarded Light direct orb countdown contrast fell below 6.0:1")
                       : (isDark ? "Fail-closed Dark direct orb countdown contrast fell below 6.0:1"
                                 : "Fail-closed Light direct orb countdown contrast fell below 6.0:1"));
            expect(contrastRatio(p.textSecondary, cavity) >= kMinOrbSubtitleContrast,
                   guarded
                       ? (isDark ? "Guarded Dark direct orb subtitle contrast fell below 4.5:1"
                                 : "Guarded Light direct orb subtitle contrast fell below 4.5:1")
                       : (isDark ? "Fail-closed Dark direct orb subtitle contrast fell below 4.5:1"
                                 : "Fail-closed Light direct orb subtitle contrast fell below 4.5:1"));
        }
    };

    for (bool isDark : {true, false}) {
        verifyFullPaletteSweep(isDark ? darkGuarded : lightGuarded, isDark, true);
        verifyFullPaletteSweep(isDark ? darkFallback : lightFallback, isDark, false);
    }
}

void testRenderedShaderCtaContrast() {
    // Render the ACTUAL precompiled v6 HLSL pixel shader via WARP over a pure #FFFFFF white backdrop
    // and verify the FULL 2D glyph footprint of "Start Cleaning" meets >= 7.5:1 contrast across BOTH
    // nominal (680x588) and compact (520x430) window sizes in normal, hovered, and pressed states!
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0};
    expect(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                       levels, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx)) && dev && ctx,
           "WARP D3D11 device creation failed");

    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11SamplerState* samp = nullptr;
    const auto cleanupBase = [&]() {
        if (samp) samp->Release();
        if (ps) ps->Release();
        if (vs) vs->Release();
        if (ctx) ctx->Release();
        if (dev) dev->Release();
    };

    try {
        expect(SUCCEEDED(dev->CreateVertexShader(kLiquidGlassVSBytecode, sizeof(kLiquidGlassVSBytecode), nullptr, &vs))
               && SUCCEEDED(dev->CreatePixelShader(kLiquidGlassPSBytecode, sizeof(kLiquidGlassPSBytecode), nullptr, &ps)),
               "Precompiled HLSL shader creation failed");

        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        expect(SUCCEEDED(dev->CreateSamplerState(&sd, &samp)), "Sampler creation failed");

        struct Case { UINT w; UINT h; bool hovered; bool pressed; };
        const Case cases[] = {
            {680, 588, false, false},
            {680, 588, true,  false},
            {680, 588, true,  true },
            {520, 430, false, false},
            {520, 430, true,  false},
            {520, 430, true,  true }
        };

        for (const auto& tc : cases) {
            const auto layout = GlassLayout::compute(static_cast<float>(tc.w), static_cast<float>(tc.h),
                                                     Phase::ready, LockTargets::both(), AppPage::main, false, true);
            ID3D11Buffer* cb = nullptr;
            ID3D11Texture2D* bgTex = nullptr;
            ID3D11ShaderResourceView* bgSrv = nullptr;
            ID3D11Texture2D* rtTex = nullptr;
            ID3D11RenderTargetView* rtv = nullptr;
            ID3D11Texture2D* staging = nullptr;
            const auto cleanupCase = [&]() {
                if (staging) staging->Release();
                if (rtv) rtv->Release();
                if (rtTex) rtTex->Release();
                if (bgSrv) bgSrv->Release();
                if (bgTex) bgTex->Release();
                if (cb) cb->Release();
            };

            try {
                D3D11_TEXTURE2D_DESC td{};
                td.Width = tc.w;
                td.Height = tc.h;
                td.MipLevels = 1;
                td.ArraySize = 1;
                td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                td.SampleDesc.Count = 1;
                td.Usage = D3D11_USAGE_DEFAULT;
                td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                std::vector<std::uint32_t> whitePx(static_cast<std::size_t>(tc.w) * tc.h, 0xFFFFFFFFu);
                D3D11_SUBRESOURCE_DATA init{whitePx.data(), tc.w * 4, 0};
                expect(SUCCEEDED(dev->CreateTexture2D(&td, &init, &bgTex))
                       && SUCCEEDED(dev->CreateShaderResourceView(bgTex, nullptr, &bgSrv)),
                       "White backdrop texture setup failed");

                td.BindFlags = D3D11_BIND_RENDER_TARGET;
                expect(SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &rtTex))
                       && SUCCEEDED(dev->CreateRenderTargetView(rtTex, nullptr, &rtv)),
                       "Render target setup failed");

                td.Usage = D3D11_USAGE_STAGING;
                td.BindFlags = 0;
                td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                expect(SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &staging)), "Staging texture setup failed");

                LiquidGlassCB data{};
                data.windowMetrics[0] = static_cast<float>(tc.w);
                data.windowMetrics[1] = static_cast<float>(tc.h);
                data.windowMetrics[2] = 1.0f;
                data.backdropUV[2] = 1.0f;
                data.backdropUV[3] = 1.0f;
                data.slabRect[0] = layout.slabRect.left;
                data.slabRect[1] = layout.slabRect.top;
                data.slabRect[2] = layout.slabRect.right;
                data.slabRect[3] = layout.slabRect.bottom;
                data.slabParams[0] = layout.slabRadius;
                data.slabParams[1] = 0.0f; // Light mode over pure white!
                data.slabParams[2] = 1.0f; // Real backdrop active!
                data.slabParams[3] = 0.0f;
                data.ctaRect[0] = layout.primaryActionRect.left;
                data.ctaRect[1] = layout.primaryActionRect.top;
                data.ctaRect[2] = layout.primaryActionRect.right;
                data.ctaRect[3] = layout.primaryActionRect.bottom;
                data.ctaState[0] = 1.0f;
                data.ctaState[1] = tc.hovered ? 1.0f : 0.0f;
                data.ctaState[2] = tc.pressed ? 1.0f : 0.0f;

                D3D11_BUFFER_DESC cbd{};
                cbd.ByteWidth = static_cast<UINT>((sizeof(LiquidGlassCB) + 15u) & ~15u);
                cbd.Usage = D3D11_USAGE_IMMUTABLE;
                cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                D3D11_SUBRESOURCE_DATA cbInit{&data, 0, 0};
                expect(SUCCEEDED(dev->CreateBuffer(&cbd, &cbInit, &cb)), "CB creation failed");

                D3D11_VIEWPORT vp{0, 0, static_cast<float>(tc.w), static_cast<float>(tc.h), 0, 1};
                ctx->OMSetRenderTargets(1, &rtv, nullptr);
                ctx->RSSetViewports(1, &vp);
                ctx->IASetInputLayout(nullptr);
                ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                ctx->VSSetShader(vs, nullptr, 0);
                ctx->PSSetShader(ps, nullptr, 0);
                ctx->PSSetConstantBuffers(0, 1, &cb);
                ctx->PSSetSamplers(0, 1, &samp);
                ctx->PSSetShaderResources(0, 1, &bgSrv);
                ctx->Draw(3, 0);
                ctx->CopyResource(staging, rtTex);

                D3D11_MAPPED_SUBRESOURCE map{};
                expect(SUCCEEDED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &map)), "Staging map failed");
                const auto* base = static_cast<const BYTE*>(map.pData);
                const float travel = tc.pressed ? 1.3f : 0.0f;
                const float ctaW = layout.primaryActionRect.width();
                const float ctaH = layout.primaryActionRect.height();
                // Full 2D DirectWrite "Start Cleaning" glyph footprint (14%..86% width, 26%..74% height)
                const int x0 = static_cast<int>(std::ceil(layout.primaryActionRect.left + ctaW * 0.14f));
                const int x1 = static_cast<int>(std::floor(layout.primaryActionRect.left + ctaW * 0.86f));
                const int y0 = static_cast<int>(std::ceil(layout.primaryActionRect.top + travel + ctaH * 0.26f));
                const int y1 = static_cast<int>(std::floor(layout.primaryActionRect.top + travel + ctaH * 0.74f));
                const ColorRgba white{1, 1, 1, 1};
                double minRatio = 999.0;
                for (int y = y0; y <= y1; y += 2) {
                    const BYTE* row = base + static_cast<std::size_t>(y) * map.RowPitch;
                    for (int x = x0; x <= x1; x += 2) {
                        const BYTE* px = row + static_cast<std::size_t>(x) * 4;
                        const float a = static_cast<float>(px[3]) / 255.0f;
                        const ColorRgba rendered{
                            static_cast<float>(px[2]) / 255.0f + (1.0f - a),
                            static_cast<float>(px[1]) / 255.0f + (1.0f - a),
                            static_cast<float>(px[0]) / 255.0f + (1.0f - a),
                            1.0f
                        };
                        minRatio = std::min(minRatio, contrastRatio(white, rendered));
                    }
                }
                ctx->Unmap(staging, 0);
                expect(minRatio >= 7.5, "Rendered HLSL CTA 2D glyph footprint contrast over white fell below 7.5:1");
            } catch (...) {
                cleanupCase();
                throw;
            }
            cleanupCase();
        }
    } catch (...) {
        cleanupBase();
        throw;
    }
    cleanupBase();
}

void testRenderedShaderOrbAndFrostedBlur() {
    // Verify via WARP D3D11:
    // 1. Rendered HLSL countdown orb at 0:47 maintains >= 6.0:1 direct textPrimary contrast over both
    //    pure white (Dark) and pure black (Light) after premultiplied compositing over the background.
    // 2. High-frequency 2px/16px horizontal stripes smooth out without banding on BOTH full mipmap
    //    and the production clean::downsampleBackdropForSingleMip 1-mip fallback.
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0};
    expect(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                       levels, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx)) && dev && ctx,
           "WARP D3D11 device creation failed for orb/frosted test");

    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11SamplerState* samp = nullptr;
    ID3D11BlendState* blend = nullptr;

    const auto cleanupBase = [&]() {
        if (blend) blend->Release();
        if (samp) samp->Release();
        if (ps) ps->Release();
        if (vs) vs->Release();
        if (ctx) ctx->Release();
        if (dev) dev->Release();
    };

    try {
        expect(SUCCEEDED(dev->CreateVertexShader(kLiquidGlassVSBytecode, sizeof(kLiquidGlassVSBytecode), nullptr, &vs))
               && SUCCEEDED(dev->CreatePixelShader(kLiquidGlassPSBytecode, sizeof(kLiquidGlassPSBytecode), nullptr, &ps)),
               "Precompiled HLSL shader creation failed");

        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        expect(SUCCEEDED(dev->CreateSamplerState(&sd, &samp)), "Sampler creation failed");

        D3D11_BLEND_DESC bd{};
        bd.RenderTarget[0].BlendEnable = FALSE;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        expect(SUCCEEDED(dev->CreateBlendState(&bd, &blend)), "BlendState creation failed");

        constexpr int kTestWidth = 680;
        constexpr int kTestHeight = 588;

        const auto renderWithSrv = [&](const LiquidGlassCB& data, ID3D11ShaderResourceView* srv,
                                       std::vector<std::uint8_t>& outBgra) {
            ID3D11Texture2D* rtTex = nullptr;
            ID3D11RenderTargetView* rtv = nullptr;
            ID3D11Texture2D* staging = nullptr;
            ID3D11Buffer* cb = nullptr;
            const auto cleanup = [&]() {
                if (cb) cb->Release();
                if (staging) staging->Release();
                if (rtv) rtv->Release();
                if (rtTex) rtTex->Release();
            };
            try {
                D3D11_TEXTURE2D_DESC rtd{};
                rtd.Width = static_cast<UINT>(kTestWidth);
                rtd.Height = static_cast<UINT>(kTestHeight);
                rtd.MipLevels = 1;
                rtd.ArraySize = 1;
                rtd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                rtd.SampleDesc.Count = 1;
                rtd.Usage = D3D11_USAGE_DEFAULT;
                rtd.BindFlags = D3D11_BIND_RENDER_TARGET;
                expect(SUCCEEDED(dev->CreateTexture2D(&rtd, nullptr, &rtTex))
                       && SUCCEEDED(dev->CreateRenderTargetView(rtTex, nullptr, &rtv)), "RT creation failed");

                D3D11_TEXTURE2D_DESC stdDesc = rtd;
                stdDesc.Usage = D3D11_USAGE_STAGING;
                stdDesc.BindFlags = 0;
                stdDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                expect(SUCCEEDED(dev->CreateTexture2D(&stdDesc, nullptr, &staging)), "Staging creation failed");

                D3D11_BUFFER_DESC cbd{};
                cbd.ByteWidth = static_cast<UINT>((sizeof(LiquidGlassCB) + 15u) & ~15u);
                cbd.Usage = D3D11_USAGE_IMMUTABLE;
                cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
                D3D11_SUBRESOURCE_DATA cbInit{&data, 0, 0};
                expect(SUCCEEDED(dev->CreateBuffer(&cbd, &cbInit, &cb)), "CB creation failed");

                constexpr float kClearZero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                ctx->ClearRenderTargetView(rtv, kClearZero);
                ctx->OMSetRenderTargets(1, &rtv, nullptr);
                ctx->OMSetBlendState(blend, kClearZero, 0xFFFFFFFFu);
                D3D11_VIEWPORT vp{0, 0, static_cast<float>(kTestWidth), static_cast<float>(kTestHeight), 0, 1};
                ctx->RSSetViewports(1, &vp);
                ctx->IASetInputLayout(nullptr);
                ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                ctx->VSSetShader(vs, nullptr, 0);
                ctx->PSSetShader(ps, nullptr, 0);
                ctx->PSSetConstantBuffers(0, 1, &cb);
                ctx->PSSetSamplers(0, 1, &samp);
                ctx->PSSetShaderResources(0, 1, &srv);
                ctx->Draw(3, 0);
                ctx->CopyResource(staging, rtTex);

                D3D11_MAPPED_SUBRESOURCE map{};
                expect(SUCCEEDED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &map)), "Map failed");
                outBgra.resize(static_cast<std::size_t>(kTestWidth) * static_cast<std::size_t>(kTestHeight) * kBgraBytesPerPixel);
                const auto* base = static_cast<const std::uint8_t*>(map.pData);
                const std::size_t rowBytes = static_cast<std::size_t>(kTestWidth) * kBgraBytesPerPixel;
                for (int y = 0; y < kTestHeight; ++y) {
                    std::memcpy(&outBgra[static_cast<std::size_t>(y) * rowBytes],
                                base + static_cast<std::size_t>(y) * map.RowPitch,
                                rowBytes);
                }
                ctx->Unmap(staging, 0);
            } catch (...) {
                cleanup();
                throw;
            }
            cleanup();
        };

        // 1. Countdown orb direct contrast in Dark (over pure white) & Light (over pure black),
        //    checking EVERY pixel (stride 1, no inset) inside BOTH countdownTextRect and dialSubtitleRect
        //    across BOTH normal (0:47, urgencyMix = 0.0) and urgent (0:07, urgencyMix = 1.0) states,
        //    covering ALL THREE shader modes:
        //    (a) shader-sampled backdrop (hasBackdropTex = true)
        //    (b) guarded WinRT pass-through (hasBackdropTex = false, winRtGuarded = true) over applyFrostedBackdropTransfer
        //    (c) fail-closed unguarded WinRT pass-through (hasBackdropTex = false, winRtGuarded = false) over raw white/black
        struct OrbSampleCase {
            float remainingQ;
            float urgencyMix;
        };
        constexpr OrbSampleCase kOrbCases[] = {
            {47.0f / 60.0f, 0.0f},
            {7.0f / 60.0f,  1.0f}
        };
        struct OrbShaderMode {
            bool hasBackdropTex;
            bool winRtGuarded;
        };
        constexpr OrbShaderMode kOrbShaderModes[] = {
            {true,  false},
            {false, true},
            {false, false}
        };
        constexpr double kMinOrbCountdownContrast = 6.0;
        constexpr double kMinOrbSubtitleContrast = 4.5;
        constexpr double kInitialMinContrast = 999.0;
        constexpr float kChannelMax = 255.0f;
        constexpr std::uint32_t kBlackHex = 0x000000u;
        constexpr std::uint32_t kWhiteHex = 0xFFFFFFu;

        const auto layoutLocked = GlassLayout::compute(static_cast<float>(kTestWidth), static_cast<float>(kTestHeight),
                                                       Phase::locked, LockTargets::both(), AppPage::main, false, true);
        expect(!layoutLocked.countdownTextRect.empty() && !layoutLocked.dialSubtitleRect.empty(),
               "Nominal locked orb must expose both countdown and subtitle rects");

        const auto minRectContrast = [&](const std::vector<std::uint8_t>& frame, const DipRect& rect,
                                         ColorRgba fg, ColorRgba bgColor) -> double {
            const int x0 = std::max(0, static_cast<int>(std::ceil(rect.left)));
            const int x1 = std::min(kTestWidth - 1, static_cast<int>(std::floor(rect.right)));
            const int y0 = std::max(0, static_cast<int>(std::ceil(rect.top)));
            const int y1 = std::min(kTestHeight - 1, static_cast<int>(std::floor(rect.bottom)));
            expect(x0 <= x1 && y0 <= y1, "Empty pixel footprint in rendered orb contrast check");
            double minRatio = kInitialMinContrast;
            for (int y = y0; y <= y1; ++y) {
                for (int x = x0; x <= x1; ++x) {
                    const std::uint8_t* px =
                        &frame[(static_cast<std::size_t>(y) * static_cast<std::size_t>(kTestWidth)
                                + static_cast<std::size_t>(x)) * kBgraBytesPerPixel];
                    const float a = static_cast<float>(px[3]) / kChannelMax;
                    const float invA = 1.0f - a;
                    const ColorRgba rendered{
                        std::clamp(static_cast<float>(px[2]) / kChannelMax + invA * bgColor.r, 0.0f, 1.0f),
                        std::clamp(static_cast<float>(px[1]) / kChannelMax + invA * bgColor.g, 0.0f, 1.0f),
                        std::clamp(static_cast<float>(px[0]) / kChannelMax + invA * bgColor.b, 0.0f, 1.0f),
                        1.0f
                    };
                    minRatio = std::min(minRatio, contrastRatio(fg, rendered));
                }
            }
            return minRatio;
        };

        for (bool isDark : {true, false}) {
            const Rgb8 worstRgb = isDark ? Rgb8::fromHex(kWhiteHex) : Rgb8::fromHex(kBlackHex);
            const std::uint32_t bgPixel = worstRgb.packedBgraOpaque();
            const ColorRgba rawBg = worstRgb.toColorRgba();
            const ColorRgba transferredBg = applyFrostedBackdropTransfer(rawBg, isDark);

            ID3D11Texture2D* bgTex = nullptr;
            ID3D11ShaderResourceView* bgSrv = nullptr;
            D3D11_TEXTURE2D_DESC td{};
            td.Width = 1;
            td.Height = 1;
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_IMMUTABLE;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA init{&bgPixel, static_cast<UINT>(kBgraBytesPerPixel), 0};
            expect(SUCCEEDED(dev->CreateTexture2D(&td, &init, &bgTex))
                   && SUCCEEDED(dev->CreateShaderResourceView(bgTex, nullptr, &bgSrv)), "Solid bg creation failed");

            try {
                for (const auto& orbCase : kOrbCases) {
                    for (const auto& mode : kOrbShaderModes) {
                        const auto pal = GlassPalette::make(isDark, true, false, mode.winRtGuarded);
                        const ColorRgba compositeBg = mode.winRtGuarded ? transferredBg : rawBg;

                        LiquidGlassCB cb{};
                        cb.windowMetrics[0] = static_cast<float>(kTestWidth);
                        cb.windowMetrics[1] = static_cast<float>(kTestHeight);
                        cb.windowMetrics[2] = 1.0f;
                        cb.windowMetrics[3] = 1.0f;
                        cb.backdropUV[2] = 1.0f;
                        cb.backdropUV[3] = 1.0f;
                        cb.slabRect[0] = layoutLocked.slabRect.left;
                        cb.slabRect[1] = layoutLocked.slabRect.top;
                        cb.slabRect[2] = layoutLocked.slabRect.right;
                        cb.slabRect[3] = layoutLocked.slabRect.bottom;
                        const OrbRingMetrics orbRing = computeOrbRingMetrics(layoutLocked.dialOuterRadius, layoutLocked.micro);
                        cb.slabParams[0] = layoutLocked.slabRadius;
                        cb.slabParams[1] = isDark ? 1.0f : 0.0f;
                        cb.slabParams[2] = mode.hasBackdropTex ? 1.0f : 0.0f;
                        cb.slabParams[3] = mode.winRtGuarded ? 1.0f : 0.0f;
                        cb.orbGeom[0] = layoutLocked.dialCenterX;
                        cb.orbGeom[1] = layoutLocked.dialCenterY;
                        cb.orbGeom[2] = layoutLocked.dialOuterRadius;
                        cb.orbGeom[3] = orbRing.strokeWidth;
                        cb.orbState[0] = 0.0f; // locked (isPreparing = 0)
                        cb.orbState[1] = orbCase.remainingQ;
                        cb.orbState[2] = orbCase.urgencyMix;
                        cb.orbState[3] = 0.0f; // holdFrac = 0

                        std::vector<std::uint8_t> frame;
                        renderWithSrv(cb, mode.hasBackdropTex ? bgSrv : nullptr, frame);

                        const double minCountdownRatio = minRectContrast(
                            frame, layoutLocked.countdownTextRect, pal.textPrimary, compositeBg);
                        expect(minCountdownRatio >= kMinOrbCountdownContrast,
                               isDark ? "Rendered Dark orb countdown contrast over white fell below 6.0:1"
                                      : "Rendered Light orb countdown contrast over black fell below 6.0:1");

                        const double minSubtitleRatio = minRectContrast(
                            frame, layoutLocked.dialSubtitleRect, pal.textSecondary, compositeBg);
                        expect(minSubtitleRatio >= kMinOrbSubtitleContrast,
                               isDark ? "Rendered Dark orb subtitle contrast over white fell below 4.5:1"
                                      : "Rendered Light orb subtitle contrast over black fell below 4.5:1");
                    }
                }
            } catch (...) {
                bgSrv->Release();
                bgTex->Release();
                throw;
            }
            bgSrv->Release();
            bgTex->Release();
        }

        // 2. Patterned 2px black stripes every 16px: verify smooth frosted blur on BOTH mipmapped and 1-mip fallback
        constexpr int kStripePeriodPx = 16;
        constexpr int kStripeBlackRowsPx = 2;
        constexpr int kBandStartY = 160;
        constexpr int kBandEndY = 400;
        constexpr int kBandStartX = 140;
        constexpr int kBandEndX = 540;
        constexpr std::size_t kBandHalfPeriod = 8;
        constexpr double kMaxAllowedRipple = 2.0;

        std::vector<std::uint8_t> striped(
            static_cast<std::size_t>(kTestWidth) * static_cast<std::size_t>(kTestHeight) * kBgraBytesPerPixel,
            kOpaqueAlphaByte);
        for (int y = 0; y < kTestHeight; ++y) {
            const bool blackRow = (y % kStripePeriodPx) < kStripeBlackRowsPx;
            const std::uint8_t tone = blackRow ? 0u : kOpaqueAlphaByte;
            for (int x = 0; x < kTestWidth; ++x) {
                const std::size_t i =
                    (static_cast<std::size_t>(y) * static_cast<std::size_t>(kTestWidth) + static_cast<std::size_t>(x))
                    * kBgraBytesPerPixel;
                striped[i + 0] = tone;
                striped[i + 1] = tone;
                striped[i + 2] = tone;
                striped[i + 3] = kOpaqueAlphaByte;
            }
        }

        const auto layoutReady = GlassLayout::compute(static_cast<float>(kTestWidth), static_cast<float>(kTestHeight),
                                                      Phase::ready, LockTargets::both(), AppPage::main, false, true);
        LiquidGlassCB slabCb{};
        slabCb.windowMetrics[0] = static_cast<float>(kTestWidth);
        slabCb.windowMetrics[1] = static_cast<float>(kTestHeight);
        slabCb.windowMetrics[2] = 1.0f;
        slabCb.backdropUV[2] = 1.0f;
        slabCb.backdropUV[3] = 1.0f;
        slabCb.slabRect[0] = layoutReady.slabRect.left;
        slabCb.slabRect[1] = layoutReady.slabRect.top;
        slabCb.slabRect[2] = layoutReady.slabRect.right;
        slabCb.slabRect[3] = layoutReady.slabRect.bottom;
        slabCb.slabParams[0] = layoutReady.slabRadius;
        slabCb.slabParams[1] = 1.0f; // Dark mode
        slabCb.slabParams[2] = 1.0f; // Real backdrop active
        slabCb.slabParams[3] = 0.0f;

        const auto checkBanding = [&](ID3D11ShaderResourceView* srv, const char* errMsg) {
            std::vector<std::uint8_t> frame;
            renderWithSrv(slabCb, srv, frame);
            std::vector<double> rowG;
            rowG.reserve(static_cast<std::size_t>(kBandEndY - kBandStartY));
            for (int y = kBandStartY; y < kBandEndY; ++y) {
                double sumG = 0.0;
                int count = 0;
                for (int x = kBandStartX; x < kBandEndX; ++x) {
                    const std::size_t idx =
                        (static_cast<std::size_t>(y) * static_cast<std::size_t>(kTestWidth) + static_cast<std::size_t>(x))
                        * kBgraBytesPerPixel + 1u;
                    sumG += frame[idx];
                    ++count;
                }
                rowG.push_back(sumG / static_cast<double>(count));
            }
            // Measure high-frequency 16px stripe ripple independent of the smooth slab vertical gradient
            double maxRipple = 0.0;
            for (std::size_t i = kBandHalfPeriod; i + kBandHalfPeriod < rowG.size(); ++i) {
                const double baseline = 0.5 * (rowG[i - kBandHalfPeriod] + rowG[i + kBandHalfPeriod]);
                maxRipple = std::max(maxRipple, std::fabs(rowG[i] - baseline));
            }
            expect(maxRipple < kMaxAllowedRipple, errMsg);
        };

        // 2a. Mipmapped texture path
        {
            ID3D11Texture2D* tex = nullptr;
            ID3D11ShaderResourceView* srv = nullptr;
            D3D11_TEXTURE2D_DESC td{};
            td.Width = static_cast<UINT>(kTestWidth);
            td.Height = static_cast<UINT>(kTestHeight);
            td.MipLevels = 0;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
            expect(SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &tex))
                   && SUCCEEDED(dev->CreateShaderResourceView(tex, nullptr, &srv)), "Mipmap test tex failed");
            ctx->UpdateSubresource(tex, 0, nullptr, striped.data(),
                                   static_cast<UINT>(static_cast<std::size_t>(kTestWidth) * kBgraBytesPerPixel), 0);
            ctx->GenerateMips(srv);
            try {
                checkBanding(srv, "Mipmapped frosted shader exhibited horizontal stripe banding");
            } catch (...) {
                srv->Release();
                tex->Release();
                throw;
            }
            srv->Release();
            tex->Release();
        }

        // 2b. 1-mip fallback downsampled texture path using production clean::downsampleBackdropForSingleMip
        {
            int dW = 0;
            int dH = 0;
            std::vector<std::uint8_t> smooth;
            clean::downsampleBackdropForSingleMip(striped.data(), kTestWidth, kTestHeight, dW, dH, smooth);
            expect(dW > 0 && dH > 0
                   && smooth.size() == static_cast<std::size_t>(dW) * static_cast<std::size_t>(dH) * kBgraBytesPerPixel,
                   "Production downsampleBackdropForSingleMip returned invalid dimensions");

            ID3D11Texture2D* tex = nullptr;
            ID3D11ShaderResourceView* srv = nullptr;
            D3D11_TEXTURE2D_DESC td{};
            td.Width = static_cast<UINT>(dW);
            td.Height = static_cast<UINT>(dH);
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_IMMUTABLE;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA init{
                smooth.data(),
                static_cast<UINT>(static_cast<std::size_t>(dW) * kBgraBytesPerPixel),
                0
            };
            expect(SUCCEEDED(dev->CreateTexture2D(&td, &init, &tex))
                   && SUCCEEDED(dev->CreateShaderResourceView(tex, nullptr, &srv)), "Fallback test tex failed");
            try {
                checkBanding(srv, "Single-mip fallback frosted shader exhibited horizontal stripe banding");
            } catch (...) {
                srv->Release();
                tex->Release();
                throw;
            }
            srv->Release();
            tex->Release();
        }

        // 3. Large color block step-edge preservation (680x588 mipmapped vertical split in Dark Mode):
        //    Verifies far-field plateaus (>= 50 DIP from seam) retain >= 95% of their steady-state color delta
        //    and the 10%-90% transition width across x = 340 lies strictly inside [14, 52] px.
        {
            constexpr int kSplitSeamX = 340;
            constexpr int kSplitCenterRowY = 294;
            constexpr std::uint32_t kSplitLeftHex = 0x181C19u;
            constexpr std::uint32_t kSplitRightHex = 0xE09050u;
            constexpr int kSplitSteadyLeftStartX = 100;
            constexpr int kSplitSteadyLeftEndX = 180;
            constexpr int kSplitSteadyRightStartX = 500;
            constexpr int kSplitSteadyRightEndX = 580;
            constexpr int kSplitFarFieldLeftStartX = 280;
            constexpr int kSplitFarFieldLeftEndX = 290;
            constexpr int kSplitFarFieldRightStartX = 390;
            constexpr int kSplitFarFieldRightEndX = 400;
            constexpr int kSplitTransitionScanStartX = 200;
            constexpr int kSplitTransitionScanEndX = 480;
            constexpr double kSplitMinSteadyDeltaNorm = 0.08;
            constexpr double kSplitMinPlateauRetention = 0.95;
            constexpr double kSplitLowTransitionThreshold = 0.10;
            constexpr double kSplitHighTransitionThreshold = 0.90;
            constexpr int kSplitMinTransitionWidthPx = 14;
            constexpr int kSplitMaxTransitionWidthPx = 52;

            const Rgb8 leftRgb = Rgb8::fromHex(kSplitLeftHex);
            const Rgb8 rightRgb = Rgb8::fromHex(kSplitRightHex);
            std::vector<std::uint8_t> splitBg(
                static_cast<std::size_t>(kTestWidth) * static_cast<std::size_t>(kTestHeight) * kBgraBytesPerPixel,
                kOpaqueAlphaByte);
            for (int y = 0; y < kTestHeight; ++y) {
                for (int x = 0; x < kTestWidth; ++x) {
                    const Rgb8 c = (x < kSplitSeamX) ? leftRgb : rightRgb;
                    const std::size_t idx =
                        (static_cast<std::size_t>(y) * static_cast<std::size_t>(kTestWidth)
                         + static_cast<std::size_t>(x)) * kBgraBytesPerPixel;
                    splitBg[idx + 0] = c.b;
                    splitBg[idx + 1] = c.g;
                    splitBg[idx + 2] = c.r;
                    splitBg[idx + 3] = kOpaqueAlphaByte;
                }
            }

            ID3D11Texture2D* tex = nullptr;
            ID3D11ShaderResourceView* srv = nullptr;
            D3D11_TEXTURE2D_DESC td{};
            td.Width = static_cast<UINT>(kTestWidth);
            td.Height = static_cast<UINT>(kTestHeight);
            td.MipLevels = 0;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
            expect(SUCCEEDED(dev->CreateTexture2D(&td, nullptr, &tex))
                   && SUCCEEDED(dev->CreateShaderResourceView(tex, nullptr, &srv)),
                   "Split-edge mipmap test texture creation failed");
            ctx->UpdateSubresource(tex, 0, nullptr, splitBg.data(),
                                   static_cast<UINT>(static_cast<std::size_t>(kTestWidth) * kBgraBytesPerPixel), 0);
            ctx->GenerateMips(srv);

            std::vector<std::uint8_t> frame;
            try {
                renderWithSrv(slabCb, srv, frame);
            } catch (...) {
                srv->Release();
                tex->Release();
                throw;
            }
            srv->Release();
            tex->Release();

            struct RgbD {
                double r = 0.0;
                double g = 0.0;
                double b = 0.0;
            };
            const auto sampleRowRgb = [&](int x) -> RgbD {
                const std::size_t idx =
                    (static_cast<std::size_t>(kSplitCenterRowY) * static_cast<std::size_t>(kTestWidth)
                     + static_cast<std::size_t>(x)) * kBgraBytesPerPixel;
                return {
                    static_cast<double>(frame[idx + 2]) / static_cast<double>(kChannelMax),
                    static_cast<double>(frame[idx + 1]) / static_cast<double>(kChannelMax),
                    static_cast<double>(frame[idx + 0]) / static_cast<double>(kChannelMax)
                };
            };
            const auto meanRowRgb = [&](int xStart, int xEndInclusive) -> RgbD {
                RgbD acc{};
                const int count = xEndInclusive - xStart + 1;
                expect(count > 0, "Invalid row range in split-edge test");
                for (int x = xStart; x <= xEndInclusive; ++x) {
                    const RgbD px = sampleRowRgb(x);
                    acc.r += px.r;
                    acc.g += px.g;
                    acc.b += px.b;
                }
                const double invCount = 1.0 / static_cast<double>(count);
                return {acc.r * invCount, acc.g * invCount, acc.b * invCount};
            };

            const RgbD steadyLeft = meanRowRgb(kSplitSteadyLeftStartX, kSplitSteadyLeftEndX);
            const RgbD steadyRight = meanRowRgb(kSplitSteadyRightStartX, kSplitSteadyRightEndX);
            const RgbD diff{
                steadyRight.r - steadyLeft.r,
                steadyRight.g - steadyLeft.g,
                steadyRight.b - steadyLeft.b
            };
            const double diffNormSq = diff.r * diff.r + diff.g * diff.g + diff.b * diff.b;
            expect(std::sqrt(diffNormSq) >= kSplitMinSteadyDeltaNorm,
                   "Split-edge steady-state color delta between #181C19 and #E09050 is unexpectedly collapsed");

            const auto normalizedProgress = [&](const RgbD& c) -> double {
                return ((c.r - steadyLeft.r) * diff.r
                      + (c.g - steadyLeft.g) * diff.g
                      + (c.b - steadyLeft.b) * diff.b) / diffNormSq;
            };

            const RgbD farFieldLeft = meanRowRgb(kSplitFarFieldLeftStartX, kSplitFarFieldLeftEndX);
            const RgbD farFieldRight = meanRowRgb(kSplitFarFieldRightStartX, kSplitFarFieldRightEndX);
            const double retainedFraction =
                normalizedProgress(farFieldRight) - normalizedProgress(farFieldLeft);
            expect(retainedFraction >= kSplitMinPlateauRetention,
                   "Far-field plateaus (>= 50 DIP from split seam) retained less than 95% of steady-state color delta");

            int x10 = -1;
            int x90 = -1;
            for (int x = kSplitTransitionScanStartX; x <= kSplitTransitionScanEndX; ++x) {
                const double t = normalizedProgress(sampleRowRgb(x));
                if (x10 < 0 && t >= kSplitLowTransitionThreshold) {
                    x10 = x;
                }
                if (x90 < 0 && t >= kSplitHighTransitionThreshold) {
                    x90 = x;
                }
            }
            expect(x10 > kSplitFarFieldLeftEndX && x90 > x10 && x90 < kSplitFarFieldRightStartX,
                   "Split-edge 10%-90% transition crossings must sit cleanly inside the seam band");
            const int transitionWidthPx = x90 - x10;
            expect(transitionWidthPx >= kSplitMinTransitionWidthPx
                   && transitionWidthPx <= kSplitMaxTransitionWidthPx,
                   "Split-edge 10%-90% transition width fell outside [14, 52] px");
        }
    } catch (...) {
        cleanupBase();
        throw;
    }
    cleanupBase();
}

void testRenderedShaderFrostedTranslucencyAndParity() {
    // Verify via WARP D3D11 against the ACTUAL precompiled HLSL pixel shader:
    // 1. 376-unique-color + adversarial WARP contrast sweep across slab, hovered summary card,
    //    stacked hovered summary card + nested idle duration pill, and 3-layer Settings shortcut stack.
    // 2. WinRT (hasBg=false, winRtGuarded=true over applyFrostedBackdropTransfer) <-> Capture (hasBg=true)
    //    pixel-for-pixel brightness parity (<= 2/255 max RGB delta across entire slab interior)
    //    plus output alpha translucency (<= 0.30 guarded) and fail-closed unguarded safety (>= 0.60).
    // 3. Per-theme & per-layer differential pixel response over dual solid backdrops.
    constexpr int kTestWidth = 680;
    constexpr int kTestHeight = 588;
    constexpr float kDefaultDpiScale = 1.0f;
    constexpr float kFullUvScale = 1.0f;
    constexpr float kChannelMax = 255.0f;
    constexpr float kPixelCenterOffset = 0.5f;
    constexpr float kSummaryCardRadiusDip = 26.0f;
    constexpr float kSummaryPadXDip = 26.0f;
    constexpr float kSummaryPadTopDip = 22.0f;
    constexpr float kDurationPillWidthDip = 134.0f;
    constexpr float kDurationPillTopOffsetDip = 1.0f;
    constexpr float kDurationPillBottomOffsetDip = 23.0f;
    constexpr float kDurationPillRadiusDip = 11.0f;
    constexpr float kSettingsCardRadiusDip = 16.0f;
    constexpr float kSettingsPillRadiusDip = 10.0f;
    constexpr float kSlabInteriorInsetDip = 4.0f;
    constexpr int kRegionInsetPx = 4;
    constexpr int kCardInteriorInsetPx = 28;
    constexpr int kCardBelowPillGapPx = 12;
    constexpr int kPillInteriorInsetPx = 4;
    constexpr int kWellInteriorInsetPx = 6;
    constexpr int kSweepPatchMaxWidthPx = 16;
    constexpr int kSweepPatchMaxHeightPx = 16;
    constexpr double kMinDarkPrimaryContrast = 5.0;
    constexpr double kMinLightPrimaryContrast = 7.0;
    constexpr double kMinSecondaryContrast = 4.5;
    constexpr float kMaxParityChannelDelta = 2.0f / kChannelMax;
    constexpr float kMaxGuardedSlabOutputAlpha = 0.30f;
    constexpr float kMinFailClosedSlabOutputAlpha = 0.60f;
    constexpr double kMinDarkSlabDiffResponse = 0.45;
    constexpr double kMinDarkSummaryCardDiffResponse = 0.42;
    constexpr double kMinLightSlabDiffResponse = 0.36;
    constexpr double kMinLightSummaryCardDiffResponse = 0.29;
    constexpr double kRgbChannelCount = 3.0;

    constexpr std::uint32_t kBlackHex = 0x000000u;
    constexpr std::uint32_t kRedHex = 0xFF0000u;
    constexpr std::uint32_t kGreenHex = 0x00FF00u;
    constexpr std::uint32_t kBlueHex = 0x0000FFu;
    constexpr std::uint32_t kYellowHex = 0xFFFF00u;
    constexpr std::uint32_t kCyanHex = 0x00FFFFu;
    constexpr std::uint32_t kMagentaHex = 0xFF00FFu;
    constexpr std::uint32_t kWhiteHex = 0xFFFFFFu;
    constexpr std::uint32_t kDarkGrayHex = 0x404040u;
    constexpr std::uint32_t kMidGrayHex = 0x808080u;
    constexpr std::uint32_t kDeepPineHex = 0x181C19u;
    constexpr std::uint32_t kDustyRoseHex = 0xA0838Cu;
    constexpr std::uint32_t kCobaltBlueHex = 0x3C82D2u;
    constexpr std::uint32_t kWarmGoldHex = 0xE5C530u;

    constexpr std::uint32_t kAdversarialHexes[] = {
        kBlackHex, kRedHex, kGreenHex, kBlueHex, kYellowHex, kCyanHex, kMagentaHex, kWhiteHex,
        kDarkGrayHex, kMidGrayHex, kDeepPineHex, kDustyRoseHex, kCobaltBlueHex, kWarmGoldHex
    };
    constexpr std::uint32_t kParityHexes[] = {
        kBlackHex, kDarkGrayHex, kBlueHex, kGreenHex, kYellowHex, kDustyRoseHex, kWhiteHex
    };

    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0};
    expect(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                       levels, 1, D3D11_SDK_VERSION, &dev, nullptr, &ctx)) && dev && ctx,
           "WARP D3D11 device creation failed for frosted translucency/parity test");

    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11SamplerState* samp = nullptr;
    ID3D11BlendState* blend = nullptr;
    ID3D11RasterizerState* scissorRs = nullptr;
    ID3D11Texture2D* rtTex = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11Texture2D* staging = nullptr;
    ID3D11Buffer* dynCb = nullptr;
    ID3D11Texture2D* dynBgTex = nullptr;
    ID3D11ShaderResourceView* dynBgSrv = nullptr;

    const auto cleanup = [&]() {
        if (dynBgSrv) dynBgSrv->Release();
        if (dynBgTex) dynBgTex->Release();
        if (dynCb) dynCb->Release();
        if (staging) staging->Release();
        if (rtv) rtv->Release();
        if (rtTex) rtTex->Release();
        if (scissorRs) scissorRs->Release();
        if (blend) blend->Release();
        if (samp) samp->Release();
        if (ps) ps->Release();
        if (vs) vs->Release();
        if (ctx) ctx->Release();
        if (dev) dev->Release();
    };

    try {
        expect(SUCCEEDED(dev->CreateVertexShader(kLiquidGlassVSBytecode, sizeof(kLiquidGlassVSBytecode), nullptr, &vs))
               && SUCCEEDED(dev->CreatePixelShader(kLiquidGlassPSBytecode, sizeof(kLiquidGlassPSBytecode), nullptr, &ps)),
               "Precompiled HLSL shader creation failed for frosted translucency/parity test");

        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        expect(SUCCEEDED(dev->CreateSamplerState(&sd, &samp)), "Sampler creation failed");

        D3D11_BLEND_DESC bd{};
        bd.RenderTarget[0].BlendEnable = FALSE;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        expect(SUCCEEDED(dev->CreateBlendState(&bd, &blend)), "BlendState creation failed");

        D3D11_RASTERIZER_DESC rsd{};
        rsd.FillMode = D3D11_FILL_SOLID;
        rsd.CullMode = D3D11_CULL_NONE;
        rsd.DepthClipEnable = TRUE;
        rsd.ScissorEnable = TRUE;
        expect(SUCCEEDED(dev->CreateRasterizerState(&rsd, &scissorRs)), "Scissor RasterizerState creation failed");

        D3D11_TEXTURE2D_DESC rtd{};
        rtd.Width = static_cast<UINT>(kTestWidth);
        rtd.Height = static_cast<UINT>(kTestHeight);
        rtd.MipLevels = 1;
        rtd.ArraySize = 1;
        rtd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        rtd.SampleDesc.Count = 1;
        rtd.Usage = D3D11_USAGE_DEFAULT;
        rtd.BindFlags = D3D11_BIND_RENDER_TARGET;
        expect(SUCCEEDED(dev->CreateTexture2D(&rtd, nullptr, &rtTex))
               && SUCCEEDED(dev->CreateRenderTargetView(rtTex, nullptr, &rtv)),
               "Render target creation failed");

        D3D11_TEXTURE2D_DESC stdDesc = rtd;
        stdDesc.Usage = D3D11_USAGE_STAGING;
        stdDesc.BindFlags = 0;
        stdDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        expect(SUCCEEDED(dev->CreateTexture2D(&stdDesc, nullptr, &staging)), "Staging texture creation failed");

        D3D11_BUFFER_DESC cbd{};
        cbd.ByteWidth = static_cast<UINT>((sizeof(LiquidGlassCB) + 15u) & ~15u);
        cbd.Usage = D3D11_USAGE_DYNAMIC;
        cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        expect(SUCCEEDED(dev->CreateBuffer(&cbd, nullptr, &dynCb)), "Dynamic CB creation failed");

        D3D11_TEXTURE2D_DESC bgDesc{};
        bgDesc.Width = 1;
        bgDesc.Height = 1;
        bgDesc.MipLevels = 1;
        bgDesc.ArraySize = 1;
        bgDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        bgDesc.SampleDesc.Count = 1;
        bgDesc.Usage = D3D11_USAGE_DYNAMIC;
        bgDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        bgDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        expect(SUCCEEDED(dev->CreateTexture2D(&bgDesc, nullptr, &dynBgTex))
               && SUCCEEDED(dev->CreateShaderResourceView(dynBgTex, nullptr, &dynBgSrv)),
               "Dynamic 1x1 backdrop texture creation failed");

        constexpr float kClearZero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        const D3D11_VIEWPORT fullVp{
            0.0f, 0.0f, static_cast<float>(kTestWidth), static_cast<float>(kTestHeight), 0.0f, 1.0f
        };
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ctx->OMSetBlendState(blend, kClearZero, 0xFFFFFFFFu);
        ctx->RSSetViewports(1, &fullVp);
        ctx->RSSetState(scissorRs);
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(vs, nullptr, 0);
        ctx->PSSetShader(ps, nullptr, 0);
        ctx->PSSetConstantBuffers(0, 1, &dynCb);
        ctx->PSSetSamplers(0, 1, &samp);

        struct PixelRect {
            int left = 0;
            int top = 0;
            int right = 0;
            int bottom = 0;

            [[nodiscard]] int width() const noexcept { return right - left; }
            [[nodiscard]] int height() const noexcept { return bottom - top; }
        };

        const auto makeInsetPixelRect = [&](const DipRect& r, int insetPx) -> PixelRect {
            PixelRect out{
                std::max(0, static_cast<int>(std::ceil(r.left)) + insetPx),
                std::max(0, static_cast<int>(std::ceil(r.top)) + insetPx),
                std::min(kTestWidth, static_cast<int>(std::floor(r.right)) - insetPx),
                std::min(kTestHeight, static_cast<int>(std::floor(r.bottom)) - insetPx)
            };
            expect(out.width() > 0 && out.height() > 0, "Inset pixel rect is empty");
            return out;
        };

        const auto centeredSubRect = [](const PixelRect& full, int maxW, int maxH) -> PixelRect {
            const int w = std::min(full.width(), maxW);
            const int h = std::min(full.height(), maxH);
            const int x0 = full.left + (full.width() - w) / 2;
            const int y0 = full.top + (full.height() - h) / 2;
            PixelRect out{x0, y0, x0 + w, y0 + h};
            expect(out.width() > 0 && out.height() > 0, "Centered sub-rect is empty");
            return out;
        };

        const auto uploadUniformBackdrop = [&](Rgb8 color) {
            D3D11_MAPPED_SUBRESOURCE bgMap{};
            expect(SUCCEEDED(ctx->Map(dynBgTex, 0, D3D11_MAP_WRITE_DISCARD, 0, &bgMap)),
                   "Dynamic backdrop map failed");
            const std::uint32_t bgra = color.packedBgraOpaque();
            std::memcpy(bgMap.pData, &bgra, sizeof(bgra));
            ctx->Unmap(dynBgTex, 0);
        };

        const auto uploadCb = [&](const LiquidGlassCB& data) {
            D3D11_MAPPED_SUBRESOURCE cbMap{};
            expect(SUCCEEDED(ctx->Map(dynCb, 0, D3D11_MAP_WRITE_DISCARD, 0, &cbMap)),
                   "Dynamic CB map failed");
            std::memcpy(cbMap.pData, &data, sizeof(data));
            ctx->Unmap(dynCb, 0);
        };

        const auto renderPatch = [&](const LiquidGlassCB& data, bool bindBg, const PixelRect& rect,
                                     std::vector<std::uint8_t>& outPatchBgra) {
            uploadCb(data);
            ID3D11ShaderResourceView* srv = bindBg ? dynBgSrv : nullptr;
            ctx->PSSetShaderResources(0, 1, &srv);
            const D3D11_RECT scissor{rect.left, rect.top, rect.right, rect.bottom};
            ctx->RSSetScissorRects(1, &scissor);
            ctx->Draw(3, 0);
            ID3D11ShaderResourceView* nullSrv = nullptr;
            ctx->PSSetShaderResources(0, 1, &nullSrv);

            const D3D11_BOX srcBox{
                static_cast<UINT>(rect.left), static_cast<UINT>(rect.top), 0u,
                static_cast<UINT>(rect.right), static_cast<UINT>(rect.bottom), 1u
            };
            ctx->CopySubresourceRegion(staging, 0, 0u, 0u, 0u, rtTex, 0, &srcBox);

            D3D11_MAPPED_SUBRESOURCE map{};
            expect(SUCCEEDED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &map)), "Staging map failed");
            const int w = rect.width();
            const int h = rect.height();
            const std::size_t rowBytes = static_cast<std::size_t>(w) * kBgraBytesPerPixel;
            outPatchBgra.resize(static_cast<std::size_t>(h) * rowBytes);
            const auto* base = static_cast<const std::uint8_t*>(map.pData);
            for (int y = 0; y < h; ++y) {
                std::memcpy(&outPatchBgra[static_cast<std::size_t>(y) * rowBytes],
                            base + static_cast<std::size_t>(y) * map.RowPitch,
                            rowBytes);
            }
            ctx->Unmap(staging, 0);
        };

        const auto makeBaseCb = [&](const GlassLayout& layout, bool isDark, bool hasBg, bool winRtGuarded) {
            LiquidGlassCB cb{};
            cb.windowMetrics[0] = static_cast<float>(kTestWidth);
            cb.windowMetrics[1] = static_cast<float>(kTestHeight);
            cb.windowMetrics[2] = kDefaultDpiScale;
            cb.backdropUV[2] = kFullUvScale;
            cb.backdropUV[3] = kFullUvScale;
            cb.slabRect[0] = layout.slabRect.left;
            cb.slabRect[1] = layout.slabRect.top;
            cb.slabRect[2] = layout.slabRect.right;
            cb.slabRect[3] = layout.slabRect.bottom;
            cb.slabParams[0] = layout.slabRadius;
            cb.slabParams[1] = isDark ? 1.0f : 0.0f;
            cb.slabParams[2] = hasBg ? 1.0f : 0.0f;
            cb.slabParams[3] = winRtGuarded ? 1.0f : 0.0f;
            return cb;
        };

        const auto layoutReady = GlassLayout::compute(
            static_cast<float>(kTestWidth), static_cast<float>(kTestHeight),
            Phase::ready, LockTargets::both(), AppPage::main, false, true);
        const auto layoutSettings = GlassLayout::compute(
            static_cast<float>(kTestWidth), static_cast<float>(kTestHeight),
            Phase::ready, LockTargets::both(), AppPage::settings, true, true);

        const DipRect durPillRect{
            layoutReady.lockSummaryRect.right - kSummaryPadXDip - kDurationPillWidthDip,
            layoutReady.lockSummaryRect.top + kSummaryPadTopDip + kDurationPillTopOffsetDip,
            layoutReady.lockSummaryRect.right - kSummaryPadXDip,
            layoutReady.lockSummaryRect.top + kSummaryPadTopDip + kDurationPillBottomOffsetDip
        };
        const DipRect summaryCardBodyRect{
            layoutReady.lockSummaryRect.left + static_cast<float>(kCardInteriorInsetPx),
            durPillRect.bottom + static_cast<float>(kCardBelowPillGapPx),
            layoutReady.lockSummaryRect.right - static_cast<float>(kCardInteriorInsetPx),
            layoutReady.lockSummaryRect.bottom - static_cast<float>(kCardInteriorInsetPx)
        };

        const PixelRect fullFrameRect{0, 0, kTestWidth, kTestHeight};
        const PixelRect slabPatchFull = makeInsetPixelRect(layoutReady.statusStripRect, kRegionInsetPx);
        const PixelRect cardPatchFull = makeInsetPixelRect(summaryCardBodyRect, 0);
        const PixelRect durPillPatchFull = makeInsetPixelRect(durPillRect, kPillInteriorInsetPx);
        const PixelRect settingsWellPatchFull = makeInsetPixelRect(layoutSettings.shortcutWellRect, kWellInteriorInsetPx);

        const PixelRect slabPatchSweep = centeredSubRect(slabPatchFull, kSweepPatchMaxWidthPx, kSweepPatchMaxHeightPx);
        const PixelRect cardPatchSweep = centeredSubRect(cardPatchFull, kSweepPatchMaxWidthPx, kSweepPatchMaxHeightPx);
        const PixelRect durPillPatchSweep = centeredSubRect(durPillPatchFull, kSweepPatchMaxWidthPx, kSweepPatchMaxHeightPx);
        const PixelRect settingsWellPatchSweep =
            centeredSubRect(settingsWellPatchFull, kSweepPatchMaxWidthPx, kSweepPatchMaxHeightPx);

        const auto checkOpaquePatchContrast = [&](const std::vector<std::uint8_t>& patch,
                                                  const PixelRect& rect,
                                                  ColorRgba fg,
                                                  double minRatio,
                                                  const char* errMsg,
                                                  const ColorRgba* topOverlay = nullptr) {
            const std::size_t pixelCount = static_cast<std::size_t>(rect.width()) * static_cast<std::size_t>(rect.height());
            expect(patch.size() == pixelCount * kBgraBytesPerPixel && pixelCount > 0u,
                   "Unexpected WARP patch buffer size");
            for (std::size_t i = 0; i < pixelCount; ++i) {
                const std::uint8_t* px = &patch[i * kBgraBytesPerPixel];
                expect(px[3] == kOpaqueAlphaByte,
                       "Capture-backdrop WARP slab interior pixel must output full alpha == 255");
                ColorRgba surface{
                    static_cast<float>(px[2]) / kChannelMax,
                    static_cast<float>(px[1]) / kChannelMax,
                    static_cast<float>(px[0]) / kChannelMax,
                    1.0f
                };
                if (topOverlay != nullptr) {
                    surface = compositeOver(*topOverlay, surface);
                }
                expect(contrastRatio(fg, surface) >= minRatio, errMsg);
            }
        };

        // 1. 376-unique-color + adversarial WARP contrast sweep (hasBg = true)
        const ColorSweepResult sweep = buildExhaustiveColorSweep();
        std::vector<Rgb8> sweepColors = sweep.uniqueColors;
        std::vector<std::uint32_t> adversarialSet;
        for (std::uint32_t hex : kAdversarialHexes) {
            adversarialSet.push_back(hex);
            const Rgb8 adv = Rgb8::fromHex(hex);
            const auto it = std::find_if(sweepColors.begin(), sweepColors.end(),
                                         [&](const Rgb8& c) { return c.packedRgb() == adv.packedRgb(); });
            if (it == sweepColors.end()) {
                sweepColors.push_back(adv);
            }
        }

        std::vector<std::uint8_t> patchBuf;
        for (bool isDark : {true, false}) {
            const auto pal = GlassPalette::make(isDark, true, false, true);
            const double minPrimary = isDark ? kMinDarkPrimaryContrast : kMinLightPrimaryContrast;

            LiquidGlassCB cbReady = makeBaseCb(layoutReady, isDark, true, false);
            cbReady.glassCards[0][0] = layoutReady.lockSummaryRect.left;
            cbReady.glassCards[0][1] = layoutReady.lockSummaryRect.top;
            cbReady.glassCards[0][2] = layoutReady.lockSummaryRect.right;
            cbReady.glassCards[0][3] = layoutReady.lockSummaryRect.bottom;
            cbReady.glassCardMeta[0][0] = kSummaryCardRadiusDip;
            cbReady.glassCardMeta[0][1] = 1.0f; // hovered
            cbReady.glassCardMeta[0][2] = 0.0f; // not pressed
            cbReady.glassCardMeta[0][3] = 1.0f; // accent
            cbReady.extraPills[0][0] = durPillRect.left;
            cbReady.extraPills[0][1] = durPillRect.top;
            cbReady.extraPills[0][2] = durPillRect.right;
            cbReady.extraPills[0][3] = durPillRect.bottom;
            cbReady.extraPillMeta[0][0] = kDurationPillRadiusDip;
            cbReady.extraPillMeta[0][1] = 0.0f; // idle
            cbReady.extraPillMeta[0][2] = 0.0f;
            cbReady.extraPillMeta[0][3] = 0.0f;

            LiquidGlassCB cbSettings = makeBaseCb(layoutSettings, isDark, true, false);
            cbSettings.glassCards[1][0] = layoutSettings.shortcutCardRect.left;
            cbSettings.glassCards[1][1] = layoutSettings.shortcutCardRect.top;
            cbSettings.glassCards[1][2] = layoutSettings.shortcutCardRect.right;
            cbSettings.glassCards[1][3] = layoutSettings.shortcutCardRect.bottom;
            cbSettings.glassCardMeta[1][0] = kSettingsCardRadiusDip;
            cbSettings.glassCardMeta[1][1] = 0.0f; // idle card
            cbSettings.glassCardMeta[1][2] = 0.0f;
            cbSettings.glassCardMeta[1][3] = 0.0f;
            cbSettings.extraPills[0][0] = layoutSettings.shortcutWellRect.left;
            cbSettings.extraPills[0][1] = layoutSettings.shortcutWellRect.top;
            cbSettings.extraPills[0][2] = layoutSettings.shortcutWellRect.right;
            cbSettings.extraPills[0][3] = layoutSettings.shortcutWellRect.bottom;
            cbSettings.extraPillMeta[0][0] = kSettingsPillRadiusDip;
            cbSettings.extraPillMeta[0][1] = 1.0f; // hovered shortcut well
            cbSettings.extraPillMeta[0][2] = 0.0f;
            cbSettings.extraPillMeta[0][3] = 0.0f;

            for (const Rgb8& bg : sweepColors) {
                uploadUniformBackdrop(bg);
                const bool useFullFootprint =
                    std::find(adversarialSet.begin(), adversarialSet.end(), bg.packedRgb()) != adversarialSet.end();
                const PixelRect& slabRect = useFullFootprint ? slabPatchFull : slabPatchSweep;
                const PixelRect& cardRect = useFullFootprint ? cardPatchFull : cardPatchSweep;
                const PixelRect& pillRect = useFullFootprint ? durPillPatchFull : durPillPatchSweep;
                const PixelRect& wellRect = useFullFootprint ? settingsWellPatchFull : settingsWellPatchSweep;

                renderPatch(cbReady, true, slabRect, patchBuf);
                checkOpaquePatchContrast(
                    patchBuf, slabRect, pal.textPrimary, minPrimary,
                    isDark ? "WARP Dark slab primary contrast fell below 5.0:1"
                           : "WARP Light slab primary contrast fell below 7.0:1");
                checkOpaquePatchContrast(
                    patchBuf, slabRect, pal.textSecondary, kMinSecondaryContrast,
                    isDark ? "WARP Dark slab secondary contrast fell below 4.5:1"
                           : "WARP Light slab secondary contrast fell below 4.5:1");

                renderPatch(cbReady, true, cardRect, patchBuf);
                checkOpaquePatchContrast(
                    patchBuf, cardRect, pal.textPrimary, minPrimary,
                    isDark ? "WARP Dark hovered summary card primary contrast fell below 5.0:1"
                           : "WARP Light hovered summary card primary contrast fell below 7.0:1");
                checkOpaquePatchContrast(
                    patchBuf, cardRect, pal.textSecondary, kMinSecondaryContrast,
                    isDark ? "WARP Dark hovered summary card secondary contrast fell below 4.5:1"
                           : "WARP Light hovered summary card secondary contrast fell below 4.5:1");

                renderPatch(cbReady, true, pillRect, patchBuf);
                checkOpaquePatchContrast(
                    patchBuf, pillRect, pal.textPrimary, minPrimary,
                    isDark ? "WARP Dark stacked hovered card + idle duration pill primary contrast fell below 5.0:1"
                           : "WARP Light stacked hovered card + idle duration pill primary contrast fell below 7.0:1");
                checkOpaquePatchContrast(
                    patchBuf, pillRect, pal.textSecondary, kMinSecondaryContrast,
                    isDark ? "WARP Dark stacked hovered card + idle duration pill secondary contrast fell below 4.5:1"
                           : "WARP Light stacked hovered card + idle duration pill secondary contrast fell below 4.5:1");

                renderPatch(cbSettings, true, wellRect, patchBuf);
                checkOpaquePatchContrast(
                    patchBuf, wellRect, pal.textPrimary, minPrimary,
                    isDark ? "WARP Dark 3-layer Settings shortcut stack primary contrast fell below 5.0:1"
                           : "WARP Light 3-layer Settings shortcut stack primary contrast fell below 7.0:1",
                    &pal.keycapFill);
            }
        }

        // 2. WinRT <-> Capture brightness parity & output alpha bounds across entire slab interior
        std::vector<std::uint8_t> guardedFrame;
        std::vector<std::uint8_t> failClosedFrame;
        std::vector<std::uint8_t> captureFrame;
        const ColorRgba rawExtremes[] = {
            Rgb8::fromHex(kBlackHex).toColorRgba(),
            Rgb8::fromHex(kWhiteHex).toColorRgba()
        };

        for (bool isDark : {true, false}) {
            const auto fallbackPal = GlassPalette::make(isDark, true, false, false);
            const double minPrimary = isDark ? kMinDarkPrimaryContrast : kMinLightPrimaryContrast;

            const LiquidGlassCB cbGuarded = makeBaseCb(layoutReady, isDark, false, true);
            const LiquidGlassCB cbFailClosed = makeBaseCb(layoutReady, isDark, false, false);
            const LiquidGlassCB cbCapture = makeBaseCb(layoutReady, isDark, true, false);

            renderPatch(cbGuarded, false, fullFrameRect, guardedFrame);
            renderPatch(cbFailClosed, false, fullFrameRect, failClosedFrame);

            // Check output alpha bounds and fail-closed direct contrast across entire slab interior.
            // Note: Live production WinRT effect graph (OpticsFxNode) parity vs WARP is verified
            // in GlassRendererGdiRetirement (gdi_retirement_tests.cpp).
            std::size_t interiorPixelCount = 0;
            bool hasWorstFailClosedPixel = false;
            double worstPrimaryContrast = 0.0;
            float worstFailR = 0.0f;
            float worstFailG = 0.0f;
            float worstFailB = 0.0f;
            float worstFailA = 0.0f;
            for (int y = 0; y < kTestHeight; ++y) {
                const float py = static_cast<float>(y) + kPixelCenterOffset;
                for (int x = 0; x < kTestWidth; ++x) {
                    const float px = static_cast<float>(x) + kPixelCenterOffset;
                    if (sdRoundedBoxDip(px, py, layoutReady.slabRect, layoutReady.slabRadius) > -kSlabInteriorInsetDip) {
                        continue;
                    }
                    ++interiorPixelCount;
                    const std::size_t off =
                        (static_cast<std::size_t>(y) * static_cast<std::size_t>(kTestWidth)
                         + static_cast<std::size_t>(x)) * kBgraBytesPerPixel;
                    const float guardedA = static_cast<float>(guardedFrame[off + 3]) / kChannelMax;
                    expect(guardedA <= kMaxGuardedSlabOutputAlpha,
                           "WinRT guarded slab output alpha exceeded 0.30 (< 70% live backdrop pass-through)");

                    const float failClosedA = static_cast<float>(failClosedFrame[off + 3]) / kChannelMax;
                    expect(failClosedA >= kMinFailClosedSlabOutputAlpha,
                           "WinRT fail-closed unguarded slab output alpha fell below 0.60");
                    const float failR = static_cast<float>(failClosedFrame[off + 2]) / kChannelMax;
                    const float failG = static_cast<float>(failClosedFrame[off + 1]) / kChannelMax;
                    const float failB = static_cast<float>(failClosedFrame[off + 0]) / kChannelMax;
                    const float invFailA = 1.0f - failClosedA;
                    for (const ColorRgba& rawBg : rawExtremes) {
                        const ColorRgba composited{
                            std::clamp(failR + invFailA * rawBg.r, 0.0f, 1.0f),
                            std::clamp(failG + invFailA * rawBg.g, 0.0f, 1.0f),
                            std::clamp(failB + invFailA * rawBg.b, 0.0f, 1.0f),
                            1.0f
                        };
                        const double primaryRatio = contrastRatio(fallbackPal.textPrimary, composited);
                        expect(primaryRatio >= minPrimary,
                               isDark ? "Fail-closed WARP Dark slab contrast over raw white/black fell below 5.0:1"
                                      : "Fail-closed WARP Light slab contrast over raw white/black fell below 7.0:1");
                        if (!hasWorstFailClosedPixel || primaryRatio < worstPrimaryContrast) {
                            hasWorstFailClosedPixel = true;
                            worstPrimaryContrast = primaryRatio;
                            worstFailR = failR;
                            worstFailG = failG;
                            worstFailB = failB;
                            worstFailA = failClosedA;
                        }
                    }
                }
            }
            expect(interiorPixelCount > 0u && hasWorstFailClosedPixel,
                   "Slab interior pixel scan found zero pixels");

            // Full 376-unique-color sweep against the worst-case fail-closed slab interior pixel
            // (verifying both primary and secondary contrast without textBackplate).
            const float invWorstFailA = 1.0f - worstFailA;
            for (const Rgb8& sample : sweep.uniqueColors) {
                const ColorRgba rawBg = sample.toColorRgba();
                const ColorRgba composited{
                    std::clamp(worstFailR + invWorstFailA * rawBg.r, 0.0f, 1.0f),
                    std::clamp(worstFailG + invWorstFailA * rawBg.g, 0.0f, 1.0f),
                    std::clamp(worstFailB + invWorstFailA * rawBg.b, 0.0f, 1.0f),
                    1.0f
                };
                expect(contrastRatio(fallbackPal.textPrimary, composited) >= minPrimary,
                       isDark ? "Fail-closed WARP Dark worst-case slab primary contrast fell below 5.0:1 in 376-color sweep"
                              : "Fail-closed WARP Light worst-case slab primary contrast fell below 7.0:1 in 376-color sweep");
                expect(contrastRatio(fallbackPal.textSecondary, composited) >= kMinSecondaryContrast,
                       isDark ? "Fail-closed WARP Dark worst-case slab secondary contrast fell below 4.5:1 in 376-color sweep"
                              : "Fail-closed WARP Light worst-case slab secondary contrast fell below 4.5:1 in 376-color sweep");
            }

            // Pixel-for-pixel WinRT <-> Capture parity across entire slab interior
            for (std::uint32_t hex : kParityHexes) {
                const Rgb8 bg = Rgb8::fromHex(hex);
                const ColorRgba transferred = applyFrostedBackdropTransfer(bg.toColorRgba(), isDark);
                uploadUniformBackdrop(bg);
                renderPatch(cbCapture, true, fullFrameRect, captureFrame);

                float maxChannelDelta = 0.0f;
                for (int y = 0; y < kTestHeight; ++y) {
                    const float py = static_cast<float>(y) + kPixelCenterOffset;
                    for (int x = 0; x < kTestWidth; ++x) {
                        const float px = static_cast<float>(x) + kPixelCenterOffset;
                        if (sdRoundedBoxDip(px, py, layoutReady.slabRect, layoutReady.slabRadius) > -kSlabInteriorInsetDip) {
                            continue;
                        }
                        const std::size_t off =
                            (static_cast<std::size_t>(y) * static_cast<std::size_t>(kTestWidth)
                             + static_cast<std::size_t>(x)) * kBgraBytesPerPixel;
                        const float aG = static_cast<float>(guardedFrame[off + 3]) / kChannelMax;
                        const float invAG = 1.0f - aG;
                        const float rG = std::clamp(static_cast<float>(guardedFrame[off + 2]) / kChannelMax + invAG * transferred.r, 0.0f, 1.0f);
                        const float gG = std::clamp(static_cast<float>(guardedFrame[off + 1]) / kChannelMax + invAG * transferred.g, 0.0f, 1.0f);
                        const float bG = std::clamp(static_cast<float>(guardedFrame[off + 0]) / kChannelMax + invAG * transferred.b, 0.0f, 1.0f);

                        const float rC = static_cast<float>(captureFrame[off + 2]) / kChannelMax;
                        const float gC = static_cast<float>(captureFrame[off + 1]) / kChannelMax;
                        const float bC = static_cast<float>(captureFrame[off + 0]) / kChannelMax;

                        maxChannelDelta = std::max(maxChannelDelta, std::fabs(rC - rG));
                        maxChannelDelta = std::max(maxChannelDelta, std::fabs(gC - gG));
                        maxChannelDelta = std::max(maxChannelDelta, std::fabs(bC - bG));
                    }
                }
                expect(maxChannelDelta <= kMaxParityChannelDelta,
                       isDark ? "Dark WinRT <-> Capture slab interior parity exceeded 2/255"
                              : "Light WinRT <-> Capture slab interior parity exceeded 2/255");
            }
        }

        // 3. Per-theme & per-layer differential pixel response (same pixel region, dual solid backdrops)
        const auto meanPatchRgb = [&](const std::vector<std::uint8_t>& patch, const PixelRect& rect) -> double {
            const std::size_t count = static_cast<std::size_t>(rect.width()) * static_cast<std::size_t>(rect.height());
            expect(patch.size() == count * kBgraBytesPerPixel && count > 0u,
                   "Unexpected patch buffer size in differential response check");
            double sum = 0.0;
            for (std::size_t i = 0; i < count; ++i) {
                const std::uint8_t* px = &patch[i * kBgraBytesPerPixel];
                sum += (static_cast<double>(px[2]) + static_cast<double>(px[1]) + static_cast<double>(px[0]))
                     / (kRgbChannelCount * static_cast<double>(kChannelMax));
            }
            return sum / static_cast<double>(count);
        };

        struct DiffResponseCase {
            bool isDark;
            std::uint32_t bgLoHex;
            std::uint32_t bgHiHex;
            double minSlabResponse;
            double minCardResponse;
        };
        constexpr DiffResponseCase kDiffCases[] = {
            {true,  kBlackHex,   kDarkGrayHex, kMinDarkSlabDiffResponse,  kMinDarkSummaryCardDiffResponse},
            {false, kMidGrayHex, kWhiteHex,    kMinLightSlabDiffResponse, kMinLightSummaryCardDiffResponse}
        };

        std::vector<std::uint8_t> loPatch;
        std::vector<std::uint8_t> hiPatch;
        for (const auto& dc : kDiffCases) {
            LiquidGlassCB cbDiff = makeBaseCb(layoutReady, dc.isDark, true, false);
            cbDiff.glassCards[0][0] = layoutReady.lockSummaryRect.left;
            cbDiff.glassCards[0][1] = layoutReady.lockSummaryRect.top;
            cbDiff.glassCards[0][2] = layoutReady.lockSummaryRect.right;
            cbDiff.glassCards[0][3] = layoutReady.lockSummaryRect.bottom;
            cbDiff.glassCardMeta[0][0] = kSummaryCardRadiusDip;
            cbDiff.glassCardMeta[0][1] = 0.0f; // idle accent summary card
            cbDiff.glassCardMeta[0][2] = 0.0f;
            cbDiff.glassCardMeta[0][3] = 1.0f; // accent

            const Rgb8 loRgb = Rgb8::fromHex(dc.bgLoHex);
            const Rgb8 hiRgb = Rgb8::fromHex(dc.bgHiHex);
            const double deltaBg =
                static_cast<double>(static_cast<int>(hiRgb.r) - static_cast<int>(loRgb.r))
                / static_cast<double>(kChannelMax);
            expect(deltaBg > 0.0, "Differential response backdrop delta must be positive");

            uploadUniformBackdrop(loRgb);
            renderPatch(cbDiff, true, slabPatchFull, loPatch);
            const double slabLo = meanPatchRgb(loPatch, slabPatchFull);
            renderPatch(cbDiff, true, cardPatchFull, loPatch);
            const double cardLo = meanPatchRgb(loPatch, cardPatchFull);

            uploadUniformBackdrop(hiRgb);
            renderPatch(cbDiff, true, slabPatchFull, hiPatch);
            const double slabHi = meanPatchRgb(hiPatch, slabPatchFull);
            renderPatch(cbDiff, true, cardPatchFull, hiPatch);
            const double cardHi = meanPatchRgb(hiPatch, cardPatchFull);

            const double slabResponse = (slabHi - slabLo) / deltaBg;
            const double cardResponse = (cardHi - cardLo) / deltaBg;
            expect(slabResponse >= dc.minSlabResponse,
                   dc.isDark ? "Dark slab differential pixel response fell below 0.45"
                             : "Light slab differential pixel response fell below 0.36");
            expect(cardResponse >= dc.minCardResponse,
                   dc.isDark ? "Dark accent summary card differential pixel response fell below 0.42"
                             : "Light accent summary card differential pixel response fell below 0.29");
        }
    } catch (...) {
        cleanup();
        throw;
    }
    cleanup();
}

void testWindowPlacementAndVirtualDesktopHelpers() {
    // 1. Mixed-DPI multi-monitor transitions:
    //    Monitor 1 (1920x1040 @ 96 DPI) -> Monitor 2 (2560x1400 @ 144 DPI)
    //    -> Monitor 3 (1366x720 @ 192 DPI) -> back to Monitor 1 (1920x1040 @ 96 DPI)
    struct MonitorSpec {
        RECT work;
        int dpi;
    };
    const MonitorSpec monitors[] = {
        {RECT{0, 0, 1920, 1040}, 96},
        {RECT{1920, 0, 4480, 1400}, 144},
        {RECT{4480, 0, 5846, 720}, 192},
        {RECT{0, 0, 1920, 1040}, 96},
        {RECT{-1366, 0, 0, 720}, 144}
    };

    const auto rectInside = [](const RECT& inner, const RECT& outer) {
        return inner.left >= outer.left
            && inner.top >= outer.top
            && inner.right <= outer.right
            && inner.bottom <= outer.bottom
            && inner.right > inner.left
            && inner.bottom > inner.top;
    };

    expect(!shouldRecomputeForPostMoveDpi(96, 96), "Identical DPI must not trigger post-move recompute");
    expect(!shouldRecomputeForPostMoveDpi(144, 0), "Zero post-move DPI must not trigger recompute");
    expect(!shouldRecomputeForPostMoveDpi(144, -96), "Negative post-move DPI must not trigger recompute");
    expect(shouldRecomputeForPostMoveDpi(96, 144), "96->144 DPI change must trigger recompute");
    expect(shouldRecomputeForPostMoveDpi(144, 192), "144->192 DPI change must trigger recompute");
    expect(shouldRecomputeForPostMoveDpi(192, 96), "192->96 DPI change must trigger recompute");

    int currentDpi = monitors[0].dpi;
    for (std::size_t i = 0; i < std::size(monitors); ++i) {
        const auto& mon = monitors[i];
        const int workW = static_cast<int>(mon.work.right - mon.work.left);
        const int workH = static_cast<int>(mon.work.bottom - mon.work.top);

        // Simulate initial move using previous monitor's DPI, then post-move DPI sync
        if (i > 0) {
            const RECT initialMove = computeMonitorTargetRect(mon.work, currentDpi, nullptr, true);
            expect(rectInside(initialMove, mon.work), "Pre-DPI-sync placement must stay strictly inside rcWork");
            expect(shouldRecomputeForPostMoveDpi(currentDpi, mon.dpi) == (currentDpi != mon.dpi),
                   "Post-move DPI recompute predicate mismatch");
        }
        currentDpi = mon.dpi;

        const RECT centered = computeMonitorTargetRect(mon.work, mon.dpi, nullptr, true);
        expect(rectInside(centered, mon.work), "Centered monitor placement escaped rcWork");

        const DipSize expectedDip = GlassLayout::windowSizeForWorkArea(mon.work, mon.dpi);
        const int expectedW = std::min(workW, std::max(kMinimumWindowExtentPx, dipToPx(expectedDip.width, mon.dpi)));
        const int expectedH = std::min(workH, std::max(kMinimumWindowExtentPx, dipToPx(expectedDip.height, mon.dpi)));
        expect((centered.right - centered.left) == expectedW && (centered.bottom - centered.top) == expectedH,
               "Centered monitor placement width/height mismatch for target DPI");
        expect(centered.left == mon.work.left + (workW - expectedW) / 2
               && centered.top == mon.work.top + (workH - expectedH) / 2,
               "Centered monitor placement is not centered inside rcWork");

        // Clamping checks: far top-left, far bottom-right, and valid interior suggestion
        const RECT farTopLeft{mon.work.left - 500, mon.work.top - 400, mon.work.left - 100, mon.work.top - 100};
        const RECT clampedTL = computeMonitorTargetRect(mon.work, mon.dpi, &farTopLeft, false);
        expect(rectInside(clampedTL, mon.work)
               && clampedTL.left == mon.work.left && clampedTL.top == mon.work.top
               && (clampedTL.right - clampedTL.left) == expectedW
               && (clampedTL.bottom - clampedTL.top) == expectedH,
               "Top-left out-of-bounds suggestion failed to clamp cleanly");

        const RECT farBottomRight{mon.work.right + 500, mon.work.bottom + 400, mon.work.right + 900, mon.work.bottom + 800};
        const RECT clampedBR = computeMonitorTargetRect(mon.work, mon.dpi, &farBottomRight, false);
        expect(rectInside(clampedBR, mon.work)
               && clampedBR.right == mon.work.right && clampedBR.bottom == mon.work.bottom
               && (clampedBR.right - clampedBR.left) == expectedW
               && (clampedBR.bottom - clampedBR.top) == expectedH,
               "Bottom-right out-of-bounds suggestion failed to clamp cleanly");

        const int interiorX = mon.work.left + std::max(0, (workW - expectedW) / 3);
        const int interiorY = mon.work.top + std::max(0, (workH - expectedH) / 3);
        const RECT inBounds{interiorX, interiorY, interiorX + expectedW, interiorY + expectedH};
        const RECT kept = computeMonitorTargetRect(mon.work, mon.dpi, &inBounds, false);
        expect(rectInside(kept, mon.work) && kept.left == interiorX && kept.top == interiorY
               && (kept.right - kept.left) == expectedW && (kept.bottom - kept.top) == expectedH,
               "In-bounds suggested origin was not preserved");
    }

    // 2. parseGuidString / guidsEqual / isNullGuid
    constexpr GUID kExpectedGuid{
        0x12345678UL,
        0x9ABC,
        0xDEF0,
        {0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC, 0xDE, 0xF0}
    };
    GUID parsedBracedLower{};
    GUID parsedBareLower{};
    GUID parsedBracedUpper{};
    GUID parsedBareMixed{};
    expect(parseGuidString(L"{12345678-9abc-def0-1234-56789abcdef0}", parsedBracedLower),
           "Braced lowercase GUID failed to parse");
    expect(parseGuidString(L"12345678-9abc-def0-1234-56789abcdef0", parsedBareLower),
           "Bare 36-char lowercase GUID failed to parse");
    expect(parseGuidString(L"{12345678-9ABC-DEF0-1234-56789ABCDEF0}", parsedBracedUpper),
           "Braced uppercase GUID failed to parse");
    expect(parseGuidString(L"12345678-9aBc-DeF0-1234-56789aBcDeF0", parsedBareMixed),
           "Bare mixed-case GUID failed to parse");
    expect(guidsEqual(parsedBracedLower, kExpectedGuid)
           && guidsEqual(parsedBareLower, kExpectedGuid)
           && guidsEqual(parsedBracedUpper, kExpectedGuid)
           && guidsEqual(parsedBareMixed, kExpectedGuid),
           "Parsed GUID fields did not match expected binary layout");
    expect(!isNullGuid(kExpectedGuid), "Non-zero GUID must not be null");

    GUID parsedZero = kExpectedGuid;
    expect(parseGuidString(L"{00000000-0000-0000-0000-000000000000}", parsedZero) && isNullGuid(parsedZero),
           "Zero GUID must parse and report isNullGuid == true");
    expect(!guidsEqual(parsedZero, kExpectedGuid), "Zero GUID must not equal non-zero GUID");

    const wchar_t* invalidGuids[] = {
        L"",
        L"{}",
        L"12345678-9abc-def0-1234-56789abcdef",      // too short (35)
        L"12345678-9abc-def0-1234-56789abcdef00",    // too long (37)
        L"{12345678-9abc-def0-1234-56789abcdef0",    // missing closing brace
        L"12345678-9abc-def0-1234-56789abcdef0}",    // missing opening brace
        L"[12345678-9abc-def0-1234-56789abcdef0]",   // wrong delimiters
        L"12345678_9abc-def0-1234-56789abcdef0",     // bad dash 0
        L"12345678-9abc_def0-1234-56789abcdef0",     // bad dash 1
        L"12345678-9abc-def0_1234-56789abcdef0",     // bad dash 2
        L"12345678-9abc-def0-1234_56789abcdef0",     // bad dash 3
        L"1234567g-9abc-def0-1234-56789abcdef0",     // non-hex in Data1
        L"12345678-9abG-def0-1234-56789abcdef0",     // non-hex in Data2
        L"12345678-9abc-def/-1234-56789abcdef0",     // non-hex in Data3
        L"12345678-9abc-def0-12Z4-56789abcdef0",     // non-hex in Data4 high
        L"12345678-9abc-def0-1234-56789abcdefZ"      // non-hex in Data4 low
    };
    for (const wchar_t* bad : invalidGuids) {
        GUID sentinel = kExpectedGuid;
        expect(!parseGuidString(bad, sentinel), "Invalid GUID string unexpectedly parsed");
        expect(guidsEqual(sentinel, kExpectedGuid), "Failed parseGuidString mutated caller output GUID");
    }

    // 3. needsDesktopBackdropRetire
    constexpr GUID kDesktop1 = kExpectedGuid;
    constexpr GUID kDesktop2{
        0x87654321UL,
        0x4321,
        0x0FED,
        {0xFE, 0xDC, 0xBA, 0x98, 0x76, 0x54, 0x32, 0x10}
    };
    constexpr GUID kNullGuid{};

    expect(!needsDesktopBackdropRetire(true, true, false, true, kDesktop1, kDesktop1),
           "Steady same-desktop uncloaked visible presentation must not retire backdrop");
    expect(!needsDesktopBackdropRetire(false, false, false, true, kDesktop1, kDesktop1),
           "Hidden window re-shown on same desktop must not retire backdrop");
    expect(!needsDesktopBackdropRetire(true, true, false, true, kNullGuid, kDesktop1),
           "Null previous desktop GUID must not spuriously retire steady visible presentation");
    expect(!needsDesktopBackdropRetire(true, true, false, true, kDesktop1, kNullGuid),
           "Null active desktop GUID must not spuriously retire steady visible presentation");

    expect(needsDesktopBackdropRetire(false, false, false, true, kDesktop1, kDesktop2),
           "Same-monitor virtual-desktop GUID change while hidden must retire backdrop");
    expect(needsDesktopBackdropRetire(true, true, false, true, kDesktop1, kDesktop2),
           "Same-monitor virtual-desktop GUID change while visible must retire backdrop");
    expect(needsDesktopBackdropRetire(true, false, false, false, kDesktop1, kDesktop1),
           "Visible off-desktop window must retire backdrop");
    expect(needsDesktopBackdropRetire(true, true, true, false, kDesktop1, kDesktop1),
           "Visible cloaked window must retire backdrop");
}

void testVirtualDesktopRevealVeilAndCancelPayload() {
    constexpr GUID kDesktop1{
        0x11111111UL,
        0x2222,
        0x3333,
        {0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB}
    };
    constexpr GUID kDesktop2{
        0xAABBCCDDUL,
        0xEEFF,
        0x0123,
        {0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF, 0x10, 0x20}
    };
    constexpr DWORD kOneMs = 1u;

    // 1. classifyVirtualDesktopQuery
    static_assert(classifyVirtualDesktopQuery(S_OK, TRUE) == VirtualDesktopPresence::onCurrent);
    static_assert(classifyVirtualDesktopQuery(S_OK, FALSE) == VirtualDesktopPresence::onOtherDesktop);
    static_assert(classifyVirtualDesktopQuery(TYPE_E_ELEMENTNOTFOUND, FALSE) == VirtualDesktopPresence::notTrackedByShell);
    static_assert(classifyVirtualDesktopQuery(E_FAIL, FALSE) == VirtualDesktopPresence::comError);
    static_assert(classifyVirtualDesktopQuery(RPC_E_DISCONNECTED, TRUE) == VirtualDesktopPresence::comError);

    expect(classifyVirtualDesktopQuery(S_OK, TRUE) == VirtualDesktopPresence::onCurrent,
           "S_OK + TRUE must classify as onCurrent");
    expect(classifyVirtualDesktopQuery(S_OK, FALSE) == VirtualDesktopPresence::onOtherDesktop,
           "S_OK + FALSE must classify as onOtherDesktop");
    expect(classifyVirtualDesktopQuery(TYPE_E_ELEMENTNOTFOUND, FALSE) == VirtualDesktopPresence::notTrackedByShell,
           "TYPE_E_ELEMENTNOTFOUND + FALSE must classify as notTrackedByShell");
    expect(classifyVirtualDesktopQuery(TYPE_E_ELEMENTNOTFOUND, TRUE) == VirtualDesktopPresence::notTrackedByShell,
           "TYPE_E_ELEMENTNOTFOUND must take precedence over BOOL output");
    expect(classifyVirtualDesktopQuery(E_FAIL, FALSE) == VirtualDesktopPresence::comError
           && classifyVirtualDesktopQuery(RPC_E_DISCONNECTED, FALSE) == VirtualDesktopPresence::comError
           && classifyVirtualDesktopQuery(RPC_E_DISCONNECTED, TRUE) == VirtualDesktopPresence::comError,
           "Unexpected COM HRESULT must classify as comError");

    // 2. isMainWindowActiveOnDesktop & isToolWindowActiveOnDesktop
    static_assert(isMainWindowActiveOnDesktop(true, false, false, VirtualDesktopPresence::onCurrent));
    static_assert(!isMainWindowActiveOnDesktop(true, false, false, VirtualDesktopPresence::notTrackedByShell));
    static_assert(!isMainWindowActiveOnDesktop(true, false, false, VirtualDesktopPresence::onOtherDesktop));
    static_assert(!isMainWindowActiveOnDesktop(true, false, false, VirtualDesktopPresence::comError));
    static_assert(!isMainWindowActiveOnDesktop(true, false, true, VirtualDesktopPresence::onCurrent));
    static_assert(!isMainWindowActiveOnDesktop(true, true, false, VirtualDesktopPresence::onCurrent));
    static_assert(!isMainWindowActiveOnDesktop(false, false, false, VirtualDesktopPresence::onCurrent));

    expect(isMainWindowActiveOnDesktop(true, false, false, VirtualDesktopPresence::onCurrent),
           "Visible uncloaked non-iconic onCurrent main window must be active");
    for (const auto badPresence : {VirtualDesktopPresence::notTrackedByShell,
                                   VirtualDesktopPresence::onOtherDesktop,
                                   VirtualDesktopPresence::comError}) {
        expect(!isMainWindowActiveOnDesktop(true, false, false, badPresence),
               "Main window must reject non-onCurrent virtual desktop presence");
    }
    expect(!isMainWindowActiveOnDesktop(false, false, false, VirtualDesktopPresence::onCurrent)
           && !isMainWindowActiveOnDesktop(true, true, false, VirtualDesktopPresence::onCurrent)
           && !isMainWindowActiveOnDesktop(true, false, true, VirtualDesktopPresence::onCurrent),
           "Main window must reject hidden, iconic, or cloaked state");

    for (const auto acceptedToolPresence : {VirtualDesktopPresence::onCurrent,
                                            VirtualDesktopPresence::notTrackedByShell}) {
        expect(isToolWindowActiveOnDesktop(true, false, false, true, true, true, true, acceptedToolPresence),
               "Tool window with all preconditions satisfied must be active on current/untracked presence");
        expect(!isToolWindowActiveOnDesktop(false, false, false, true, true, true, true, acceptedToolPresence),
               "Tool window must reject !visible");
        expect(!isToolWindowActiveOnDesktop(true, true, false, true, true, true, true, acceptedToolPresence),
               "Tool window must reject iconic");
        expect(!isToolWindowActiveOnDesktop(true, false, true, true, true, true, true, acceptedToolPresence),
               "Tool window must reject cloaked");
        expect(!isToolWindowActiveOnDesktop(true, false, false, false, true, true, true, acceptedToolPresence),
               "Tool window must reject !isToolWindow");
        expect(!isToolWindowActiveOnDesktop(true, false, false, true, false, true, true, acceptedToolPresence),
               "Tool window must reject !hudActiveOnDesktop");
        expect(!isToolWindowActiveOnDesktop(true, false, false, true, true, false, true, acceptedToolPresence),
               "Tool window must reject !topmost");
        expect(!isToolWindowActiveOnDesktop(true, false, false, true, true, true, false, acceptedToolPresence),
               "Tool window must reject !directlyBelowHud");
    }
    expect(!isToolWindowActiveOnDesktop(true, false, false, true, true, true, true,
                                        VirtualDesktopPresence::onOtherDesktop),
           "Tool window must reject onOtherDesktop");
    expect(!isToolWindowActiveOnDesktop(true, false, false, true, true, true, true,
                                        VirtualDesktopPresence::comError),
           "Tool window must reject comError");

    // 3. evaluateRevealStep deterministic scenarios
    // 3a. Fast path -> complete
    {
        RevealObservation obs{};
        obs.visible = true;
        obs.iconic = false;
        obs.cloaked = false;
        obs.isTopmost = true;
        obs.presence = VirtualDesktopPresence::onCurrent;
        obs.elapsedMs = 0u;

        RevealProgress prog{};
        prog.requireTopmost = true;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::complete,
               "Visible uncloaked onCurrent topmost window must complete immediately");
        prog.requireTopmost = false;
        obs.isTopmost = false;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::complete,
               "Visible uncloaked onCurrent non-topmost window without requireTopmost must complete");
    }

    // 3b. Deadline checked FIRST even if window is already ready or only needs promoteTopmost
    {
        RevealObservation obs{};
        obs.visible = true;
        obs.iconic = false;
        obs.cloaked = false;
        obs.isTopmost = true;
        obs.presence = VirtualDesktopPresence::onCurrent;
        obs.elapsedMs = kVirtualDesktopRevealDeadlineMs;

        RevealProgress prog{};
        prog.requireTopmost = true;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::failDeadline,
               "Deadline must take priority over fast-path complete");

        obs.isTopmost = false;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::failDeadline,
               "Deadline must take priority over promoteTopmost");

        obs.elapsedMs = kVirtualDesktopRevealDeadlineMs + kOneMs;
        obs.isTopmost = true;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::failDeadline,
               "Past-deadline observation must failDeadline");
    }

    // 3c. Delayed uncloak (onCurrent && cloaked, no move in flight) waits without migrating, then completes
    {
        constexpr DWORD kDelayedUncloakSampleMs[] = {
            0u, 100u, 200u, 400u, kVirtualDesktopRevealDeadlineMs - kOneMs
        };
        RevealObservation obs{};
        obs.visible = true;
        obs.iconic = false;
        obs.cloaked = true;
        obs.isTopmost = true;
        obs.presence = VirtualDesktopPresence::onCurrent;

        RevealProgress prog{};
        prog.requireTopmost = true;
        prog.hasMoveTargetGuid = false;

        for (const DWORD sampleMs : kDelayedUncloakSampleMs) {
            obs.elapsedMs = sampleMs;
            expect(evaluateRevealStep(obs, prog) == RevealStepAction::wait,
                   "Delayed uncloak on current desktop must wait and never issue migrateRegistry");
        }
        obs.cloaked = false;
        obs.elapsedMs = kVirtualDesktopRevealDeadlineMs - kOneMs;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::complete,
               "Uncloaking before deadline must complete cleanly");
    }

    // 3d. Topmost bootstrap: notTrackedByShell + requireTopmost -> dropTopmostBootstrap at 60ms -> promoteTopmost -> complete
    {
        RevealObservation obs{};
        obs.visible = true;
        obs.iconic = false;
        obs.cloaked = false;
        obs.isTopmost = true;
        obs.presence = VirtualDesktopPresence::notTrackedByShell;

        RevealProgress prog{};
        prog.requireTopmost = true;
        prog.triedNonTopmostBootstrap = false;

        obs.elapsedMs = 0u;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::wait,
               "Topmost bootstrap must wait at 0ms");
        obs.elapsedMs = kVirtualDesktopTopmostBootstrapAfterMs - kOneMs;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::wait,
               "Topmost bootstrap must wait strictly before kVirtualDesktopTopmostBootstrapAfterMs");
        obs.elapsedMs = kVirtualDesktopTopmostBootstrapAfterMs;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::dropTopmostBootstrap,
               "Topmost bootstrap must drop topmost at kVirtualDesktopTopmostBootstrapAfterMs");

        prog.triedNonTopmostBootstrap = true;
        obs.isTopmost = false;
        obs.elapsedMs = kVirtualDesktopRegistrationFallbackMs - kOneMs;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::wait,
               "After dropping topmost, notTrackedByShell must wait before registration fallback");

        obs.presence = VirtualDesktopPresence::onCurrent;
        obs.cloaked = false;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::promoteTopmost,
               "Once Shell tracks window onCurrent && !cloaked && !isTopmost, must promoteTopmost");

        obs.isTopmost = true;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::complete,
               "Once re-promoted to topmost onCurrent && !cloaked, must complete");
    }

    // 3e. Destination-GUID verification after move
    {
        RevealObservation obs{};
        obs.visible = true;
        obs.iconic = false;
        obs.cloaked = false;
        obs.isTopmost = true;
        obs.presence = VirtualDesktopPresence::onCurrent;
        obs.elapsedMs = kVirtualDesktopMoveRetryCooldownMs;

        RevealProgress prog{};
        prog.requireTopmost = true;
        prog.hasMoveTargetGuid = true;
        prog.moveTargetGuid = kDesktop2;
        prog.moveSource = RevealMoveSource::registry;

        obs.hasActualDesktopGuid = false;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::wait,
               "Move in flight without readable actualDesktopGuid must not complete");

        obs.hasActualDesktopGuid = true;
        obs.actualDesktopGuid = kDesktop1;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::wait,
               "Move in flight still reporting pre-move Desktop1 GUID must wait");

        obs.actualDesktopGuid = kDesktop2;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::complete,
               "Move in flight reporting target Desktop2 GUID while onCurrent && !cloaked must complete");

        obs.isTopmost = false;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::promoteTopmost,
               "Move completed on target GUID without topmost must promoteTopmost");
    }

    // 3f. Wrong registry GUID bailout -> advanceProbe -> migrateProbe -> complete
    {
        RevealObservation obs{};
        obs.visible = true;
        obs.iconic = false;
        obs.cloaked = true;
        obs.isTopmost = true;
        obs.presence = VirtualDesktopPresence::onOtherDesktop;
        obs.hasActualDesktopGuid = true;
        obs.actualDesktopGuid = kDesktop1;
        obs.elapsedMs = kVirtualDesktopMoveRetryCooldownMs;

        RevealProgress prog{};
        prog.requireTopmost = true;
        prog.hasMoveTargetGuid = true;
        prog.moveTargetGuid = kDesktop1;
        prog.moveSource = RevealMoveSource::registry;
        prog.registryMoveAttempts = 1;

        obs.moveElapsedMs = 0u;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::wait,
               "Registry move must wait at moveElapsedMs == 0");
        obs.moveElapsedMs = kVirtualDesktopWrongGuidBailoutMs - kOneMs;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::wait,
               "Registry move must wait strictly before kVirtualDesktopWrongGuidBailoutMs");
        obs.moveElapsedMs = kVirtualDesktopWrongGuidBailoutMs;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::advanceProbe,
               "Confirmed wrong registry GUID at bailout threshold must yield to advanceProbe");

        prog.probeFinished = true;
        prog.probeSucceeded = true;
        prog.probeMoveAttempts = 0;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::migrateProbe,
               "Once probe succeeds after wrong registry GUID bailout, must issue migrateProbe");

        prog.moveSource = RevealMoveSource::probe;
        prog.moveTargetGuid = kDesktop2;
        prog.probeMoveAttempts = 1;
        obs.moveElapsedMs = 0u;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::wait,
               "Active probe move settling on old desktop must wait");

        obs.presence = VirtualDesktopPresence::onCurrent;
        obs.cloaked = false;
        obs.actualDesktopGuid = kDesktop2;
        obs.elapsedMs = kVirtualDesktopRegistryMoveCutoffMs;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::complete,
               "Probe move landing uncloaked on Desktop2 must complete");
    }

    // 3g. Persistent registry TYPE_E_ELEMENTNOTFOUND: cooldown retries + max-retry cap + cutoff -> probe well before deadline
    {
        RevealObservation obs{};
        obs.visible = true;
        obs.iconic = false;
        obs.cloaked = false;
        obs.isTopmost = false;
        obs.presence = VirtualDesktopPresence::notTrackedByShell;
        obs.elapsedMs = kVirtualDesktopRegistrationFallbackMs;

        RevealProgress prog{};
        prog.requireTopmost = true;
        prog.triedNonTopmostBootstrap = true;

        expect(evaluateRevealStep(obs, prog) == RevealStepAction::migrateRegistry,
               "First registry move attempt at registration fallback must run immediately");

        for (int attempt = 1; attempt < kVirtualDesktopMaxRegistryMoveRetries; ++attempt) {
            prog.registryMoveAttempts = attempt;
            obs.sinceLastMoveAttemptMs = kVirtualDesktopMoveRetryCooldownMs - kOneMs;
            expect(evaluateRevealStep(obs, prog) == RevealStepAction::wait,
                   "Registry retry before cooldown must wait");
            obs.sinceLastMoveAttemptMs = kVirtualDesktopMoveRetryCooldownMs;
            expect(evaluateRevealStep(obs, prog) == RevealStepAction::migrateRegistry,
                   "Registry retry at cooldown must issue migrateRegistry");
        }

        // Retry cap reached well before deadline -> yields to advanceProbe -> migrateProbe
        prog.registryMoveAttempts = kVirtualDesktopMaxRegistryMoveRetries;
        obs.sinceLastMoveAttemptMs = kVirtualDesktopMoveRetryCooldownMs;
        expect(obs.elapsedMs < kVirtualDesktopRevealDeadlineMs,
               "Retry cap fallback must happen well before reveal deadline");
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::advanceProbe,
               "Exhausting kVirtualDesktopMaxRegistryMoveRetries must yield to advanceProbe");
        prog.probeFinished = true;
        prog.probeSucceeded = true;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::migrateProbe,
               "Finished successful probe after retry cap must issue migrateProbe");

        // Probe retry cooldown when first probe move failed synchronously (no moveTargetGuid recorded)
        prog.probeMoveAttempts = 1;
        obs.sinceLastMoveAttemptMs = kVirtualDesktopMoveRetryCooldownMs - kOneMs;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::wait,
               "Probe retry before cooldown must wait");
        obs.sinceLastMoveAttemptMs = kVirtualDesktopMoveRetryCooldownMs;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::migrateProbe,
               "Probe retry at cooldown must issue migrateProbe");

        // Time cutoff reached even with remaining registry retries -> yields to advanceProbe -> migrateProbe
        RevealProgress cutoffProg{};
        cutoffProg.requireTopmost = true;
        cutoffProg.triedNonTopmostBootstrap = true;
        cutoffProg.registryMoveAttempts = 1;
        obs.elapsedMs = kVirtualDesktopRegistryMoveCutoffMs;
        obs.sinceLastMoveAttemptMs = kVirtualDesktopMoveRetryCooldownMs;
        expect(kVirtualDesktopRegistryMoveCutoffMs < kVirtualDesktopRevealDeadlineMs,
               "Registry cutoff must leave ample budget before reveal deadline");
        expect(evaluateRevealStep(obs, cutoffProg) == RevealStepAction::advanceProbe,
               "Reaching kVirtualDesktopRegistryMoveCutoffMs must yield to advanceProbe");
        cutoffProg.probeFinished = true;
        cutoffProg.probeSucceeded = true;
        expect(evaluateRevealStep(obs, cutoffProg) == RevealStepAction::migrateProbe,
               "Reaching cutoff with finished probe must issue migrateProbe");

        // Stalled in-flight registry move reaching kVirtualDesktopRegistryMoveCutoffMs also yields to probe
        RevealProgress stalledMoveProg{};
        stalledMoveProg.requireTopmost = true;
        stalledMoveProg.hasMoveTargetGuid = true;
        stalledMoveProg.moveTargetGuid = kDesktop2;
        stalledMoveProg.moveSource = RevealMoveSource::registry;
        stalledMoveProg.registryMoveAttempts = 1;
        RevealObservation stalledObs = obs;
        stalledObs.presence = VirtualDesktopPresence::onOtherDesktop;
        stalledObs.hasActualDesktopGuid = false;
        stalledObs.elapsedMs = kVirtualDesktopRegistryMoveCutoffMs - kOneMs;
        expect(evaluateRevealStep(stalledObs, stalledMoveProg) == RevealStepAction::wait,
               "In-flight registry move without confirmed wrong GUID must wait before cutoff");
        stalledObs.elapsedMs = kVirtualDesktopRegistryMoveCutoffMs;
        expect(evaluateRevealStep(stalledObs, stalledMoveProg) == RevealStepAction::advanceProbe,
               "Stalled in-flight registry move at cutoff must yield to advanceProbe");

        // comError must wait before registration fallback without triggering dropTopmostBootstrap
        RevealObservation comErrObs{};
        comErrObs.visible = true;
        comErrObs.isTopmost = true;
        comErrObs.presence = VirtualDesktopPresence::comError;
        comErrObs.elapsedMs = kVirtualDesktopTopmostBootstrapAfterMs;
        RevealProgress comErrProg{};
        comErrProg.requireTopmost = true;
        expect(evaluateRevealStep(comErrObs, comErrProg) == RevealStepAction::wait,
               "comError must not trigger dropTopmostBootstrap before registration fallback");
        comErrObs.elapsedMs = kVirtualDesktopRegistrationFallbackMs;
        expect(evaluateRevealStep(comErrObs, comErrProg) == RevealStepAction::migrateRegistry,
               "Persistent comError at registration fallback must attempt migrateRegistry");

        // Failed probe yields cleanly to wait until deadline (no migrateProbe loop)
        RevealProgress failedProbeProg{};
        failedProbeProg.registryMoveExhausted = true;
        failedProbeProg.probeFinished = true;
        failedProbeProg.probeSucceeded = false;
        RevealObservation otherDesktopObs = comErrObs;
        otherDesktopObs.presence = VirtualDesktopPresence::onOtherDesktop;
        expect(evaluateRevealStep(otherDesktopObs, failedProbeProg) == RevealStepAction::wait,
               "Exhausted registry + failed probe must wait instead of issuing migrateProbe");
    }

    // 3h. Post-probe handoff before kVirtualDesktopRegistryMoveCutoffMs:
    //     must route to migrateProbe (never migrateRegistry, never premature complete on stale Desktop1 GUID)
    {
        constexpr DWORD kPreCutoffBailoutElapsedMs = 80u;
        constexpr DWORD kPreCutoffPostProbeElapsedMs = 120u;
        static_assert(kPreCutoffBailoutElapsedMs < kVirtualDesktopRegistryMoveCutoffMs);
        static_assert(kPreCutoffPostProbeElapsedMs < kVirtualDesktopRegistryMoveCutoffMs);

        RevealObservation obs{};
        obs.visible = true;
        obs.iconic = false;
        obs.cloaked = true;
        obs.isTopmost = true;
        obs.presence = VirtualDesktopPresence::onOtherDesktop;
        obs.hasActualDesktopGuid = true;
        obs.actualDesktopGuid = kDesktop1;
        obs.elapsedMs = kPreCutoffBailoutElapsedMs;
        obs.moveElapsedMs = kVirtualDesktopWrongGuidBailoutMs;

        RevealProgress prog{};
        prog.requireTopmost = true;
        prog.hasMoveTargetGuid = true;
        prog.moveTargetGuid = kDesktop1;
        prog.moveSource = RevealMoveSource::registry;
        prog.registryMoveAttempts = 1;

        expect(evaluateRevealStep(obs, prog) == RevealStepAction::advanceProbe,
               "Wrong registry GUID at pre-cutoff bailout (elapsedMs=80, moveElapsedMs=45) must trigger advanceProbe");

        // Probe discovers Desktop2 (matching app.cpp: keeps hasMoveTargetGuid/moveTargetGuid/moveSource=registry
        // while marking probeFinished=true, probeSucceeded=true, registryMoveExhausted=true)
        prog.probeFinished = true;
        prog.probeSucceeded = true;
        prog.registryMoveExhausted = true;
        obs.elapsedMs = kPreCutoffPostProbeElapsedMs;

        const RevealStepAction postProbeOtherDesktop = evaluateRevealStep(obs, prog);
        expect(postProbeOtherDesktop == RevealStepAction::migrateProbe,
               "Post-probe handoff before cutoff while onOtherDesktop must return migrateProbe (never migrateRegistry)");

        // Even if Shell transiently reports onCurrent && !cloaked with stale pre-probe Desktop1 GUID,
        // evaluateRevealStep must NOT return complete; it must still issue migrateProbe.
        RevealObservation staleCurrentObs = obs;
        staleCurrentObs.presence = VirtualDesktopPresence::onCurrent;
        staleCurrentObs.cloaked = false;
        staleCurrentObs.hasActualDesktopGuid = true;
        staleCurrentObs.actualDesktopGuid = kDesktop1;
        const RevealStepAction postProbeStaleCurrent = evaluateRevealStep(staleCurrentObs, prog);
        expect(postProbeStaleCurrent == RevealStepAction::migrateProbe,
               "Post-probe handoff with stale Desktop1 GUID onCurrent && !cloaked must return migrateProbe (not complete)");

        // Even if hasMoveTargetGuid were false with probeSucceeded + registryMoveExhausted before cutoff,
        // evaluateRevealStep must NEVER return migrateRegistry (must return migrateProbe).
        RevealProgress noTargetPostProbeProg = prog;
        noTargetPostProbeProg.hasMoveTargetGuid = false;
        noTargetPostProbeProg.moveTargetGuid = GUID{};
        noTargetPostProbeProg.moveSource = RevealMoveSource::none;
        const RevealStepAction noTargetPostProbeAction = evaluateRevealStep(obs, noTargetPostProbeProg);
        expect(noTargetPostProbeAction == RevealStepAction::migrateProbe,
               "Post-probe handoff without moveTargetGuid before cutoff must return migrateProbe (never migrateRegistry)");

        // After probe move targets Desktop2 (RevealMoveSource::probe), wait while actual == Desktop1,
        // then complete once onCurrent && !cloaked && actual == Desktop2.
        prog.hasMoveTargetGuid = true;
        prog.moveTargetGuid = kDesktop2;
        prog.moveSource = RevealMoveSource::probe;
        prog.probeMoveAttempts = 1;
        obs.moveElapsedMs = 0u;

        obs.presence = VirtualDesktopPresence::onOtherDesktop;
        obs.cloaked = true;
        obs.actualDesktopGuid = kDesktop1;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::wait,
               "In-flight probe move to Desktop2 still reporting Desktop1 onOtherDesktop must wait");

        obs.presence = VirtualDesktopPresence::onCurrent;
        obs.cloaked = false;
        obs.actualDesktopGuid = kDesktop1;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::wait,
               "In-flight probe move to Desktop2 still reporting stale Desktop1 when onCurrent && !cloaked must wait");

        obs.actualDesktopGuid = kDesktop2;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::complete,
               "Probe move landing uncloaked onCurrent with actualDesktopGuid == Desktop2 must complete");
    }

    // 4. evaluateVeilSettleStep deterministic scenarios
    const auto makeReadyVeilObs = []() {
        VeilObservation obs{};
        obs.hudVisibleOnActiveDesktop = true;
        obs.hudTopmost = true;
        obs.hasHudDesktopGuid = true;
        obs.visible = true;
        obs.iconic = false;
        obs.cloaked = false;
        obs.isToolWindow = true;
        obs.topmost = true;
        obs.directlyBelowHud = true;
        obs.presence = VirtualDesktopPresence::onCurrent;
        obs.elapsedMs = 0u;
        return obs;
    };

    // 4a. Fast settled for both onCurrent and notTrackedByShell
    {
        VeilObservation obs = makeReadyVeilObs();
        VeilProgress prog{};
        expect(evaluateVeilSettleStep(obs, prog) == VeilSettleAction::settled,
               "Ready veil onCurrent must settle immediately");
        obs.presence = VirtualDesktopPresence::notTrackedByShell;
        expect(evaluateVeilSettleStep(obs, prog) == VeilSettleAction::settled,
               "Ready toolwindow veil notTrackedByShell must settle immediately");
    }

    // 4b. failHudLost takes top priority (even at 0ms when ready or past deadline)
    {
        VeilProgress prog{};
        VeilObservation obs = makeReadyVeilObs();
        obs.hudVisibleOnActiveDesktop = false;
        expect(evaluateVeilSettleStep(obs, prog) == VeilSettleAction::failHudLost,
               "!hudVisibleOnActiveDesktop must immediately failHudLost");
        obs.elapsedMs = kVeilSettleDeadlineMs;
        expect(evaluateVeilSettleStep(obs, prog) == VeilSettleAction::failHudLost,
               "failHudLost must outrank failDeadline when HUD is not visible");

        obs = makeReadyVeilObs();
        obs.hudTopmost = false;
        expect(evaluateVeilSettleStep(obs, prog) == VeilSettleAction::failHudLost,
               "!hudTopmost must immediately failHudLost");
        obs.elapsedMs = kVeilSettleDeadlineMs;
        expect(evaluateVeilSettleStep(obs, prog) == VeilSettleAction::failHudLost,
               "failHudLost must outrank failDeadline when HUD loses topmost");
    }

    // 4c. failDeadline at kVeilSettleDeadlineMs even if veil looks ready
    {
        VeilObservation obs = makeReadyVeilObs();
        obs.elapsedMs = kVeilSettleDeadlineMs;
        VeilProgress prog{};
        expect(evaluateVeilSettleStep(obs, prog) == VeilSettleAction::failDeadline,
               "Veil settle deadline must failDeadline even when veil looks ready");
        obs.elapsedMs = kVeilSettleDeadlineMs + kOneMs;
        expect(evaluateVeilSettleStep(obs, prog) == VeilSettleAction::failDeadline,
               "Past-deadline veil observation must failDeadline");
    }

    // 4d. Delayed veil uncloak after recoverMove (does not destroy/recreate prematurely)
    {
        VeilObservation obs = makeReadyVeilObs();
        obs.cloaked = true;
        obs.presence = VirtualDesktopPresence::onOtherDesktop;
        obs.hasHudDesktopGuid = true;
        obs.elapsedMs = 0u;

        VeilProgress prog{};
        expect(evaluateVeilSettleStep(obs, prog) == VeilSettleAction::recoverMove,
               "Off-desktop veil with HUD desktop GUID must attempt recoverMove");

        prog.attemptedMove = true;
        prog.hasMoveTargetGuid = true;
        prog.moveTargetGuid = kDesktop2;

        // While settling before kVeilMoveFallbackAfterMs, both onOtherDesktop and cloaked onCurrent must wait
        obs.elapsedMs = kVeilInitialSettleMs;
        obs.moveElapsedMs = kVeilMoveFallbackAfterMs - kOneMs;
        expect(evaluateVeilSettleStep(obs, prog) == VeilSettleAction::wait,
               "Veil move still settling before kVeilMoveFallbackAfterMs must wait");

        obs.presence = VirtualDesktopPresence::onCurrent;
        obs.cloaked = true;
        obs.moveElapsedMs = kVeilMoveFallbackAfterMs - kOneMs;
        expect(evaluateVeilSettleStep(obs, prog) == VeilSettleAction::wait,
               "Cloaked veil on target desktop during move settle must wait without recreating");

        // Uncloaked but stale pre-move actualDesktopGuid still waits
        obs.cloaked = false;
        obs.hasActualDesktopGuid = true;
        obs.actualDesktopGuid = kDesktop1;
        expect(evaluateVeilSettleStep(obs, prog) == VeilSettleAction::wait,
               "Veil still reporting stale pre-move Desktop1 GUID must not settle prematurely");

        // Target GUID reached and uncloaked -> settled
        obs.actualDesktopGuid = kDesktop2;
        expect(evaluateVeilSettleStep(obs, prog) == VeilSettleAction::settled,
               "Veil uncloaked on target Desktop2 GUID must settle");

        // Toolwindow veil without readable actualDesktopGuid after move also settles once uncloaked & active
        obs.hasActualDesktopGuid = false;
        obs.presence = VirtualDesktopPresence::notTrackedByShell;
        expect(evaluateVeilSettleStep(obs, prog) == VeilSettleAction::settled,
               "Active uncloaked toolwindow veil without GetWindowDesktopId must settle");
    }

    // 4e. Move failure or unresolved placement past kVeilMoveFallbackAfterMs -> single recoverRecreate -> wait -> settled
    {
        // Case 1: synchronous moveCallFailed -> immediate recoverRecreate
        VeilObservation obs = makeReadyVeilObs();
        obs.cloaked = true;
        obs.presence = VirtualDesktopPresence::onOtherDesktop;
        obs.elapsedMs = kVeilInitialSettleMs;
        obs.moveElapsedMs = 0u;

        VeilProgress prog{};
        prog.attemptedMove = true;
        prog.moveCallFailed = true;
        expect(evaluateVeilSettleStep(obs, prog) == VeilSettleAction::recoverRecreate,
               "Failed MoveWindowToDesktop call on veil must trigger recoverRecreate");

        // Case 2: lingering onOtherDesktop past kVeilMoveFallbackAfterMs -> recoverRecreate
        prog.moveCallFailed = false;
        obs.moveElapsedMs = kVeilMoveFallbackAfterMs;
        expect(evaluateVeilSettleStep(obs, prog) == VeilSettleAction::recoverRecreate,
               "Veil lingering onOtherDesktop at kVeilMoveFallbackAfterMs must trigger recoverRecreate");

        // After single recreate, must wait while replacement settles (never recreate a second time)
        prog.recreated = true;
        prog.hasMoveTargetGuid = false;
        obs.presence = VirtualDesktopPresence::notTrackedByShell;
        obs.cloaked = true;
        obs.elapsedMs = kVeilSettleDeadlineMs - kOneMs;
        expect(evaluateVeilSettleStep(obs, prog) == VeilSettleAction::wait,
               "Recreated veil still cloaked before deadline must wait without recreating again");

        obs.cloaked = false;
        expect(evaluateVeilSettleStep(obs, prog) == VeilSettleAction::settled,
               "Recreated veil uncloaking before deadline must settle");

        // Case 3: Initial cloaked untracked veil waits before kVeilInitialSettleMs then recreates
        VeilObservation initObs = makeReadyVeilObs();
        initObs.cloaked = true;
        initObs.presence = VirtualDesktopPresence::notTrackedByShell;
        initObs.elapsedMs = kVeilInitialSettleMs - kOneMs;
        VeilProgress freshProg{};
        expect(evaluateVeilSettleStep(initObs, freshProg) == VeilSettleAction::wait,
               "Initial cloaked veil must wait before kVeilInitialSettleMs");
        initObs.elapsedMs = kVeilInitialSettleMs;
        expect(evaluateVeilSettleStep(initObs, freshProg) == VeilSettleAction::recoverRecreate,
               "Initial cloaked veil still not active at kVeilInitialSettleMs must recoverRecreate");

        // Case 4: Off-desktop veil without HUD desktop GUID skips recoverMove and recreates after initial settle
        VeilObservation noGuidObs = makeReadyVeilObs();
        noGuidObs.cloaked = true;
        noGuidObs.presence = VirtualDesktopPresence::onOtherDesktop;
        noGuidObs.hasHudDesktopGuid = false;
        noGuidObs.elapsedMs = kVeilInitialSettleMs - kOneMs;
        expect(evaluateVeilSettleStep(noGuidObs, freshProg) == VeilSettleAction::wait,
               "Off-desktop veil without HUD GUID must wait before kVeilInitialSettleMs");
        noGuidObs.elapsedMs = kVeilInitialSettleMs;
        expect(evaluateVeilSettleStep(noGuidObs, freshProg) == VeilSettleAction::recoverRecreate,
               "Off-desktop veil without HUD GUID at kVeilInitialSettleMs must recoverRecreate");

        // Case 5: Cloaked onCurrent after recoverMove hits kVeilMoveFallbackAfterMs -> single recoverRecreate -> wait -> settled
        VeilObservation cloakedOnCurrentObs = makeReadyVeilObs();
        cloakedOnCurrentObs.presence = VirtualDesktopPresence::onCurrent;
        cloakedOnCurrentObs.cloaked = true;
        cloakedOnCurrentObs.elapsedMs = kVeilInitialSettleMs + kVeilMoveFallbackAfterMs;
        cloakedOnCurrentObs.moveElapsedMs = kVeilMoveFallbackAfterMs;

        VeilProgress movedProg{};
        movedProg.attemptedMove = true;
        movedProg.hasMoveTargetGuid = true;
        movedProg.moveTargetGuid = kDesktop2;
        expect(evaluateVeilSettleStep(cloakedOnCurrentObs, movedProg) == VeilSettleAction::recoverRecreate,
               "Cloaked onCurrent veil at kVeilMoveFallbackAfterMs before deadline must trigger recoverRecreate");

        movedProg.recreated = true;
        movedProg.hasMoveTargetGuid = false;
        cloakedOnCurrentObs.elapsedMs = kVeilSettleDeadlineMs - kOneMs;
        expect(evaluateVeilSettleStep(cloakedOnCurrentObs, movedProg) == VeilSettleAction::wait,
               "Recreated veil still cloaked onCurrent before deadline must wait without recreating again");

        cloakedOnCurrentObs.cloaked = false;
        expect(evaluateVeilSettleStep(cloakedOnCurrentObs, movedProg) == VeilSettleAction::settled,
               "Recreated veil uncloaking onCurrent before deadline must settle");

        // Case 6: Uncloaked onCurrent with stale pre-move actualDesktopGuid at kVeilMoveFallbackAfterMs -> recoverRecreate
        VeilObservation staleGuidObs = makeReadyVeilObs();
        staleGuidObs.presence = VirtualDesktopPresence::onCurrent;
        staleGuidObs.cloaked = false;
        staleGuidObs.hasActualDesktopGuid = true;
        staleGuidObs.actualDesktopGuid = kDesktop1;
        staleGuidObs.elapsedMs = kVeilInitialSettleMs + kVeilMoveFallbackAfterMs;
        staleGuidObs.moveElapsedMs = kVeilMoveFallbackAfterMs;

        VeilProgress staleGuidProg{};
        staleGuidProg.attemptedMove = true;
        staleGuidProg.hasMoveTargetGuid = true;
        staleGuidProg.moveTargetGuid = kDesktop2;
        expect(evaluateVeilSettleStep(staleGuidObs, staleGuidProg) == VeilSettleAction::recoverRecreate,
               "Veil with stale pre-move actualDesktopGuid at kVeilMoveFallbackAfterMs must trigger recoverRecreate");

        // Defense-in-depth after recoverRecreate: recreated veil on Desktop1 (different from old moveTargetGuid Desktop2)
        // must still wait while cloaked, then settle once uncloaked BOTH even if hasMoveTargetGuid remained set AND when cleared.
        staleGuidProg.recreated = true;
        staleGuidObs.elapsedMs = kVeilSettleDeadlineMs - kOneMs;
        staleGuidObs.cloaked = true;
        expect(evaluateVeilSettleStep(staleGuidObs, staleGuidProg) == VeilSettleAction::wait,
               "Recreated veil still cloaked on Desktop1 must wait even with stale moveTargetGuid");

        staleGuidObs.cloaked = false;
        expect(evaluateVeilSettleStep(staleGuidObs, staleGuidProg) == VeilSettleAction::settled,
               "Recreated active uncloaked veil on Desktop1 must settle even if stale hasMoveTargetGuid remained set");

        staleGuidProg.hasMoveTargetGuid = false;
        expect(evaluateVeilSettleStep(staleGuidObs, staleGuidProg) == VeilSettleAction::settled,
               "Recreated active uncloaked veil on Desktop1 must settle when hasMoveTargetGuid is cleared");
    }

    // 5. StashedHudVerify & RenderFailureStage cancel payload
    {
        constexpr std::uint32_t kSessionA = 7u;
        constexpr std::uint32_t kSessionB = 8u;
        constexpr std::uint32_t kCloseToken1 = 2u;
        constexpr std::uint32_t kCloseToken2 = 3u;
        constexpr std::uint32_t kVerifySeqOld = 9u;
        constexpr std::uint32_t kVerifySeqInitial = 11u;
        constexpr std::uint32_t kVerifySeqNewer = 15u;
        constexpr std::uint32_t kSentinelOut = 999u;

        StashedHudVerify stashed{};
        std::uint32_t consumedSeq = kSentinelOut;
        expect(!stashed.active && !stashed.matches(kSessionA, kCloseToken1)
               && !stashed.consume(kSessionA, kCloseToken1, consumedSeq)
               && consumedSeq == kSentinelOut,
               "Default StashedHudVerify must be inactive and not mutate outVerifySeq");

        // Zero sessionId or zero verifySeq must be ignored
        stashed.stash(0u, kVerifySeqInitial, kCloseToken1);
        expect(!stashed.active, "stash with zero sessionId must be ignored");
        stashed.stash(kSessionA, 0u, kCloseToken1);
        expect(!stashed.active, "stash with zero verifySeq must be ignored");

        // Stash and preserve across same-session reveal replacement
        stashed.stash(kSessionA, kVerifySeqInitial, kCloseToken1);
        expect(stashed.active && stashed.matches(kSessionA, kCloseToken1)
               && stashed.verifySeq == kVerifySeqInitial,
               "Valid stash must activate and match session/closeToken");
        stashed.prune(Phase::preparing, kSessionA, kCloseToken1);
        expect(stashed.active && stashed.verifySeq == kVerifySeqInitial,
               "Same-session preparing prune must preserve stashed verifySeq");

        // Older/lower verifySeq for same session+closeToken must NOT overwrite newer verifySeq
        stashed.stash(kSessionA, kVerifySeqOld, kCloseToken1);
        expect(stashed.active && stashed.verifySeq == kVerifySeqInitial,
               "Lower verifySeq for same session/closeToken must not regress stashed verifySeq");

        // Newer/higher verifySeq must update stashed verifySeq
        stashed.stash(kSessionA, kVerifySeqNewer, kCloseToken1);
        expect(stashed.active && stashed.verifySeq == kVerifySeqNewer,
               "Higher verifySeq for same session/closeToken must update stashed verifySeq");

        // Mismatched consume must fail without clearing stash
        consumedSeq = kSentinelOut;
        expect(!stashed.consume(kSessionB, kCloseToken1, consumedSeq)
               && !stashed.consume(kSessionA, kCloseToken2, consumedSeq)
               && consumedSeq == kSentinelOut && stashed.active,
               "Mismatched consume must not clear stash or modify output");

        // Matching consume succeeds exactly once
        expect(stashed.consume(kSessionA, kCloseToken1, consumedSeq) && consumedSeq == kVerifySeqNewer,
               "Matching consume must return stashed verifySeq");
        expect(!stashed.active && !stashed.matches(kSessionA, kCloseToken1),
               "Consume must clear stashed state");
        consumedSeq = kSentinelOut;
        expect(!stashed.consume(kSessionA, kCloseToken1, consumedSeq) && consumedSeq == kSentinelOut,
               "Second consume must fail (consume exactly once)");

        // Prune on phase != preparing, sessionId change, or closeTokenSeq change
        for (const Phase nonPreparing : {Phase::ready, Phase::locked, Phase::draining}) {
            stashed.stash(kSessionA, kVerifySeqInitial, kCloseToken1);
            stashed.prune(nonPreparing, kSessionA, kCloseToken1);
            expect(!stashed.active, "Prune when phase != preparing must clear stash");
        }
        stashed.stash(kSessionA, kVerifySeqInitial, kCloseToken1);
        stashed.prune(Phase::preparing, kSessionB, kCloseToken1);
        expect(!stashed.active, "Prune on sessionId change must clear stash");

        stashed.stash(kSessionA, kVerifySeqInitial, kCloseToken1);
        stashed.prune(Phase::preparing, kSessionA, kCloseToken2);
        expect(!stashed.active, "Prune on closeTokenSeq change must clear stash");
    }

    // packSessionCancelPayload / unpackSessionCancelIssue / unpackSessionCancelStage exhaustive roundtrip
    {
        static_assert(unpackSessionCancelIssue(packSessionCancelPayload(Issue::renderFailed,
                                                                        RenderFailureStage::veilPlacement))
                      == Issue::renderFailed);
        static_assert(unpackSessionCancelStage(packSessionCancelPayload(Issue::renderFailed,
                                                                        RenderFailureStage::veilPlacement))
                      == RenderFailureStage::veilPlacement);
        static_assert(unpackSessionCancelStage(packSessionCancelPayload(Issue::cancelled))
                      == RenderFailureStage::none);

        constexpr Issue kAllIssues[] = {
            Issue::none,
            Issue::releaseInput,
            Issue::shortcutUnavailable,
            Issue::desktopUnavailable,
            Issue::keyboardHook,
            Issue::mouseHook,
            Issue::cursor,
            Issue::sessionChanged,
            Issue::powerChanged,
            Issue::displayChanged,
            Issue::timedOut,
            Issue::shortcutUnlock,
            Issue::cancelled,
            Issue::applicationExit,
            Issue::renderFailed
        };
        constexpr RenderFailureStage kAllStages[] = {
            RenderFailureStage::none,
            RenderFailureStage::hudDesktopPlacement,
            RenderFailureStage::veilPlacement,
            RenderFailureStage::frameRetirement,
            RenderFailureStage::frameRender,
            RenderFailureStage::hudVerify,
            RenderFailureStage::prepareTimeout
        };
        for (const Issue issue : kAllIssues) {
            const std::uintptr_t defaultPacked = packSessionCancelPayload(issue);
            expect(unpackSessionCancelIssue(defaultPacked) == issue
                   && unpackSessionCancelStage(defaultPacked) == RenderFailureStage::none,
                   "Default packSessionCancelPayload must roundtrip issue with RenderFailureStage::none");
            for (const RenderFailureStage stage : kAllStages) {
                const std::uintptr_t packed = packSessionCancelPayload(issue, stage);
                expect(unpackSessionCancelIssue(packed) == issue
                       && unpackSessionCancelStage(packed) == stage,
                       "packSessionCancelPayload roundtrip mismatch across Issue x RenderFailureStage");
            }
        }
    }

    // Production clean::formatSessionEndJson exact JSON row serialization checks
    {
        constexpr std::wstring_view kSessionId = L"133700000000000000-4242-1";
        constexpr std::string_view kSessionIdUtf8 = "133700000000000000-4242-1";
        constexpr ULONGLONG kElapsedMs = 312u;
        constexpr std::int64_t kRelativeToLockMs = 218;
        constexpr std::string_view kFailureStageField = "\"failure_stage\"";
        constexpr std::string_view kRelativeToLockField = "\"relative_to_lock_ms\"";

        const std::string kRowPrefix =
            std::string("{\"session\":\"") + std::string(kSessionIdUtf8)
            + "\",\"elapsed_ms\":" + std::to_string(kElapsedMs);
        const std::string kRelLockFragment =
            std::string(",\"relative_to_lock_ms\":") + std::to_string(kRelativeToLockMs);

        struct StageCase {
            RenderFailureStage stage;
            const char* expectedName;
        };
        constexpr StageCase kNonNoneStages[] = {
            {RenderFailureStage::hudDesktopPlacement, "hud_desktop_placement"},
            {RenderFailureStage::veilPlacement, "veil_placement"},
            {RenderFailureStage::frameRetirement, "frame_retirement"},
            {RenderFailureStage::frameRender, "frame_render"},
            {RenderFailureStage::hudVerify, "hud_verify"},
            {RenderFailureStage::prepareTimeout, "prepare_timeout"}
        };
        for (const auto& sc : kNonNoneStages) {
            const std::string expected =
                kRowPrefix + kRelLockFragment
                + ",\"phase\":\"ready\",\"event\":\"session_ended\",\"reason\":\"render_failed\""
                + ",\"failure_stage\":\"" + sc.expectedName + "\",\"diagnostics_incomplete\":false}\n";
            const std::string actual = formatSessionEndJson(
                kSessionId, kElapsedMs, kRelativeToLockMs, Issue::renderFailed, sc.stage, false);
            expect(actual == expected,
                   "formatSessionEndJson exact row mismatch for Issue::renderFailed with non-none stage");
        }

        // RenderFailureStage::none with Issue::renderFailed must omit "failure_stage"
        {
            const std::string expectedNoStage =
                kRowPrefix
                + ",\"phase\":\"ready\",\"event\":\"session_ended\",\"reason\":\"render_failed\""
                + ",\"diagnostics_incomplete\":false}\n";
            const std::string actualNoStage = formatSessionEndJson(
                kSessionId, kElapsedMs, std::nullopt, Issue::renderFailed, RenderFailureStage::none, false);
            expect(actualNoStage == expectedNoStage
                   && actualNoStage.find(kFailureStageField) == std::string::npos
                   && actualNoStage.find(kRelativeToLockField) == std::string::npos,
                   "formatSessionEndJson must omit failure_stage for RenderFailureStage::none and relative_to_lock_ms when nullopt");
        }

        // Non-renderFailed issues must omit "failure_stage" even if a non-none RenderFailureStage is supplied
        struct NonRenderCase {
            Issue issue;
            const char* expectedReason;
        };
        constexpr NonRenderCase kNonRenderCases[] = {
            {Issue::timedOut, "timer_finished"},
            {Issue::shortcutUnlock, "shortcut"},
            {Issue::cancelled, "cancelled"},
            {Issue::applicationExit, "application_exit"}
        };
        for (const auto& nc : kNonRenderCases) {
            const std::string expected =
                kRowPrefix
                + ",\"phase\":\"ready\",\"event\":\"session_ended\",\"reason\":\"" + nc.expectedReason
                + "\",\"diagnostics_incomplete\":false}\n";
            const std::string actual = formatSessionEndJson(
                kSessionId, kElapsedMs, std::nullopt, nc.issue, RenderFailureStage::veilPlacement, false);
            expect(actual == expected && actual.find(kFailureStageField) == std::string::npos,
                   "formatSessionEndJson must omit failure_stage for non-renderFailed issues");
        }

        // relativeToLockMs present vs std::nullopt, and incomplete = true vs false
        {
            const std::string expectedWithRelIncomplete =
                kRowPrefix + kRelLockFragment
                + ",\"phase\":\"ready\",\"event\":\"session_ended\",\"reason\":\"render_failed\""
                + ",\"failure_stage\":\"veil_placement\",\"diagnostics_incomplete\":true}\n";
            const std::string actualWithRelIncomplete = formatSessionEndJson(
                kSessionId, kElapsedMs, kRelativeToLockMs, Issue::renderFailed,
                RenderFailureStage::veilPlacement, true);
            expect(actualWithRelIncomplete == expectedWithRelIncomplete,
                   "formatSessionEndJson mismatch with relativeToLockMs present and incomplete=true");

            const std::string expectedNoRelIncomplete =
                kRowPrefix
                + ",\"phase\":\"ready\",\"event\":\"session_ended\",\"reason\":\"timer_finished\""
                + ",\"diagnostics_incomplete\":true}\n";
            const std::string actualNoRelIncomplete = formatSessionEndJson(
                kSessionId, kElapsedMs, std::nullopt, Issue::timedOut,
                RenderFailureStage::none, true);
            expect(actualNoRelIncomplete == expectedNoRelIncomplete
                   && actualNoRelIncomplete.find(kRelativeToLockField) == std::string::npos
                   && actualNoRelIncomplete.find(kFailureStageField) == std::string::npos,
                   "formatSessionEndJson mismatch with relativeToLockMs=nullopt and incomplete=true");
        }
    }
}

void testFinishResumeAndHudPlacementDiagnostics() {
    constexpr GUID kNullGuid{};
    constexpr GUID kDesktop1{
        0x11111111UL,
        0x2222,
        0x3333,
        {0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB}
    };
    constexpr GUID kDesktop2{
        0xAABBCCDDUL,
        0xEEFF,
        0x0123,
        {0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF, 0x10, 0x20}
    };
    constexpr DWORD kOneMs = 1u;

    // 1. isRevealDestinationSatisfied
    {
        // No move target and !requireDestinationGuidProof: satisfied even without actual GUID
        RevealProgress openProg{};
        openProg.requireDestinationGuidProof = false;
        openProg.hasMoveTargetGuid = false;
        expect(isRevealDestinationSatisfied(openProg, false, kNullGuid),
               "No move target without destination GUID proof must be satisfied without actual GUID");
        expect(isRevealDestinationSatisfied(openProg, true, kNullGuid),
               "No move target without destination GUID proof must be satisfied with null GUID");
        expect(isRevealDestinationSatisfied(openProg, true, kDesktop2),
               "No move target without destination GUID proof must be satisfied with valid GUID");

        // requireDestinationGuidProof == true: requires hasActualDesktopGuid && !isNullGuid
        RevealProgress proofProg{};
        proofProg.requireDestinationGuidProof = true;
        proofProg.hasMoveTargetGuid = false;
        expect(!isRevealDestinationSatisfied(proofProg, false, kDesktop2),
               "requireDestinationGuidProof must reject missing actual desktop GUID");
        expect(!isRevealDestinationSatisfied(proofProg, true, kNullGuid),
               "requireDestinationGuidProof must reject null actual desktop GUID");
        expect(isRevealDestinationSatisfied(proofProg, true, kDesktop2),
               "requireDestinationGuidProof must accept valid non-null actual desktop GUID");

        // Also verify evaluateRevealStep enforces requireDestinationGuidProof before completing
        RevealObservation proofObs{};
        proofObs.visible = true;
        proofObs.iconic = false;
        proofObs.cloaked = false;
        proofObs.isTopmost = true;
        proofObs.presence = VirtualDesktopPresence::onCurrent;
        proofObs.elapsedMs = kOneMs;
        proofObs.hasActualDesktopGuid = false;
        expect(evaluateRevealStep(proofObs, proofProg) == RevealStepAction::wait,
               "evaluateRevealStep must wait when requireDestinationGuidProof lacks actual desktop GUID");
        proofObs.hasActualDesktopGuid = true;
        proofObs.actualDesktopGuid = kNullGuid;
        expect(evaluateRevealStep(proofObs, proofProg) == RevealStepAction::wait,
               "evaluateRevealStep must wait when requireDestinationGuidProof observes null desktop GUID");
        proofObs.actualDesktopGuid = kDesktop2;
        expect(evaluateRevealStep(proofObs, proofProg) == RevealStepAction::complete,
               "evaluateRevealStep must complete once requireDestinationGuidProof observes valid desktop GUID");

        // hasMoveTargetGuid == true: satisfied only when hasActualDesktopGuid && actual == target
        RevealProgress targetProg{};
        targetProg.hasMoveTargetGuid = true;
        targetProg.moveTargetGuid = kDesktop2;
        targetProg.moveSource = RevealMoveSource::registry;
        expect(!isRevealDestinationSatisfied(targetProg, false, kDesktop2),
               "hasMoveTargetGuid must reject missing actual desktop GUID");
        expect(!isRevealDestinationSatisfied(targetProg, true, kNullGuid),
               "hasMoveTargetGuid must reject null actual desktop GUID");
        expect(!isRevealDestinationSatisfied(targetProg, true, kDesktop1),
               "hasMoveTargetGuid must reject wrong actual desktop GUID");
        expect(isRevealDestinationSatisfied(targetProg, true, kDesktop2),
               "hasMoveTargetGuid must accept matching actual desktop GUID");

        // supersededByProbe (probeSucceeded && moveSource != probe): always unsatisfied
        RevealProgress supersededTargetProg = targetProg;
        supersededTargetProg.probeFinished = true;
        supersededTargetProg.probeSucceeded = true;
        expect(!isRevealDestinationSatisfied(supersededTargetProg, true, kDesktop2),
               "supersededByProbe must reject even when actualDesktopGuid equals registry moveTargetGuid");

        RevealProgress supersededOpenProg = openProg;
        supersededOpenProg.probeFinished = true;
        supersededOpenProg.probeSucceeded = true;
        expect(!isRevealDestinationSatisfied(supersededOpenProg, true, kDesktop2),
               "supersededByProbe must reject even when no moveTargetGuid is active");

        // Non-superseded probe move (probeSucceeded && moveSource == probe): satisfied on target GUID match
        RevealProgress probeTargetProg = supersededTargetProg;
        probeTargetProg.moveSource = RevealMoveSource::probe;
        expect(!isRevealDestinationSatisfied(probeTargetProg, false, kDesktop2),
               "Probe move target must reject missing actual desktop GUID");
        expect(!isRevealDestinationSatisfied(probeTargetProg, true, kDesktop1),
               "Probe move target must reject wrong actual desktop GUID");
        expect(isRevealDestinationSatisfied(probeTargetProg, true, kDesktop2),
               "Probe move target must accept matching actual desktop GUID");
    }

    // 2. evaluateRevealStep with RevealStepAction::reprobeDesktop
    {
        constexpr DWORD kProbeMoveElapsedMs = 120u;
        static_assert(kProbeMoveElapsedMs < kVirtualDesktopRevealDeadlineMs);

        RevealProgress prog{};
        prog.requireTopmost = true;
        prog.registryMoveExhausted = true;
        prog.probeFinished = true;
        prog.probeSucceeded = true;
        prog.hasMoveTargetGuid = true;
        prog.moveTargetGuid = kDesktop2;
        prog.moveSource = RevealMoveSource::probe;
        prog.probeMoveAttempts = 1;
        prog.reprobedAfterMove = false;

        RevealObservation obs{};
        obs.visible = true;
        obs.iconic = false;
        obs.cloaked = true;
        obs.isTopmost = true;
        obs.presence = VirtualDesktopPresence::onOtherDesktop;
        obs.hasActualDesktopGuid = true;
        obs.actualDesktopGuid = kDesktop2;
        obs.elapsedMs = kProbeMoveElapsedMs;
        obs.moveElapsedMs = kVirtualDesktopWrongGuidBailoutMs - kOneMs;

        expect(evaluateRevealStep(obs, prog) == RevealStepAction::wait,
               "Probe move onOtherDesktop before bailout threshold must wait");

        obs.moveElapsedMs = kVirtualDesktopWrongGuidBailoutMs;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::reprobeDesktop,
               "Probe move confirmed off-desktop on target GUID at bailout must trigger reprobeDesktop");

        // Also trigger reprobeDesktop when !obs.hasActualDesktopGuid at bailout
        RevealObservation noGuidObs = obs;
        noGuidObs.hasActualDesktopGuid = false;
        noGuidObs.actualDesktopGuid = kNullGuid;
        expect(evaluateRevealStep(noGuidObs, prog) == RevealStepAction::reprobeDesktop,
               "Probe move onOtherDesktop without actual GUID at bailout must trigger reprobeDesktop");

        // Different actual GUID (kDesktop1 != kDesktop2) means move is still in flight -> wait
        RevealObservation inFlightObs = obs;
        inFlightObs.hasActualDesktopGuid = true;
        inFlightObs.actualDesktopGuid = kDesktop1;
        expect(evaluateRevealStep(inFlightObs, prog) == RevealStepAction::wait,
               "Probe move still reporting source Desktop1 GUID must wait instead of reprobing");

        // Bounded to 1 reprobe: once reprobedAfterMove == true, both matching GUID and missing GUID must wait
        prog.reprobedAfterMove = true;
        expect(evaluateRevealStep(obs, prog) == RevealStepAction::wait,
               "Probe move after reprobedAfterMove=true with matching GUID must wait (bounded to 1 reprobe)");
        expect(evaluateRevealStep(noGuidObs, prog) == RevealStepAction::wait,
               "Probe move after reprobedAfterMove=true without GUID must wait (bounded to 1 reprobe)");

        // Healthy current-desktop window with confirmed mismatched actual GUID (kDesktop1 != kDesktop2):
        // waits strictly before bailout, triggers reprobeDesktop at bailout once, then waits once reprobedAfterMove==true.
        prog.reprobedAfterMove = false;
        RevealObservation mismatchedCurrentObs{};
        mismatchedCurrentObs.visible = true;
        mismatchedCurrentObs.iconic = false;
        mismatchedCurrentObs.cloaked = false;
        mismatchedCurrentObs.isTopmost = true;
        mismatchedCurrentObs.presence = VirtualDesktopPresence::onCurrent;
        mismatchedCurrentObs.hasActualDesktopGuid = true;
        mismatchedCurrentObs.actualDesktopGuid = kDesktop1;
        mismatchedCurrentObs.elapsedMs = kProbeMoveElapsedMs;
        mismatchedCurrentObs.moveElapsedMs = kVirtualDesktopWrongGuidBailoutMs - kOneMs;

        expect(evaluateRevealStep(mismatchedCurrentObs, prog) == RevealStepAction::wait,
               "Probe move onCurrent with mismatched GUID before bailout threshold must wait");

        mismatchedCurrentObs.moveElapsedMs = kVirtualDesktopWrongGuidBailoutMs;
        expect(evaluateRevealStep(mismatchedCurrentObs, prog) == RevealStepAction::reprobeDesktop,
               "Probe move onCurrent with confirmed mismatched GUID at bailout must trigger reprobeDesktop");

        RevealObservation cloakedMismatchedCurrentObs = mismatchedCurrentObs;
        cloakedMismatchedCurrentObs.cloaked = true;
        expect(evaluateRevealStep(cloakedMismatchedCurrentObs, prog) == RevealStepAction::reprobeDesktop,
               "Cloaked probe move onCurrent with confirmed mismatched GUID at bailout must trigger reprobeDesktop");

        // Missing or null actual GUID onCurrent must NOT trigger reprobeDesktop (preserves target proof and waits)
        RevealObservation missingCurrentGuidObs = mismatchedCurrentObs;
        missingCurrentGuidObs.hasActualDesktopGuid = false;
        missingCurrentGuidObs.actualDesktopGuid = kNullGuid;
        expect(evaluateRevealStep(missingCurrentGuidObs, prog) == RevealStepAction::wait,
               "Probe move onCurrent with missing actual GUID must wait instead of reprobing");

        RevealObservation nullCurrentGuidObs = mismatchedCurrentObs;
        nullCurrentGuidObs.hasActualDesktopGuid = true;
        nullCurrentGuidObs.actualDesktopGuid = kNullGuid;
        expect(evaluateRevealStep(nullCurrentGuidObs, prog) == RevealStepAction::wait,
               "Probe move onCurrent with null actual GUID must wait instead of reprobing");

        // Bounded to 1 reprobe onCurrent as well
        prog.reprobedAfterMove = true;
        expect(evaluateRevealStep(mismatchedCurrentObs, prog) == RevealStepAction::wait,
               "Probe move onCurrent with mismatched GUID after reprobedAfterMove=true must wait (bounded to 1 reprobe)");
    }

    // 3. canResumeRevealFromFinish, resetRevealProgressForReprobe & prepareProgressForFinishResume
    {
        constexpr DWORD kWithinDeadlineElapsedMs = 100u;
        constexpr int kZeroRecoveries = 0;
        constexpr int kRegistryAttemptsSample = 2;
        constexpr int kProbeAttemptsSample = 1;
        static_assert(kWithinDeadlineElapsedMs < kVirtualDesktopRevealDeadlineMs);
        static_assert(canResumeRevealFromFinish(0u, kZeroRecoveries));
        static_assert(canResumeRevealFromFinish(kVirtualDesktopRevealDeadlineMs - kOneMs,
                                                kMaxFinishRevealRecoveries - 1));
        static_assert(!canResumeRevealFromFinish(kVirtualDesktopRevealDeadlineMs, kZeroRecoveries));
        static_assert(!canResumeRevealFromFinish(kWithinDeadlineElapsedMs, kMaxFinishRevealRecoveries));

        expect(canResumeRevealFromFinish(0u, kZeroRecoveries),
               "canResumeRevealFromFinish(0, 0) must be true");
        expect(canResumeRevealFromFinish(kVirtualDesktopRevealDeadlineMs - kOneMs,
                                         kMaxFinishRevealRecoveries - 1),
               "canResumeRevealFromFinish at last ms and last recovery attempt must be true");
        expect(!canResumeRevealFromFinish(kVirtualDesktopRevealDeadlineMs, kZeroRecoveries),
               "canResumeRevealFromFinish at deadline must be false");
        expect(!canResumeRevealFromFinish(kWithinDeadlineElapsedMs, kMaxFinishRevealRecoveries),
               "canResumeRevealFromFinish at recovery limit must be false");

        RevealProgress baseProg{};
        baseProg.requireTopmost = true;
        baseProg.triedNonTopmostBootstrap = true;
        baseProg.registryMoveExhausted = true;
        baseProg.registryMoveAttempts = kRegistryAttemptsSample;
        baseProg.probeFinished = true;
        baseProg.probeSucceeded = true;
        baseProg.probeMoveExhausted = true;
        baseProg.probeMoveAttempts = kProbeAttemptsSample;
        baseProg.hasMoveTargetGuid = true;
        baseProg.moveTargetGuid = kDesktop2;
        baseProg.moveSource = RevealMoveSource::probe;
        baseProg.requireDestinationGuidProof = false;
        baseProg.reprobedAfterMove = true;

        // Direct unit tests for shared helper resetRevealProgressForReprobe(prog, markReprobed)
        {
            RevealProgress freshProg = baseProg;
            freshProg.reprobedAfterMove = false;

            const RevealProgress marked = resetRevealProgressForReprobe(freshProg, true);
            expect(marked.requireDestinationGuidProof,
                   "resetRevealProgressForReprobe(prog, true) must enable requireDestinationGuidProof");
            expect(marked.reprobedAfterMove,
                   "resetRevealProgressForReprobe(prog, true) must set reprobedAfterMove=true");
            expect(!marked.hasMoveTargetGuid
                   && isNullGuid(marked.moveTargetGuid)
                   && marked.moveSource == RevealMoveSource::none
                   && !marked.probeFinished
                   && !marked.probeSucceeded
                   && !marked.probeMoveExhausted,
                   "resetRevealProgressForReprobe(prog, true) must clear move target and probe state");
            expect(marked.requireTopmost == freshProg.requireTopmost
                   && marked.triedNonTopmostBootstrap == freshProg.triedNonTopmostBootstrap
                   && marked.registryMoveExhausted == freshProg.registryMoveExhausted
                   && marked.registryMoveAttempts == freshProg.registryMoveAttempts
                   && marked.probeMoveAttempts == freshProg.probeMoveAttempts,
                   "resetRevealProgressForReprobe(prog, true) must preserve topmost, bootstrap, and attempt counters");

            const RevealProgress unmarked = resetRevealProgressForReprobe(freshProg, false);
            expect(unmarked.requireDestinationGuidProof,
                   "resetRevealProgressForReprobe(prog, false) must enable requireDestinationGuidProof");
            expect(!unmarked.reprobedAfterMove,
                   "resetRevealProgressForReprobe(prog, false) must keep reprobedAfterMove=false when initially false");
            expect(!unmarked.hasMoveTargetGuid
                   && isNullGuid(unmarked.moveTargetGuid)
                   && unmarked.moveSource == RevealMoveSource::none
                   && !unmarked.probeFinished
                   && !unmarked.probeSucceeded
                   && !unmarked.probeMoveExhausted,
                   "resetRevealProgressForReprobe(prog, false) must clear move target and probe state");
            expect(unmarked.requireTopmost == freshProg.requireTopmost
                   && unmarked.triedNonTopmostBootstrap == freshProg.triedNonTopmostBootstrap
                   && unmarked.registryMoveExhausted == freshProg.registryMoveExhausted
                   && unmarked.registryMoveAttempts == freshProg.registryMoveAttempts
                   && unmarked.probeMoveAttempts == freshProg.probeMoveAttempts,
                   "resetRevealProgressForReprobe(prog, false) must preserve topmost, bootstrap, and attempt counters");

            // Calling with markReprobed=false when reprobedAfterMove is already true must preserve true
            const RevealProgress preservedReprobed = resetRevealProgressForReprobe(baseProg, false);
            expect(preservedReprobed.requireDestinationGuidProof
                   && preservedReprobed.reprobedAfterMove
                   && !preservedReprobed.hasMoveTargetGuid
                   && isNullGuid(preservedReprobed.moveTargetGuid)
                   && preservedReprobed.moveSource == RevealMoveSource::none
                   && !preservedReprobed.probeFinished
                   && !preservedReprobed.probeSucceeded
                   && !preservedReprobed.probeMoveExhausted
                   && preservedReprobed.requireTopmost == baseProg.requireTopmost
                   && preservedReprobed.triedNonTopmostBootstrap == baseProg.triedNonTopmostBootstrap
                   && preservedReprobed.registryMoveExhausted == baseProg.registryMoveExhausted
                   && preservedReprobed.registryMoveAttempts == baseProg.registryMoveAttempts
                   && preservedReprobed.probeMoveAttempts == baseProg.probeMoveAttempts,
                   "resetRevealProgressForReprobe(prog, false) must preserve an already-true reprobedAfterMove");
        }

        // Transient states preserve all progress fields unchanged
        for (const VirtualDesktopPresence transientPresence : {VirtualDesktopPresence::onCurrent,
                                                               VirtualDesktopPresence::notTrackedByShell,
                                                               VirtualDesktopPresence::comError}) {
            const RevealProgress resumed = prepareProgressForFinishResume(baseProg, transientPresence);
            expect(resumed.requireTopmost == baseProg.requireTopmost
                   && resumed.hasMoveTargetGuid == baseProg.hasMoveTargetGuid
                   && guidsEqual(resumed.moveTargetGuid, baseProg.moveTargetGuid)
                   && resumed.moveSource == baseProg.moveSource
                   && resumed.probeFinished == baseProg.probeFinished
                   && resumed.probeSucceeded == baseProg.probeSucceeded
                   && resumed.probeMoveExhausted == baseProg.probeMoveExhausted
                   && resumed.requireDestinationGuidProof == baseProg.requireDestinationGuidProof
                   && resumed.triedNonTopmostBootstrap == baseProg.triedNonTopmostBootstrap
                   && resumed.registryMoveExhausted == baseProg.registryMoveExhausted
                   && resumed.registryMoveAttempts == baseProg.registryMoveAttempts
                   && resumed.probeMoveAttempts == baseProg.probeMoveAttempts
                   && resumed.reprobedAfterMove == baseProg.reprobedAfterMove,
                   "prepareProgressForFinishResume must preserve progress on transient presence states");
        }

        // onOtherDesktop with hasMoveTargetGuid == true: enables GUID proof and resets stale target/probe state
        {
            const RevealProgress resumed =
                prepareProgressForFinishResume(baseProg, VirtualDesktopPresence::onOtherDesktop);
            expect(resumed.requireDestinationGuidProof,
                   "onOtherDesktop finish resume must enable requireDestinationGuidProof");
            expect(!resumed.hasMoveTargetGuid
                   && isNullGuid(resumed.moveTargetGuid)
                   && resumed.moveSource == RevealMoveSource::none
                   && !resumed.probeFinished
                   && !resumed.probeSucceeded
                   && !resumed.probeMoveExhausted,
                   "onOtherDesktop finish resume with moveTargetGuid must clear move target and probe state");
            expect(resumed.requireTopmost == baseProg.requireTopmost
                   && resumed.triedNonTopmostBootstrap == baseProg.triedNonTopmostBootstrap
                   && resumed.registryMoveExhausted == baseProg.registryMoveExhausted
                   && resumed.registryMoveAttempts == baseProg.registryMoveAttempts
                   && resumed.probeMoveAttempts == baseProg.probeMoveAttempts
                   && resumed.reprobedAfterMove == baseProg.reprobedAfterMove,
                   "onOtherDesktop finish resume with moveTargetGuid must preserve bootstrap, attempt counters, and reprobedAfterMove");
        }

        // hasConsistentDesktopProvenance
        {
            static_assert(!hasConsistentDesktopProvenance(false, kDesktop1, false, kDesktop1));
            static_assert(!hasConsistentDesktopProvenance(false, kDesktop1, true, kDesktop1));
            static_assert(!hasConsistentDesktopProvenance(true, kDesktop1, false, kDesktop1));
            static_assert(!hasConsistentDesktopProvenance(true, kNullGuid, true, kDesktop1));
            static_assert(!hasConsistentDesktopProvenance(true, kDesktop1, true, kNullGuid));
            static_assert(!hasConsistentDesktopProvenance(true, kNullGuid, true, kNullGuid));
            static_assert(!hasConsistentDesktopProvenance(true, kDesktop1, true, kDesktop2));
            static_assert(hasConsistentDesktopProvenance(true, kDesktop1, true, kDesktop1));

            expect(!hasConsistentDesktopProvenance(false, kDesktop1, false, kDesktop1),
                   "hasConsistentDesktopProvenance must return false when both GUIDs are missing");
            expect(!hasConsistentDesktopProvenance(false, kDesktop1, true, kDesktop1),
                   "hasConsistentDesktopProvenance must return false when pre-render GUID is missing");
            expect(!hasConsistentDesktopProvenance(true, kDesktop1, false, kDesktop1),
                   "hasConsistentDesktopProvenance must return false when post-render GUID is missing");
            expect(!hasConsistentDesktopProvenance(true, kNullGuid, true, kDesktop1),
                   "hasConsistentDesktopProvenance must return false when pre-render GUID is null");
            expect(!hasConsistentDesktopProvenance(true, kDesktop1, true, kNullGuid),
                   "hasConsistentDesktopProvenance must return false when post-render GUID is null");
            expect(!hasConsistentDesktopProvenance(true, kNullGuid, true, kNullGuid),
                   "hasConsistentDesktopProvenance must return false when both GUIDs are null");
            expect(!hasConsistentDesktopProvenance(true, kDesktop1, true, kDesktop2),
                   "hasConsistentDesktopProvenance must return false when pre/post GUIDs differ");
            expect(hasConsistentDesktopProvenance(true, kDesktop1, true, kDesktop1),
                   "hasConsistentDesktopProvenance must return true for identical non-null GUIDs");
        }

        // missingOrChangedProvenance == true with missing/null GUID on onCurrent:
        // enables requireDestinationGuidProof while preserving moveTarget/probe state (even when !reprobedAfterMove)
        {
            RevealProgress freshProbeProg = baseProg;
            freshProbeProg.reprobedAfterMove = false;

            const RevealProgress resumedMissing = prepareProgressForFinishResume(
                freshProbeProg, VirtualDesktopPresence::onCurrent, true, false, kNullGuid);
            expect(resumedMissing.requireDestinationGuidProof,
                   "onCurrent finish resume with missing GUID must enable requireDestinationGuidProof");
            expect(resumedMissing.hasMoveTargetGuid == freshProbeProg.hasMoveTargetGuid
                   && guidsEqual(resumedMissing.moveTargetGuid, freshProbeProg.moveTargetGuid)
                   && resumedMissing.moveSource == freshProbeProg.moveSource
                   && resumedMissing.probeFinished == freshProbeProg.probeFinished
                   && resumedMissing.probeSucceeded == freshProbeProg.probeSucceeded
                   && resumedMissing.probeMoveExhausted == freshProbeProg.probeMoveExhausted
                   && resumedMissing.requireTopmost == freshProbeProg.requireTopmost
                   && resumedMissing.triedNonTopmostBootstrap == freshProbeProg.triedNonTopmostBootstrap
                   && resumedMissing.registryMoveExhausted == freshProbeProg.registryMoveExhausted
                   && resumedMissing.registryMoveAttempts == freshProbeProg.registryMoveAttempts
                   && resumedMissing.probeMoveAttempts == freshProbeProg.probeMoveAttempts
                   && !resumedMissing.reprobedAfterMove,
                   "onCurrent finish resume with missing GUID must preserve move target, probe state, and reprobedAfterMove");

            const RevealProgress resumedNull = prepareProgressForFinishResume(
                freshProbeProg, VirtualDesktopPresence::onCurrent, true, true, kNullGuid);
            expect(resumedNull.requireDestinationGuidProof
                   && resumedNull.hasMoveTargetGuid
                   && guidsEqual(resumedNull.moveTargetGuid, kDesktop2)
                   && resumedNull.moveSource == RevealMoveSource::probe
                   && resumedNull.probeFinished
                   && resumedNull.probeSucceeded
                   && resumedNull.probeMoveExhausted
                   && !resumedNull.reprobedAfterMove,
                   "onCurrent finish resume with null actual GUID must treat GUID as missing and preserve target/probe state");

            const RevealProgress resumedMatching = prepareProgressForFinishResume(
                freshProbeProg, VirtualDesktopPresence::onCurrent, false, true, kDesktop2);
            expect(!resumedMatching.requireDestinationGuidProof
                   && resumedMatching.hasMoveTargetGuid
                   && guidsEqual(resumedMatching.moveTargetGuid, kDesktop2)
                   && resumedMatching.moveSource == RevealMoveSource::probe
                   && resumedMatching.probeFinished
                   && resumedMatching.probeSucceeded
                   && resumedMatching.probeMoveExhausted
                   && !resumedMatching.reprobedAfterMove,
                   "onCurrent finish resume with matching target GUID must preserve target/probe state");
        }

        // Confirmed mismatch on onCurrent (actualDesktopGuid == kDesktop1 != moveTargetGuid == kDesktop2):
        // when !reprobedAfterMove, clears target/probe state, enables GUID proof, and sets reprobedAfterMove for probe source.
        {
            RevealProgress freshProbeProg = baseProg;
            freshProbeProg.reprobedAfterMove = false;

            const RevealProgress resumedMismatch = prepareProgressForFinishResume(
                freshProbeProg, VirtualDesktopPresence::onCurrent, false, true, kDesktop1);
            expect(resumedMismatch.requireDestinationGuidProof,
                   "onCurrent confirmed mismatch must enable requireDestinationGuidProof");
            expect(resumedMismatch.reprobedAfterMove,
                   "onCurrent confirmed mismatch for probe move must set reprobedAfterMove=true");
            expect(!resumedMismatch.hasMoveTargetGuid
                   && isNullGuid(resumedMismatch.moveTargetGuid)
                   && resumedMismatch.moveSource == RevealMoveSource::none
                   && !resumedMismatch.probeFinished
                   && !resumedMismatch.probeSucceeded
                   && !resumedMismatch.probeMoveExhausted,
                   "onCurrent confirmed mismatch when !reprobedAfterMove must clear move target and probe state");
            expect(resumedMismatch.requireTopmost == freshProbeProg.requireTopmost
                   && resumedMismatch.triedNonTopmostBootstrap == freshProbeProg.triedNonTopmostBootstrap
                   && resumedMismatch.registryMoveExhausted == freshProbeProg.registryMoveExhausted
                   && resumedMismatch.registryMoveAttempts == freshProbeProg.registryMoveAttempts
                   && resumedMismatch.probeMoveAttempts == freshProbeProg.probeMoveAttempts,
                   "onCurrent confirmed mismatch must preserve bootstrap and attempt counters");

            // Registry-sourced confirmed mismatch clears target/probe state without consuming probe's reprobedAfterMove budget
            RevealProgress freshRegistryProg = freshProbeProg;
            freshRegistryProg.moveSource = RevealMoveSource::registry;
            const RevealProgress resumedRegMismatch = prepareProgressForFinishResume(
                freshRegistryProg, VirtualDesktopPresence::onCurrent, false, true, kDesktop1);
            expect(resumedRegMismatch.requireDestinationGuidProof
                   && !resumedRegMismatch.reprobedAfterMove
                   && !resumedRegMismatch.hasMoveTargetGuid
                   && isNullGuid(resumedRegMismatch.moveTargetGuid)
                   && resumedRegMismatch.moveSource == RevealMoveSource::none
                   && !resumedRegMismatch.probeFinished
                   && !resumedRegMismatch.probeSucceeded
                   && !resumedRegMismatch.probeMoveExhausted,
                   "onCurrent confirmed mismatch for registry move must clear target/probe state without setting reprobedAfterMove");

            // Bounded to 1 reprobe: once reprobedAfterMove == true already, confirmed mismatch must NOT clear target/probe again
            const RevealProgress resumedAlreadyReprobed = prepareProgressForFinishResume(
                baseProg, VirtualDesktopPresence::onCurrent, true, true, kDesktop1);
            expect(resumedAlreadyReprobed.requireDestinationGuidProof
                   && resumedAlreadyReprobed.reprobedAfterMove
                   && resumedAlreadyReprobed.hasMoveTargetGuid
                   && guidsEqual(resumedAlreadyReprobed.moveTargetGuid, kDesktop2)
                   && resumedAlreadyReprobed.moveSource == RevealMoveSource::probe
                   && resumedAlreadyReprobed.probeFinished
                   && resumedAlreadyReprobed.probeSucceeded
                   && resumedAlreadyReprobed.probeMoveExhausted,
                   "onCurrent confirmed mismatch when reprobedAfterMove==true must NOT clear target/probe state again");
        }

        // onOtherDesktop with hasMoveTargetGuid == false: enables GUID proof and preserves probe flags
        {
            RevealProgress noTargetProg = baseProg;
            noTargetProg.hasMoveTargetGuid = false;
            noTargetProg.moveTargetGuid = kNullGuid;
            noTargetProg.moveSource = RevealMoveSource::none;

            const RevealProgress resumed =
                prepareProgressForFinishResume(noTargetProg, VirtualDesktopPresence::onOtherDesktop);
            expect(resumed.requireDestinationGuidProof,
                   "onOtherDesktop finish resume without moveTargetGuid must enable requireDestinationGuidProof");
            expect(!resumed.hasMoveTargetGuid
                   && isNullGuid(resumed.moveTargetGuid)
                   && resumed.moveSource == RevealMoveSource::none
                   && resumed.probeFinished == noTargetProg.probeFinished
                   && resumed.probeSucceeded == noTargetProg.probeSucceeded
                   && resumed.probeMoveExhausted == noTargetProg.probeMoveExhausted
                   && resumed.triedNonTopmostBootstrap == noTargetProg.triedNonTopmostBootstrap
                   && resumed.registryMoveExhausted == noTargetProg.registryMoveExhausted
                   && resumed.registryMoveAttempts == noTargetProg.registryMoveAttempts
                   && resumed.probeMoveAttempts == noTargetProg.probeMoveAttempts
                   && resumed.reprobedAfterMove == noTargetProg.reprobedAfterMove,
                   "onOtherDesktop finish resume without moveTargetGuid must preserve existing probe state");
        }
    }

    // 4. PreparingHudRecoveryTracker
    {
        constexpr std::uint32_t kZeroSessionId = 0u;
        constexpr std::uint32_t kSessionA = 11u;
        constexpr std::uint32_t kSessionB = 12u;
        constexpr std::uint32_t kCloseSeq1 = 3u;
        constexpr std::uint32_t kCloseSeq2 = 4u;
        constexpr int kZeroMaxAttempts = 0;
        constexpr int kNegativeMaxAttempts = -1;

        PreparingHudRecoveryTracker tracker{};
        expect(tracker.sessionId == 0u && tracker.closeSeq == 0u && tracker.attempts == 0 && !tracker.hadRetry
               && tracker.attemptsFor(kSessionA, kCloseSeq1) == 0
               && !tracker.consumeHadRetry(kSessionA, kCloseSeq1),
               "Default PreparingHudRecoveryTracker must start empty");

        // Refuses sid == 0 and maxAttempts <= 0
        expect(!tracker.tryConsume(kZeroSessionId, kCloseSeq1, kMaxPreparingHudPlacementRecoveries),
               "PreparingHudRecoveryTracker must refuse sid == 0");
        expect(!tracker.tryConsume(kSessionA, kCloseSeq1, kZeroMaxAttempts),
               "PreparingHudRecoveryTracker must refuse maxAttempts == 0");
        expect(!tracker.tryConsume(kSessionA, kCloseSeq1, kNegativeMaxAttempts),
               "PreparingHudRecoveryTracker must refuse negative maxAttempts");
        expect(tracker.sessionId == 0u && tracker.attempts == 0 && !tracker.hadRetry,
               "Refused tryConsume calls must leave tracker state unchanged");

        // Consumes 1..kMaxPreparingHudPlacementRecoveries and rejects kMaxPreparingHudPlacementRecoveries + 1
        for (int attempt = 1; attempt <= kMaxPreparingHudPlacementRecoveries; ++attempt) {
            expect(tracker.tryConsume(kSessionA, kCloseSeq1, kMaxPreparingHudPlacementRecoveries),
                   "tryConsume within budget must succeed");
            expect(tracker.attemptsFor(kSessionA, kCloseSeq1) == attempt,
                   "attemptsFor must report exact consumed count");
            expect(tracker.attemptsFor(kZeroSessionId, kCloseSeq1) == 0
                   && tracker.attemptsFor(kSessionB, kCloseSeq1) == 0
                   && tracker.attemptsFor(kSessionA, kCloseSeq2) == 0,
                   "attemptsFor must return 0 for mismatched or zero session/closeSeq");
        }
        expect(!tracker.tryConsume(kSessionA, kCloseSeq1, kMaxPreparingHudPlacementRecoveries),
               "tryConsume at kMaxPreparingHudPlacementRecoveries + 1 must be rejected");
        expect(tracker.attemptsFor(kSessionA, kCloseSeq1) == kMaxPreparingHudPlacementRecoveries,
               "Rejected attempt must not increment attempts count");

        // consumeHadRetry returns false for wrong sid/closeSeq, true ONCE for matching pair, then false
        expect(!tracker.consumeHadRetry(kZeroSessionId, kCloseSeq1)
               && !tracker.consumeHadRetry(kSessionB, kCloseSeq1)
               && !tracker.consumeHadRetry(kSessionA, kCloseSeq2),
               "consumeHadRetry must return false for zero or mismatched sid/closeSeq without clearing");
        expect(tracker.consumeHadRetry(kSessionA, kCloseSeq1),
               "consumeHadRetry must return true once for matching sid/closeSeq");
        expect(!tracker.consumeHadRetry(kSessionA, kCloseSeq1),
               "Second consumeHadRetry must return false");
        expect(tracker.attemptsFor(kSessionA, kCloseSeq1) == kMaxPreparingHudPlacementRecoveries,
               "consumeHadRetry must preserve attempts count");

        // Switching sessionId resets attempts and hadRetry
        expect(tracker.tryConsume(kSessionB, kCloseSeq1, kMaxPreparingHudPlacementRecoveries),
               "Switching sessionId must reset attempts and allow new consumption");
        expect(tracker.attemptsFor(kSessionB, kCloseSeq1) == 1
               && tracker.attemptsFor(kSessionA, kCloseSeq1) == 0
               && tracker.hadRetry,
               "Switching sessionId must track new session with attempts=1 and hadRetry=true");

        // Switching closeSeq resets attempts and hadRetry even after prior closeSeq is exhausted
        for (int attempt = 2; attempt <= kMaxPreparingHudPlacementRecoveries; ++attempt) {
            expect(tracker.tryConsume(kSessionB, kCloseSeq1, kMaxPreparingHudPlacementRecoveries),
                   "Remaining attempts on SessionB/closeSeq1 must succeed");
        }
        expect(!tracker.tryConsume(kSessionB, kCloseSeq1, kMaxPreparingHudPlacementRecoveries),
               "Exhausted SessionB/closeSeq1 must reject further attempts");
        expect(tracker.tryConsume(kSessionB, kCloseSeq2, kMaxPreparingHudPlacementRecoveries),
               "Switching closeSeq must reset attempts and allow consumption");
        expect(tracker.attemptsFor(kSessionB, kCloseSeq2) == 1
               && tracker.attemptsFor(kSessionB, kCloseSeq1) == 0
               && !tracker.consumeHadRetry(kSessionB, kCloseSeq1)
               && tracker.consumeHadRetry(kSessionB, kCloseSeq2)
               && !tracker.consumeHadRetry(kSessionB, kCloseSeq2),
               "Switching closeSeq must reset attempts and hadRetry cleanly");

        // clear() resets all fields
        expect(tracker.tryConsume(kSessionB, kCloseSeq2, kMaxPreparingHudPlacementRecoveries),
               "Setup attempt before clear() must succeed");
        tracker.clear();
        expect(tracker.sessionId == 0u && tracker.closeSeq == 0u && tracker.attempts == 0 && !tracker.hadRetry
               && tracker.attemptsFor(kSessionB, kCloseSeq2) == 0
               && !tracker.consumeHadRetry(kSessionB, kCloseSeq2),
               "clear() must reset all PreparingHudRecoveryTracker fields");
    }

    // 5. shouldAttachHudDiagnosticToSession & formatHudPlacementDiagnosticJson
    {
        static_assert(!shouldAttachHudDiagnosticToSession(0u, 0u));
        static_assert(!shouldAttachHudDiagnosticToSession(0u, 1u));
        static_assert(!shouldAttachHudDiagnosticToSession(1u, 0u));
        static_assert(!shouldAttachHudDiagnosticToSession(1u, 2u));
        static_assert(shouldAttachHudDiagnosticToSession(2u, 2u));

        expect(!shouldAttachHudDiagnosticToSession(0u, 0u)
               && !shouldAttachHudDiagnosticToSession(0u, 1u)
               && !shouldAttachHudDiagnosticToSession(1u, 0u)
               && !shouldAttachHudDiagnosticToSession(1u, 2u),
               "shouldAttachHudDiagnosticToSession must reject zero or mismatched session IDs");
        expect(shouldAttachHudDiagnosticToSession(2u, 2u),
               "shouldAttachHudDiagnosticToSession must accept matching non-zero session IDs");

        constexpr std::wstring_view kSessionId = L"133700000000000000-4242-2";
        constexpr std::string_view kRelativeToLockField = "\"relative_to_lock_ms\"";
        constexpr ULONGLONG kElapsedNoRelMs = 123u;
        constexpr DWORD kRevealElapsedSampleMs = 46u;
        constexpr int kRecoveryAttemptSample = 1;

        // Exact JSON string without relative_to_lock_ms
        {
            HudPlacementDiagnostic diag{};
            diag.outcome = HudPlacementOutcome::retryReveal;
            diag.site = HudPlacementSite::finishPostRender;
            diag.visible = true;
            diag.iconic = false;
            diag.cloaked = true;
            diag.cloakedValue = kDwmCloakQueryFailedSentinel;
            diag.presence = VirtualDesktopPresence::notTrackedByShell;
            diag.vdmHr = TYPE_E_ELEMENTNOTFOUND;
            diag.topmost = false;
            diag.revealElapsedMs = kRevealElapsedSampleMs;
            diag.recoveryAttempt = kRecoveryAttemptSample;

            const std::string expected =
                "{\"session\":\"133700000000000000-4242-2\",\"elapsed_ms\":123,\"phase\":\"preparing\","
                "\"event\":\"hud_placement_diagnostic\",\"outcome\":\"retry_reveal\","
                "\"site\":\"finish_post_render\",\"visible\":true,\"iconic\":false,\"cloaked\":true,"
                "\"cloaked_value\":4294967295,\"presence\":\"not_tracked\",\"vdm_hr\":\"0x8002802b\","
                "\"vdm_query_skipped\":false,\"topmost\":false,\"guid_proof\":\"not_checked\","
                "\"reveal_elapsed_ms\":46,\"recovery_attempt\":1}\n";
            const std::string actual = formatHudPlacementDiagnosticJson(
                kSessionId, kElapsedNoRelMs, std::nullopt, Phase::preparing, diag);
            expect(actual == expected && actual.find(kRelativeToLockField) == std::string::npos,
                   "formatHudPlacementDiagnosticJson exact mismatch without relative_to_lock_ms");
        }

        // Exact JSON string WITH relative_to_lock_ms (negative and positive values)
        {
            constexpr ULONGLONG kElapsedNegRelMs = 710u;
            constexpr ULONGLONG kElapsedPosRelMs = 1250u;
            constexpr std::int64_t kNegativeRelativeMs = -15;
            constexpr std::int64_t kPositiveRelativeMs = 500;
            constexpr DWORD kFailedRevealElapsedMs = 700u;
            constexpr int kFailedRecoveryAttempt = 6;

            HudPlacementDiagnostic diag{};
            diag.outcome = HudPlacementOutcome::failed;
            diag.site = HudPlacementSite::veilSettleHudLost;
            diag.visible = false;
            diag.iconic = true;
            diag.cloaked = false;
            diag.cloakedValue = 0u;
            diag.presence = VirtualDesktopPresence::onOtherDesktop;
            diag.vdmHr = S_OK;
            diag.topmost = true;
            diag.revealElapsedMs = kFailedRevealElapsedMs;
            diag.recoveryAttempt = kFailedRecoveryAttempt;

            const std::string expectedNeg =
                "{\"session\":\"133700000000000000-4242-2\",\"elapsed_ms\":710,\"relative_to_lock_ms\":-15,"
                "\"phase\":\"preparing\",\"event\":\"hud_placement_diagnostic\",\"outcome\":\"failed\","
                "\"site\":\"veil_settle_hud_lost\",\"visible\":false,\"iconic\":true,\"cloaked\":false,"
                "\"cloaked_value\":0,\"presence\":\"on_other\",\"vdm_hr\":\"0x00000000\","
                "\"vdm_query_skipped\":false,\"topmost\":true,\"guid_proof\":\"not_checked\","
                "\"reveal_elapsed_ms\":700,\"recovery_attempt\":6}\n";
            const std::string actualNeg = formatHudPlacementDiagnosticJson(
                kSessionId, kElapsedNegRelMs, kNegativeRelativeMs, Phase::preparing, diag);
            expect(actualNeg == expectedNeg,
                   "formatHudPlacementDiagnosticJson exact mismatch with negative relative_to_lock_ms");

            const std::string expectedPos =
                "{\"session\":\"133700000000000000-4242-2\",\"elapsed_ms\":1250,\"relative_to_lock_ms\":500,"
                "\"phase\":\"locked\",\"event\":\"hud_placement_diagnostic\",\"outcome\":\"failed\","
                "\"site\":\"veil_settle_hud_lost\",\"visible\":false,\"iconic\":true,\"cloaked\":false,"
                "\"cloaked_value\":0,\"presence\":\"on_other\",\"vdm_hr\":\"0x00000000\","
                "\"vdm_query_skipped\":false,\"topmost\":true,\"guid_proof\":\"not_checked\","
                "\"reveal_elapsed_ms\":700,\"recovery_attempt\":6}\n";
            const std::string actualPos = formatHudPlacementDiagnosticJson(
                kSessionId, kElapsedPosRelMs, kPositiveRelativeMs, Phase::locked, diag);
            expect(actualPos == expectedPos,
                   "formatHudPlacementDiagnosticJson exact mismatch with positive relative_to_lock_ms");
        }

        // Escaped sessionId containing quote, backslash, and control character 0x07
        {
            constexpr std::wstring_view kEscapedSessionId = L"s\"\\a\x07";
            constexpr ULONGLONG kEscapedElapsedMs = 5u;

            HudPlacementDiagnostic diag{};
            diag.outcome = HudPlacementOutcome::recovered;
            diag.site = HudPlacementSite::finishPreRender;
            diag.visible = true;
            diag.iconic = false;
            diag.cloaked = false;
            diag.cloakedValue = 0u;
            diag.presence = VirtualDesktopPresence::onCurrent;
            diag.vdmHr = S_OK;
            diag.topmost = true;
            diag.revealElapsedMs = 12u;
            diag.recoveryAttempt = 2;

            const std::string expected =
                "{\"session\":\"s\\\"\\\\a\\u0007\",\"elapsed_ms\":5,\"phase\":\"preparing\","
                "\"event\":\"hud_placement_diagnostic\",\"outcome\":\"recovered\","
                "\"site\":\"finish_pre_render\",\"visible\":true,\"iconic\":false,\"cloaked\":false,"
                "\"cloaked_value\":0,\"presence\":\"on_current\",\"vdm_hr\":\"0x00000000\","
                "\"vdm_query_skipped\":false,\"topmost\":true,\"guid_proof\":\"not_checked\","
                "\"reveal_elapsed_ms\":12,\"recovery_attempt\":2}\n";
            const std::string actual = formatHudPlacementDiagnosticJson(
                kEscapedSessionId, kEscapedElapsedMs, std::nullopt, Phase::preparing, diag);
            expect(actual == expected,
                   "formatHudPlacementDiagnosticJson must escape quotes, backslashes, and control chars in sessionId");
        }

        // Exhaustive enum name serialization: all 3 outcomes, all 11 sites, all 4 virtual desktop presences
        {
            constexpr ULONGLONG kEnumCheckElapsedMs = 10u;

            struct OutcomeCase {
                HudPlacementOutcome outcome;
                const char* expectedName;
            };
            constexpr OutcomeCase kOutcomeCases[] = {
                {HudPlacementOutcome::retryReveal, "retry_reveal"},
                {HudPlacementOutcome::recovered, "recovered"},
                {HudPlacementOutcome::failed, "failed"}
            };
            for (const auto& oc : kOutcomeCases) {
                HudPlacementDiagnostic diag{};
                diag.outcome = oc.outcome;
                diag.site = HudPlacementSite::finishPostRender;
                diag.presence = VirtualDesktopPresence::onCurrent;
                const std::string expected =
                    std::string("{\"session\":\"133700000000000000-4242-2\",\"elapsed_ms\":10,\"phase\":\"preparing\","
                                "\"event\":\"hud_placement_diagnostic\",\"outcome\":\"")
                    + oc.expectedName
                    + "\",\"site\":\"finish_post_render\",\"visible\":false,\"iconic\":false,\"cloaked\":false,"
                      "\"cloaked_value\":0,\"presence\":\"on_current\",\"vdm_hr\":\"0x00000000\","
                      "\"vdm_query_skipped\":false,\"topmost\":false,\"guid_proof\":\"not_checked\","
                      "\"reveal_elapsed_ms\":0,\"recovery_attempt\":0}\n";
                const std::string actual = formatHudPlacementDiagnosticJson(
                    kSessionId, kEnumCheckElapsedMs, std::nullopt, Phase::preparing, diag);
                expect(actual == expected, "formatHudPlacementDiagnosticJson HudPlacementOutcome name mismatch");
            }

            struct SiteCase {
                HudPlacementSite site;
                const char* expectedName;
            };
            constexpr SiteCase kSiteCases[] = {
                {HudPlacementSite::finishPreRender, "finish_pre_render"},
                {HudPlacementSite::finishPostRender, "finish_post_render"},
                {HudPlacementSite::revealDeadline, "reveal_deadline"},
                {HudPlacementSite::revealTimer, "reveal_timer"},
                {HudPlacementSite::applySnapshotPre, "apply_snapshot_pre"},
                {HudPlacementSite::applySnapshotPost, "apply_snapshot_post"},
                {HudPlacementSite::verifyPreRender, "verify_pre_render"},
                {HudPlacementSite::verifyPostRender, "verify_post_render"},
                {HudPlacementSite::renderVerify, "render_verify"},
                {HudPlacementSite::veilSettleHudLost, "veil_settle_hud_lost"},
                {HudPlacementSite::lockedTrayOpen, "locked_tray_open"}
            };
            for (const auto& sc : kSiteCases) {
                HudPlacementDiagnostic diag{};
                diag.outcome = HudPlacementOutcome::failed;
                diag.site = sc.site;
                diag.presence = VirtualDesktopPresence::onCurrent;
                const std::string expected =
                    std::string("{\"session\":\"133700000000000000-4242-2\",\"elapsed_ms\":10,\"phase\":\"preparing\","
                                "\"event\":\"hud_placement_diagnostic\",\"outcome\":\"failed\",\"site\":\"")
                    + sc.expectedName
                    + "\",\"visible\":false,\"iconic\":false,\"cloaked\":false,"
                      "\"cloaked_value\":0,\"presence\":\"on_current\",\"vdm_hr\":\"0x00000000\","
                      "\"vdm_query_skipped\":false,\"topmost\":false,\"guid_proof\":\"not_checked\","
                      "\"reveal_elapsed_ms\":0,\"recovery_attempt\":0}\n";
                const std::string actual = formatHudPlacementDiagnosticJson(
                    kSessionId, kEnumCheckElapsedMs, std::nullopt, Phase::preparing, diag);
                expect(actual == expected, "formatHudPlacementDiagnosticJson HudPlacementSite name mismatch");
            }

            struct PresenceCase {
                VirtualDesktopPresence presence;
                const char* expectedName;
            };
            constexpr PresenceCase kPresenceCases[] = {
                {VirtualDesktopPresence::onCurrent, "on_current"},
                {VirtualDesktopPresence::onOtherDesktop, "on_other"},
                {VirtualDesktopPresence::notTrackedByShell, "not_tracked"},
                {VirtualDesktopPresence::comError, "com_error"}
            };
            for (const auto& pc : kPresenceCases) {
                HudPlacementDiagnostic diag{};
                diag.outcome = HudPlacementOutcome::failed;
                diag.site = HudPlacementSite::finishPostRender;
                diag.presence = pc.presence;
                const std::string expected =
                    std::string("{\"session\":\"133700000000000000-4242-2\",\"elapsed_ms\":10,\"phase\":\"preparing\","
                                "\"event\":\"hud_placement_diagnostic\",\"outcome\":\"failed\","
                                "\"site\":\"finish_post_render\",\"visible\":false,\"iconic\":false,\"cloaked\":false,"
                                "\"cloaked_value\":0,\"presence\":\"")
                    + pc.expectedName
                    + "\",\"vdm_hr\":\"0x00000000\",\"vdm_query_skipped\":false,\"topmost\":false,"
                      "\"guid_proof\":\"not_checked\",\"reveal_elapsed_ms\":0,\"recovery_attempt\":0}\n";
                const std::string actual = formatHudPlacementDiagnosticJson(
                    kSessionId, kEnumCheckElapsedMs, std::nullopt, Phase::preparing, diag);
                expect(actual == expected, "formatHudPlacementDiagnosticJson VirtualDesktopPresence name mismatch");
            }

            struct GuidProofCase {
                DesktopGuidProofStatus status;
                const char* expectedName;
            };
            constexpr GuidProofCase kGuidProofCases[] = {
                {DesktopGuidProofStatus::notChecked, "not_checked"},
                {DesktopGuidProofStatus::valid, "valid"},
                {DesktopGuidProofStatus::missing, "missing"},
                {DesktopGuidProofStatus::mismatched, "mismatched"}
            };
            for (const auto& gc : kGuidProofCases) {
                HudPlacementDiagnostic diag{};
                diag.outcome = HudPlacementOutcome::failed;
                diag.site = HudPlacementSite::finishPostRender;
                diag.presence = VirtualDesktopPresence::onCurrent;
                diag.guidProof = gc.status;
                const std::string expected =
                    std::string("{\"session\":\"133700000000000000-4242-2\",\"elapsed_ms\":10,\"phase\":\"preparing\","
                                "\"event\":\"hud_placement_diagnostic\",\"outcome\":\"failed\","
                                "\"site\":\"finish_post_render\",\"visible\":false,\"iconic\":false,\"cloaked\":false,"
                                "\"cloaked_value\":0,\"presence\":\"on_current\",\"vdm_hr\":\"0x00000000\","
                                "\"vdm_query_skipped\":false,\"topmost\":false,\"guid_proof\":\"")
                    + gc.expectedName
                    + "\",\"reveal_elapsed_ms\":0,\"recovery_attempt\":0}\n";
                const std::string actual = formatHudPlacementDiagnosticJson(
                    kSessionId, kEnumCheckElapsedMs, std::nullopt, Phase::preparing, diag);
                expect(actual == expected, "formatHudPlacementDiagnosticJson DesktopGuidProofStatus name mismatch");
            }

            // Skipped desktop query emits "vdm_query_skipped":true and "guid_proof":"not_checked"
            {
                HudPlacementDiagnostic diag{};
                diag.outcome = HudPlacementOutcome::failed;
                diag.site = HudPlacementSite::renderVerify;
                diag.visible = false;
                diag.presence = VirtualDesktopPresence::notTrackedByShell;
                diag.vdmHr = S_OK;
                diag.vdmQuerySkipped = true;
                diag.topmost = false;
                diag.guidProof = DesktopGuidProofStatus::notChecked;

                const std::string expected =
                    "{\"session\":\"133700000000000000-4242-2\",\"elapsed_ms\":10,\"phase\":\"preparing\","
                    "\"event\":\"hud_placement_diagnostic\",\"outcome\":\"failed\","
                    "\"site\":\"render_verify\",\"visible\":false,\"iconic\":false,\"cloaked\":false,"
                    "\"cloaked_value\":0,\"presence\":\"not_tracked\",\"vdm_hr\":\"0x00000000\","
                    "\"vdm_query_skipped\":true,\"topmost\":false,\"guid_proof\":\"not_checked\","
                    "\"reveal_elapsed_ms\":0,\"recovery_attempt\":0}\n";
                const std::string actual = formatHudPlacementDiagnosticJson(
                    kSessionId, kEnumCheckElapsedMs, std::nullopt, Phase::preparing, diag);
                expect(actual == expected,
                       "formatHudPlacementDiagnosticJson vdmQuerySkipped=true exact serialization mismatch");
            }
        }
    }

    // 6. PendingCancelDelivery state machine & injected post-failure retry flow
    {
        constexpr std::uint32_t kZeroSessionId = 0u;
        constexpr std::uint32_t kSessionA = 21u;
        constexpr std::uint32_t kSessionB = 22u;
        constexpr std::uint32_t kCloseSeq0 = 0u;
        constexpr std::uint32_t kCloseSeq1 = 1u;
        constexpr std::uint32_t kCloseToken1 = 1u;
        constexpr std::uint32_t kCloseToken2 = 2u;

        // Compile-time constexpr verification of PendingCancelDelivery basics
        constexpr auto kDefaultPending = PendingCancelDelivery{};
        static_assert(!kDefaultPending.active());
        static_assert(kDefaultPending.kind == PendingCancelKind::none);
        static_assert(!kDefaultPending.matchesHudSession(kZeroSessionId, kCloseSeq0));
        static_assert(!kDefaultPending.matchesHudSession(kSessionA, kCloseSeq0));

        PendingCancelDelivery basic{};
        basic.armHudSession(kZeroSessionId, kCloseSeq0, RenderFailureStage::hudDesktopPlacement);
        expect(!basic.active() && basic.kind == PendingCancelKind::none,
               "armHudSession must ignore zero sessionId");
        basic.armHudSession(kSessionA, kCloseSeq0, RenderFailureStage::hudDesktopPlacement);
        expect(basic.active()
               && basic.kind == PendingCancelKind::hudSession
               && basic.matchesHudSession(kSessionA, kCloseSeq0)
               && !basic.matchesHudSession(kZeroSessionId, kCloseSeq0)
               && !basic.matchesHudSession(kSessionB, kCloseSeq0)
               && !basic.matchesHudSession(kSessionA, kCloseSeq1)
               && basic.issue == Issue::renderFailed
               && basic.stage == RenderFailureStage::hudDesktopPlacement
               && basic.closeToken == 0u,
               "armHudSession must arm hudSession with Issue::renderFailed and exact stage");
        basic.clearHudSessionOnly();
        expect(!basic.active() && basic.kind == PendingCancelKind::none,
               "clearHudSessionOnly must clear an armed hudSession");

        // Injected failing-post simulation harness
        struct DeliveredCancel {
            PendingCancelKind kind = PendingCancelKind::none;
            std::uint32_t sessionId = 0;
            Issue issue = Issue::none;
            RenderFailureStage stage = RenderFailureStage::none;
            std::uint32_t closeToken = 0;
        };

        bool workerQueueAccepts = false;
        int failedPostAttempts = 0;
        std::vector<DeliveredCancel> delivered;

        const auto postCancelSession = [&](std::uint32_t sid, Issue issue, RenderFailureStage stage) -> bool {
            if (!workerQueueAccepts) {
                ++failedPostAttempts;
                return false;
            }
            delivered.push_back({PendingCancelKind::hudSession, sid, issue, stage, 0u});
            return true;
        };
        const auto postCancelAll = [&](Issue issue, std::uint32_t token) -> bool {
            if (!workerQueueAccepts) {
                ++failedPostAttempts;
                return false;
            }
            delivered.push_back({PendingCancelKind::closeAll, 0u, issue, RenderFailureStage::none, token});
            return true;
        };

        PendingCancelDelivery pending{};
        CloseGate closeGate{};

        const auto requestHudSessionCancel = [&](std::uint32_t sid, std::uint32_t closeSeq, RenderFailureStage stage) {
            if (!postCancelSession(sid, Issue::renderFailed, stage)) {
                pending.armHudSession(sid, closeSeq, stage);
            } else {
                pending.clearHudSessionOnly();
            }
        };
        const auto hideToTray = [&]() -> std::uint32_t {
            const std::uint32_t token = closeGate.beginClose();
            if (!postCancelAll(Issue::cancelled, token)) {
                pending.armCloseAll(Issue::cancelled, token);
            } else {
                pending.clear();
            }
            return token;
        };
        const auto retryPendingCancel = [&]() -> bool {
            if (pending.kind == PendingCancelKind::hudSession) {
                if (postCancelSession(pending.sessionId, pending.issue, pending.stage)) {
                    pending.clear();
                    return true;
                }
                return false;
            }
            if (pending.kind == PendingCancelKind::closeAll) {
                if (postCancelAll(pending.issue, pending.closeToken)) {
                    pending.clear();
                    return true;
                }
                return false;
            }
            return false;
        };

        // Step 1: cancelSession post fails -> arms PendingCancelKind::hudSession
        workerQueueAccepts = false;
        requestHudSessionCancel(kSessionA, kCloseSeq0, RenderFailureStage::hudDesktopPlacement);
        expect(pending.active()
               && pending.kind == PendingCancelKind::hudSession
               && pending.matchesHudSession(kSessionA, kCloseSeq0)
               && pending.issue == Issue::renderFailed
               && pending.stage == RenderFailureStage::hudDesktopPlacement
               && delivered.empty()
               && failedPostAttempts == 1,
               "Failed cancelSession post must arm PendingCancelKind::hudSession");

        // Step 2: hideToTray() runs while worker queue still rejects cancel(Issue::cancelled, token)
        // -> upgrades/transfers retry to PendingCancelKind::closeAll (preserving token, NOT dropping unlock!)
        const std::uint32_t closeToken = hideToTray();
        expect(closeToken == kCloseToken1
               && pending.active()
               && pending.kind == PendingCancelKind::closeAll
               && pending.issue == Issue::cancelled
               && pending.closeToken == kCloseToken1
               && pending.sessionId == 0u
               && pending.closeSeq == 0u
               && pending.stage == RenderFailureStage::none
               && !pending.matchesHudSession(kSessionA, kCloseSeq0)
               && delivered.empty()
               && failedPostAttempts == 2,
               "Failed hideToTray cancel post must upgrade pending hudSession to closeAll preserving closeToken");

        // Step 3: Another armHudSession attempt does NOT downgrade closeAll
        requestHudSessionCancel(kSessionA, kCloseSeq0, RenderFailureStage::hudVerify);
        pending.armHudSession(kSessionB, kCloseSeq1, RenderFailureStage::veilPlacement);
        expect(pending.active()
               && pending.kind == PendingCancelKind::closeAll
               && pending.issue == Issue::cancelled
               && pending.closeToken == kCloseToken1
               && pending.sessionId == 0u
               && pending.stage == RenderFailureStage::none,
               "armHudSession must NEVER downgrade an armed closeAll");

        // Step 4: clearHudSessionOnly() preserves closeAll
        pending.clearHudSessionOnly();
        expect(pending.active()
               && pending.kind == PendingCancelKind::closeAll
               && pending.issue == Issue::cancelled
               && pending.closeToken == kCloseToken1,
               "clearHudSessionOnly must preserve an armed closeAll");

        // Step 5a: Retry while worker queue still rejects preserves closeAll
        expect(!retryPendingCancel()
               && pending.active()
               && pending.kind == PendingCancelKind::closeAll
               && pending.closeToken == kCloseToken1
               && delivered.empty(),
               "Failed retryPendingCancel must keep closeAll armed");

        // Step 5b: Subsequent retry posts cancel(Issue::cancelled, token) and succeeds -> clears cleanly
        workerQueueAccepts = true;
        expect(retryPendingCancel()
               && !pending.active()
               && pending.kind == PendingCancelKind::none
               && pending.closeToken == 0u
               && delivered.size() == 1
               && delivered.back().kind == PendingCancelKind::closeAll
               && delivered.back().issue == Issue::cancelled
               && delivered.back().closeToken == kCloseToken1,
               "Successful retryPendingCancel must deliver closeAll(Issue::cancelled, token) and clear state");

        // Additional check: hudSession retry succeeds cleanly when no hideToTray intervenes
        workerQueueAccepts = false;
        requestHudSessionCancel(kSessionB, kCloseSeq1, RenderFailureStage::hudVerify);
        expect(pending.matchesHudSession(kSessionB, kCloseSeq1),
               "Second failed cancelSession must arm hudSession for kSessionB");
        workerQueueAccepts = true;
        expect(retryPendingCancel()
               && !pending.active()
               && delivered.size() == 2
               && delivered.back().kind == PendingCancelKind::hudSession
               && delivered.back().sessionId == kSessionB
               && delivered.back().issue == Issue::renderFailed
               && delivered.back().stage == RenderFailureStage::hudVerify,
               "Successful hudSession retry must deliver cancelSession and clear state");

        // Additional check: immediate hideToTray success supersedes and clears an armed hudSession
        workerQueueAccepts = false;
        requestHudSessionCancel(kSessionB, kCloseSeq1, RenderFailureStage::hudDesktopPlacement);
        expect(pending.matchesHudSession(kSessionB, kCloseSeq1),
               "Setup armed hudSession before immediate hideToTray success");
        workerQueueAccepts = true;
        const std::uint32_t secondCloseToken = hideToTray();
        expect(secondCloseToken == kCloseToken2
               && !pending.active()
               && pending.kind == PendingCancelKind::none
               && delivered.size() == 3
               && delivered.back().kind == PendingCancelKind::closeAll
               && delivered.back().issue == Issue::cancelled
               && delivered.back().closeToken == kCloseToken2,
               "Immediate hideToTray success must clear any superseded pending hudSession");
    }
}

bool sameRect(const DipRect& expected, const DipRect& actual) {
    return expected.left == actual.left && expected.top == actual.top
        && expected.right == actual.right && expected.bottom == actual.bottom;
}

void testStableWindowsLayouts() {
    const struct {
        DipSize size;
        float keyboardDiameter;
        float pointerDiameter;
    } cases[] = {
        {{680, 588}, 292, 336},
        {{520, 460}, 164, 208},
        {{519, 460}, 288, 324},
        {{520, 459}, 287, 323},
        {{520, 430}, 258, 292},
        {{360, 300}, 128, 164},
        {{240, 220}, 48, 84},
        {{239, 220}, 64, 64},
        {{240, 219}, 64, 64},
        {{200, 160}, 50, 64},
        {{150, 150}, 40, 64}
    };
    for (const auto& test : cases) {
        const auto [w, h] = test.size;
        for (const auto targets : {LockTargets::keyboardOnly(), LockTargets::both(), LockTargets::pointerOnly()}) {
            const auto compute = [&](Phase phase, bool notice) {
                return GlassLayout::compute(w, h, phase, targets, AppPage::main, false, false, 0, notice);
            };
            const auto preparing = compute(Phase::preparing, false);
            const float expectedDiameter = targets.keyboard ? test.keyboardDiameter : test.pointerDiameter;
            expect(preparing.dialOuterRadius * 2 == expectedDiameter, "HUD orb must use the available stage up to its cap");
            expect(!preparing.titleRect.overlaps(preparing.closeButtonRect), "HUD title intrudes into the close slot");

            for (const auto phase : {Phase::preparing, Phase::locked}) {
                for (const bool notice : {false, true, false}) {
                    const auto layout = compute(phase, notice);
                    for (const auto member : {&GlassLayout::headerRect, &GlassLayout::iconBadgeRect,
                                              &GlassLayout::titleRect, &GlassLayout::dialAreaRect,
                                              &GlassLayout::countdownTextRect, &GlassLayout::dialSubtitleRect,
                                              &GlassLayout::holdSectionRect, &GlassLayout::holdLabelRect,
                                              &GlassLayout::holdBarRect, &GlassLayout::statusStripRect}) {
                        expect(sameRect(preparing.*member, layout.*member), "Notice or phase moved a HUD anchor");
                    }
                    expect(sameRect(layout.statusStripRect, layout.holdLabelRect), "UIA bounds must follow HUD guidance");
                    const bool showsNotice = phase == Phase::locked && targets.keyboard && notice;
                    const bool showsAction = phase == Phase::preparing || allowsPointerUnlock(targets);
                    expect(layout.bluetoothNoticeTitleRect.empty() == !showsNotice
                           && layout.bluetoothNoticeHintRect.empty() == !showsNotice,
                           "Only a locked keyboard session can expose a Bluetooth notice");
                    expect(layout.primaryActionRect.empty() == !showsAction
                           && layout.closeButtonRect.empty() == !showsAction
                           && layout.lockedFooterRect.empty() == showsAction,
                           "HUD action, footer, or close visibility changed");
                    const auto& bottom = showsAction ? layout.primaryActionRect : layout.lockedFooterRect;
                    expect(bottom.top == preparing.primaryActionRect.top
                           && bottom.bottom == preparing.primaryActionRect.bottom
                           && bottom.centerX() == preparing.primaryActionRect.centerX(),
                           "Action and safety footer must share the same bottom band");
                    const auto hit = [&](const DipRect& slot) {
                        return layout.hitTest(slot.centerX(), slot.centerY(), phase, targets,
                                              AppPage::main, false, false, false);
                    };
                    expect(hit(preparing.primaryActionRect) == (showsAction ? HitTarget::primaryAction : HitTarget::none)
                           && hit(preparing.closeButtonRect) == (showsAction ? HitTarget::closeButton : HitTarget::none),
                           "HUD phase changed a hit target or exposed a hidden control");
                    if (showsAction) {
                        expect(sameRect(layout.primaryActionRect, preparing.primaryActionRect)
                               && sameRect(layout.closeButtonRect, preparing.closeButtonRect),
                               "Visible HUD controls moved");
                    }
                    const DipRect regions[] = {
                        layout.headerRect, layout.dialAreaRect,
                        layout.bluetoothNoticeTitleRect, layout.bluetoothNoticeHintRect,
                        layout.holdLabelRect, layout.holdBarRect, bottom
                    };
                    expect(!layout.holdLabelRect.empty() && !layout.holdBarRect.empty() && !bottom.empty(),
                           "HUD guidance or bottom band is missing");
                    for (std::size_t i = 0; i < std::size(regions); ++i) {
                        expect(regions[i].inside(w, h), "HUD region escaped the viewport");
                        for (std::size_t j = i + 1; j < std::size(regions); ++j) {
                            expect(!regions[i].overlaps(regions[j]), "HUD regions overlap");
                        }
                    }
                }
            }
        }

        const auto settings = [&](Phase phase, bool link, float offset) {
            return GlassLayout::compute(w, h, phase, LockTargets::both(), AppPage::settings, link, false, offset);
        };
        const auto initial = settings(Phase::ready, false, 0);
        if (w == 360 && h == 300) {
            expect(initial.autoStartCardRect.height() == 68 && initial.settingsMaxScroll == 56,
                   "360x300 settings must retain the launch card's link-capable budget");
        }
        for (const float requested : {-1000.0f, 0.0f, initial.settingsMaxScroll * 0.5f,
                                      initial.settingsMaxScroll, 1000.0f}) {
            const auto before = settings(Phase::ready, false, requested);
            const auto withLink = settings(Phase::ready, true, before.settingsScrollOffset);
            expect(before.settingsScrollOffset == std::clamp(requested, 0.0f, initial.settingsMaxScroll),
                   "Settings clamp changed");
            expect(!withLink.startupSettingsRect.empty()
                   && !withLink.autoStartSwitchRect.overlaps(withLink.startupSettingsRect)
                   && !withLink.autoStartTextRect.overlaps(withLink.startupSettingsRect),
                   "Startup link overlaps the launch row");
            for (const auto phase : {Phase::ready, Phase::draining}) {
                for (const bool link : {false, true, false}) {
                    const auto layout = settings(phase, link, withLink.settingsScrollOffset);
                    expect(layout.settingsMaxScroll == initial.settingsMaxScroll
                           && layout.settingsScrollOffset == before.settingsScrollOffset,
                           "Startup link changed the scroll range or restored offset");
                    for (const auto member : {&GlassLayout::settingsViewportRect, &GlassLayout::lockCardRect,
                                              &GlassLayout::shortcutCardRect, &GlassLayout::autoStartCardRect,
                                              &GlassLayout::autoStartTextRect, &GlassLayout::autoStartSwitchRect}) {
                        const auto& original = before.*member;
                        const auto& current = layout.*member;
                        expect(sameRect(original, current), "Startup link moved a settings anchor");
                        for (const int dpi : {96, 120, 144, 192}) {
                            const RECT originalPx = dipToPxRect(original, dpi);
                            const RECT currentPx = dipToPxRect(current, dpi);
                            expect(EqualRect(&originalPx, &currentPx), "Startup link moved a settings pixel anchor");
                        }
                    }
                    expect(layout.startupSettingsRect.empty() == !link, "Hidden startup link published a rectangle");
                    const auto hit = [&](const DipRect& slot, bool showStartupLink) {
                        return layout.hitTest(slot.centerX(), slot.centerY(), phase, LockTargets::both(),
                                              AppPage::settings, showStartupLink, false, true);
                    };
                    const auto visible = [&](const DipRect& slot) {
                        return layout.settingsViewportRect.contains(slot.centerX(), slot.centerY());
                    };
                    const auto& linkSlot = withLink.startupSettingsRect;
                    const auto& switchSlot = withLink.autoStartSwitchRect;
                    expect(hit(linkSlot, link) == (phase == Phase::ready && link && visible(linkSlot)
                                                      ? HitTarget::startupSettings : HitTarget::none),
                           "Settings hit-test activated a hidden, offscreen, or disabled startup link");
                    if (!link) {
                        expect(hit(linkSlot, true) == HitTarget::none,
                               "A stale availability flag activated the hidden startup link");
                    }
                    expect(hit(switchSlot, link) == (phase == Phase::ready && visible(switchSlot)
                                                        ? HitTarget::autoStartSwitch : HitTarget::none),
                           "Settings hit-test changed startup switch availability");
                }
            }
        }

        const auto noLog = GlassLayout::compute(w, h, Phase::ready, LockTargets::both(), AppPage::main, false, false);
        const auto withLog = GlassLayout::compute(w, h, Phase::ready, LockTargets::both(), AppPage::main, false, true);
        expect(sameRect(noLog.viewLogRect, withLog.viewLogRect)
               && sameRect(noLog.footerShortcutRect, withLog.footerShortcutRect),
               "Optional log moved the footer controls");
        for (const bool hasLog : {false, true}) {
            expect(noLog.hitTest(noLog.viewLogRect.centerX(), noLog.viewLogRect.centerY(), Phase::ready,
                                 LockTargets::both(), AppPage::main, false, hasLog, true)
                       == (hasLog ? HitTarget::viewLog : HitTarget::none),
                   "Log hit target must follow log availability");
        }
    }
}

enum class LabelLayout { fitted, fixedCentered, fixedLeadingGdi };

void checkGdiTextInk(HDC dc, const wchar_t* family, std::wstring_view sample, const DipRect& rect,
                     int weight, float startDip, int dpi, const GlassLayout* orb,
                     LabelLayout layout, const auto& require) {
    const RECT target = dipToPxRect(rect, dpi);
    const int w = target.right - target.left;
    const int h = target.bottom - target.top;
    constexpr int padding = 12;
    const int bitmapW = w + padding * 2;
    const int bitmapH = h + padding * 2;
    BITMAPINFO bitmapInfo{};
    bitmapInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmapInfo.bmiHeader.biWidth = bitmapW;
    bitmapInfo.bmiHeader.biHeight = -bitmapH;
    bitmapInfo.bmiHeader.biPlanes = 1;
    bitmapInfo.bmiHeader.biBitCount = 32;
    bitmapInfo.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &bitmapInfo, DIB_RGB_COLORS, &bits, nullptr, 0);
    require(bitmap != nullptr && bits != nullptr, sample, "GDI could not allocate the ink test bitmap");
    const auto oldBitmap = SelectObject(dc, bitmap);
    auto* pixels = static_cast<DWORD*>(bits);
    std::fill_n(pixels, bitmapW * bitmapH, 0);

    int fontPx = 0;
    SIZE measured{};
    HFONT font = nullptr;
    if (layout == LabelLayout::fitted) {
        const int fitW = std::max(1, w - 2 * kGdiTextInkPadPx);
        font = fitSingleLineFontGdi(dc, dpi, family, weight, sample, fitW, h, startDip, fontPx, measured);
    } else {
        fontPx = dipToPx(startDip, dpi);
        font = CreateFontW(-fontPx, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_SWISS, family);
    }
    int drawHeight = 0;
    if (font) {
        const auto oldFont = SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        const int length = static_cast<int>(sample.size());
        if (layout != LabelLayout::fitted) {
            RECT measuredRect{0, 0, w, h};
            DrawTextW(dc, sample.data(), length, &measuredRect, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
            measured = {measuredRect.right - measuredRect.left, measuredRect.bottom - measuredRect.top};
        }
        const UINT alignment = layout == LabelLayout::fixedLeadingGdi ? DT_LEFT : DT_CENTER;
        RECT drawRect{padding, padding, padding + w, padding + h};
        drawHeight = DrawTextW(dc, sample.data(), length, &drawRect,
                               alignment | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_NOCLIP);
        SelectObject(dc, oldFont);
        DeleteObject(font);
    }
    GdiFlush();
    DipRect ink{static_cast<float>(bitmapW), static_cast<float>(bitmapH), 0, 0};
    for (int y = 0; y < bitmapH; ++y) {
        for (int x = 0; x < bitmapW; ++x) {
            if ((pixels[y * bitmapW + x] & 0x00FFFFFFu) == 0) continue;
            ink.left = std::min(ink.left, static_cast<float>(x));
            ink.top = std::min(ink.top, static_cast<float>(y));
            ink.right = std::max(ink.right, static_cast<float>(x + 1));
            ink.bottom = std::max(ink.bottom, static_cast<float>(y + 1));
        }
    }
    SelectObject(dc, oldBitmap);
    DeleteObject(bitmap);
    const auto context = " at " + std::to_string(dpi) + " DPI";
    const auto box = " font " + std::to_string(fontPx) + " px, measured " + std::to_string(measured.cx)
        + "x" + std::to_string(measured.cy) + " in " + std::to_string(w) + "x" + std::to_string(h)
        + ", ink (" + std::to_string(static_cast<int>(ink.left) - padding)
        + "," + std::to_string(static_cast<int>(ink.top) - padding)
        + ")-(" + std::to_string(static_cast<int>(ink.right) - padding)
        + "," + std::to_string(static_cast<int>(ink.bottom) - padding) + ")";
    require(fontPx >= kMinGdiFontPx && measured.cx <= w && measured.cy <= h
            && drawHeight > 0 && !ink.empty() && ink.left >= padding && ink.top >= padding
            && ink.right <= padding + w && ink.bottom <= padding + h,
            sample, ("GDI text failed to fit its box" + context + box).c_str());
    if (orb) {
        const RECT dial = dipToPxRect(orb->dialAreaRect, dpi);
        const float centerX = static_cast<float>((dial.left + dial.right) / 2 - target.left + padding);
        const float centerY = static_cast<float>((dial.top + dial.bottom) / 2 - target.top + padding);
        const float radius = orb->dialInnerClearRadius * static_cast<float>(dpi) / 96.0f;
        require(circleContainsRectCorners(centerX, centerY, radius, ink.left, ink.top, ink.right, ink.bottom),
                sample, ("GDI text ink escaped the ring" + context + box).c_str());
    }
}

void testProductionTextFitAndHighContrast() {
    IDWriteFactory* rawFactory = nullptr;
    expect(SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                         reinterpret_cast<IUnknown**>(&rawFactory))) && rawFactory,
           "DWriteCreateFactory failed");
    IDWriteTypography* rawTypo = nullptr;
    HDC memDc = CreateCompatibleDC(nullptr);

    const auto cleanup = [&]() {
        if (memDc) DeleteDC(memDc);
        if (rawTypo) rawTypo->Release();
        if (rawFactory) rawFactory->Release();
    };

    try {
        expect(memDc != nullptr, "CreateCompatibleDC failed");
        expect(SUCCEEDED(rawFactory->CreateTypography(&rawTypo)) && rawTypo, "CreateTypography failed");
        const DWRITE_FONT_FEATURE tabFeat{DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1};
        expect(SUCCEEDED(rawTypo->AddFontFeature(tabFeat)), "AddFontFeature(tabular) failed");

        constexpr const wchar_t* kGdiFamily = L"Segoe UI";
        detail::ScopedCom<IDWriteFontCollection> fonts;
        expect(SUCCEEDED(rawFactory->GetSystemFontCollection(fonts.put())) && fonts.get(),
               "Could not get DirectWrite system fonts");
        const auto preferredFamily = [&](const wchar_t* variant) {
            for (const auto* family : {variant, L"Segoe UI Variable", kGdiFamily}) {
                UINT32 index = 0;
                BOOL exists = FALSE;
                if (SUCCEEDED(fonts->FindFamilyName(family, &index, &exists)) && exists) return family;
            }
            return kGdiFamily;
        };
        const auto* uiFamily = preferredFamily(L"Segoe UI Variable Text");
        const auto* displayFamily = preferredFamily(L"Segoe UI Variable Display");

        const DipSize orbSizes[] = {
            {150, 150}, {200, 160}, {240, 220}, {360, 300}, {520, 336}, {520, 430}, {520, 460}, {680, 588}
        };
        const std::wstring shortcut = L"Ctrl+Alt+Shift+Space";
        for (const auto& [w, h] : orbSizes) {
            for (const auto targets : {LockTargets::keyboardOnly(), LockTargets::both(), LockTargets::pointerOnly()}) {
                for (const auto phase : {Phase::preparing, Phase::locked}) {
                    const auto L = GlassLayout::compute(w, h, phase, targets, AppPage::main, false, false, 0, true);
                    const bool inSession = phase == Phase::locked;
                    const bool hasSubtitle = !L.dialSubtitleRect.empty();
                    const bool expectSubtitle = w >= 360;
                    expect(hasSubtitle == expectSubtitle, "Expected an orb subtitle only where its text fits");
                    expect(!L.countdownTextRect.empty() && !L.countdownTextRect.overlaps(L.dialSubtitleRect),
                           "Orb text regions overlap or lack a countdown");
                    if (hasSubtitle) {
                        expect(L.countdownTextRect.centerY() < L.dialCenterY
                               && L.dialSubtitleRect.centerY() > L.dialCenterY,
                               "Orb must place countdown above center and subtitle below center");
                    } else {
                        expect(L.countdownTextRect.centerY() == L.dialCenterY,
                               "Orb without subtitle must center its countdown");
                        const auto ring = computeOrbRingMetrics(L.dialOuterRadius, L.micro);
                        expect(ring.strokeWidth < kOrbStrokeMinDip
                               && std::abs(L.dialOuterRadius - ring.ringRadius - ring.strokeWidth * 0.5f
                                           - (L.micro ? kOrbMicroRingOuterMarginDip : kOrbRingOuterMarginDip)) < 0.01f,
                               "Small orb must thin its ring and keep the renderer's outer margin");
                    }
                    if (inSession) {
                        const float barWidth = L.micro ? L.holdLabelRect.width()
                            : std::min(kHoldBarMaxWidthDip, L.holdLabelRect.width());
                        expect(L.holdBarRect.width() == barWidth
                               && L.holdBarRect.centerX() == L.holdLabelRect.centerX(),
                               "Hold bar must stay centered within its width cap");
                        expect(!L.holdLabelRect.overlaps(L.holdBarRect), "Hold label overlaps the track");
                        if (L.micro) expect(L.holdLabelRect.height() >= 15, "Micro guidance band is too short");
                    }

                    const auto require = [&](bool result, std::wstring_view sample, const char* failure) {
                        if (result) return;
                        std::string sampleUtf8(sample.size() * 4, '\0');
                        const int length = WideCharToMultiByte(CP_UTF8, 0, sample.data(),
                            static_cast<int>(sample.size()), sampleUtf8.data(), static_cast<int>(sampleUtf8.size()),
                            nullptr, nullptr);
                        sampleUtf8.resize(length);
                        throw std::runtime_error(std::to_string(static_cast<int>(w)) + "x"
                            + std::to_string(static_cast<int>(h)) + " " + failure + ": " + sampleUtf8);
                    };
                    const auto checkGdi = [&](std::wstring_view sample, const DipRect& rect, int weight,
                                              float startDip, bool insideOrb,
                                              LabelLayout layout = LabelLayout::fitted) {
                        for (const int dpi : {96, 120, 144, 192}) {
                            checkGdiTextInk(memDc, kGdiFamily, sample, rect, weight, startDip, dpi,
                                            insideOrb ? &L : nullptr, layout, require);
                        }
                    };
                    const auto checkLabel = [&](std::wstring_view sample, const DipRect& rect,
                                                DWRITE_FONT_WEIGHT dwWeight, int gdiWeight,
                                                float dwDip, float gdiDip, bool insideOrb = false,
                                                LabelLayout layout = LabelLayout::fitted) {
                        for (const auto* family : {uiFamily, kGdiFamily}) {
                            detail::ScopedCom<IDWriteTextLayout> textLayout;
                            SingleLineFitMetrics fit{};
                            DWRITE_OVERHANG_METRICS ink{};
                            require(fitSingleLineFormatDWrite(rawFactory, family, dwWeight, sample,
                                                               rect.width(), rect.height(), dwDip,
                                                               nullptr, textLayout.put(), fit, false)
                                    && textLayout.get() && SUCCEEDED(textLayout->GetOverhangMetrics(&ink))
                                    && fit.fitsBox && !fit.trimmed && fit.fontSizeDip >= kMinLabelFontDip
                                    && ink.left <= 0.01f && ink.right <= 0.01f
                                    && ink.top <= 0.01f && ink.bottom <= 0.01f,
                                    sample, "DirectWrite label ink escaped its box");
                            require(layout == LabelLayout::fitted
                                        || std::abs(fit.fontSizeDip - dwDip) < kTextFitSizeDeltaEpsilon,
                                    sample, "Fixed DirectWrite label needed a smaller font");
                            if (insideOrb) {
                                require(circleContainsRectCorners(L.dialCenterX, L.dialCenterY, L.dialInnerClearRadius,
                                                                  rect.left - ink.left, rect.top - ink.top,
                                                                  rect.right + ink.right, rect.bottom + ink.bottom),
                                        sample, "DirectWrite subtitle ink escaped the ring");
                            }
                        }
                        checkGdi(sample, rect, gdiWeight, gdiDip, insideOrb, layout);
                    };

                    const std::wstring_view orbText = inSession ? L"10:00" : kOrbPreparingText;
                    const float orbFont = inSession ? L.dialTargetFontSize
                        : (L.micro ? kOrbPreparingMicroFontDip
                           : (L.compact ? kOrbPreparingCompactFontDip : kOrbPreparingNominalFontDip));
                    for (const auto* family : {displayFamily, kGdiFamily}) {
                        CountdownFitMetrics fit{};
                        const auto& rect = L.countdownTextRect;
                        require(fitCountdownFormatDWrite(rawFactory, inSession ? rawTypo : nullptr, family,
                                                         rect.width(), rect.height(), orbFont, L.dialCenterX,
                                                         L.dialCenterY, rect, L.dialInnerClearRadius,
                                                         nullptr, fit, orbText)
                                && fit.fontSizeDip >= kMinCountdownFontDip && fit.fitsBox && fit.fitsCircle
                                && circleContainsRectCorners(L.dialCenterX, L.dialCenterY, L.dialInnerClearRadius,
                                                             fit.inkRectDip.left, fit.inkRectDip.top,
                                                             fit.inkRectDip.right, fit.inkRectDip.bottom),
                                orbText, "DirectWrite orb text escaped the ring");
                    }
                    checkGdi(orbText, L.countdownTextRect, FW_SEMIBOLD, orbFont, true);
                    if (hasSubtitle) {
                        checkLabel(orbSubtitleForState(phase, targets), L.dialSubtitleRect,
                                   DWRITE_FONT_WEIGHT_MEDIUM, FW_MEDIUM,
                                   L.compact ? kOrbSubtitleCompactFontDip : kOrbSubtitleNominalFontDip,
                                   L.compact ? kOrbSubtitleGdiCompactFontDip : kOrbSubtitleGdiNominalFontDip,
                                   true);
                    }
                    if (inSession && targets.keyboard) {
                        for (const auto* text : {L"IQUNIX Q101 BT1 disconnected", L"Other Keyboard BT3 disconnected"}) {
                            const float font = L.micro ? kNoticeTitleMicroFontDip : kNoticeTitleNominalFontDip;
                            checkLabel(text, L.bluetoothNoticeTitleRect, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                       FW_SEMIBOLD, font, font);
                        }
                        for (const auto* text : {L"Tap Fn + 1 to reconnect", L"Switch the keyboard back to this PC"}) {
                            const float font = L.micro ? kNoticeHintMicroFontDip : kNoticeHintNominalFontDip;
                            checkLabel(text, L.bluetoothNoticeHintRect, DWRITE_FONT_WEIGHT_MEDIUM,
                                       FW_NORMAL, font, font);
                        }
                    }
                    const float guideFont = L.micro
                        ? (inSession ? kHoldLabelMicroFontDip : kNoticeHintMicroFontDip) : kHoldLabelNominalFontDip;
                    if (inSession) {
                        for (const bool holding : {false, true}) {
                            const auto guide = L.micro ? microHoldLabelText(shortcut, holding)
                                : (holding ? L"Keep holding " + shortcut + L"..."
                                           : L"Hold " + shortcut + L" for 2s to unlock");
                            checkLabel(guide, L.holdLabelRect, DWRITE_FONT_WEIGHT_SEMI_BOLD, FW_SEMIBOLD,
                                       guideFont, guideFont);
                        }
                    } else {
                        const auto guide = L"Release " + shortcut
                            + (targets.pointer ? L" and any mouse buttons." : L" to start cleaning.");
                        checkLabel(guide, L.holdLabelRect, DWRITE_FONT_WEIGHT_SEMI_BOLD, FW_SEMIBOLD,
                                   guideFont, guideFont);
                    }
                    if (L.micro) {
                        checkLabel(inSession ? kMicroLockedTitle : kPreparingTitle, L.titleRect,
                                   DWRITE_FONT_WEIGHT_SEMI_BOLD, FW_SEMIBOLD,
                                   kCaptionFontDip, kGdiMicroTitleFontDip, false, LabelLayout::fixedLeadingGdi);
                    }
                    if (!L.primaryActionRect.empty()) {
                        checkLabel(inSession ? L"End Cleaning" : L"Cancel", L.primaryActionRect,
                                   DWRITE_FONT_WEIGHT_SEMI_BOLD, FW_SEMIBOLD,
                                   usesCaptionForPrimaryAction(L.primaryActionRect) ? kCaptionFontDip : kPrimaryActionFontDip,
                                   L.micro ? kGdiMicroActionFontDip : kPrimaryActionFontDip,
                                   false, LabelLayout::fixedCentered);
                    } else {
                        const auto footer = L.micro ? microHoldLabelText(shortcut, true)
                            : (targets.keyboard ? L"Keyboard, trackpad & mouse paused"
                               : L"Trackpad & mouse paused · Keyboard stays active");
                        const float footerFont = L.micro ? kLockedFooterMicroFontDip : kLockedFooterNominalFontDip;
                        checkLabel(footer, L.lockedFooterRect, DWRITE_FONT_WEIGHT_SEMI_BOLD, FW_NORMAL,
                                   footerFont, footerFont);
                    }
                }
            }
        }

        // High Contrast palette exact Win32 system color surface/foreground pairing verification
        const auto colorEq = [](ColorRgba a, ColorRgba b) {
            return std::fabs(a.r - b.r) < 1e-5f && std::fabs(a.g - b.g) < 1e-5f
                && std::fabs(a.b - b.b) < 1e-5f && std::fabs(a.a - b.a) < 1e-5f
                && a.toColorRef() == b.toColorRef();
        };
        const auto sysWin = ColorRgba::fromColorRef(GetSysColor(COLOR_WINDOW));
        const auto sysWinText = ColorRgba::fromColorRef(GetSysColor(COLOR_WINDOWTEXT));
        const auto sysBtnFace = ColorRgba::fromColorRef(GetSysColor(COLOR_BTNFACE));
        const auto sysBtnText = ColorRgba::fromColorRef(GetSysColor(COLOR_BTNTEXT));
        const auto sysHighlight = ColorRgba::fromColorRef(GetSysColor(COLOR_HIGHLIGHT));
        const auto sysHighlightText = ColorRgba::fromColorRef(GetSysColor(COLOR_HIGHLIGHTTEXT));
        for (bool darkFlag : {false, true}) {
            const auto hc = GlassPalette::make(darkFlag, false, true);
            expect(hc.highContrast && !hc.transparent, "High Contrast palette flags mismatch");

            // Window / Orb surface (COLOR_WINDOW) <-> textPrimary / textSecondary (COLOR_WINDOWTEXT)
            expect(colorEq(hc.slabWashMid, sysWin), "HC slabWashMid must equal COLOR_WINDOW");
            expect(colorEq(hc.sphereCavity, sysWin), "HC sphereCavity must equal COLOR_WINDOW");
            expect(colorEq(hc.textPrimary, sysWinText), "HC textPrimary must equal COLOR_WINDOWTEXT");
            expect(colorEq(hc.textSecondary, sysWinText), "HC textSecondary must equal COLOR_WINDOWTEXT");

            // Settings card / idle control / idle keycap surface (COLOR_BTNFACE) <-> COLOR_BTNTEXT
            expect(colorEq(hc.controlFill, sysBtnFace), "HC controlFill must equal COLOR_BTNFACE");
            expect(colorEq(hc.controlHoverFill, sysBtnFace), "HC controlHoverFill must equal COLOR_BTNFACE");
            expect(colorEq(hc.modeIdleFill, sysBtnFace), "HC modeIdleFill must equal COLOR_BTNFACE");
            expect(colorEq(hc.textOnControl, sysBtnText), "HC textOnControl must equal COLOR_BTNTEXT");
            expect(colorEq(hc.textSecondaryOnControl, sysBtnText),
                   "HC textSecondaryOnControl must equal COLOR_BTNTEXT");
            expect(colorEq(controlForegroundColor(hc, false), sysBtnText),
                   "HC controlForegroundColor(primary) must equal COLOR_BTNTEXT");
            expect(colorEq(controlForegroundColor(hc, true), sysBtnText),
                   "HC controlForegroundColor(secondary) must equal COLOR_BTNTEXT");
            expect(colorEq(keycapForegroundColor(hc, false), sysBtnText),
                   "HC idle keycapForegroundColor must equal COLOR_BTNTEXT");

            // Selected summary / CTA / glowing held keycap surface (COLOR_HIGHLIGHT) <-> COLOR_HIGHLIGHTTEXT
            expect(colorEq(hc.modeSelectedFill, sysHighlight), "HC modeSelectedFill must equal COLOR_HIGHLIGHT");
            expect(colorEq(hc.modeHoverFill, sysHighlight), "HC modeHoverFill must equal COLOR_HIGHLIGHT");
            expect(colorEq(hc.ctaGlassFill, sysHighlight), "HC ctaGlassFill must equal COLOR_HIGHLIGHT");
            expect(colorEq(hc.ctaGlassHoverFill, sysHighlight), "HC ctaGlassHoverFill must equal COLOR_HIGHLIGHT");
            expect(colorEq(selectedCardForegroundColor(hc, false), sysHighlightText),
                   "HC selectedCardForegroundColor(primary) must equal COLOR_HIGHLIGHTTEXT");
            expect(colorEq(selectedCardForegroundColor(hc, true), sysHighlightText),
                   "HC selectedCardForegroundColor(secondary) must equal COLOR_HIGHLIGHTTEXT");
            expect(colorEq(keycapForegroundColor(hc, true), sysHighlightText),
                   "HC glowing keycapForegroundColor must equal COLOR_HIGHLIGHTTEXT");
            expect(colorEq(hc.textOnAccent, sysHighlightText), "HC textOnAccent must equal COLOR_HIGHLIGHTTEXT");

            // Progress arc and hold bar accents
            expect(colorEq(hc.progressArcNormal, sysHighlight), "HC progressArcNormal must equal COLOR_HIGHLIGHT");
            expect(colorEq(hc.progressArcUrgent, sysHighlight), "HC progressArcUrgent must equal COLOR_HIGHLIGHT");
            expect(colorEq(hc.holdStart, sysHighlight), "HC holdStart must equal COLOR_HIGHLIGHT");
            expect(colorEq(hc.holdEnd, sysHighlight), "HC holdEnd must equal COLOR_HIGHLIGHT");

            // Non-High-Contrast pairing invariants (control/keycap/selected card map to primary/secondary)
            const auto normal = GlassPalette::make(darkFlag, true, false);
            expect(colorEq(controlForegroundColor(normal, false), normal.textPrimary),
                   "Non-HC controlForegroundColor(primary) must match textPrimary");
            expect(colorEq(controlForegroundColor(normal, true), normal.textSecondary),
                   "Non-HC controlForegroundColor(secondary) must match textSecondary");
            expect(colorEq(keycapForegroundColor(normal, false), normal.textPrimary)
                   && colorEq(keycapForegroundColor(normal, true), normal.textPrimary),
                   "Non-HC keycapForegroundColor must match textPrimary");
            expect(colorEq(selectedCardForegroundColor(normal, false), normal.textPrimary)
                   && colorEq(selectedCardForegroundColor(normal, true), normal.textSecondary),
                   "Non-HC selectedCardForegroundColor must match textPrimary/textSecondary");
        }
    } catch (...) {
        cleanup();
        throw;
    }
    cleanup();
}

void testPendingBackdropPollBudget() {
    constexpr ULONGLONG kExpectedBudgetMs = 2000;
    constexpr ULONGLONG kTickZero = 0;
    constexpr ULONGLONG kTickOneFrame = 33;
    constexpr ULONGLONG kTickBeforeExpiry = 1999;
    constexpr ULONGLONG kTickAtExpiry = 2000;
    constexpr ULONGLONG kTickAfterExpiry1 = 2033;
    constexpr ULONGLONG kTickAfterExpiry2 = 5000;
    constexpr ULONGLONG kTickCleared = 5100;
    constexpr ULONGLONG kTickRestart = 6000;
    constexpr ULONGLONG kTickRestartBeforeExpiry = 7999;
    constexpr ULONGLONG kTickRestartAtExpiry = 8000;
    constexpr ULONGLONG kTickResetStart = 9000;
    constexpr ULONGLONG kTickResetRegressed = 8999;
    constexpr ULONGLONG kTickResetBeforeExpiry = 10999;
    constexpr ULONGLONG kTickResetAtExpiry = 11000;
    constexpr ULONGLONG kTickZeroDuration = 12000;
    constexpr ULONGLONG kZeroDurationMs = 0;

    static_assert(kMaxPendingHostBackdropRecheckMs == kExpectedBudgetMs,
                  "kMaxPendingHostBackdropRecheckMs must equal 2000ms");

    PendingBackdropPollBudget budget{};
    expect(!budget.isArmed() && !budget.active && !budget.expired,
           "PendingBackdropPollBudget must start unarmed");
    expect(!budget.shouldPoll(false, kTickZero) && !budget.isArmed() && !budget.active && !budget.expired,
           "Non-pending poll must return false and remain unarmed");

    // First pending tick (including nowTick == 0) must arm budget and return true
    expect(budget.shouldPoll(true, kTickZero),
           "First pending tick at t=0 must arm budget and return true");
    expect(budget.isArmed() && budget.active && !budget.expired && budget.startTick == kTickZero,
           "Budget state mismatch after arming at t=0");

    // Polls strictly before the 2000ms limit must return true
    expect(budget.shouldPoll(true, kTickZero) && !budget.expired,
           "Poll at t=0 must return true");
    expect(budget.shouldPoll(true, kTickOneFrame) && !budget.expired,
           "Poll at t=33ms must return true");
    expect(budget.shouldPoll(true, kTickBeforeExpiry) && !budget.expired,
           "Poll at t=1999ms must return true");

    // Reaching 2000ms expires the budget and returns false
    expect(!budget.shouldPoll(true, kTickAtExpiry),
           "Poll at t=2000ms must expire and return false");
    expect(budget.isArmed() && budget.expired,
           "Expired budget must remain armed with expired == true");

    // Repeated calls after expiry must continue returning false without restarting
    expect(!budget.shouldPoll(true, kTickAfterExpiry1) && budget.expired && budget.startTick == kTickZero,
           "Poll at t=2033ms after expiry must remain false without restarting");
    expect(!budget.shouldPoll(true, kTickAfterExpiry2) && budget.expired && budget.startTick == kTickZero,
           "Poll at t=5000ms after expiry must remain false without restarting");

    // Clearing pending state via shouldPoll(false, ...) resets expiry for a fresh 2000ms window
    expect(!budget.shouldPoll(false, kTickCleared),
           "shouldPoll(false, ...) must return false");
    expect(!budget.isArmed() && !budget.active && !budget.expired && budget.startTick == kTickZero,
           "shouldPoll(false, ...) must clear active, expired, and startTick");

    expect(budget.shouldPoll(true, kTickRestart) && budget.isArmed() && !budget.expired,
           "Fresh pending window after shouldPoll(false) must arm and return true");
    expect(budget.shouldPoll(true, kTickRestartBeforeExpiry) && !budget.expired,
           "Fresh pending window must continue polling at elapsed 1999ms");
    expect(!budget.shouldPoll(true, kTickRestartAtExpiry) && budget.expired,
           "Fresh pending window must expire at elapsed 2000ms");

    // Explicit reset() also clears expiry for a fresh 2000ms window
    budget.reset();
    expect(!budget.isArmed() && !budget.active && !budget.expired && budget.startTick == kTickZero,
           "reset() must clear active, expired, and startTick");
    expect(budget.shouldPoll(true, kTickResetStart) && !budget.expired,
           "Fresh pending window after reset() must arm and return true");
    expect(budget.shouldPoll(true, kTickResetRegressed) && !budget.expired,
           "Clock tick earlier than startTick must not underflow or prematurely expire");
    expect(budget.shouldPoll(true, kTickResetBeforeExpiry) && !budget.expired,
           "Fresh pending window after reset() must continue polling at elapsed 1999ms");
    expect(!budget.shouldPoll(true, kTickResetAtExpiry) && budget.expired,
           "Fresh pending window after reset() must expire at elapsed 2000ms");

    // maxDurationMs == 0 expires immediately and returns false
    PendingBackdropPollBudget zeroBudget{};
    expect(!zeroBudget.shouldPoll(true, kTickZeroDuration, kZeroDurationMs),
           "Zero-duration budget must expire immediately and return false");
    expect(zeroBudget.isArmed() && zeroBudget.expired && zeroBudget.startTick == kTickZeroDuration,
           "Zero-duration budget must record expired == true and startTick");
    expect(!zeroBudget.shouldPoll(true, kTickZeroDuration, kZeroDurationMs),
           "Repeated calls on zero-duration expired budget must remain false");
}
}

int main() {
    try {
        testSession();
        testBluetoothKeyboardNotices();
        testSettings();
        testCloseGate();
        testSessionEndWindowActionsAndTracker();
        testAutoStart();
        testPendingBackdropPollBudget();
        testLayoutAndContrast();
        testStableWindowsLayouts();
        testRenderedShaderCtaContrast();
        testRenderedShaderOrbAndFrostedBlur();
        testRenderedShaderFrostedTranslucencyAndParity();
        testWindowPlacementAndVirtualDesktopHelpers();
        testVirtualDesktopRevealVeilAndCancelPayload();
        testFinishResumeAndHudPlacementDiagnostics();
        testProductionTextFitAndHighContrast();
        std::cout << "All KeyboardClean unit checks passed (session, settings, close-gate, autostart, pending-backdrop-poll-budget, layout, contrast, rendered-shader, frosted-orb, frosted-translucency-parity, placement, reveal-veil-cancel, finish-resume-diag, text-fit-hc)\n";
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << '\n';
        return 1;
    }
}
