import CoreGraphics
import XCTest
@testable import KeyboardClean

final class CleaningSessionTests: XCTestCase {
    func testHoldingShortcutUnlocksAfterTwoSecondsEvenWithKeyRepeat() {
        var session = CleaningSession(startedAt: 100, mode: .keyboardOnly)
        session.receive(shortcutDown(), at: 101)
        session.receive(shortcutDown(repeated: true), at: 102)

        XCTAssertEqual(session.holdProgress(at: 102), 0.5)
        XCTAssertNil(session.endReason(at: 102.99))
        XCTAssertEqual(session.endReason(at: 103), .shortcut)
    }

    func testReleaseAfterThresholdStillUnlocksBeforeNextTimerTick() {
        var session = CleaningSession(startedAt: 100, mode: .keyboardOnly)
        session.receive(shortcutDown(), at: 101)
        session.receive(.up(CleaningShortcut.key), at: 103.01)

        XCTAssertEqual(session.endReason(at: 103.05), .shortcut)
    }

    func testEarlyReleaseOfKeyOrModifierCancelsHold() {
        for release in [KeyboardInput.up(CleaningShortcut.key), .modifiers([.maskCommand, .maskControl])] {
            var session = CleaningSession(startedAt: 100, mode: .keyboardOnly)
            session.receive(shortcutDown(), at: 101)
            session.receive(release, at: 102.9)

            XCTAssertEqual(session.holdProgress(at: 104), 0)
            XCTAssertNil(session.endReason(at: 104))
        }
    }

    func testStrayKeyCancelsHoldAndRepeatsCannotRestartIt() {
        var session = CleaningSession(startedAt: 100, mode: .keyboardOnly)
        session.receive(shortcutDown(), at: 101)
        session.receive(.down(0, flags: CleaningShortcut.flags, repeated: false), at: 102)
        session.receive(.up(0), at: 102.1)
        session.receive(shortcutDown(repeated: true), at: 102.2)
        XCTAssertNil(session.endReason(at: 105))

        session.receive(.up(CleaningShortcut.key), at: 105)
        session.receive(shortcutDown(), at: 106)
        XCTAssertEqual(session.endReason(at: 108), .shortcut)
    }

    func testRepeatWithoutInitialPressAndShortcutWithExtraModifierCannotUnlock() {
        var session = CleaningSession(startedAt: 100, mode: .keyboardOnly)
        session.receive(shortcutDown(repeated: true), at: 101)
        XCTAssertNil(session.endReason(at: 104))

        session.receive(.up(CleaningShortcut.key), at: 104)
        session.receive(.down(CleaningShortcut.key,
                              flags: CleaningShortcut.flags.union(.maskShift), repeated: false), at: 105)
        XCTAssertNil(session.endReason(at: 108))
    }

    func testCountdownAndTenMinuteLimit() {
        let session = CleaningSession(startedAt: 100, mode: .keyboardOnly)
        XCTAssertEqual(session.secondsRemaining(at: 100), 600)
        XCTAssertEqual(session.secondsRemaining(at: 699.9), 1)
        XCTAssertNil(session.endReason(at: 699.9))
        XCTAssertEqual(session.secondsRemaining(at: 700), 0)
        XCTAssertEqual(session.endReason(at: 700), .timeout)
    }

    func testCombinedModeRestoresInputAfterOneMinute() {
        let session = CleaningSession(startedAt: 100, mode: .keyboardAndPointer)
        XCTAssertEqual(session.secondsRemaining(at: 100), 60)
        XCTAssertNil(session.endReason(at: 159.99))
        XCTAssertEqual(session.endReason(at: 160), .timeout)
    }

    func testCombinedModeKeepsKeyboardUnlockAvailable() {
        var session = CleaningSession(startedAt: 100, mode: .keyboardAndPointer)
        session.receive(shortcutDown(), at: 101)
        XCTAssertEqual(session.endReason(at: 103), .shortcut)
    }

    func testReleaseFilterSuppressesOldKeyTailsAndLetsNewPressesThrough() {
        var session = CleaningSession(startedAt: 100, mode: .keyboardOnly)
        session.receive(shortcutDown(), at: 101)
        var filter = session.releaseFilter(at: 103)

        XCTAssertTrue(filter.suppresses(shortcutDown(repeated: true), at: 103.1))
        XCTAssertFalse(filter.suppresses(.down(0, flags: [], repeated: false), at: 103.2))
        XCTAssertFalse(filter.suppresses(.up(0), at: 103.3))
        XCTAssertTrue(filter.suppresses(.up(CleaningShortcut.key), at: 103.4))
        XCTAssertTrue(filter.suppresses(.modifiers([]), at: 103.5))
        XCTAssertTrue(filter.isFinished(at: 103.5))
    }

    func testReleaseFilterExpiresAndDoesNotCarryIntoNextSession() {
        var first = CleaningSession(startedAt: 100, mode: .keyboardOnly)
        first.receive(shortcutDown(), at: 101)
        var filter = first.releaseFilter(at: 103)
        XCTAssertTrue(filter.isFinished(at: 104))
        XCTAssertFalse(filter.suppresses(shortcutDown(repeated: true), at: 104))

        let next = CleaningSession(startedAt: 104, mode: .keyboardOnly)
        XCTAssertEqual(next.holdProgress(at: 105), 0)
        XCTAssertTrue(next.releaseFilter(at: 105).isFinished(at: 105))
    }

    func testHoldingBeyondUnlockKeepsOnlyTheOldPressFiltered() {
        var session = CleaningSession(startedAt: 100, mode: .keyboardOnly)
        session.receive(shortcutDown(), at: 101)
        var filter = session.releaseFilter(at: 103, endingByShortcut: true)
        XCTAssertFalse(filter.isFinished(at: 105, shortcutReleased: false))
        XCTAssertTrue(filter.suppresses(shortcutDown(repeated: true), at: 105, shortcutReleased: false))
        XCTAssertFalse(filter.suppresses(.down(0, flags: [], repeated: false), at: 105, shortcutReleased: false))
        XCTAssertTrue(filter.isFinished(at: 105, shortcutReleased: true))
    }

    private func shortcutDown(repeated: Bool = false) -> KeyboardInput {
        .down(CleaningShortcut.key, flags: CleaningShortcut.flags, repeated: repeated)
    }
}
