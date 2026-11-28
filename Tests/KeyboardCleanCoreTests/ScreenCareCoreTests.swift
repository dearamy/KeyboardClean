import XCTest
@testable import KeyboardCleanCore

final class ScreenCareCoreTests: XCTestCase {
    func testSessionCountdownFractionAndExpirationWithExplicitTimestamps() {
        var session = ScreenCareSession(
            surface: .pureBlack,
            durationPreset: .minute1,
            startedAt: 100.0
        )

        XCTAssertEqual(session.deadline, 160.0)
        XCTAssertEqual(session.remainingTime(at: 100.0) ?? -1, 60.0, accuracy: 0.001)
        XCTAssertEqual(session.remainingSeconds(at: 100.0), 60)
        XCTAssertEqual(session.remainingFraction(at: 100.0) ?? -1, 1.0, accuracy: 0.001)
        XCTAssertFalse(session.isExpired(at: 159.9))

        XCTAssertEqual(session.remainingSeconds(at: 114.2), 46)
        XCTAssertEqual(session.remainingFraction(at: 130.0) ?? -1, 0.5, accuracy: 0.001)
        XCTAssertTrue(session.isExpired(at: 160.0))
        XCTAssertEqual(session.remainingSeconds(at: 170.0), 0)
        XCTAssertEqual(session.remainingFraction(at: 170.0) ?? -1, 0.0, accuracy: 0.001)

        session.recordAbsorbedKey()
        session.recordAbsorbedKey()
        XCTAssertEqual(session.absorbedKeyCount, 2)
    }

    func testManualSessionHasNoDeadlineAndTracksElapsedTime() {
        let session = ScreenCareSession(
            surface: .alignmentGrid,
            durationPreset: .manual,
            startedAt: 50.0
        )

        XCTAssertNil(session.deadline)
        XCTAssertNil(session.remainingTime(at: 200.0))
        XCTAssertNil(session.remainingSeconds(at: 200.0))
        XCTAssertNil(session.remainingFraction(at: 200.0))
        XCTAssertFalse(session.isExpired(at: 9999.0))
        XCTAssertEqual(session.elapsedSeconds(at: 125.9), 75)
        XCTAssertEqual(ScreenCareSession.formatClock(seconds: 75), "1:15")
    }

    func testForegroundKeyGuardPolicyAlwaysPreservesEscapeAndCommandShortcuts() {
        XCTAssertEqual(
            ForegroundKeyGuard.evaluate(
                keyCode: ForegroundKeyGuard.escapeKeyCode,
                hasCommand: false,
                hasControl: false,
                hasOption: false,
                charactersIgnoringModifiers: nil,
                guardEnabled: true
            ),
            .exitCleaning
        )

        XCTAssertEqual(
            ForegroundKeyGuard.evaluate(
                keyCode: 47,
                hasCommand: true,
                hasControl: false,
                hasOption: false,
                charactersIgnoringModifiers: ".",
                guardEnabled: true
            ),
            .exitCleaning
        )

        // System/app shortcuts like Cmd+Q or Cmd+Tab pass through safely
        XCTAssertEqual(
            ForegroundKeyGuard.evaluate(
                keyCode: 12,
                hasCommand: true,
                hasControl: false,
                hasOption: false,
                charactersIgnoringModifiers: "q",
                guardEnabled: true
            ),
            .passThrough
        )

        // Ordinary typing is absorbed only when guardEnabled is true
        XCTAssertEqual(
            ForegroundKeyGuard.evaluate(
                keyCode: 0,
                hasCommand: false,
                hasControl: false,
                hasOption: false,
                charactersIgnoringModifiers: "a",
                guardEnabled: true
            ),
            .absorb
        )
        XCTAssertEqual(
            ForegroundKeyGuard.evaluate(
                keyCode: 0,
                hasCommand: false,
                hasControl: false,
                hasOption: false,
                charactersIgnoringModifiers: "a",
                guardEnabled: false
            ),
            .passThrough
        )
    }

    func testDisplayTargetResolutionFallsBackToMainDisplayWhenDisconnected() {
        let displays = [
            DisplayDescriptor(id: 10, name: "Built-in Retina Display", width: 1512, height: 982, isMain: true),
            DisplayDescriptor(id: 20, name: "Studio Display", width: 2560, height: 1440, isMain: false)
        ]

        XCTAssertEqual(DisplayTarget.allDisplays.resolvedDisplayIDs(from: displays), [10, 20])
        XCTAssertEqual(DisplayTarget.single(displayID: 20).resolvedDisplayIDs(from: displays), [20])
        XCTAssertEqual(DisplayTarget.single(displayID: 999).resolvedDisplayIDs(from: displays), [10])
        XCTAssertEqual(DisplayTarget.allDisplays.resolvedDisplayIDs(from: []), [])
    }

    func testSettingsStoreRoundTripAndLanguageResolution() {
        let suite = "com.dearamy.KeyboardCleanCoreTests.\(UUID().uuidString)"
        let defaults = UserDefaults(suiteName: suite)!
        defer { defaults.removePersistentDomain(forName: suite) }

        let store = ScreenCareSettingsStore(defaults: defaults)
        XCTAssertEqual(store.load(), ScreenCareSettings())

        let custom = ScreenCareSettings(
            defaultSurface: .alignmentGrid,
            defaultDuration: .minutes2,
            foregroundKeyGuardEnabled: false,
            endOnAppSwitch: false,
            language: .simplifiedChinese,
            completedSessionsCount: 4,
            lastCleanedTimestamp: 1_750_000_000
        )
        store.save(custom)
        XCTAssertEqual(store.load(), custom)

        XCTAssertTrue(AppLanguage.simplifiedChinese.resolvedIsChinese(preferredLanguages: ["en-US"]))
        XCTAssertFalse(AppLanguage.english.resolvedIsChinese(preferredLanguages: ["zh-Hans-CN"]))
        XCTAssertTrue(AppLanguage.system.resolvedIsChinese(preferredLanguages: ["zh-Hans-CN"]))
        XCTAssertFalse(AppLanguage.system.resolvedIsChinese(preferredLanguages: ["en-US"]))

        for surface in InspectionSurface.allCases {
            XCTAssertFalse(surface.title(isChinese: false).isEmpty)
            XCTAssertFalse(surface.title(isChinese: true).isEmpty)
            XCTAssertFalse(surface.summary(isChinese: false).isEmpty)
            XCTAssertFalse(surface.summary(isChinese: true).isEmpty)
        }
    }
}
