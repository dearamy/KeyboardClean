#pragma once
#include "glass_theme.hpp"
#include <windows.h>
#include <winerror.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace clean {

inline constexpr int kMinimumWindowExtentPx = 1;
inline constexpr int kMinimumValidDpi = 1;
inline constexpr int kVirtualDesktopComRetryCount = 2;
inline constexpr int kVirtualDesktopProbeOriginPx = -32000;
inline constexpr int kVirtualDesktopProbeExtentPx = 1;
inline constexpr int kVirtualDesktopProbeFirstPassAttempts = 2;
inline constexpr int kVirtualDesktopProbeFallbackAttempts = 8;
inline constexpr DWORD kVirtualDesktopProbePollDelayMs = 5;
inline constexpr DWORD kVirtualDesktopRevealPollIntervalMs = 15;
inline constexpr DWORD kVirtualDesktopRevealDeadlineMs = 700;
inline constexpr DWORD kVirtualDesktopTopmostBootstrapAfterMs = 60;
inline constexpr DWORD kVirtualDesktopRegistrationFallbackMs = 180;
inline constexpr DWORD kVirtualDesktopRegistryMoveCutoffMs = 360;
inline constexpr DWORD kVirtualDesktopWrongGuidBailoutMs = 45;
inline constexpr DWORD kVirtualDesktopMoveRetryCooldownMs = 30;
inline constexpr int kVirtualDesktopMaxRegistryMoveRetries = 4;
inline constexpr DWORD kVeilSettleDeadlineMs = 300;
inline constexpr DWORD kVeilInitialSettleMs = 45;
inline constexpr DWORD kVeilMoveFallbackAfterMs = 120;
inline constexpr int kMaxFinishRevealRecoveries = 6;
inline constexpr int kMaxPreparingHudPlacementRecoveries = 2;
inline constexpr DWORD kDwmCloakQueryFailedSentinel = 0xFFFFFFFFu;

inline constexpr std::size_t kBareGuidLength = 36;
inline constexpr std::size_t kBracedGuidLength = 38;
inline constexpr std::size_t kGuidData4Size = 8;
inline constexpr std::size_t kGuidDashOffset0 = 8;
inline constexpr std::size_t kGuidDashOffset1 = 13;
inline constexpr std::size_t kGuidDashOffset2 = 18;
inline constexpr std::size_t kGuidDashOffset3 = 23;
inline constexpr std::size_t kGuidData1Offset = 0;
inline constexpr std::size_t kGuidData1Digits = 8;
inline constexpr std::size_t kGuidData2Offset = 9;
inline constexpr std::size_t kGuidData2Digits = 4;
inline constexpr std::size_t kGuidData3Offset = 14;
inline constexpr std::size_t kGuidData3Digits = 4;
inline constexpr std::size_t kGuidData4HighOffset = 19;
inline constexpr std::size_t kGuidData4LowOffset = 24;
inline constexpr std::size_t kGuidData4HighByteCount = 2;
inline constexpr std::size_t kGuidByteHexDigits = 2;
inline constexpr int kHexAlphaValueBase = 10;
inline constexpr unsigned int kBitsPerHexNibble = 4;

