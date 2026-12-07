#pragma once
#include <windows.h>

namespace clean {
inline constexpr wchar_t windowClass[] = L"KeyboardClean.Main";
inline constexpr wchar_t veilWindowClass[] = L"KeyboardClean.Veil";
enum ControlId {
    startButton = 102,
    statusText = 103,
    timeText = 104,
    trayOpen = 105,
    trayStart = 106,
    trayExit = 107
};
inline constexpr int openLog = 108;
inline constexpr int toggleAutoStart = 109;
inline constexpr int openStartupSettings = 110;
inline constexpr int closeToTray = 111;
inline constexpr int openSettings = 112;
inline constexpr int closeSettings = 113;
inline constexpr int toggleLockKeyboard = 114;
inline constexpr int toggleLockPointer = 115;
inline constexpr int resetShortcut = 116;
inline constexpr int trayEnd = 117;

inline constexpr UINT trayMessage = WM_APP + 2;
inline constexpr UINT queryTestStateMessage = WM_APP + 5;
inline constexpr UINT testCancelSessionMessage = WM_APP + 8;
inline constexpr UINT testStallUiMessage = WM_APP + 9;
inline constexpr UINT testEnqueueTrayCommandMessage = WM_APP + 10;

enum TestStateQuery : WPARAM {
    queryPendingCancelToken = 1,
    queryCancelTokenSeq = 2,
    queryShortcutAvailable = 3,
    queryUsingGdiFallback = 4,
    queryGpuRecoveryCount = 5,
    queryRenderFailCount = 6,
    queryVeilVisible = 7,
    querySettingsOpen = 8,
    queryLockTargetsMask = 9,
    queryLockShortcutPacked = 10,
    queryRecordingShortcut = 11,
    queryLastShortcutStatus = 12,
    queryRendererInitialized = 13,
    queryLayoutRecomputeCount = 14,
    queryVeilSetWindowPosCount = 15,
    queryUsingWinRtComp = 16,
    queryGpuFrameCount = 17,
    queryGpuDeviceGeneration = 18,
    queryLastPresentedGpuGeneration = 19,
    queryBackdropPixelDiscardCount = 20,
    queryPresentedFrameClearCount = 21,
    queryHasPresentedFrame = 22,
    queryReadyFramePaintCount = 23,
    queryWindowHasCapture = 24,
    querySessionId = 25,
    queryPendingRevealActive = 26,
    queryPendingVeilSettleActive = 27,
    queryStashedVerifyActive = 28,
    queryDeferredShowReplayCount = 29,
    queryFinishRevealRecoveryCount = 30,
    queryHudRevealArmCount = 31,
    queryHudRevealArmCountAtFirstLock = 32,
    queryLockedPlacementSampleCount = 33,
    queryLastResumedRevealDeadlineDeltaMs = 34,
    queryCloseCancelRetryArmedCount = 35,
    queryCloseCancelRetryToken = 36,
    queryLastAckedCancelToken = 37,
    queryUsingFrostedHostBackdropEffect = 38,
    queryUsingLuminosityGuardedHostBackdrop = 39,
    queryLastRenderedFrameLuminosityGuarded = 40,
    queryHostBackdropBindCount = 41,
    queryHasPendingHostBackdropEffect = 42
};
}
