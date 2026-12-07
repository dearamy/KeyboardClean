#pragma once
#include "session.hpp"
#include "window_placement.hpp"
#include <windows.h>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace clean {
inline constexpr UINT diagnosticsChangedMessage = WM_APP + 3;

enum class HudPlacementOutcome {
    retryReveal,
    recovered,
    failed
};

enum class HudPlacementSite {
    finishPreRender,
    finishPostRender,
    revealDeadline,
    revealTimer,
    applySnapshotPre,
    applySnapshotPost,
    verifyPreRender,
    verifyPostRender,
    renderVerify,
    veilSettleHudLost,
    lockedTrayOpen
};

enum class DesktopGuidProofStatus {
    notChecked,
    valid,
    missing,
    mismatched
};

struct HudPlacementDiagnostic {
    HudPlacementOutcome outcome = HudPlacementOutcome::failed;
    HudPlacementSite site = HudPlacementSite::finishPostRender;
    bool visible = false;
    bool iconic = false;
    bool cloaked = false;
    DWORD cloakedValue = 0;
    VirtualDesktopPresence presence = VirtualDesktopPresence::notTrackedByShell;
    HRESULT vdmHr = S_OK;
    bool vdmQuerySkipped = false;
    bool topmost = false;
    DesktopGuidProofStatus guidProof = DesktopGuidProofStatus::notChecked;
    DWORD revealElapsedMs = 0;
    int recoveryAttempt = 0;
};

[[nodiscard]] constexpr bool shouldAttachHudDiagnosticToSession(
    std::uint32_t activeWorkerSessionId, std::uint32_t diagnosticSessionId) noexcept {
    return activeWorkerSessionId != 0
        && diagnosticSessionId != 0
        && activeWorkerSessionId == diagnosticSessionId;
}

[[nodiscard]] std::string formatHudPlacementDiagnosticJson(
    std::wstring_view sessionId,
    ULONGLONG elapsedMs,
    std::optional<std::int64_t> relativeToLockMs,
    Phase phase,
    const HudPlacementDiagnostic& diag);

[[nodiscard]] std::string formatSessionEndJson(std::wstring_view sessionId,
                                               ULONGLONG elapsedMs,
                                               std::optional<std::int64_t> relativeToLockMs,
                                               Issue issue,
                                               RenderFailureStage failureStage,
                                               bool incomplete);

struct InputCounts {
    unsigned keyboard = 0;
    unsigned media = 0;
    unsigned system = 0;
    unsigned pointer = 0;
};

class Diagnostics {
public:
    Diagnostics();
    ~Diagnostics();
    bool launch(HWND window);
    void shutdown();
    void transition(Phase phase, LockTargets targets, Issue issue,
                    RenderFailureStage failureStage = RenderFailureStage::none,
                    std::uint32_t sessionId = 0) noexcept;
    void hudPlacementDiagnostic(std::uint32_t sessionId, Phase phase,
                                const HudPlacementDiagnostic& diag) noexcept;
    void counted(ULONGLONG from, ULONGLONG until, InputCounts counts) noexcept;
    void rawInput(HRAWINPUT input) noexcept;
    bool incomplete() const;
    std::wstring latestLog() const;

private:
    static void CALLBACK windowEvent(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);
    void observe(DWORD event, HWND window, DWORD eventTime) noexcept;

    struct State;
    std::unique_ptr<State> state_;
    HWINEVENTHOOK foreground_ = nullptr;
    HWINEVENTHOOK shown_ = nullptr;
};
}