[[nodiscard]] constexpr bool guidsEqual(const GUID& a, const GUID& b) noexcept {
    if (a.Data1 != b.Data1 || a.Data2 != b.Data2 || a.Data3 != b.Data3) {
        return false;
    }
    for (std::size_t i = 0; i < kGuidData4Size; ++i) {
        if (a.Data4[i] != b.Data4[i]) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] constexpr bool isNullGuid(const GUID& guid) noexcept {
    constexpr GUID kZeroGuid{};
    return guidsEqual(guid, kZeroGuid);
}

[[nodiscard]] constexpr int parseHexNibble(wchar_t ch) noexcept {
    if (ch >= L'0' && ch <= L'9') return static_cast<int>(ch - L'0');
    if (ch >= L'a' && ch <= L'f') return static_cast<int>(ch - L'a') + kHexAlphaValueBase;
    if (ch >= L'A' && ch <= L'F') return static_cast<int>(ch - L'A') + kHexAlphaValueBase;
    return -1;
}

template<typename UInt>
[[nodiscard]] constexpr bool parseHexField(std::wstring_view text, std::size_t offset,
                                           std::size_t digits, UInt& out) noexcept {
    if (offset + digits > text.size()) return false;
    UInt value = 0;
    for (std::size_t i = 0; i < digits; ++i) {
        const int nibble = parseHexNibble(text[offset + i]);
        if (nibble < 0) return false;
        value = static_cast<UInt>((value << kBitsPerHexNibble) | static_cast<UInt>(nibble));
    }
    out = value;
    return true;
}

[[nodiscard]] constexpr bool parseGuidString(std::wstring_view text, GUID& out) noexcept {
    if (text.size() == kBracedGuidLength) {
        if (text.front() != L'{' || text.back() != L'}') return false;
        text = text.substr(1, kBareGuidLength);
    } else if (text.size() != kBareGuidLength) {
        return false;
    }

    if (text[kGuidDashOffset0] != L'-'
        || text[kGuidDashOffset1] != L'-'
        || text[kGuidDashOffset2] != L'-'
        || text[kGuidDashOffset3] != L'-') {
        return false;
    }

    GUID parsed{};
    std::uint32_t data1 = 0;
    std::uint16_t data2 = 0;
    std::uint16_t data3 = 0;
    if (!parseHexField(text, kGuidData1Offset, kGuidData1Digits, data1)
        || !parseHexField(text, kGuidData2Offset, kGuidData2Digits, data2)
        || !parseHexField(text, kGuidData3Offset, kGuidData3Digits, data3)) {
        return false;
    }
    parsed.Data1 = static_cast<unsigned long>(data1);
    parsed.Data2 = static_cast<unsigned short>(data2);
    parsed.Data3 = static_cast<unsigned short>(data3);

    for (std::size_t i = 0; i < kGuidData4HighByteCount; ++i) {
        std::uint8_t byteVal = 0;
        if (!parseHexField(text, kGuidData4HighOffset + i * kGuidByteHexDigits, kGuidByteHexDigits, byteVal)) {
            return false;
        }
        parsed.Data4[i] = byteVal;
    }
    for (std::size_t i = kGuidData4HighByteCount; i < kGuidData4Size; ++i) {
        const std::size_t lowIndex = i - kGuidData4HighByteCount;
        std::uint8_t byteVal = 0;
        if (!parseHexField(text, kGuidData4LowOffset + lowIndex * kGuidByteHexDigits, kGuidByteHexDigits, byteVal)) {
            return false;
        }
        parsed.Data4[i] = byteVal;
    }

    out = parsed;
    return true;
}

[[nodiscard]] inline RECT computeMonitorTargetRect(const RECT& workArea, int dpi,
                                                   const RECT* currentOrSuggestedPx, bool center) {
    const int workWidth = std::max<int>(kMinimumWindowExtentPx, static_cast<int>(workArea.right - workArea.left));
    const int workHeight = std::max<int>(kMinimumWindowExtentPx, static_cast<int>(workArea.bottom - workArea.top));
    const DipSize dip = GlassLayout::windowSizeForWorkArea(workArea, dpi);
    const int targetWidth = std::min<int>(workWidth, std::max<int>(kMinimumWindowExtentPx, dipToPx(dip.width, dpi)));
    const int targetHeight = std::min<int>(workHeight, std::max<int>(kMinimumWindowExtentPx, dipToPx(dip.height, dpi)));

    int targetX = static_cast<int>(workArea.left) + (workWidth - targetWidth) / 2;
    int targetY = static_cast<int>(workArea.top) + (workHeight - targetHeight) / 2;
    if (!center && currentOrSuggestedPx != nullptr) {
        const int maxX = std::max<int>(static_cast<int>(workArea.left), static_cast<int>(workArea.right) - targetWidth);
        const int maxY = std::max<int>(static_cast<int>(workArea.top), static_cast<int>(workArea.bottom) - targetHeight);
        targetX = std::clamp<int>(static_cast<int>(currentOrSuggestedPx->left), static_cast<int>(workArea.left), maxX);
        targetY = std::clamp<int>(static_cast<int>(currentOrSuggestedPx->top), static_cast<int>(workArea.top), maxY);
    }
    return RECT{targetX, targetY, targetX + targetWidth, targetY + targetHeight};
}

[[nodiscard]] constexpr bool shouldRecomputeForPostMoveDpi(int previousDpi, int postMoveDpi) noexcept {
    return postMoveDpi >= kMinimumValidDpi && postMoveDpi != previousDpi;
}

[[nodiscard]] constexpr bool needsDesktopBackdropRetire(
    bool wasVisible,
    bool wasOnCurrentDesktop,
    bool wasCloaked,
    bool hasActiveDesktopId,
    const GUID& lastPresentedDesktopId,
    const GUID& activeDesktopId) noexcept {
    if (wasVisible && (!wasOnCurrentDesktop || wasCloaked)) {
        return true;
    }
    if (hasActiveDesktopId
        && !isNullGuid(lastPresentedDesktopId)
        && !isNullGuid(activeDesktopId)
        && !guidsEqual(lastPresentedDesktopId, activeDesktopId)) {
        return true;
    }
    return false;
}

enum class VirtualDesktopPresence { onCurrent, onOtherDesktop, notTrackedByShell, comError };

[[nodiscard]] constexpr VirtualDesktopPresence classifyVirtualDesktopQuery(HRESULT hr, BOOL onCurrent) noexcept {
    if (SUCCEEDED(hr)) {
        return (onCurrent != FALSE) ? VirtualDesktopPresence::onCurrent : VirtualDesktopPresence::onOtherDesktop;
    }
    if (hr == TYPE_E_ELEMENTNOTFOUND) {
        return VirtualDesktopPresence::notTrackedByShell;
    }
    return VirtualDesktopPresence::comError;
}

[[nodiscard]] constexpr bool isMainWindowActiveOnDesktop(
    bool visible, bool iconic, bool cloaked, VirtualDesktopPresence presence) noexcept {
    return visible && !iconic && !cloaked && presence == VirtualDesktopPresence::onCurrent;
}

[[nodiscard]] constexpr bool isToolWindowActiveOnDesktop(
    bool visible, bool iconic, bool cloaked, bool isToolWindow, bool hudActiveOnDesktop,
    bool topmost, bool directlyBelowHud, VirtualDesktopPresence presence) noexcept {
    return visible && !iconic && !cloaked && isToolWindow && hudActiveOnDesktop && topmost && directlyBelowHud
        && (presence == VirtualDesktopPresence::onCurrent || presence == VirtualDesktopPresence::notTrackedByShell);
}

enum class RevealMoveSource { none, registry, probe };
enum class RevealStepAction {
    failDeadline,
    complete,
    promoteTopmost,
    dropTopmostBootstrap,
    migrateRegistry,
    advanceProbe,
    migrateProbe,
    reprobeDesktop,
    wait
};

struct RevealObservation {
    bool visible = false;
    bool iconic = false;
    bool cloaked = false;
    bool isTopmost = false;
    VirtualDesktopPresence presence = VirtualDesktopPresence::notTrackedByShell;
    bool hasActualDesktopGuid = false;
    GUID actualDesktopGuid{};
    DWORD elapsedMs = 0;
    DWORD moveElapsedMs = 0;
    DWORD sinceLastMoveAttemptMs = 0;
};

struct RevealProgress {
    bool requireTopmost = false;
    bool triedNonTopmostBootstrap = false;
    bool registryMoveExhausted = false;
    int registryMoveAttempts = 0;
    bool probeFinished = false;
    bool probeSucceeded = false;
    bool probeMoveExhausted = false;
    int probeMoveAttempts = 0;
    bool hasMoveTargetGuid = false;
    GUID moveTargetGuid{};
    RevealMoveSource moveSource = RevealMoveSource::none;
    bool requireDestinationGuidProof = false;
    bool reprobedAfterMove = false;
};

[[nodiscard]] constexpr bool isRevealDestinationSatisfied(
    const RevealProgress& prog,
    bool hasActualDesktopGuid,
    const GUID& actualDesktopGuid) noexcept {
    const bool supersededByProbe = prog.probeSucceeded && prog.moveSource != RevealMoveSource::probe;
    if (supersededByProbe) {
        return false;
    }
    if (prog.hasMoveTargetGuid) {
        return hasActualDesktopGuid && guidsEqual(actualDesktopGuid, prog.moveTargetGuid);
    }
    return !prog.requireDestinationGuidProof
        || (hasActualDesktopGuid && !isNullGuid(actualDesktopGuid));
}

[[nodiscard]] constexpr bool hasConsistentDesktopProvenance(
    bool preRenderHasGuid,
    const GUID& preRenderGuid,
    bool postRenderHasGuid,
    const GUID& postRenderGuid) noexcept {
    return preRenderHasGuid
        && postRenderHasGuid
        && !isNullGuid(preRenderGuid)
        && !isNullGuid(postRenderGuid)
        && guidsEqual(preRenderGuid, postRenderGuid);
}

[[nodiscard]] constexpr RevealStepAction evaluateRevealStep(
    const RevealObservation& obs, const RevealProgress& prog) noexcept {
    if (obs.elapsedMs >= kVirtualDesktopRevealDeadlineMs) {
        return RevealStepAction::failDeadline;
    }

    const bool supersededByProbe = prog.probeSucceeded && prog.moveSource != RevealMoveSource::probe;
    const bool mainActive = isMainWindowActiveOnDesktop(obs.visible, obs.iconic, obs.cloaked, obs.presence);
    const bool destGuidSatisfied = isRevealDestinationSatisfied(prog, obs.hasActualDesktopGuid, obs.actualDesktopGuid);
    if (mainActive && destGuidSatisfied) {
        return (prog.requireTopmost && !obs.isTopmost)
            ? RevealStepAction::promoteTopmost
            : RevealStepAction::complete;
    }

    const auto probeOrMoveFallback = [&]() noexcept -> RevealStepAction {
        if (!prog.probeFinished) {
            return RevealStepAction::advanceProbe;
        }
        if (prog.probeSucceeded && !prog.probeMoveExhausted) {
            return (prog.probeMoveAttempts == 0 || obs.sinceLastMoveAttemptMs >= kVirtualDesktopMoveRetryCooldownMs)
                ? RevealStepAction::migrateProbe
                : RevealStepAction::wait;
        }
        return RevealStepAction::wait;
    };

    if (supersededByProbe) {
        return probeOrMoveFallback();
    }

    if (obs.presence == VirtualDesktopPresence::onCurrent && obs.cloaked && !prog.hasMoveTargetGuid) {
        return RevealStepAction::wait;
    }

    if (prog.hasMoveTargetGuid) {
        if (prog.moveSource == RevealMoveSource::registry) {
            const bool wrongGuidConfirmed = (obs.presence == VirtualDesktopPresence::onOtherDesktop
                && obs.hasActualDesktopGuid
                && guidsEqual(obs.actualDesktopGuid, prog.moveTargetGuid)
                && obs.moveElapsedMs >= kVirtualDesktopWrongGuidBailoutMs);
            if (prog.probeSucceeded || wrongGuidConfirmed || obs.elapsedMs >= kVirtualDesktopRegistryMoveCutoffMs) {
                return probeOrMoveFallback();
            }
            return RevealStepAction::wait;
        }
        if (prog.moveSource == RevealMoveSource::probe) {
            const bool probeTargetConfirmedOffDesktop = (obs.presence == VirtualDesktopPresence::onOtherDesktop
                && !prog.reprobedAfterMove
                && obs.moveElapsedMs >= kVirtualDesktopWrongGuidBailoutMs
                && (!obs.hasActualDesktopGuid || guidsEqual(obs.actualDesktopGuid, prog.moveTargetGuid)));
            const bool probeTargetConfirmedMismatchedCurrent = (obs.presence == VirtualDesktopPresence::onCurrent
                && !prog.reprobedAfterMove
                && obs.moveElapsedMs >= kVirtualDesktopWrongGuidBailoutMs
                && obs.hasActualDesktopGuid
                && !isNullGuid(obs.actualDesktopGuid)
                && !guidsEqual(obs.actualDesktopGuid, prog.moveTargetGuid));
            if (probeTargetConfirmedOffDesktop || probeTargetConfirmedMismatchedCurrent) {
                return RevealStepAction::reprobeDesktop;
            }
            return RevealStepAction::wait;
        }
        return RevealStepAction::wait;
    }

    const auto migrateRegistryThenProbe = [&]() noexcept -> RevealStepAction {
        const bool canTryRegistry = !prog.registryMoveExhausted
            && !prog.probeFinished
            && !prog.probeSucceeded
            && prog.registryMoveAttempts < kVirtualDesktopMaxRegistryMoveRetries
            && obs.elapsedMs < kVirtualDesktopRegistryMoveCutoffMs;
        if (canTryRegistry) {
            return (prog.registryMoveAttempts == 0 || obs.sinceLastMoveAttemptMs >= kVirtualDesktopMoveRetryCooldownMs)
                ? RevealStepAction::migrateRegistry
                : RevealStepAction::wait;
        }
        return probeOrMoveFallback();
    };

    if (obs.presence == VirtualDesktopPresence::onOtherDesktop) {
        return migrateRegistryThenProbe();
    }

    if (obs.presence == VirtualDesktopPresence::notTrackedByShell
        || obs.presence == VirtualDesktopPresence::comError) {
        if (obs.presence == VirtualDesktopPresence::notTrackedByShell
            && prog.requireTopmost
            && !prog.triedNonTopmostBootstrap
            && obs.elapsedMs >= kVirtualDesktopTopmostBootstrapAfterMs) {
            return RevealStepAction::dropTopmostBootstrap;
        }
        if (obs.elapsedMs < kVirtualDesktopRegistrationFallbackMs) {
            return RevealStepAction::wait;
        }
        return migrateRegistryThenProbe();
    }

    return RevealStepAction::wait;
}

[[nodiscard]] constexpr bool canResumeRevealFromFinish(
    DWORD elapsedMs, int finishRecoveryAttempts) noexcept {
    return elapsedMs < kVirtualDesktopRevealDeadlineMs
        && finishRecoveryAttempts < kMaxFinishRevealRecoveries;
}

[[nodiscard]] constexpr RevealProgress prepareProgressForFinishResume(
    RevealProgress prog,
    VirtualDesktopPresence obsPresence,
    bool missingOrChangedProvenance = false,
    bool hasActualDesktopGuid = false,
    const GUID& actualDesktopGuid = {}) noexcept {
    if (missingOrChangedProvenance) {
        prog.requireDestinationGuidProof = true;
    }
    const bool confirmedTargetMismatch = prog.hasMoveTargetGuid
        && hasActualDesktopGuid
        && !isNullGuid(actualDesktopGuid)
        && !guidsEqual(actualDesktopGuid, prog.moveTargetGuid);
    if (obsPresence == VirtualDesktopPresence::onOtherDesktop) {
        prog.requireDestinationGuidProof = true;
        if (prog.hasMoveTargetGuid) {
            prog.hasMoveTargetGuid = false;
            prog.moveTargetGuid = {};
            prog.moveSource = RevealMoveSource::none;
            prog.probeFinished = false;
            prog.probeSucceeded = false;
            prog.probeMoveExhausted = false;
        }
    } else if (confirmedTargetMismatch && !prog.reprobedAfterMove) {
        prog.requireDestinationGuidProof = true;
        if (prog.moveSource == RevealMoveSource::probe) {
            prog.reprobedAfterMove = true;
        }
        prog.hasMoveTargetGuid = false;
        prog.moveTargetGuid = {};
        prog.moveSource = RevealMoveSource::none;
        prog.probeFinished = false;
        prog.probeSucceeded = false;
        prog.probeMoveExhausted = false;
    }
    return prog;
}

enum class VeilSettleAction {
    failHudLost,
    failDeadline,
    settled,
    recoverMove,
    recoverRecreate,
    wait
};

struct VeilObservation {
    bool hudVisibleOnActiveDesktop = false;
    bool hudTopmost = false;
    bool hasHudDesktopGuid = false;
    bool visible = false;
    bool iconic = false;
    bool cloaked = false;
    bool isToolWindow = false;
    bool topmost = false;
    bool directlyBelowHud = false;
    VirtualDesktopPresence presence = VirtualDesktopPresence::notTrackedByShell;
    bool hasActualDesktopGuid = false;
    GUID actualDesktopGuid{};
    DWORD elapsedMs = 0;
    DWORD moveElapsedMs = 0;
};

struct VeilProgress {
    bool attemptedMove = false;
    bool moveCallFailed = false;
    bool hasMoveTargetGuid = false;
    GUID moveTargetGuid{};
    bool recreated = false;
};

[[nodiscard]] constexpr VeilSettleAction evaluateVeilSettleStep(
    const VeilObservation& obs, const VeilProgress& prog) noexcept {
    if (!obs.hudVisibleOnActiveDesktop || !obs.hudTopmost) {
        return VeilSettleAction::failHudLost;
    }
    if (obs.elapsedMs >= kVeilSettleDeadlineMs) {
        return VeilSettleAction::failDeadline;
    }

    const bool veilActive = isToolWindowActiveOnDesktop(
        obs.visible, obs.iconic, obs.cloaked, obs.isToolWindow,
        obs.hudVisibleOnActiveDesktop, obs.topmost, obs.directlyBelowHud, obs.presence);
    const bool destGuidOk = prog.recreated
        || !prog.hasMoveTargetGuid
        || !obs.hasActualDesktopGuid
        || guidsEqual(obs.actualDesktopGuid, prog.moveTargetGuid);
    if (veilActive && destGuidOk) {
        return VeilSettleAction::settled;
    }

    if (!prog.attemptedMove && !prog.recreated) {
        if (obs.presence == VirtualDesktopPresence::onOtherDesktop && obs.hasHudDesktopGuid) {
            return VeilSettleAction::recoverMove;
        }
        if (obs.elapsedMs < kVeilInitialSettleMs) {
            return VeilSettleAction::wait;
        }
        return VeilSettleAction::recoverRecreate;
    }

    if (prog.attemptedMove && !prog.recreated) {
        if (prog.moveCallFailed || obs.moveElapsedMs >= kVeilMoveFallbackAfterMs) {
            return VeilSettleAction::recoverRecreate;
        }
        return VeilSettleAction::wait;
    }

    return VeilSettleAction::wait;
}

}
