#include "app_ui.hpp"
#include "autostart.hpp"
#include "bluetooth_keyboards.hpp"
#include "glass_renderer.hpp"
#include "glass_theme.hpp"
#include "glass_uia.hpp"
#include "input_worker.hpp"
#include "resource.h"
#include "settings.hpp"
#include "window_placement.hpp"
#include <commctrl.h>
#include <dwmapi.h>
#include <objbase.h>
#include <roapi.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <windowsx.h>
#include <wtsapi32.h>
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace clean {
namespace {
constexpr UINT bluetoothNoticeMessage = WM_APP + 6;
constexpr UINT trayCommandMessage = WM_APP + 7;
constexpr UINT backdropFrameMessage = WM_APP + 12;
// WM_APP + 13 is verifyHudForLockMessage (windows/input_worker.hpp).
constexpr UINT backdropFollowupRepaintMessage = WM_APP + 14;
static_assert(backdropFollowupRepaintMessage != verifyHudForLockMessage
                  && backdropFollowupRepaintMessage != backdropFrameMessage,
              "backdropFollowupRepaintMessage must not collide with existing window WM_APP IDs");
constexpr UINT trayId = 1;
constexpr UINT_PTR animTimerId = 1;
constexpr UINT_PTR bluetoothNoticeTimerId = 2;
constexpr UINT_PTR revealRetryTimerId = 3;
constexpr UINT_PTR veilSettleTimerId = 4;
constexpr UINT_PTR cancelRetryTimerId = 5;
constexpr DWORD kToolProbeExStyle =
    WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
constexpr DWORD kStandardProbeExStyle = WS_EX_LAYERED | WS_EX_TRANSPARENT;
constexpr COLORREF kProbeColorKey = 0;
constexpr BYTE kProbeAlpha = 0;
constexpr wchar_t appName[] = L"KeyboardClean";
constexpr wchar_t instanceName[] = L"Local\\KeyboardClean.Instance";
constexpr wchar_t virtualDesktopsRegPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VirtualDesktops";
constexpr wchar_t currentVirtualDesktopRegValue[] = L"CurrentVirtualDesktop";
constexpr std::size_t kWindowClassNameBufferLen = 64;
constexpr DWORD kMaxTestUiStallMs = 4000;
constexpr DWORD kMaxTestDelayRevealMs = 500;
static_assert(kMaxTestDelayRevealMs <= kVirtualDesktopRevealDeadlineMs - kVirtualDesktopRevealPollIntervalMs,
              "Test reveal delay must stay below the reveal deadline");
constexpr long long kMinTestDelayRevealMs = 0;
constexpr long long kMinTestFailCancelPostCount = 0;
constexpr long long kMaxTestFailCancelPostCount = 32;
constexpr long long kMinTestFailPutBrushCount = 0;
constexpr long long kMaxTestFailPutBrushCount = 16;
constexpr int kDecimalRadix = 10;
constexpr int kMaxDeferredRenderPasses = 2;
constexpr std::chrono::milliseconds kTestInjectLockWaitTimeout{1500};
constexpr DWORD kTestInjectLockPollMs = 10;
constexpr wchar_t kTestStallEnteredEventPrefix[] = L"Local\\KeyboardClean.TestStallEntered.";
constexpr wchar_t kTestStallExitedEventPrefix[] = L"Local\\KeyboardClean.TestStallExited.";

void signalNamedTestEvent(const wchar_t* prefix) {
    const std::wstring name = std::wstring(prefix) + std::to_wstring(GetCurrentProcessId());
    if (HANDLE ev = OpenEventW(EVENT_MODIFY_STATE, FALSE, name.c_str())) {
        SetEvent(ev);
        CloseHandle(ev);
    }
}

struct ScopedBoolFlag {
    bool& flag;
    bool prev;
    explicit ScopedBoolFlag(bool& f) noexcept : flag(f), prev(f) { flag = true; }
    ~ScopedBoolFlag() noexcept { flag = prev; }
    ScopedBoolFlag(const ScopedBoolFlag&) = delete;
    ScopedBoolFlag& operator=(const ScopedBoolFlag&) = delete;
};
using ScopedRenderSuppress = ScopedBoolFlag;

std::optional<long long> parseClampedLongLong(const wchar_t* raw, long long minVal, long long maxVal) {
    if (!raw || !*raw) return std::nullopt;
    wchar_t* end = nullptr;
    errno = 0;
    const long long parsed = std::wcstoll(raw, &end, kDecimalRadix);
    if (end == raw || *end != L'\0' || errno != 0) return std::nullopt;
    return std::clamp<long long>(parsed, minVal, maxVal);
}

struct LaunchOptions {
    bool background = false;
    bool noAutoStart = false;
    bool testHooks = false;
    bool testInjectLockBeforeRestore = false;
    bool testInjectLockDuringOpen = false;
    bool testFailRenderPreparing = false;
    bool testFailRenderLocked = false;
    bool testSimulateDeviceLoss = false;
    bool testSimulateDeviceLossGdi = false;
    bool testForceVeilSettleTimeout = false;
    bool testInjectTrayOpenDuringRender = false;
    bool testCloakPostRenderOnce = false;
    bool testLoseHudOnFirstLock = false;
    bool testDisableBackdropCapture = false;
    DWORD testDelayRevealMs = 0;
    DWORD testDelayResumedRevealMs = 0;
    int testFailHudCancelPostsRemaining = 0;
    int testFailCloseCancelPostsRemaining = 0;
    int testFailPutBrushCount = 0;
    std::optional<std::chrono::milliseconds> testLockDuration;
    std::wstring settingsKey;
    std::wstring testInstanceSuffix;
    std::optional<GUID> testOverrideDesktopId;
};

LaunchOptions parseOptions(const wchar_t* cmdLine) {
    LaunchOptions opts{};
    if (!cmdLine || !*cmdLine) return opts;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(cmdLine, &argc);
    if (!argv) return opts;
    for (int i = 0; i < argc; ++i) {
        const std::wstring_view arg(argv[i]);
        if (arg == L"--background") opts.background = true;
        else if (arg == L"--no-autostart") opts.noAutoStart = true;
        else if (arg == L"--test-hooks") opts.testHooks = true;
        else if (arg == L"--test-inject-lock-before-restore") opts.testInjectLockBeforeRestore = true;
        else if (arg == L"--test-inject-lock-during-open") opts.testInjectLockDuringOpen = true;
        else if (arg == L"--test-fail-render-preparing") opts.testFailRenderPreparing = true;
        else if (arg == L"--test-fail-render-locked") opts.testFailRenderLocked = true;
        else if (arg == L"--test-simulate-device-loss") opts.testSimulateDeviceLoss = true;
        else if (arg == L"--test-simulate-device-loss-gdi") {
            opts.testSimulateDeviceLoss = true;
            opts.testSimulateDeviceLossGdi = true;
        } else if (arg == L"--test-force-veil-settle-timeout") {
            opts.testForceVeilSettleTimeout = true;
        } else if (arg == L"--test-inject-tray-open-during-render") {
            opts.testInjectTrayOpenDuringRender = true;
        } else if (arg == L"--test-cloak-post-render-once") {
            opts.testCloakPostRenderOnce = true;
        } else if (arg == L"--test-lose-hud-on-first-lock") {
            opts.testLoseHudOnFirstLock = true;
        } else if (arg == L"--test-delay-reveal-ms" && i + 1 < argc) {
            const long long maxDelay = static_cast<long long>(
                std::min<DWORD>(kMaxTestDelayRevealMs,
                                kVirtualDesktopRevealDeadlineMs - kVirtualDesktopRevealPollIntervalMs));
            if (const auto clamped = parseClampedLongLong(argv[++i], kMinTestDelayRevealMs, maxDelay)) {
                opts.testDelayRevealMs = static_cast<DWORD>(*clamped);
            }
        } else if (arg == L"--test-delay-resumed-reveal-ms" && i + 1 < argc) {
            const long long maxDelay = static_cast<long long>(kVirtualDesktopRevealDeadlineMs);
            if (const auto clamped = parseClampedLongLong(argv[++i], kMinTestDelayRevealMs, maxDelay)) {
                opts.testDelayResumedRevealMs = static_cast<DWORD>(*clamped);
            }
        } else if (arg == L"--test-fail-hud-cancel-post-count" && i + 1 < argc) {
            if (const auto clamped = parseClampedLongLong(
                    argv[++i], kMinTestFailCancelPostCount, kMaxTestFailCancelPostCount)) {
                opts.testFailHudCancelPostsRemaining = static_cast<int>(*clamped);
            }
        } else if (arg == L"--test-fail-close-cancel-post-count" && i + 1 < argc) {
            if (const auto clamped = parseClampedLongLong(
                    argv[++i], kMinTestFailCancelPostCount, kMaxTestFailCancelPostCount)) {
                opts.testFailCloseCancelPostsRemaining = static_cast<int>(*clamped);
            }
        } else if (arg == L"--test-disable-backdrop-capture") {
            opts.testDisableBackdropCapture = true;
        } else if (arg == L"--test-fail-put-brush-count" && i + 1 < argc) {
            if (const auto clamped = parseClampedLongLong(
                    argv[++i], kMinTestFailPutBrushCount, kMaxTestFailPutBrushCount)) {
                opts.testFailPutBrushCount = static_cast<int>(*clamped);
            }
        } else if (arg == L"--test-lock-duration-ms" && i + 1 < argc) {
            if (const auto clamped = parseClampedLongLong(
                    argv[++i], kMinTestLockDuration.count(), kMaxTestLockDuration.count())) {
                opts.testLockDuration = std::chrono::milliseconds(*clamped);
            }
        } else if (arg == L"--settings-key" && i + 1 < argc) {
            opts.settingsKey = argv[++i];
        } else if (arg == L"--test-instance-suffix" && i + 1 < argc) {
            opts.testInstanceSuffix = argv[++i];
        } else if (arg == L"--test-override-desktop-id" && i + 1 < argc) {
            GUID parsed{};
            if (parseGuidString(argv[++i], parsed)) {
                opts.testOverrideDesktopId = parsed;
            }
        }
    }
    LocalFree(argv);
    return opts;
}

std::wstring issueText(Issue issue, const Shortcut& shortcut) {
    switch (issue) {
    case Issue::releaseInput: return L"Release the shortcut and any mouse buttons, then try again.";
    case Issue::shortcutUnavailable: return L"The shortcut is in use. Change it in Settings or start from here.";
    case Issue::desktopUnavailable: return L"Open KeyboardClean on your active Windows desktop.";
    case Issue::keyboardHook: return L"Windows could not start the keyboard lock.";
    case Issue::mouseHook: return L"Windows could not start the mouse lock. Input is available.";
    case Issue::cursor: return L"Windows could not freeze the cursor. Input is available.";
    case Issue::sessionChanged: return L"Cleaning ended when the Windows session changed.";
    case Issue::powerChanged: return L"Cleaning ended when Windows went to sleep.";
    case Issue::displayChanged: return L"Cleaning ended when the display configuration changed.";
    case Issue::timedOut: return L"Timer finished. Input is available.";
    case Issue::shortcutUnlock: return L"Unlocked with " + formatShortcut(shortcut) + L".";
    case Issue::cancelled: return L"Cleaning ended. Input is available.";
    case Issue::renderFailed: return L"KeyboardClean could not display the cleaning overlay. Input is available.";
    default: return L"";
    }
}

bool readDwordPref(const wchar_t* subKey, const wchar_t* valueName, DWORD defaultVal) {
    DWORD val = defaultVal;
    DWORD len = sizeof(val);
    if (RegGetValueW(HKEY_CURRENT_USER, subKey, valueName, RRF_RT_REG_DWORD,
                     nullptr, &val, &len) == ERROR_SUCCESS) {
        return val != 0;
    }
    return defaultVal != 0;
}

bool querySystemDarkMode() {
    return !readDwordPref(L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                          L"AppsUseLightTheme", 1);
}

bool querySystemTransparency() {
    return readDwordPref(L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                         L"EnableTransparency", 1);
}

bool queryHighContrast() {
    HIGHCONTRASTW hc{sizeof(hc)};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0)
        && ((hc.dwFlags & HCF_HIGHCONTRASTON) != 0);
}

bool queryReducedMotion() {
    BOOL enabled = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0)) {
        return enabled == FALSE;
    }
    return false;
}

ToggleState toUiaToggleState(AutoStartVisualState s) {
    switch (s) {
    case AutoStartVisualState::on: return ToggleState_On;
    case AutoStartVisualState::indeterminate: return ToggleState_Indeterminate;
    case AutoStartVisualState::off:
    case AutoStartVisualState::disabledByWindows:
    default: return ToggleState_Off;
    }
}

HitTarget uiaToHit(UiaNodeId id) {
    switch (id) {
    case UiaNodeId::settingsButton: return HitTarget::settingsButton;
    case UiaNodeId::backButton: return HitTarget::backButton;
    case UiaNodeId::lockSummary: return HitTarget::lockSummaryCard;
    case UiaNodeId::primaryAction: return HitTarget::primaryAction;
    case UiaNodeId::viewLog: return HitTarget::viewLog;
    case UiaNodeId::closeButton: return HitTarget::closeButton;
    case UiaNodeId::lockKeyboardToggle: return HitTarget::lockKeyboardSwitch;
    case UiaNodeId::lockPointerToggle: return HitTarget::lockPointerSwitch;
    case UiaNodeId::shortcutRecordButton: return HitTarget::shortcutRecordButton;
    case UiaNodeId::shortcutResetButton: return HitTarget::shortcutResetButton;
    case UiaNodeId::autoStartToggle: return HitTarget::autoStartSwitch;
    case UiaNodeId::startupSettings: return HitTarget::startupSettings;
    default: return HitTarget::none;
    }
}

UiaNodeId hitToUia(HitTarget hit) {
    switch (hit) {
    case HitTarget::settingsButton: return UiaNodeId::settingsButton;
    case HitTarget::backButton: return UiaNodeId::backButton;
    case HitTarget::lockSummaryCard: return UiaNodeId::lockSummary;
    case HitTarget::primaryAction: return UiaNodeId::primaryAction;
    case HitTarget::viewLog: return UiaNodeId::viewLog;
    case HitTarget::closeButton: return UiaNodeId::closeButton;
    case HitTarget::lockKeyboardSwitch: return UiaNodeId::lockKeyboardToggle;
    case HitTarget::lockPointerSwitch: return UiaNodeId::lockPointerToggle;
    case HitTarget::shortcutRecordButton: return UiaNodeId::shortcutRecordButton;
    case HitTarget::shortcutResetButton: return UiaNodeId::shortcutResetButton;
    case HitTarget::autoStartSwitch: return UiaNodeId::autoStartToggle;
    case HitTarget::startupSettings: return UiaNodeId::startupSettings;
    default: return UiaNodeId::root;
    }
}

std::wstring escapeMenuAmpersands(std::wstring_view text) {
    std::wstring out;
    out.reserve(text.size() + 4);
    for (wchar_t ch : text) {
        if (ch == L'&') out += L"&&";
        else out.push_back(ch);
    }
    return out;
}

AutoStartPaths makeAutoStartPaths(const std::wstring& settingsKey) {
    AutoStartPaths paths{};
    if (!settingsKey.empty()) {
        paths.runKey = settingsKey + L"\\Run";
        paths.approvedKey = settingsKey + L"\\StartupApproved";
        paths.prefKey = settingsKey;
    }
    return paths;
}

DipRect intersectDip(const DipRect& a, const DipRect& b) {
    DipRect r{
        std::max(a.left, b.left),
        std::max(a.top, b.top),
        std::min(a.right, b.right),
        std::min(a.bottom, b.bottom)
    };
    return r.empty() ? DipRect{} : r;
}

bool isSettingsScrollNode(UiaNodeId id) {
    switch (id) {
    case UiaNodeId::lockKeyboardToggle:
    case UiaNodeId::lockPointerToggle:
    case UiaNodeId::shortcutRecordButton:
    case UiaNodeId::shortcutResetButton:
    case UiaNodeId::autoStartToggle:
    case UiaNodeId::startupSettings:
        return true;
    default:
        return false;
    }
}

bool isDesktopShellWindow(HWND hwnd) {
    if (!hwnd) return true;
    wchar_t cls[kWindowClassNameBufferLen]{};
    if (!GetClassNameW(hwnd, cls, static_cast<int>(std::size(cls)))) return false;
    const std::wstring_view name(cls);
    return name == L"Progman"
        || name == L"WorkerW"
        || name == L"Shell_TrayWnd"
        || name == L"Shell_SecondaryTrayWnd"
        || name == L"NotifyIconOverflowWindow";
}

void hideWindowNoActivate(HWND hwnd, bool dropTopMost) {
    if (!hwnd) return;
    const UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_HIDEWINDOW
        | (dropTopMost ? 0u : SWP_NOZORDER);
    SetWindowPos(hwnd, dropTopMost ? HWND_NOTOPMOST : nullptr, 0, 0, 0, 0, flags);
}

RECT virtualScreenRect() {
    const int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    const int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    const int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    const int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    return RECT{vx, vy, vx + vw, vy + vh};
}

class App final : public UiaHostCallback {
public:
    App(HINSTANCE instance, LaunchOptions opts)
        : instance_(instance),
          options_(std::move(opts)),
          settingsStore_(options_.settingsKey),
          autoStart_({}, makeAutoStartPaths(options_.settingsKey)),
          testFailHudCancelPostsRemaining_(options_.testFailHudCancelPostsRemaining),
          testFailCloseCancelPostsRemaining_(options_.testFailCloseCancelPostsRemaining) {
        settings_ = settingsStore_.load();
        activeTargets_ = settings_.targets;
        activeShortcut_ = settings_.lockShortcut;
    }
    ~App() override {
        releaseVirtualDesktopManager();
        destroyIcons();
    }
    int run();

    // UiaHostCallback
    bool uiaIsVisible(UiaNodeId id) const override;
    bool uiaIsEnabled(UiaNodeId id) const override;
    bool uiaIsOffscreen(UiaNodeId id) const override;
    bool uiaIsWindowVisible() const override { return window_ && IsWindowVisible(window_) != FALSE; }
    RECT uiaScreenRect(UiaNodeId id) const override;
    std::wstring uiaName(UiaNodeId id) const override;
    ToggleState uiaToggleState(UiaNodeId id) const override;
    UiaNodeId uiaFocusedNode() const override { return hitToUia(focused_); }
    void uiaSetFocus(UiaNodeId id) override;
    bool uiaInvoke(UiaNodeId id) override;
    bool uiaToggle(UiaNodeId id) override;
    UiaNodeId uiaHitTestScreenPoint(int xPx, int yPx) const override;

private:
    static LRESULT CALLBACK dispatch(HWND, UINT, WPARAM, LPARAM);
    static LRESULT CALLBACK veilDispatch(HWND, UINT, WPARAM, LPARAM);
    LRESULT message(UINT, WPARAM, LPARAM);

    void loadIconsForDpi(int dpi);
    void destroyIcons();
    void createProxyControls();
    void createVeilWindow();
    void recreateVeilWindow();
    void refreshSystemAppearance();
    void refreshAutoStart(bool allowInteractiveSync);
    void recomputeLayout();
    void syncTimeProxy();
    void syncProxies();
    void syncVeil(bool hudAlreadyVerified = false);
    void cancelPendingVeilSettle();
    bool isVeilSettleActiveForCurrentSession() const;
    void stepPendingVeilSettle();
    void syncAnimationTimer();
    void scheduleBluetoothNotice();
    enum class MonitorFollow {
        none,
        ifInactive,
        always,
    };

    enum class WindowRevealMode {
        interactiveActivate,
        noticeNoActivate,
        hudTopmostNoActivate,
    };

    enum class RenderFrameResult {
        rendered,
        deferred,
        failed,
    };

    enum class ResumeRevealOutcome {
        resumed,
        notEligible,
        timerFailed,
    };

    enum class ProbeStage {
        inactive,
        toolWindowPass,
        standardWindowPass,
        succeeded,
        failed,
    };

    struct HudPlacementSnapshot {
        bool visible = false;
        bool iconic = false;
        bool cloaked = false;
        DWORD cloakedValue = 0;
        VirtualDesktopPresence presence = VirtualDesktopPresence::notTrackedByShell;
        HRESULT vdmHr = S_OK;
        bool vdmQuerySkipped = false;
        bool topmost = false;
        bool hasActualDesktopGuid = false;
        GUID actualDesktopGuid{};

        [[nodiscard]] bool isActiveOnDesktop() const noexcept {
            return isMainWindowActiveOnDesktop(visible, iconic, cloaked, presence);
        }
        [[nodiscard]] bool isHudActiveAndTopmost() const noexcept {
            return isActiveOnDesktop() && topmost;
        }
    };

    struct ActiveRevealOwner {
        bool active = false;
        std::uint64_t generation = 0;
        WindowRevealMode revealMode = WindowRevealMode::interactiveActivate;
        std::uint32_t expectedSessionId = 0;
        std::uint32_t entryCloseSeq = 0;
    };

    struct ScopedActiveRevealOwner {
        ActiveRevealOwner& slot;
        ActiveRevealOwner prev;
        ScopedActiveRevealOwner(ActiveRevealOwner& target, ActiveRevealOwner next) noexcept
            : slot(target), prev(target) {
            slot = next;
        }
        ~ScopedActiveRevealOwner() noexcept {
            slot = prev;
        }
        ScopedActiveRevealOwner(const ScopedActiveRevealOwner&) = delete;
        ScopedActiveRevealOwner& operator=(const ScopedActiveRevealOwner&) = delete;
    };

    struct PendingReveal {
        bool active = false;
        std::uint64_t generation = 0;
        std::uint64_t armId = 0;
        WindowRevealMode revealMode = WindowRevealMode::interactiveActivate;
        std::uint32_t expectedSessionId = 0;
        std::uint64_t expectedOpenSeq = 0;
        std::uint32_t entryCloseSeq = 0;
        bool isNewSessionForHud = false;
        ULONGLONG startTick = 0;
        ULONGLONG deadlineTick = 0;
        ULONGLONG initialDeadlineTick = 0;
        ULONGLONG earliestStepTick = 0;
        ULONGLONG moveRequestedTick = 0;
        ULONGLONG lastMoveAttemptTick = 0;
        int finishRecoveryAttempts = 0;
        DWORD resumedAtElapsedMs = 0;
        bool retireBeforeFinishRender = false;
        bool hasLastObservation = false;
        HudPlacementSnapshot lastObservation{};
        RevealProgress progress{};
        ProbeStage probeStage = ProbeStage::inactive;
        HWND probeHwnd = nullptr;
        int probePassAttempts = 0;
        GUID probedDesktopGuid{};
    };

    struct PendingVeilSettle {
        bool active = false;
        std::uint64_t armId = 0;
        std::uint32_t sessionId = 0;
        std::uint32_t entryCloseSeq = 0;
        ULONGLONG startTick = 0;
        ULONGLONG deadlineTick = 0;
        ULONGLONG earliestStepTick = 0;
        ULONGLONG moveRequestedTick = 0;
        VeilProgress progress{};
    };

    struct TrayCommandPayload {
        UINT command = 0;
        HMONITOR monitor = nullptr;
        std::uint32_t sessionId = 0;
    };

    struct DeferredShowRequest {
        bool pending = false;
        WindowRevealMode revealMode = WindowRevealMode::interactiveActivate;
        MonitorFollow follow = MonitorFollow::none;
        HMONITOR preferredMonitor = nullptr;
        std::uint32_t expectedSessionId = 0;
        std::uint64_t expectedOpenSeq = 0;
        bool isNewSessionForHud = false;
        bool forceRetireBeforeShow = false;
    };

    enum class RendererState {
        uninitialized,
        initializing,
        ready
    };

    bool isRendererReady() const;
    bool ensureRendererInitialized();
    IVirtualDesktopManager* ensureVirtualDesktopManager() const;
    void releaseVirtualDesktopManager() const;

    HMONITOR preferredActiveMonitor(bool preferForeground) const;
    void clampWindowToMonitor(HMONITOR monitor, const RECT* suggestedPx, bool center);
    bool readRegistryVirtualDesktopId(GUID& out) const;
    bool queryHwndCloaked(HWND hwnd, DWORD* outCloaked) const;
    bool isHwndCloaked(HWND hwnd) const;
    VirtualDesktopPresence queryVirtualDesktopPresenceWithHr(HWND hwnd, HRESULT* outHr) const;
    VirtualDesktopPresence queryVirtualDesktopPresence(HWND hwnd) const;
    bool queryHwndVirtualDesktopId(HWND hwnd, GUID& out) const;
    bool moveHwndToVirtualDesktopId(HWND hwnd, const GUID& desktopId, HRESULT* outHr = nullptr) const;
    bool isHwndTopmost(HWND hwnd) const;
    bool isHwndToolWindow(HWND hwnd) const;
    bool isHwndVisibleOnActiveDesktop(HWND hwnd) const;
    bool isVeilVisibleOnActiveDesktop(HWND veil, bool hudAlreadyVerified) const;
    bool captureWin32HudPlacementFields(HWND hwnd, HudPlacementSnapshot& snap) const;
    HudPlacementSnapshot captureHudPlacementSnapshot(HWND hwnd,
                                                     bool includeDesktopGuid = true,
                                                     bool skipComWhenWin32Unhealthy = false) const;
    HudPlacementSnapshot sampleHudPlacementSnapshot(HWND hwnd,
                                                    bool allowTestPostRenderCloak = false,
                                                    bool allowTestLoseHudOnFirstLock = false,
                                                    bool includeDesktopGuid = true,
                                                    bool skipComWhenWin32Unhealthy = false);
    [[nodiscard]] static DesktopGuidProofStatus classifyGuidProofStatus(
        bool preHasGuid, const GUID& preGuid,
        bool postHasGuid, const GUID& postGuid) noexcept;
    [[nodiscard]] static DesktopGuidProofStatus classifySingleGuidProofStatus(
        const HudPlacementSnapshot& snap, const RevealProgress* prog = nullptr) noexcept;
    void logHudPlacementDiagnostic(std::uint32_t sid, Phase phase,
                                   HudPlacementOutcome outcome, HudPlacementSite site,
                                   const HudPlacementSnapshot& snap,
                                   DWORD revealElapsedMs, int recoveryAttempt,
                                   DesktopGuidProofStatus guidProof = DesktopGuidProofStatus::notChecked);
    void logTerminalHudFailureOnce(std::uint32_t sid, std::uint32_t closeSeq, Phase phase,
                                   HudPlacementSite site, const HudPlacementSnapshot& snap,
                                   DWORD revealElapsedMs, int recoveryAttempt,
                                   DesktopGuidProofStatus guidProof = DesktopGuidProofStatus::notChecked);
    bool isHudRevealOwnedForSession(std::uint32_t sid, std::uint32_t closeSeq) const;
    bool hasOutstandingPostedConfirm(std::uint32_t sid, std::uint32_t closeSeq) const;
    void clearPostedConfirm();
    bool isSessionCancelDelivered(std::uint32_t sid, std::uint32_t closeSeq) const;
    bool isSessionCancelRetryPending(std::uint32_t sid, std::uint32_t closeSeq) const;
    bool isSessionCancelPendingOrDelivered(std::uint32_t sid, std::uint32_t closeSeq) const;
    [[nodiscard]] bool postWorkerCancelSession(std::uint32_t sid, Issue issue, RenderFailureStage stage);
    [[nodiscard]] bool postWorkerCancel(Issue issue, std::uint32_t closeToken);
    void clearPendingCancelRetry();
    void retryPendingTerminalCancel();
    void postTerminalHudCancel(std::uint32_t sid, std::uint32_t closeSeq, RenderFailureStage stage);
    void confirmHudRenderedChecked(std::uint32_t sid, std::uint32_t closeSeq, std::uint32_t verifySeq);
    bool canRevealOrRecoverPreparingHud(std::uint32_t sid, std::uint32_t closeSeq,
                                        const InputSnapshot& liveSnap) const;
    void clearHudSessionLifecycleState(bool preserveCloseCancelRetry = false);
    bool hasVisiblePresentedFrame() const;
    bool retirePresentedFrameLocked();
    bool retirePresentedFrameForActiveReveal(std::uint64_t gen, std::uint64_t armId);
    bool isRenderSuppressed() const { return destroying_ || suppressingRender_ || pendingReveal_.active; }
    bool stillValidToReveal(const PendingReveal& req) const;
    void destroyRevealProbe(PendingReveal& r);
    void cancelPendingReveal(bool hideSurface);
    DWORD computeRevealElapsedMs(const PendingReveal& req, ULONGLONG now) const noexcept;
    RevealObservation sampleRevealObservation(const PendingReveal& req,
                                              HudPlacementSnapshot* outSnap = nullptr) const;
    bool armPendingRevealTimer(PendingReveal req, DWORD minDelayMs);
    void show(WindowRevealMode revealMode, MonitorFollow follow = MonitorFollow::none,
              HMONITOR preferredMonitor = nullptr, std::uint32_t expectedSessionId = 0,
              std::uint64_t expectedOpenSeq = 0, bool isNewSessionForHud = false,
              bool forceRetireBeforeShow = false);
    void executeRevealAction(std::uint64_t gen, std::uint64_t armId);
    ResumeRevealOutcome resumePendingRevealFromFinish(const PendingReveal& req,
                                                      HudPlacementSite site,
                                                      const HudPlacementSnapshot& snap,
                                                      bool forceRetireBeforeFinish,
                                                      bool missingOrChangedProvenance = false,
                                                      DesktopGuidProofStatus guidProof = DesktopGuidProofStatus::notChecked);
    void finishReveal(const PendingReveal& req);
    void failExpiredReveal(const PendingReveal& req, const HudPlacementSnapshot* knownSnap);
    void failReveal(const PendingReveal& req, RenderFailureStage stage);
    bool tryRecoverPreparingHudPlacement(std::uint32_t sid, std::uint32_t closeSeq,
                                         HudPlacementSite site, const HudPlacementSnapshot& snap,
                                         bool forceRetireBeforeShow = false,
                                         DesktopGuidProofStatus guidProof = DesktopGuidProofStatus::notChecked);
    void repositionOrVerifyLockedHud(HMONITOR preferredMonitor);
    void applyWorkerSnapshot(SnapshotSyncMode mode);
    void openFromTray(HMONITOR preferredMonitor);
    bool handleCommand(UINT command, HMONITOR preferredMonitor, std::uint32_t targetSessionId = 0);
    void hideWindowSurface();
    void hideToTray();
    RenderFrameResult renderCurrentFrame(bool callerHandlesStashedVerify = false);
    GlassViewModel buildViewModel() const;

    bool isIsolatedTestInstance() const { return options_.testHooks && !options_.testInstanceSuffix.empty(); }
    HICON trayIconForPhase() const;
    void addTray();
    void updateTray();
    void trayMenu();

    void openSettingsPage();
    void closeSettingsPage();
    void toggleLockTarget(bool isKeyboard);
    void beginShortcutRecording();
    void cancelShortcutRecording();
    void toggleAutoStartAction();
    bool isTargetVisible(HitTarget target) const;
    bool isTargetEnabled(HitTarget target) const;
    void clearStaleFocus();
    DipRect dipRectForNode(UiaNodeId id) const;
    void invokeTarget(HitTarget target);
    void openDiagnostics();
    void cycleFocus(bool reverse);
    void ensureFocusedVisibleInSettings();
    std::vector<HitTarget> focusableTargets() const;

    std::wstring currentStatusText() const;
    std::wstring currentPrimaryActionText() const;
    std::wstring currentAutoStartSubtext() const;
    std::wstring currentLockNoteText() const;
    std::wstring currentShortcutFeedback() const;
    bool currentShortcutFeedbackIsError() const;

    HINSTANCE instance_;
    LaunchOptions options_;
    SettingsStore settingsStore_;
    AppSettings settings_{};

    HWND window_ = nullptr;
    HWND veil_ = nullptr;
    HWND proxyStatus_ = nullptr;
    HWND proxyTime_ = nullptr;
    HWND proxyAction_ = nullptr;
    HICON iconBig_ = nullptr, iconSmall_ = nullptr, lockedBig_ = nullptr, trayLocked_ = nullptr;
    HBRUSH veilBrush_ = nullptr;
    UINT taskbarCreated_ = 0;

    int dpi_ = 96;
    int widthPx_ = 680;
    int heightPx_ = 588;
    GlassLayout layout_{};
    GlassRenderer renderer_;
    RendererState rendererState_ = RendererState::uninitialized;
    bool reentrantPaintDuringInit_ = false;
    mutable ComPtr<IVirtualDesktopManager> virtualDesktopManager_;
    GlassUiaController uia_;
    AutoStart autoStart_;
    AutoStartStatus autoStartStatus_{};

    AppPage page_ = AppPage::main;
    float settingsScroll_ = 0.0f;
    bool lockGuardHint_ = false;
    std::wstring lockNoteErrorText_;

    bool recordingShortcut_ = false;
    std::vector<std::wstring> recordingPreviewParts_;
    std::wstring shortcutFeedback_;
    bool shortcutFeedbackError_ = false;
    std::uint32_t lastShortcutEventSeq_ = 0;
    ShortcutUpdateStatus lastShortcutStatus_ = ShortcutUpdateStatus::none;

    LockTargets activeTargets_ = LockTargets::both();
    Shortcut activeShortcut_ = Shortcut::defaultLock();
    Phase phase_ = Phase::ready;
    Issue issue_ = Issue::none;
    int seconds_ = 0;
    int hold_ = 0;
    std::uint32_t sessionId_ = 0;
    std::uint32_t positionedSessionId_ = 0;
    std::uint32_t lastAckedCancelToken_ = 0;
    std::deque<TrayCommandPayload> pendingTrayCommands_;
    GUID lastPresentedDesktopId_{};
    bool hasLastPresentedDesktopId_ = false;
    bool shortcutAvailable_ = true;
    CloseGate closeGate_{};
    SessionWindowTracker windowTracker_{};
    std::uint64_t revealGenerationSeq_ = 0;
    std::uint64_t activeRevealGeneration_ = 0;
    ActiveRevealOwner activeShow_{};
    ActiveRevealOwner activeFinish_{};
    std::uint64_t revealArmSeq_ = 0;
    bool revealStepInProgress_ = false;
    std::uint64_t veilSettleArmSeq_ = 0;
    bool veilSettleStepInProgress_ = false;
    PreparingHudRecoveryTracker preparingHudRecovery_{};
    std::uint32_t preparingInitialShowSessionId_ = 0;
    std::uint32_t preparingInitialShowCloseSeq_ = 0;
    std::uint32_t postedConfirmSessionId_ = 0;
    std::uint32_t postedConfirmCloseSeq_ = 0;
    std::uint32_t postedConfirmVerifySeq_ = 0;
    std::uint32_t terminalDiagLoggedSessionId_ = 0;
    std::uint32_t terminalDiagLoggedCloseSeq_ = 0;
    std::uint32_t terminalCancelDeliveredSessionId_ = 0;
    std::uint32_t terminalCancelDeliveredCloseSeq_ = 0;
    PendingCancelDelivery pendingCancelRetry_{};
    std::uint32_t firstLockRecordedSessionId_ = 0;
    std::uint32_t firstLockRecordedCloseSeq_ = 0;
    PendingReveal pendingReveal_{};
    PendingVeilSettle pendingVeilSettle_{};
    StashedHudVerify stashedVerify_{};
    bool retiringPresentedFrame_ = false;
    DeferredShowRequest deferredShow_{};
    std::optional<PendingReveal> deferredFinishReveal_;
    bool suppressingRender_ = false;
    bool renderInProgress_ = false;
    bool deferredRenderRequested_ = false;
    std::uint32_t readyFramePaintCount_ = 0;
    std::uint32_t deferredShowReplayCount_ = 0;
    std::uint32_t finishRevealRecoveryCount_ = 0;
    std::uint32_t hudRevealArmCount_ = 0;
    std::uint32_t hudRevealArmCountAtFirstLock_ = 0;
    std::uint32_t lockedPlacementSampleCount_ = 0;
    std::int64_t lastResumedRevealDeadlineDeltaMs_ = 0;
    std::uint32_t closeCancelRetryArmedCount_ = 0;
    std::uint32_t lastArmedCloseCancelRetryToken_ = 0;
    int testFailHudCancelPostsRemaining_ = 0;
    int testFailCloseCancelPostsRemaining_ = 0;
    bool testInjectedLockBeforeRestoreOnce_ = false;
    bool testInjectedLockDuringOpenOnce_ = false;
    bool testInjectedTrayOpenDuringRenderOnce_ = false;
    bool testCloakedPostRenderOnce_ = false;
    bool testLostHudOnFirstLockOnce_ = false;

    ULONGLONG lastSecondTick_ = 0;
    ULONGLONG lastAnimTick_ = 0;
    PendingBackdropPollBudget pendingBackdropPollBudget_{};
    int lastAnchorSeconds_ = 0;
    float pulsePhase_ = 0.0f;
    float urgencyMix_ = 0.0f;
    float togglePos_ = 0.0f;
    bool animTimerRunning_ = false;
    bool backdropFollowupRepaintPosted_ = false;
    bool trackingMouse_ = false;
    bool isActive_ = false;
    bool destroying_ = false;

    bool isDark_ = true;
    bool transparencyEnabled_ = true;
    bool highContrast_ = false;
    bool reducedMotion_ = false;
    bool win11Backdrop_ = false;

    HitTarget hovered_ = HitTarget::none;
    HitTarget pressed_ = HitTarget::none;
    HitTarget focused_ = HitTarget::none;
    bool showFocusRing_ = false;

    bool simulatedLossFired_ = false;
    int renderFailCount_ = 0;

    bool layoutValid_ = false;
    Phase layoutPhase_ = Phase::ready;
    LockTargets layoutTargets_ = LockTargets::both();
    AppPage layoutPage_ = AppPage::main;
    bool layoutHasStartupLink_ = false;
    bool layoutHasLog_ = false;
    bool layoutHasBluetoothNotice_ = false;
    std::wstring lastSyncedBtNoticeTitle_;
    std::wstring lastSyncedBtNoticeReconnect_;
    bool veilBoundsApplied_ = false;
    int layoutRecomputeCount_ = 0;
    int veilSetWindowPosCount_ = 0;

    Diagnostics diagnostics_;
    InputWorker worker_{diagnostics_, settingsStore_};
    BluetoothKeyboards bluetoothKeyboards_;
};

void App::destroyIcons() {
    if (iconBig_) { DestroyIcon(iconBig_); iconBig_ = nullptr; }
    if (iconSmall_) { DestroyIcon(iconSmall_); iconSmall_ = nullptr; }
    if (lockedBig_) { DestroyIcon(lockedBig_); lockedBig_ = nullptr; }
    if (trayLocked_) { DestroyIcon(trayLocked_); trayLocked_ = nullptr; }
    if (veilBrush_) { DeleteObject(veilBrush_); veilBrush_ = nullptr; }
}

void App::loadIconsForDpi(int dpi) {
    if (iconBig_) { DestroyIcon(iconBig_); iconBig_ = nullptr; }
    if (iconSmall_) { DestroyIcon(iconSmall_); iconSmall_ = nullptr; }
    if (lockedBig_) { DestroyIcon(lockedBig_); lockedBig_ = nullptr; }
    if (trayLocked_) { DestroyIcon(trayLocked_); trayLocked_ = nullptr; }
    const auto loadSized = [&](int id, int metric) {
        const int sz = GetSystemMetricsForDpi(metric, static_cast<UINT>(dpi));
        return static_cast<HICON>(LoadImageW(instance_, MAKEINTRESOURCEW(id), IMAGE_ICON, sz, sz, LR_DEFAULTCOLOR));
    };
    iconBig_ = loadSized(IDI_APP_ICON, SM_CXICON);
    iconSmall_ = loadSized(IDI_APP_ICON, SM_CXSMICON);
    lockedBig_ = loadSized(IDI_TRAY_LOCKED, SM_CXICON);
    trayLocked_ = loadSized(IDI_TRAY_LOCKED, SM_CXSMICON);
}

int App::run() {
    INITCOMMONCONTROLSEX common{sizeof(common), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&common);

    win11Backdrop_ = GlassRenderer::isWin11AcrylicSupported();
    refreshSystemAppearance();
    refreshAutoStart(!options_.background && !options_.noAutoStart);

    POINT cursor{};
    GetCursorPos(&cursor);
    HMONITOR mon = MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    dpi_ = static_cast<int>(GetDpiForSystem());
    loadIconsForDpi(dpi_);

    WNDCLASSEXW veilClass{sizeof(veilClass)};
    veilClass.lpfnWndProc = veilDispatch;
    veilClass.hInstance = instance_;
    veilClass.lpszClassName = veilWindowClass;
    veilClass.hbrBackground = nullptr;
    RegisterClassExW(&veilClass);

    WNDCLASSEXW type{sizeof(type)};
    type.style = CS_DBLCLKS;
    type.lpfnWndProc = dispatch;
    type.hInstance = instance_;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.hIcon = iconBig_ ? iconBig_ : LoadIconW(nullptr, IDI_APPLICATION);
    type.hIconSm = iconSmall_ ? iconSmall_ : type.hIcon;
    type.hbrBackground = nullptr;
    type.lpszClassName = windowClass;
    if (!RegisterClassExW(&type)) {
        UnregisterClassW(veilWindowClass, instance_);
        return 1;
    }

    const RECT initRect = computeMonitorTargetRect(mi.rcWork, dpi_, nullptr, true);
    widthPx_ = std::max<int>(kMinimumWindowExtentPx, static_cast<int>(initRect.right - initRect.left));
    heightPx_ = std::max<int>(kMinimumWindowExtentPx, static_cast<int>(initRect.bottom - initRect.top));

    if (!CreateWindowExW(0, windowClass, appName, WS_POPUP | WS_CLIPCHILDREN,
                         initRect.left, initRect.top, widthPx_, heightPx_, nullptr, nullptr, instance_, this)) {
        UnregisterClassW(windowClass, instance_);
        UnregisterClassW(veilWindowClass, instance_);
        return 1;
    }

    const int windowDpi = static_cast<int>(GetDpiForWindow(window_));
    if (shouldRecomputeForPostMoveDpi(dpi_, windowDpi)) {
        dpi_ = windowDpi;
        loadIconsForDpi(dpi_);
        SendMessageW(window_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(iconBig_));
        SendMessageW(window_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(iconSmall_));
        clampWindowToMonitor(mon, nullptr, true);
        updateTray();
    }

    if (!options_.background) {
        show(WindowRevealMode::interactiveActivate);
    }

    MSG item{};
    while (GetMessageW(&item, nullptr, 0, 0) > 0) {
        TranslateMessage(&item);
        DispatchMessageW(&item);
    }

    UnregisterClassW(windowClass, instance_);
    UnregisterClassW(veilWindowClass, instance_);
    return 0;
}

LRESULT CALLBACK App::dispatch(HWND window, UINT code, WPARAM w, LPARAM l) {
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (code == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(l);
        app = static_cast<App*>(create->lpCreateParams);
        app->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    return app ? app->message(code, w, l) : DefWindowProcW(window, code, w, l);
}

LRESULT CALLBACK App::veilDispatch(HWND window, UINT code, WPARAM w, LPARAM l) {
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (code == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(l);
        app = static_cast<App*>(create->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    if (code == WM_ERASEBKGND) return 1;
    if (code == WM_PAINT && app) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(window, &ps);
        if (dc && app->veilBrush_) {
            RECT rc{};
            GetClientRect(window, &rc);
            FillRect(dc, &rc, app->veilBrush_);
        }
        EndPaint(window, &ps);
        return 0;
    }
    if (code == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(window, code, w, l);
}

void App::createProxyControls() {
    proxyStatus_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD, 0, 0, 1, 1, window_,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(statusText)), instance_, nullptr);
    proxyTime_ = CreateWindowExW(0, L"STATIC", L"", WS_CHILD, 0, 0, 1, 1, window_,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(timeText)), instance_, nullptr);
    proxyAction_ = CreateWindowExW(0, L"BUTTON", L"Start Cleaning", WS_CHILD, 0, 0, 1, 1, window_,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(startButton)), instance_, nullptr);
}

void App::createVeilWindow() {
    veil_ = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        veilWindowClass, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance_, this);
    refreshSystemAppearance();
}

void App::recreateVeilWindow() {
    if (veil_) {
        DestroyWindow(veil_);
        veil_ = nullptr;
    }
    veilBoundsApplied_ = false;
    if (!destroying_) {
        createVeilWindow();
    }
}

void App::refreshSystemAppearance() {
    isDark_ = querySystemDarkMode();
    transparencyEnabled_ = querySystemTransparency();
    highContrast_ = queryHighContrast();
    reducedMotion_ = queryReducedMotion();

    const auto p = GlassPalette::make(isDark_, transparencyEnabled_ && !highContrast_, highContrast_);
    if (veilBrush_) { DeleteObject(veilBrush_); veilBrush_ = nullptr; }
    veilBrush_ = CreateSolidBrush(p.veilTint.toColorRef());
    if (veil_) {
        const BYTE alpha = static_cast<BYTE>(std::clamp(std::lround(p.veilTint.a * 255.0f), 0L, 255L));
        SetLayeredWindowAttributes(veil_, 0, alpha, LWA_ALPHA);
        if (IsWindowVisible(veil_)) InvalidateRect(veil_, nullptr, FALSE);
    }
}

void App::refreshAutoStart(bool allowInteractiveSync) {
    const auto prev = toUiaToggleState(autoStartStatus_.visualState());
    autoStartStatus_ = allowInteractiveSync ? autoStart_.syncOnInteractiveLaunch() : autoStart_.query();
    const auto nextState = autoStartStatus_.visualState();
    if (nextState == AutoStartVisualState::on) togglePos_ = 1.0f;
    else if (nextState == AutoStartVisualState::indeterminate) togglePos_ = 0.5f;
    else togglePos_ = 0.0f;
    uia_.notifyToggleChanged(UiaNodeId::autoStartToggle, prev, toUiaToggleState(nextState));
}

void App::recomputeLayout() {
    const float wDip = pxToDip(widthPx_, dpi_);
    const float hDip = pxToDip(heightPx_, dpi_);
    const bool hasLog = !diagnostics_.latestLog().empty();
    const bool showStartupLink = autoStartStatus_.needsStartupSettingsLink();
    const LockTargets displayTargets = (phase_ == Phase::ready) ? settings_.targets : activeTargets_;
    const bool hasBtNotice = bluetoothKeyboards_.hasNotice();
    layout_ = GlassLayout::compute(wDip, hDip, phase_, displayTargets, page_,
                                   showStartupLink, hasLog, settingsScroll_,
                                   hasBtNotice);
    settingsScroll_ = layout_.settingsScrollOffset;
    layoutValid_ = true;
    layoutPhase_ = phase_;
    layoutTargets_ = displayTargets;
    layoutPage_ = page_;
    layoutHasStartupLink_ = showStartupLink;
    layoutHasLog_ = hasLog;
    layoutHasBluetoothNotice_ = hasBtNotice;
    ++layoutRecomputeCount_;
    syncProxies();
}

void App::syncTimeProxy() {
    if (!proxyTime_) return;
    if (phase_ == Phase::locked) {
        wchar_t elapsed[64]{};
        swprintf_s(elapsed, L"Auto-unlocks in %d:%02d", seconds_ / 60, seconds_ % 60);
        SetWindowTextW(proxyTime_, elapsed);
    } else {
        SetWindowTextW(proxyTime_, L"");
    }
}

void App::syncProxies() {
    syncTimeProxy();
    if (phase_ == Phase::locked && activeTargets_.keyboard && bluetoothKeyboards_.hasNotice()) {
        const auto notice = bluetoothKeyboards_.notice();
        lastSyncedBtNoticeTitle_ = notice.title;
        lastSyncedBtNoticeReconnect_ = notice.reconnect;
    } else {
        lastSyncedBtNoticeTitle_.clear();
        lastSyncedBtNoticeReconnect_.clear();
    }
    if (proxyStatus_) {
        const auto st = currentStatusText();
        SetWindowTextW(proxyStatus_, st.c_str());
    }
    if (proxyAction_) {
        const auto act = currentPrimaryActionText();
        SetWindowTextW(proxyAction_, act.c_str());
        const bool visibleBtn = !layout_.primaryActionRect.empty();
        EnableWindow(proxyAction_, (visibleBtn && phase_ != Phase::draining) ? TRUE : FALSE);
        if (visibleBtn) {
            const RECT r = dipToPxRect(layout_.primaryActionRect, dpi_);
            MoveWindow(proxyAction_, r.left, r.top, std::max(1L, r.right - r.left),
                       std::max(1L, r.bottom - r.top), FALSE);
        } else {
            MoveWindow(proxyAction_, 0, 0, 1, 1, FALSE);
        }
    }
}

void App::cancelPendingVeilSettle() {
    if (window_) {
        KillTimer(window_, veilSettleTimerId);
    }
    pendingVeilSettle_ = {};
}

bool App::isVeilSettleActiveForCurrentSession() const {
    return pendingVeilSettle_.active
        && !destroying_
        && !pendingReveal_.active
        && phase_ == Phase::locked
        && showsVeil(activeTargets_)
        && pendingVeilSettle_.sessionId == sessionId_
        && pendingVeilSettle_.entryCloseSeq == closeGate_.cancelTokenSeq;
}

void App::stepPendingVeilSettle() {
    if (veilSettleStepInProgress_) return;
    ScopedBoolFlag settleGuard(veilSettleStepInProgress_);

    if (!pendingVeilSettle_.active) return;
    if (destroying_ || pendingReveal_.active
        || phase_ != Phase::locked || !showsVeil(activeTargets_)
        || !isVeilSettleActiveForCurrentSession()
        || !closeGate_.allowsShowFromWorker(lastAckedCancelToken_)
        || isSessionCancelPendingOrDelivered(pendingVeilSettle_.sessionId, pendingVeilSettle_.entryCloseSeq)) {
        cancelPendingVeilSettle();
        return;
    }

    const std::uint64_t expectedArmId = pendingVeilSettle_.armId;
    const std::uint32_t expectedSid = pendingVeilSettle_.sessionId;
    const std::uint32_t expectedCloseSeq = pendingVeilSettle_.entryCloseSeq;
    const auto stillOwnsSettle = [&]() -> bool {
        return pendingVeilSettle_.active
            && pendingVeilSettle_.armId == expectedArmId
            && !destroying_
            && !pendingReveal_.active
            && phase_ == Phase::locked
            && showsVeil(activeTargets_)
            && pendingVeilSettle_.sessionId == expectedSid
            && pendingVeilSettle_.entryCloseSeq == expectedCloseSeq
            && sessionId_ == expectedSid
            && closeGate_.cancelTokenSeq == expectedCloseSeq
            && closeGate_.allowsShowFromWorker(lastAckedCancelToken_)
            && !isSessionCancelPendingOrDelivered(expectedSid, expectedCloseSeq);
    };
    const auto cleanupStaleSettleIfSameArm = [&]() {
        if (pendingVeilSettle_.active
            && pendingVeilSettle_.armId == expectedArmId
            && pendingVeilSettle_.sessionId == expectedSid
            && pendingVeilSettle_.entryCloseSeq == expectedCloseSeq) {
            cancelPendingVeilSettle();
        }
    };
    const auto failHudLost = [&](const HudPlacementSnapshot& snap) {
        cancelPendingVeilSettle();
        const auto liveSnap = worker_.snapshot();
        if (liveSnap.phase == Phase::locked && liveSnap.sessionId == expectedSid) {
            logTerminalHudFailureOnce(expectedSid, expectedCloseSeq, phase_,
                                      HudPlacementSite::veilSettleHudLost, snap, 0, 0);
            postTerminalHudCancel(expectedSid, expectedCloseSeq,
                                  RenderFailureStage::hudDesktopPlacement);
        }
    };
    const auto failVeilPlacement = [&]() {
        cancelPendingVeilSettle();
        hideWindowNoActivate(veil_, false);
        const auto liveSnap = worker_.snapshot();
        if (liveSnap.phase == Phase::locked && liveSnap.sessionId == expectedSid) {
            postTerminalHudCancel(expectedSid, expectedCloseSeq,
                                  RenderFailureStage::veilPlacement);
        }
    };
    const auto failExpiredVeilSettle = [&]() {
        const HudPlacementSnapshot expiredHudSnap = sampleHudPlacementSnapshot(
            window_, false, false, /*includeDesktopGuid=*/false, /*skipComWhenWin32Unhealthy=*/true);
        if (!stillOwnsSettle()) {
            cleanupStaleSettleIfSameArm();
            return;
        }
        if (!expiredHudSnap.isHudActiveAndTopmost()) {
            failHudLost(expiredHudSnap);
        } else {
            failVeilPlacement();
        }
    };

    const HudPlacementSnapshot hudSnap = sampleHudPlacementSnapshot(
        window_, false, false, /*includeDesktopGuid=*/true, /*skipComWhenWin32Unhealthy=*/true);
    if (!stillOwnsSettle()) {
        cleanupStaleSettleIfSameArm();
        return;
    }
    if (!hudSnap.isHudActiveAndTopmost()) {
        failHudLost(hudSnap);
        return;
    }

    VeilObservation obs{};
    const GUID hudDesk = hudSnap.actualDesktopGuid;
    obs.hudVisibleOnActiveDesktop = hudSnap.isActiveOnDesktop();
    obs.hudTopmost = hudSnap.topmost;
    obs.hasHudDesktopGuid = hudSnap.hasActualDesktopGuid;

    if (veil_) {
        obs.visible = IsWindowVisible(veil_) != FALSE;
        obs.iconic = IsIconic(veil_) != FALSE;
        obs.cloaked = (options_.testHooks && options_.testForceVeilSettleTimeout)
            ? true
            : isHwndCloaked(veil_);
        obs.isToolWindow = isHwndToolWindow(veil_);
        obs.topmost = isHwndTopmost(veil_);
        obs.directlyBelowHud = (window_ != nullptr && GetWindow(window_, GW_HWNDNEXT) == veil_);
        obs.presence = queryVirtualDesktopPresence(veil_);
        obs.hasActualDesktopGuid = queryHwndVirtualDesktopId(veil_, obs.actualDesktopGuid);
    }

    if (!stillOwnsSettle()) {
        cleanupStaleSettleIfSameArm();
        return;
    }

    const ULONGLONG now = GetTickCount64();
    if (pendingVeilSettle_.deadlineTick > 0 && now >= pendingVeilSettle_.deadlineTick) {
        obs.elapsedMs = kVeilSettleDeadlineMs;
    } else if (now >= pendingVeilSettle_.startTick) {
        obs.elapsedMs = static_cast<DWORD>(
            std::min<ULONGLONG>(now - pendingVeilSettle_.startTick, kVeilSettleDeadlineMs));
    }
    if (pendingVeilSettle_.moveRequestedTick > 0 && now >= pendingVeilSettle_.moveRequestedTick) {
        obs.moveElapsedMs = static_cast<DWORD>(
            std::min<ULONGLONG>(now - pendingVeilSettle_.moveRequestedTick, kVeilSettleDeadlineMs));
    }

    const VeilSettleAction action = evaluateVeilSettleStep(obs, pendingVeilSettle_.progress);
    switch (action) {
    case VeilSettleAction::settled:
        cancelPendingVeilSettle();
        return;

    case VeilSettleAction::failHudLost:
        failHudLost(hudSnap);
        return;

    case VeilSettleAction::failDeadline:
        failVeilPlacement();
        return;

    case VeilSettleAction::recoverMove: {
        pendingVeilSettle_.progress.attemptedMove = true;
        HRESULT hr = E_FAIL;
        const bool moved = veil_ != nullptr && moveHwndToVirtualDesktopId(veil_, hudDesk, &hr);
        if (!stillOwnsSettle()) {
            cleanupStaleSettleIfSameArm();
            return;
        }
        if (veil_) {
            const RECT targetRect = virtualScreenRect();
            SetWindowPos(veil_, window_,
                         static_cast<int>(targetRect.left),
                         static_cast<int>(targetRect.top),
                         static_cast<int>(targetRect.right - targetRect.left),
                         static_cast<int>(targetRect.bottom - targetRect.top),
                         SWP_NOACTIVATE | SWP_SHOWWINDOW);
            veilBoundsApplied_ = true;
            ++veilSetWindowPosCount_;
            InvalidateRect(veil_, nullptr, FALSE);
        }
        if (!stillOwnsSettle()) {
            cleanupStaleSettleIfSameArm();
            return;
        }
        const ULONGLONG postMoveNow = GetTickCount64();
        if (pendingVeilSettle_.deadlineTick > 0 && postMoveNow >= pendingVeilSettle_.deadlineTick) {
            failExpiredVeilSettle();
            return;
        }
        pendingVeilSettle_.progress.moveCallFailed = !moved || FAILED(hr);
        pendingVeilSettle_.progress.hasMoveTargetGuid = moved && SUCCEEDED(hr);
        if (pendingVeilSettle_.progress.hasMoveTargetGuid) {
            pendingVeilSettle_.progress.moveTargetGuid = hudDesk;
        }
        pendingVeilSettle_.moveRequestedTick = postMoveNow;
        return;
    }

    case VeilSettleAction::recoverRecreate: {
        pendingVeilSettle_.progress.recreated = true;
        pendingVeilSettle_.progress.hasMoveTargetGuid = false;
        pendingVeilSettle_.progress.moveTargetGuid = {};
        recreateVeilWindow();
        if (!stillOwnsSettle()) {
            cleanupStaleSettleIfSameArm();
            return;
        }
        if (veil_) {
            const RECT targetRect = virtualScreenRect();
            SetWindowPos(veil_, window_,
                         static_cast<int>(targetRect.left),
                         static_cast<int>(targetRect.top),
                         static_cast<int>(targetRect.right - targetRect.left),
                         static_cast<int>(targetRect.bottom - targetRect.top),
                         SWP_NOACTIVATE | SWP_SHOWWINDOW);
            veilBoundsApplied_ = true;
            ++veilSetWindowPosCount_;
            InvalidateRect(veil_, nullptr, FALSE);
        }
        if (!stillOwnsSettle()) {
            cleanupStaleSettleIfSameArm();
            return;
        }
        if (pendingVeilSettle_.deadlineTick > 0 && GetTickCount64() >= pendingVeilSettle_.deadlineTick) {
            failExpiredVeilSettle();
            return;
        }
        return;
    }

    case VeilSettleAction::wait:
    default:
        return;
    }
}

void App::syncVeil(bool hudAlreadyVerified) {
    if (!veil_ && !destroying_) {
        createVeilWindow();
    }
    if (!veil_) return;

    const std::uint32_t entrySid = sessionId_;
    const std::uint32_t entryCloseSeq = closeGate_.cancelTokenSeq;
    const std::uint64_t entryGen = activeRevealGeneration_;

    const bool baseWantVeil = (!destroying_
                               && phase_ == Phase::locked
                               && entrySid != 0
                               && showsVeil(activeTargets_)
                               && !pendingReveal_.active
                               && closeGate_.allowsShowFromWorker(lastAckedCancelToken_)
                               && !isSessionCancelPendingOrDelivered(entrySid, entryCloseSeq));
    bool hudHealthy = false;
    if (baseWantVeil) {
        hudHealthy = hudAlreadyVerified
            ? true
            : captureHudPlacementSnapshot(
                  window_, /*includeDesktopGuid=*/false, /*skipComWhenWin32Unhealthy=*/true)
                  .isHudActiveAndTopmost();
    }

    const auto stillOwnsSync = [&]() -> bool {
        return !destroying_
            && veil_ != nullptr
            && phase_ == Phase::locked
            && showsVeil(activeTargets_)
            && sessionId_ == entrySid
            && closeGate_.cancelTokenSeq == entryCloseSeq
            && closeGate_.allowsShowFromWorker(lastAckedCancelToken_)
            && activeRevealGeneration_ == entryGen
            && !pendingReveal_.active
            && !isSessionCancelPendingOrDelivered(entrySid, entryCloseSeq);
    };

    if (!baseWantVeil || !hudHealthy || !stillOwnsSync()) {
        cancelPendingVeilSettle();
        if (veil_ && IsWindowVisible(veil_) && !isSessionCancelPendingOrDelivered(entrySid, entryCloseSeq)) {
            hideWindowNoActivate(veil_, false);
        }
        return;
    }

    if (isVeilSettleActiveForCurrentSession()) {
        return;
    }
    if (pendingVeilSettle_.active) {
        cancelPendingVeilSettle();
    }

    const RECT targetRect = virtualScreenRect();
    const int vx = static_cast<int>(targetRect.left);
    const int vy = static_cast<int>(targetRect.top);
    const int vw = static_cast<int>(targetRect.right - targetRect.left);
    const int vh = static_cast<int>(targetRect.bottom - targetRect.top);

    const bool wasVisible = IsWindowVisible(veil_) != FALSE;
    RECT currentRect{};
    const bool haveRect = GetWindowRect(veil_, &currentRect) != FALSE;
    const bool geometryChanged = !veilBoundsApplied_ || !haveRect || !EqualRect(&currentRect, &targetRect);
    const bool alreadySettled = wasVisible && !geometryChanged && isVeilVisibleOnActiveDesktop(veil_, true);
    if (!stillOwnsSync() || isVeilSettleActiveForCurrentSession()) {
        return;
    }
    if (alreadySettled) {
        return;
    }

    UINT flags = SWP_NOACTIVATE;
    if (!wasVisible) flags |= SWP_SHOWWINDOW;
    if (!geometryChanged) flags |= SWP_NOMOVE | SWP_NOSIZE;
    SetWindowPos(veil_, window_, vx, vy, vw, vh, flags);
    veilBoundsApplied_ = true;
    ++veilSetWindowPosCount_;
    if (!wasVisible || geometryChanged) {
        InvalidateRect(veil_, nullptr, FALSE);
    }
    if (!stillOwnsSync()) {
        if (phase_ != Phase::locked && veil_ && IsWindowVisible(veil_)) {
            hideWindowNoActivate(veil_, false);
        }
        return;
    }
    if (isVeilSettleActiveForCurrentSession()) {
        return;
    }

    if (isVeilVisibleOnActiveDesktop(veil_, true)) {
        return;
    }

    if (!stillOwnsSync() || pendingVeilSettle_.active) {
        return;
    }

    const std::uint64_t armedId = ++veilSettleArmSeq_;
    const ULONGLONG now = GetTickCount64();
    pendingVeilSettle_ = {};
    pendingVeilSettle_.active = true;
    pendingVeilSettle_.armId = armedId;
    pendingVeilSettle_.sessionId = entrySid;
    pendingVeilSettle_.entryCloseSeq = entryCloseSeq;
    pendingVeilSettle_.startTick = now;
    pendingVeilSettle_.deadlineTick = now + kVeilSettleDeadlineMs;
    pendingVeilSettle_.earliestStepTick = now + kVirtualDesktopRevealPollIntervalMs;

    stepPendingVeilSettle();
    if (pendingVeilSettle_.active && pendingVeilSettle_.armId == armedId
        && window_ && !destroying_ && !isSessionCancelPendingOrDelivered(entrySid, entryCloseSeq)) {
        const bool expired = (pendingVeilSettle_.deadlineTick > 0
                              && GetTickCount64() >= pendingVeilSettle_.deadlineTick);
        if (expired
            || SetTimer(window_, veilSettleTimerId, kVirtualDesktopRevealPollIntervalMs, nullptr) == 0) {
            const std::uint32_t sid = pendingVeilSettle_.sessionId;
            const std::uint32_t cSeq = pendingVeilSettle_.entryCloseSeq;
            if (expired) {
                const HudPlacementSnapshot expiredHudSnap = sampleHudPlacementSnapshot(
                    window_, false, false, /*includeDesktopGuid=*/false, /*skipComWhenWin32Unhealthy=*/true);
                if (pendingVeilSettle_.active && pendingVeilSettle_.armId == armedId && stillOwnsSync()) {
                    cancelPendingVeilSettle();
                    const auto liveSnap = worker_.snapshot();
                    if (liveSnap.phase == Phase::locked && liveSnap.sessionId == sid) {
                        if (!expiredHudSnap.isHudActiveAndTopmost()) {
                            logTerminalHudFailureOnce(sid, cSeq, phase_,
                                                      HudPlacementSite::veilSettleHudLost, expiredHudSnap, 0, 0);
                            postTerminalHudCancel(sid, cSeq, RenderFailureStage::hudDesktopPlacement);
                        } else {
                            hideWindowNoActivate(veil_, false);
                            postTerminalHudCancel(sid, cSeq, RenderFailureStage::veilPlacement);
                        }
                    }
                }
            } else {
                cancelPendingVeilSettle();
                hideWindowNoActivate(veil_, false);
                const auto liveSnap = worker_.snapshot();
                if (liveSnap.phase == Phase::locked && liveSnap.sessionId == sid) {
                    postTerminalHudCancel(sid, cSeq, RenderFailureStage::veilPlacement);
                }
            }
        }
    }
}

void App::syncAnimationTimer() {
    if (!window_) return;
    const bool visible = IsWindowVisible(window_) != FALSE;
    const bool allowed = closeGate_.allowsShowFromWorker(lastAckedCancelToken_);
    const float targetToggle = (autoStartStatus_.visualState() == AutoStartVisualState::on) ? 1.0f
                             : (autoStartStatus_.visualState() == AutoStartVisualState::indeterminate ? 0.5f : 0.0f);
    const bool toggleAnimating = !reducedMotion_ && page_ == AppPage::settings
                              && std::fabs(togglePos_ - targetToggle) > 0.01f;
    const bool lockedAnimating = !reducedMotion_ && (phase_ == Phase::locked || phase_ == Phase::preparing);
    const bool hasPendingBackdrop = visible && isRendererReady() && renderer_.hasPendingHostBackdropEffect();
    const bool pendingBackdropRecheck =
        pendingBackdropPollBudget_.shouldPoll(hasPendingBackdrop, GetTickCount64());
    const bool needTimer = visible && allowed && !pendingReveal_.active
                        && (lockedAnimating || toggleAnimating || pendingBackdropRecheck);

    if (needTimer && !animTimerRunning_) {
        lastAnimTick_ = GetTickCount64();
        SetTimer(window_, animTimerId, 33, nullptr);
        animTimerRunning_ = true;
    } else if (!needTimer && animTimerRunning_) {
        KillTimer(window_, animTimerId);
        animTimerRunning_ = false;
    }
}

void App::scheduleBluetoothNotice() {
    KillTimer(window_, bluetoothNoticeTimerId);
    const auto deadline = bluetoothKeyboards_.nextNoticeDeadline();
    if (!deadline) return;
    const auto delay = std::chrono::ceil<std::chrono::milliseconds>(*deadline - BluetoothKeyboards::Clock::now());
    SetTimer(window_, bluetoothNoticeTimerId,
             static_cast<UINT>(std::max(std::chrono::milliseconds(1), delay).count()), nullptr);
}

void App::clampWindowToMonitor(HMONITOR monitor, const RECT* suggestedPx, bool center) {
    if (!window_) return;
    MONITORINFO mi{sizeof(mi)};
    if (!monitor || !GetMonitorInfoW(monitor, &mi)) {
        monitor = MonitorFromWindow(window_, MONITOR_DEFAULTTOPRIMARY);
        if (!GetMonitorInfoW(monitor, &mi)) return;
    }

    const auto targetRectForDpi = [&](int targetDpi) {
        RECT cur{};
        const RECT* reference = suggestedPx;
        if (!center && !reference) {
            GetWindowRect(window_, &cur);
            reference = &cur;
        }
        return computeMonitorTargetRect(mi.rcWork, targetDpi, reference, center);
    };

    const int initialDpi = dpi_;
    RECT target = targetRectForDpi(dpi_);
    RECT current{};
    GetWindowRect(window_, &current);
    const int newW = static_cast<int>(target.right - target.left);
    const int newH = static_cast<int>(target.bottom - target.top);
    if (!EqualRect(&current, &target)) {
        SetWindowPos(window_, nullptr, target.left, target.top, newW, newH,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }

    // Moving a hidden window across monitors with different DPIs may not deliver WM_DPICHANGED;
    // moving a visible window can deliver WM_DPICHANGED synchronously (updating dpi_ and placing
    // at Windows' non-centered suggested rect). Sync DPI and re-apply the target rect if DPI changed.
    const int postMoveDpi = static_cast<int>(GetDpiForWindow(window_));
    const bool postMoveDpiChanged = shouldRecomputeForPostMoveDpi(dpi_, postMoveDpi);
    if (postMoveDpiChanged) {
        dpi_ = postMoveDpi;
        pendingBackdropPollBudget_.reset();
        loadIconsForDpi(dpi_);
        SendMessageW(window_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(iconBig_));
        SendMessageW(window_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(iconSmall_));
        updateTray();
    }
    if (postMoveDpiChanged || (center && dpi_ != initialDpi)) {
        target = targetRectForDpi(dpi_);
        GetWindowRect(window_, &current);
        if (!EqualRect(&current, &target)) {
            SetWindowPos(window_, nullptr, target.left, target.top,
                         static_cast<int>(target.right - target.left),
                         static_cast<int>(target.bottom - target.top),
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }

    RECT actual{};
    if (GetClientRect(window_, &actual) && actual.right > actual.left && actual.bottom > actual.top) {
        widthPx_ = static_cast<int>(actual.right - actual.left);
        heightPx_ = static_cast<int>(actual.bottom - actual.top);
    } else {
        widthPx_ = std::max<int>(kMinimumWindowExtentPx, static_cast<int>(target.right - target.left));
        heightPx_ = std::max<int>(kMinimumWindowExtentPx, static_cast<int>(target.bottom - target.top));
    }
    if (isRendererReady()) {
        if (!renderer_.resize(widthPx_, heightPx_, dpi_) && IsWindowVisible(window_)) {
            InvalidateRect(window_, nullptr, FALSE);
        }
    }
    recomputeLayout();
}

bool App::isRendererReady() const {
    return rendererState_ == RendererState::ready && !destroying_;
}

bool App::ensureRendererInitialized() {
    if (destroying_ || !window_) return false;
    if (rendererState_ == RendererState::ready) return true;
    if (rendererState_ == RendererState::initializing) return false;

    rendererState_ = RendererState::initializing;
    reentrantPaintDuringInit_ = false;
    renderer_.setBackdropFrameNotificationMessage(backdropFrameMessage);
    const bool ok = renderer_.initialize(window_, widthPx_, heightPx_, dpi_);
    if (!ok || destroying_) {
        renderer_.shutdown();
        rendererState_ = RendererState::uninitialized;
        reentrantPaintDuringInit_ = false;
        if (deferredFinishReveal_.has_value()) {
            const PendingReveal deferredReq = *std::exchange(deferredFinishReveal_, std::nullopt);
            if (!destroying_) {
                failReveal(deferredReq, RenderFailureStage::frameRender);
            }
        }
        return false;
    }

    rendererState_ = RendererState::ready;
    if (options_.testHooks) {
        if (options_.testDisableBackdropCapture) {
            renderer_.setBackdropCaptureDisabledForTest(true);
        }
        if (options_.testFailPutBrushCount > 0) {
            renderer_.setSimulateHostBackdropPutBrushFailureCountForTest(options_.testFailPutBrushCount);
        }
    }
    // Sync geometry in case WM_SIZE or WM_DPICHANGED arrived reentrantly during initialize().
    renderer_.resize(widthPx_, heightPx_, dpi_);
    if (std::exchange(reentrantPaintDuringInit_, false) && IsWindowVisible(window_)) {
        InvalidateRect(window_, nullptr, FALSE);
    }
    return true;
}

IVirtualDesktopManager* App::ensureVirtualDesktopManager() const {
    if (destroying_) return nullptr;
    if (!virtualDesktopManager_) {
        if (FAILED(CoCreateInstance(CLSID_VirtualDesktopManager, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(virtualDesktopManager_.put())))) {
            virtualDesktopManager_.reset();
        }
    }
    return virtualDesktopManager_.get();
}

void App::releaseVirtualDesktopManager() const {
    virtualDesktopManager_.reset();
}

HMONITOR App::preferredActiveMonitor(bool preferForeground) const {
    if (preferForeground) {
        HWND fg = GetForegroundWindow();
        if (fg && fg != window_ && IsWindowVisible(fg) && !IsIconic(fg) && !isDesktopShellWindow(fg)) {
            if (!isHwndCloaked(fg)) {
                if (HMONITOR fgMon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST)) {
                    return fgMon;
                }
            }
        }
    }
    POINT pt{};
    GetCursorPos(&pt);
    return MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
}

bool App::readRegistryVirtualDesktopId(GUID& out) const {
    if (options_.testOverrideDesktopId) {
        out = *options_.testOverrideDesktopId;
        return !isNullGuid(out);
    }
    BYTE buf[sizeof(GUID)]{};
    DWORD bytes = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     virtualDesktopsRegPath,
                     currentVirtualDesktopRegValue,
                     RRF_RT_REG_BINARY, nullptr, buf, &bytes) == ERROR_SUCCESS
        && bytes == sizeof(GUID)) {
        std::memcpy(&out, buf, sizeof(GUID));
        return !isNullGuid(out);
    }
    return false;
}

bool App::queryHwndCloaked(HWND hwnd, DWORD* outCloaked) const {
    if (!hwnd) {
        if (outCloaked) *outCloaked = kDwmCloakQueryFailedSentinel;
        return true;
    }
    DWORD cloaked = 0;
    const HRESULT hr = DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    if (FAILED(hr)) {
        if (outCloaked) *outCloaked = kDwmCloakQueryFailedSentinel;
        return true;
    }
    if (outCloaked) *outCloaked = cloaked;
    return cloaked != 0;
}

bool App::isHwndCloaked(HWND hwnd) const {
    return queryHwndCloaked(hwnd, nullptr);
}

VirtualDesktopPresence App::queryVirtualDesktopPresenceWithHr(HWND hwnd, HRESULT* outHr) const {
    if (!hwnd || destroying_) {
        if (outHr) *outHr = !hwnd ? E_INVALIDARG : E_ABORT;
        return VirtualDesktopPresence::comError;
    }
    HRESULT lastHr = E_NOINTERFACE;
    for (int attempt = 0; attempt < kVirtualDesktopComRetryCount; ++attempt) {
        IVirtualDesktopManager* vdm = ensureVirtualDesktopManager();
        if (!vdm) {
            if (outHr) *outHr = E_NOINTERFACE;
            return VirtualDesktopPresence::comError;
        }
        BOOL onCurrent = FALSE;
        const HRESULT hr = vdm->IsWindowOnCurrentVirtualDesktop(hwnd, &onCurrent);
        lastHr = hr;
        if (outHr) *outHr = hr;
        const VirtualDesktopPresence presence = classifyVirtualDesktopQuery(hr, onCurrent);
        if (presence != VirtualDesktopPresence::comError) {
            return presence;
        }
        releaseVirtualDesktopManager();
    }
    if (outHr) *outHr = lastHr;
    return VirtualDesktopPresence::comError;
}

VirtualDesktopPresence App::queryVirtualDesktopPresence(HWND hwnd) const {
    return queryVirtualDesktopPresenceWithHr(hwnd, nullptr);
}

bool App::queryHwndVirtualDesktopId(HWND hwnd, GUID& out) const {
    if (!hwnd || destroying_) return false;
    for (int attempt = 0; attempt < kVirtualDesktopComRetryCount; ++attempt) {
        IVirtualDesktopManager* vdm = ensureVirtualDesktopManager();
        if (!vdm) return false;
        GUID desktopId{};
        const HRESULT hr = vdm->GetWindowDesktopId(hwnd, &desktopId);
        if (SUCCEEDED(hr)) {
            if (isNullGuid(desktopId)) return false;
            out = desktopId;
            return true;
        }
        if (hr == TYPE_E_ELEMENTNOTFOUND) {
            return false;
        }
        releaseVirtualDesktopManager();
    }
    return false;
}

bool App::moveHwndToVirtualDesktopId(HWND hwnd, const GUID& desktopId, HRESULT* outHr) const {
    if (outHr) *outHr = E_INVALIDARG;
    if (!hwnd || destroying_ || isNullGuid(desktopId)) return false;
    HRESULT lastHr = E_FAIL;
    for (int attempt = 0; attempt < kVirtualDesktopComRetryCount; ++attempt) {
        IVirtualDesktopManager* vdm = ensureVirtualDesktopManager();
        if (!vdm) {
            if (outHr) *outHr = E_NOINTERFACE;
            return false;
        }
        const HRESULT hr = vdm->MoveWindowToDesktop(hwnd, desktopId);
        lastHr = hr;
        if (outHr) *outHr = hr;
        if (SUCCEEDED(hr)) {
            return true;
        }
        if (hr == TYPE_E_ELEMENTNOTFOUND) {
            return false;
        }
        releaseVirtualDesktopManager();
    }
    if (outHr) *outHr = lastHr;
    return false;
}

bool App::isHwndTopmost(HWND hwnd) const {
    return hwnd != nullptr && (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
}

bool App::isHwndToolWindow(HWND hwnd) const {
    return hwnd != nullptr && (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) != 0;
}

bool App::isHwndVisibleOnActiveDesktop(HWND hwnd) const {
    return !destroying_ && hwnd != nullptr
        && isMainWindowActiveOnDesktop(
            IsWindowVisible(hwnd) != FALSE,
            IsIconic(hwnd) != FALSE,
            isHwndCloaked(hwnd),
            queryVirtualDesktopPresence(hwnd));
}

bool App::isVeilVisibleOnActiveDesktop(HWND veil, bool hudAlreadyVerified) const {
    if (destroying_ || !veil || veil != veil_ || !hudAlreadyVerified) return false;
    if (options_.testHooks && options_.testForceVeilSettleTimeout) return false;
    return isToolWindowActiveOnDesktop(
        IsWindowVisible(veil) != FALSE,
        IsIconic(veil) != FALSE,
        isHwndCloaked(veil),
        isHwndToolWindow(veil),
        hudAlreadyVerified,
        isHwndTopmost(veil),
        GetWindow(window_, GW_HWNDNEXT) == veil,
        queryVirtualDesktopPresence(veil));
}

bool App::captureWin32HudPlacementFields(HWND hwnd, HudPlacementSnapshot& snap) const {
    if (!hwnd || destroying_) {
        snap.cloaked = true;
        snap.cloakedValue = kDwmCloakQueryFailedSentinel;
        snap.presence = VirtualDesktopPresence::comError;
        snap.vdmHr = !hwnd ? E_INVALIDARG : E_ABORT;
        return false;
    }
    snap.visible = IsWindowVisible(hwnd) != FALSE;
    snap.iconic = IsIconic(hwnd) != FALSE;
    snap.topmost = isHwndTopmost(hwnd);
    snap.cloaked = queryHwndCloaked(hwnd, &snap.cloakedValue);
    return true;
}

App::HudPlacementSnapshot App::captureHudPlacementSnapshot(HWND hwnd,
                                                           bool includeDesktopGuid,
                                                           bool skipComWhenWin32Unhealthy) const {
    HudPlacementSnapshot snap{};
    if (!captureWin32HudPlacementFields(hwnd, snap)) {
        return snap;
    }
    if (skipComWhenWin32Unhealthy && (!snap.visible || snap.iconic || snap.cloaked || !snap.topmost)) {
        snap.vdmQuerySkipped = true;
        return snap;
    }
    snap.presence = queryVirtualDesktopPresenceWithHr(hwnd, &snap.vdmHr);
    const bool shouldQueryGuid = includeDesktopGuid
        && (skipComWhenWin32Unhealthy
            ? snap.isHudActiveAndTopmost()
            : (snap.presence == VirtualDesktopPresence::onCurrent
               || snap.presence == VirtualDesktopPresence::onOtherDesktop));
    if (shouldQueryGuid) {
        snap.hasActualDesktopGuid = queryHwndVirtualDesktopId(hwnd, snap.actualDesktopGuid);
    }
    return snap;
}

App::HudPlacementSnapshot App::sampleHudPlacementSnapshot(HWND hwnd,
                                                          bool allowTestPostRenderCloak,
                                                          bool allowTestLoseHudOnFirstLock,
                                                          bool includeDesktopGuid,
                                                          bool skipComWhenWin32Unhealthy) {
    if (hwnd == window_ && phase_ == Phase::locked) {
        ++lockedPlacementSampleCount_;
    }
    HudPlacementSnapshot snap{};
    if (!captureWin32HudPlacementFields(hwnd, snap)) {
        return snap;
    }
    if (allowTestLoseHudOnFirstLock && options_.testHooks && options_.testLoseHudOnFirstLock
        && !testLostHudOnFirstLockOnce_ && phase_ == Phase::locked) {
        testLostHudOnFirstLockOnce_ = true;
        snap.topmost = false;
    }
    if (skipComWhenWin32Unhealthy && (!snap.visible || snap.iconic || snap.cloaked || !snap.topmost)) {
        snap.vdmQuerySkipped = true;
        return snap;
    }
    snap.presence = queryVirtualDesktopPresenceWithHr(hwnd, &snap.vdmHr);
    if (allowTestPostRenderCloak && options_.testHooks && options_.testCloakPostRenderOnce
        && !testCloakedPostRenderOnce_ && phase_ == Phase::preparing) {
        testCloakedPostRenderOnce_ = true;
        snap.cloaked = true;
        snap.cloakedValue = DWM_CLOAKED_SHELL;
    }
    const bool shouldQueryGuid = includeDesktopGuid
        && (skipComWhenWin32Unhealthy
            ? snap.isHudActiveAndTopmost()
            : (snap.presence == VirtualDesktopPresence::onCurrent
               || snap.presence == VirtualDesktopPresence::onOtherDesktop));
    if (shouldQueryGuid) {
        snap.hasActualDesktopGuid = queryHwndVirtualDesktopId(hwnd, snap.actualDesktopGuid);
    }
    return snap;
}

DesktopGuidProofStatus App::classifyGuidProofStatus(bool preHasGuid,
                                                    const GUID& preGuid,
                                                    bool postHasGuid,
                                                    const GUID& postGuid) noexcept {
    if (!preHasGuid || !postHasGuid || isNullGuid(preGuid) || isNullGuid(postGuid)) {
        return DesktopGuidProofStatus::missing;
    }
    if (!guidsEqual(preGuid, postGuid)) {
        return DesktopGuidProofStatus::mismatched;
    }
    return DesktopGuidProofStatus::valid;
}

DesktopGuidProofStatus App::classifySingleGuidProofStatus(const HudPlacementSnapshot& snap,
                                                          const RevealProgress* prog) noexcept {
    if (!snap.hasActualDesktopGuid || isNullGuid(snap.actualDesktopGuid)) {
        return DesktopGuidProofStatus::missing;
    }
    if (prog && prog->hasMoveTargetGuid
        && !guidsEqual(snap.actualDesktopGuid, prog->moveTargetGuid)) {
        return DesktopGuidProofStatus::mismatched;
    }
    return DesktopGuidProofStatus::valid;
}

void App::logHudPlacementDiagnostic(std::uint32_t sid,
                                    Phase phase,
                                    HudPlacementOutcome outcome,
                                    HudPlacementSite site,
                                    const HudPlacementSnapshot& snap,
                                    DWORD revealElapsedMs,
                                    int recoveryAttempt,
                                    DesktopGuidProofStatus guidProof) {
    if (sid == 0) return;
    HudPlacementDiagnostic diag{};
    diag.outcome = outcome;
    diag.site = site;
    diag.visible = snap.visible;
    diag.iconic = snap.iconic;
    diag.cloaked = snap.cloaked;
    diag.cloakedValue = snap.cloakedValue;
    diag.presence = snap.presence;
    diag.vdmHr = snap.vdmHr;
    diag.vdmQuerySkipped = snap.vdmQuerySkipped;
    diag.topmost = snap.topmost;
    diag.guidProof = guidProof;
    diag.revealElapsedMs = revealElapsedMs;
    diag.recoveryAttempt = recoveryAttempt;
    diagnostics_.hudPlacementDiagnostic(sid, phase, diag);
}

void App::logTerminalHudFailureOnce(std::uint32_t sid,
                                    std::uint32_t closeSeq,
                                    Phase phase,
                                    HudPlacementSite site,
                                    const HudPlacementSnapshot& snap,
                                    DWORD revealElapsedMs,
                                    int recoveryAttempt,
                                    DesktopGuidProofStatus guidProof) {
    if (sid == 0) return;
    if (terminalDiagLoggedSessionId_ == sid && terminalDiagLoggedCloseSeq_ == closeSeq) {
        return;
    }
    terminalDiagLoggedSessionId_ = sid;
    terminalDiagLoggedCloseSeq_ = closeSeq;
    logHudPlacementDiagnostic(sid, phase, HudPlacementOutcome::failed, site, snap,
                              revealElapsedMs, recoveryAttempt, guidProof);
}

bool App::isHudRevealOwnedForSession(std::uint32_t sid, std::uint32_t closeSeq) const {
    if (sid == 0) return false;
    const auto matchesHudOwner = [&](bool active,
                                     std::uint64_t generation,
                                     WindowRevealMode mode,
                                     std::uint32_t expectedSid,
                                     std::uint32_t entryCloseSeq) {
        return active
            && generation == activeRevealGeneration_
            && mode == WindowRevealMode::hudTopmostNoActivate
            && expectedSid == sid
            && entryCloseSeq == closeSeq;
    };
    if (matchesHudOwner(activeShow_.active, activeShow_.generation, activeShow_.revealMode,
                        activeShow_.expectedSessionId, activeShow_.entryCloseSeq)) {
        return true;
    }
    if (matchesHudOwner(pendingReveal_.active, pendingReveal_.generation, pendingReveal_.revealMode,
                        pendingReveal_.expectedSessionId, pendingReveal_.entryCloseSeq)) {
        return true;
    }
    if (deferredFinishReveal_.has_value()
        && matchesHudOwner(true, deferredFinishReveal_->generation, deferredFinishReveal_->revealMode,
                           deferredFinishReveal_->expectedSessionId, deferredFinishReveal_->entryCloseSeq)) {
        return true;
    }
    if (matchesHudOwner(activeFinish_.active, activeFinish_.generation, activeFinish_.revealMode,
                        activeFinish_.expectedSessionId, activeFinish_.entryCloseSeq)) {
        return true;
    }
    return false;
}

bool App::hasOutstandingPostedConfirm(std::uint32_t sid, std::uint32_t closeSeq) const {
    return sid != 0
        && postedConfirmSessionId_ == sid
        && postedConfirmCloseSeq_ == closeSeq
        && postedConfirmVerifySeq_ != 0;
}

void App::clearPostedConfirm() {
    postedConfirmSessionId_ = 0;
    postedConfirmCloseSeq_ = 0;
    postedConfirmVerifySeq_ = 0;
}

bool App::isSessionCancelDelivered(std::uint32_t sid, std::uint32_t closeSeq) const {
    return sid != 0
        && terminalCancelDeliveredSessionId_ == sid
        && terminalCancelDeliveredCloseSeq_ == closeSeq;
}

bool App::isSessionCancelRetryPending(std::uint32_t sid, std::uint32_t closeSeq) const {
    return pendingCancelRetry_.matchesHudSession(sid, closeSeq);
}

bool App::isSessionCancelPendingOrDelivered(std::uint32_t sid, std::uint32_t closeSeq) const {
    return isSessionCancelDelivered(sid, closeSeq) || isSessionCancelRetryPending(sid, closeSeq);
}

bool App::postWorkerCancelSession(std::uint32_t sid, Issue issue, RenderFailureStage stage) {
    if (options_.testHooks && testFailHudCancelPostsRemaining_ > 0) {
        --testFailHudCancelPostsRemaining_;
        return false;
    }
    return worker_.cancelSession(sid, issue, stage);
}

bool App::postWorkerCancel(Issue issue, std::uint32_t closeToken) {
    if (options_.testHooks && testFailCloseCancelPostsRemaining_ > 0) {
        --testFailCloseCancelPostsRemaining_;
        return false;
    }
    return worker_.cancel(issue, closeToken);
}

void App::clearPendingCancelRetry() {
    if (window_) {
        KillTimer(window_, cancelRetryTimerId);
    }
    pendingCancelRetry_.clear();
}

void App::retryPendingTerminalCancel() {
    if (!pendingCancelRetry_.active()) {
        if (window_) {
            KillTimer(window_, cancelRetryTimerId);
        }
        return;
    }
    if (pendingCancelRetry_.kind == PendingCancelKind::closeAll) {
        if (destroying_) {
            clearPendingCancelRetry();
            return;
        }
        const auto liveSnap = worker_.snapshot();
        if (liveSnap.ackedCancelToken >= pendingCancelRetry_.closeToken
            && (liveSnap.phase == Phase::ready || liveSnap.phase == Phase::draining)) {
            clearPendingCancelRetry();
            return;
        }
        if (postWorkerCancel(pendingCancelRetry_.issue, pendingCancelRetry_.closeToken)) {
            clearPendingCancelRetry();
        } else if (window_ && !destroying_) {
            SetTimer(window_, cancelRetryTimerId, kVirtualDesktopRevealPollIntervalMs, nullptr);
        }
        return;
    }
    const std::uint32_t sid = pendingCancelRetry_.sessionId;
    const std::uint32_t closeSeq = pendingCancelRetry_.closeSeq;
    const RenderFailureStage stage = pendingCancelRetry_.stage;
    const bool uiSessionMatches = !destroying_
        && (phase_ == Phase::preparing || phase_ == Phase::locked)
        && sessionId_ == sid
        && closeGate_.cancelTokenSeq == closeSeq
        && closeGate_.allowsShowFromWorker(lastAckedCancelToken_);
    if (!uiSessionMatches) {
        clearPendingCancelRetry();
        return;
    }
    const auto liveSnap = worker_.snapshot();
    const bool workerSessionMatches =
        (liveSnap.phase == Phase::preparing || liveSnap.phase == Phase::locked)
        && liveSnap.sessionId == sid
        && closeGate_.allowsShowFromWorker(liveSnap.ackedCancelToken);
    if (!workerSessionMatches) {
        clearPendingCancelRetry();
        return;
    }
    if (postWorkerCancelSession(sid, Issue::renderFailed, stage)) {
        terminalCancelDeliveredSessionId_ = sid;
        terminalCancelDeliveredCloseSeq_ = closeSeq;
        clearPendingCancelRetry();
    } else if (window_ && !destroying_) {
        SetTimer(window_, cancelRetryTimerId, kVirtualDesktopRevealPollIntervalMs, nullptr);
    }
}

void App::postTerminalHudCancel(std::uint32_t sid, std::uint32_t closeSeq, RenderFailureStage stage) {
    if (sid == 0 || isSessionCancelDelivered(sid, closeSeq)) {
        return;
    }
    if (pendingCancelRetry_.kind == PendingCancelKind::closeAll) {
        retryPendingTerminalCancel();
        return;
    }
    if (isSessionCancelRetryPending(sid, closeSeq)) {
        retryPendingTerminalCancel();
        return;
    }
    if (postWorkerCancelSession(sid, Issue::renderFailed, stage)) {
        pendingCancelRetry_.clearHudSessionOnly();
        if (!pendingCancelRetry_.active() && window_) {
            KillTimer(window_, cancelRetryTimerId);
        }
        terminalCancelDeliveredSessionId_ = sid;
        terminalCancelDeliveredCloseSeq_ = closeSeq;
        return;
    }
    pendingCancelRetry_.armHudSession(sid, closeSeq, stage);
    if (pendingCancelRetry_.active() && window_ && !destroying_) {
        SetTimer(window_, cancelRetryTimerId, kVirtualDesktopRevealPollIntervalMs, nullptr);
    }
}

void App::confirmHudRenderedChecked(std::uint32_t sid, std::uint32_t closeSeq, std::uint32_t verifySeq) {
    postedConfirmSessionId_ = sid;
    postedConfirmCloseSeq_ = closeSeq;
    postedConfirmVerifySeq_ = verifySeq;
    worker_.confirmHudRendered(sid, verifySeq);
}

bool App::canRevealOrRecoverPreparingHud(std::uint32_t sid,
                                         std::uint32_t closeSeq,
                                         const InputSnapshot& liveSnap) const {
    return !destroying_
        && phase_ == Phase::preparing
        && liveSnap.phase == Phase::preparing
        && sid != 0
        && sessionId_ == sid
        && liveSnap.sessionId == sid
        && closeGate_.cancelTokenSeq == closeSeq
        && closeGate_.allowsShowFromWorker(lastAckedCancelToken_)
        && closeGate_.allowsShowFromWorker(liveSnap.ackedCancelToken)
        && !liveSnap.hudConfirmed
        && !hasOutstandingPostedConfirm(sid, closeSeq)
        && !isSessionCancelPendingOrDelivered(sid, closeSeq);
}

void App::clearHudSessionLifecycleState(bool preserveCloseCancelRetry) {
    preparingHudRecovery_.clear();
    preparingInitialShowSessionId_ = 0;
    preparingInitialShowCloseSeq_ = 0;
    clearPostedConfirm();
    terminalDiagLoggedSessionId_ = 0;
    terminalDiagLoggedCloseSeq_ = 0;
    terminalCancelDeliveredSessionId_ = 0;
    terminalCancelDeliveredCloseSeq_ = 0;
    if (preserveCloseCancelRetry) {
        pendingCancelRetry_.clearHudSessionOnly();
        if (!pendingCancelRetry_.active() && window_) {
            KillTimer(window_, cancelRetryTimerId);
        }
    } else {
        clearPendingCancelRetry();
    }
    firstLockRecordedSessionId_ = 0;
    firstLockRecordedCloseSeq_ = 0;
}

bool App::hasVisiblePresentedFrame() const {
    return isRendererReady() && renderer_.hasPresentedFrame() && !renderer_.isGdiSurfaceHidden();
}

bool App::retirePresentedFrameLocked() {
    if (!isRendererReady()) return true;
    ScopedBoolFlag retiring(retiringPresentedFrame_);
    ScopedRenderSuppress suppress(suppressingRender_);
    const bool cleared = renderer_.clearPresentedFrame();
    if (cleared) {
        lastPresentedDesktopId_ = {};
        hasLastPresentedDesktopId_ = false;
    }
    return cleared;
}

bool App::retirePresentedFrameForActiveReveal(std::uint64_t gen, std::uint64_t armId) {
    if (!isRendererReady() || !renderer_.hasPresentedFrame()) {
        return true;
    }
    const bool cleared = retirePresentedFrameLocked();
    const auto ownsCurrentArm = [&]() -> bool {
        return pendingReveal_.active
            && pendingReveal_.generation == gen
            && pendingReveal_.armId == armId
            && gen == activeRevealGeneration_;
    };
    if (deferredShow_.pending) {
        DeferredShowRequest deferred = std::exchange(deferredShow_, {});
        if (cleared) {
            if (ownsCurrentArm()) {
                if (deferred.revealMode == WindowRevealMode::hudTopmostNoActivate
                    && pendingReveal_.revealMode == WindowRevealMode::hudTopmostNoActivate
                    && deferred.expectedSessionId == pendingReveal_.expectedSessionId) {
                    deferred.isNewSessionForHud = deferred.isNewSessionForHud || pendingReveal_.isNewSessionForHud;
                }
                cancelPendingReveal(false);
            }
            if (!destroying_) {
                show(deferred.revealMode,
                     deferred.follow,
                     deferred.preferredMonitor,
                     deferred.expectedSessionId,
                     deferred.expectedOpenSeq,
                     deferred.isNewSessionForHud,
                     deferred.forceRetireBeforeShow);
            }
            return false;
        }
        if (ownsCurrentArm()) {
            const PendingReveal failedReq = pendingReveal_;
            cancelPendingReveal(false);
            failReveal(failedReq, RenderFailureStage::frameRetirement);
        }
        if (!destroying_ && deferred.revealMode != WindowRevealMode::hudTopmostNoActivate) {
            show(deferred.revealMode,
                 deferred.follow,
                 deferred.preferredMonitor,
                 deferred.expectedSessionId,
                 deferred.expectedOpenSeq,
                 deferred.isNewSessionForHud,
                 deferred.forceRetireBeforeShow);
        }
        return false;
    }
    if (!cleared) {
        if (ownsCurrentArm()) {
            const PendingReveal failedReq = pendingReveal_;
            cancelPendingReveal(false);
            failReveal(failedReq, RenderFailureStage::frameRetirement);
        }
        return false;
    }
    return true;
}

bool App::stillValidToReveal(const PendingReveal& req) const {
    if (destroying_ || !window_) return false;
    const bool isHud = (req.revealMode == WindowRevealMode::hudTopmostNoActivate);
    const auto liveSnap = worker_.snapshot();
    if (!isHud) {
        if (liveSnap.phase != Phase::ready && liveSnap.phase != Phase::draining) {
            return false;
        }
        if (req.expectedOpenSeq == 0) {
            return closeGate_.cancelTokenSeq == req.entryCloseSeq
                && (phase_ == Phase::ready || phase_ == Phase::draining)
                && windowTracker_.activeHudSessionId == 0;
        }
        return liveSnap.sessionId <= windowTracker_.explicitOpenSessionFloor
            && windowTracker_.canRevealInteractive(req.expectedOpenSeq, req.entryCloseSeq, closeGate_, phase_);
    }
    return canRevealOrRecoverPreparingHud(req.expectedSessionId, req.entryCloseSeq, liveSnap)
        && windowTracker_.canRevealHud(req.expectedSessionId, req.entryCloseSeq, closeGate_,
                                       lastAckedCancelToken_, phase_, sessionId_);
}

void App::destroyRevealProbe(PendingReveal& r) {
    if (r.probeHwnd) {
        DestroyWindow(r.probeHwnd);
        r.probeHwnd = nullptr;
    }
}

void App::cancelPendingReveal(bool hideSurface) {
    if (window_) {
        KillTimer(window_, revealRetryTimerId);
    }
    destroyRevealProbe(pendingReveal_);
    pendingReveal_ = {};
    if (hideSurface) {
        hideWindowNoActivate(veil_, false);
        hideWindowNoActivate(window_, true);
        syncAnimationTimer();
    }
}

DWORD App::computeRevealElapsedMs(const PendingReveal& req, ULONGLONG now) const noexcept {
    if (req.deadlineTick > 0 && now >= req.deadlineTick) {
        return kVirtualDesktopRevealDeadlineMs;
    }
    if (req.startTick > 0 && now >= req.startTick) {
        return static_cast<DWORD>(
            std::min<ULONGLONG>(now - req.startTick, kVirtualDesktopRevealDeadlineMs));
    }
    return 0;
}

RevealObservation App::sampleRevealObservation(const PendingReveal& req,
                                               HudPlacementSnapshot* outSnap) const {
    HudPlacementSnapshot snap = captureHudPlacementSnapshot(window_);
    RevealObservation obs{};
    obs.visible = snap.visible;
    obs.iconic = snap.iconic;
    obs.cloaked = snap.cloaked;
    obs.isTopmost = snap.topmost;
    obs.presence = snap.presence;
    obs.hasActualDesktopGuid = snap.hasActualDesktopGuid;
    obs.actualDesktopGuid = snap.actualDesktopGuid;

    const ULONGLONG now = GetTickCount64();
    obs.elapsedMs = computeRevealElapsedMs(req, now);
    if (req.moveRequestedTick > 0 && now >= req.moveRequestedTick) {
        obs.moveElapsedMs = static_cast<DWORD>(
            std::min<ULONGLONG>(now - req.moveRequestedTick, kVirtualDesktopRevealDeadlineMs));
    }
    if (req.lastMoveAttemptTick > 0 && now >= req.lastMoveAttemptTick) {
        obs.sinceLastMoveAttemptMs = static_cast<DWORD>(
            std::min<ULONGLONG>(now - req.lastMoveAttemptTick, kVirtualDesktopRevealDeadlineMs));
    }
    if (options_.testHooks && options_.testDelayRevealMs > 0
        && !testInjectedTrayOpenDuringRenderOnce_
        && req.revealMode == WindowRevealMode::hudTopmostNoActivate
        && obs.elapsedMs < options_.testDelayRevealMs) {
        obs.cloaked = true;
        snap.cloaked = true;
        if (snap.cloakedValue == 0) snap.cloakedValue = DWM_CLOAKED_SHELL;
    }
    if (options_.testHooks && options_.testDelayResumedRevealMs > 0
        && req.finishRecoveryAttempts > 0
        && req.revealMode == WindowRevealMode::hudTopmostNoActivate
        && static_cast<ULONGLONG>(obs.elapsedMs)
            < static_cast<ULONGLONG>(req.resumedAtElapsedMs) + static_cast<ULONGLONG>(options_.testDelayResumedRevealMs)) {
        obs.cloaked = true;
        snap.cloaked = true;
        if (snap.cloakedValue == 0) snap.cloakedValue = DWM_CLOAKED_SHELL;
    }
    if (outSnap) {
        *outSnap = snap;
    }
    return obs;
}

bool App::armPendingRevealTimer(PendingReveal req, DWORD minDelayMs) {
    if (!window_ || destroying_) return false;
    if (req.revealMode == WindowRevealMode::hudTopmostNoActivate) {
        if (!canRevealOrRecoverPreparingHud(req.expectedSessionId, req.entryCloseSeq, worker_.snapshot())) {
            return false;
        }
    }
    if (pendingReveal_.probeHwnd && pendingReveal_.probeHwnd != req.probeHwnd) {
        destroyRevealProbe(pendingReveal_);
    }
    req.armId = ++revealArmSeq_;
    req.active = true;
    req.earliestStepTick = (minDelayMs > 0) ? (GetTickCount64() + minDelayMs) : 0;
    pendingReveal_ = req;
    if (SetTimer(window_, revealRetryTimerId, kVirtualDesktopRevealPollIntervalMs, nullptr) == 0) {
        pendingReveal_ = {};
        return false;
    }
    if (req.revealMode == WindowRevealMode::hudTopmostNoActivate) {
        ++hudRevealArmCount_;
    }
    return true;
}

void App::show(WindowRevealMode revealMode, MonitorFollow follow, HMONITOR preferredMonitor,
               std::uint32_t expectedSessionId, std::uint64_t expectedOpenSeq,
               bool isNewSessionForHud, bool forceRetireBeforeShow) {
    if (!window_ || destroying_) return;

    const bool isInteractive = (revealMode == WindowRevealMode::interactiveActivate);
    const bool isHud = (revealMode == WindowRevealMode::hudTopmostNoActivate);
    PendingReveal req{};
    req.revealMode = revealMode;
    req.expectedSessionId = expectedSessionId;
    req.expectedOpenSeq = expectedOpenSeq;
    req.entryCloseSeq = closeGate_.cancelTokenSeq;
    req.isNewSessionForHud = isNewSessionForHud;
    req.progress.requireTopmost = isHud;
    if (isHud && forceRetireBeforeShow) {
        req.progress.requireDestinationGuidProof = true;
    }

    if (!stillValidToReveal(req)) return;

    if (retiringPresentedFrame_ || renderInProgress_) {
        const bool sameDeferredHudSession = deferredShow_.pending
            && deferredShow_.revealMode == WindowRevealMode::hudTopmostNoActivate
            && revealMode == WindowRevealMode::hudTopmostNoActivate
            && deferredShow_.expectedSessionId == expectedSessionId;
        const bool preserveNewSession = sameDeferredHudSession && deferredShow_.isNewSessionForHud;
        const bool preserveForceRetire = sameDeferredHudSession && deferredShow_.forceRetireBeforeShow;
        deferredShow_ = DeferredShowRequest{
            true,
            revealMode,
            follow,
            preferredMonitor,
            expectedSessionId,
            expectedOpenSeq,
            isNewSessionForHud || preserveNewSession,
            forceRetireBeforeShow || preserveForceRetire
        };
        return;
    }

    const std::uint64_t gen = ++revealGenerationSeq_;
    activeRevealGeneration_ = gen;
    ScopedActiveRevealOwner showOwner(
        activeShow_,
        ActiveRevealOwner{true, gen, revealMode, expectedSessionId, req.entryCloseSeq});
    if (isHud && expectedSessionId != 0) {
        preparingInitialShowSessionId_ = expectedSessionId;
        preparingInitialShowCloseSeq_ = req.entryCloseSeq;
    }
    deferredFinishReveal_.reset();
    req.generation = gen;
    cancelPendingReveal(false);
    cancelPendingVeilSettle();
    if (veil_ && IsWindowVisible(veil_)) {
        hideWindowNoActivate(veil_, false);
    }

    const auto stillOwnsAndValid = [&]() -> bool {
        return gen == activeRevealGeneration_ && stillValidToReveal(req);
    };
    if (!stillOwnsAndValid()) return;

    enum class PreFinishOutcome {
        aborted,
        completeNow,
        replayDeferredShow,
        failFrameRetirement,
        failDeadline,
        needsPending
    };
    PreFinishOutcome outcome = PreFinishOutcome::aborted;
    DeferredShowRequest deferredAfterRetire{};
    HudPlacementSnapshot step0Snap{};

    do {
        ScopedRenderSuppress suppress(suppressingRender_);

        const bool initialWasVisible = IsWindowVisible(window_) != FALSE;
        const bool initialWasIconic = IsIconic(window_) != FALSE;
        const bool initialWasZoomed = IsZoomed(window_) != FALSE;
        const bool initialWasCloaked = initialWasVisible ? isHwndCloaked(window_) : false;
        const VirtualDesktopPresence initialPresence = initialWasVisible
            ? queryVirtualDesktopPresence(window_)
            : VirtualDesktopPresence::notTrackedByShell;
        const bool currentlyOnActiveDesktop = isMainWindowActiveOnDesktop(
            initialWasVisible, initialWasIconic, initialWasCloaked, initialPresence);
        const bool preserveVisiblePlacement = initialWasVisible
            && currentlyOnActiveDesktop
            && (follow == MonitorFollow::none)
            && !initialWasIconic
            && !initialWasZoomed;

        bool retireBeforeShow = false;
        if (initialWasVisible) {
            GUID activeDesktop{};
            bool haveActiveDesktop = false;
            if (currentlyOnActiveDesktop) {
                haveActiveDesktop = queryHwndVirtualDesktopId(window_, activeDesktop);
            }
            const bool desktopChanged = needsDesktopBackdropRetire(
                initialWasVisible,
                currentlyOnActiveDesktop,
                initialWasCloaked,
                haveActiveDesktop && hasLastPresentedDesktopId_,
                lastPresentedDesktopId_,
                activeDesktop);
            const bool unverifiedPresentedFrame = isRendererReady()
                && renderer_.hasPresentedFrame()
                && !hasLastPresentedDesktopId_;
            retireBeforeShow = desktopChanged || !currentlyOnActiveDesktop || unverifiedPresentedFrame;
        } else {
            retireBeforeShow = isRendererReady() && renderer_.hasPresentedFrame();
        }
        retireBeforeShow = retireBeforeShow || forceRetireBeforeShow;

        if (!stillOwnsAndValid()) {
            outcome = PreFinishOutcome::aborted;
            break;
        }

        if (retireBeforeShow) {
            if (veil_ && IsWindowVisible(veil_)) {
                hideWindowNoActivate(veil_, false);
            }
            if (IsWindowVisible(window_)) {
                hideWindowNoActivate(window_, true);
            }
            if (isRendererReady() && renderer_.hasPresentedFrame()) {
                const bool cleared = retirePresentedFrameLocked();
                if (deferredShow_.pending) {
                    deferredAfterRetire = std::exchange(deferredShow_, {});
                    if (cleared
                        && deferredAfterRetire.revealMode == WindowRevealMode::hudTopmostNoActivate
                        && deferredAfterRetire.expectedSessionId == req.expectedSessionId) {
                        if (req.isNewSessionForHud) {
                            deferredAfterRetire.isNewSessionForHud = true;
                        }
                        if (forceRetireBeforeShow) {
                            deferredAfterRetire.forceRetireBeforeShow = true;
                        }
                    }
                    outcome = cleared ? PreFinishOutcome::replayDeferredShow
                                      : PreFinishOutcome::failFrameRetirement;
                    break;
                }
                if (!cleared) {
                    outcome = PreFinishOutcome::failFrameRetirement;
                    break;
                }
            }
            if (!stillOwnsAndValid()) {
                outcome = PreFinishOutcome::aborted;
                break;
            }
        }

        const bool wasVisible = IsWindowVisible(window_) != FALSE;
        const bool wasIconic = IsIconic(window_) != FALSE;
        const bool wasZoomed = IsZoomed(window_) != FALSE;
        const bool wasActiveSelf = (GetForegroundWindow() == window_);
        const bool shouldFollow = (follow == MonitorFollow::always)
            || (follow == MonitorFollow::ifInactive && (!wasActiveSelf || wasIconic));
        if (preferredMonitor) {
            MONITORINFO pmi{sizeof(pmi)};
            if (!GetMonitorInfoW(preferredMonitor, &pmi)) {
                preferredMonitor = nullptr;
            }
        }
        HMONITOR targetMon = nullptr;
        if ((!wasVisible && !preserveVisiblePlacement) || shouldFollow) {
            targetMon = preferredMonitor ? preferredMonitor : preferredActiveMonitor(!isInteractive);
        }

        const auto injectConcurrentLockForTest = [&](bool& firedFlag) {
            firedFlag = true;
            worker_.start(LockTargets::keyboardOnly());
            const auto waitDeadline = Clock::now() + kTestInjectLockWaitTimeout;
            while (!destroying_ && Clock::now() < waitDeadline) {
                const auto liveSnap = worker_.snapshot();
                if (liveSnap.phase == Phase::preparing || liveSnap.phase == Phase::locked) {
                    break;
                }
                Sleep(kTestInjectLockPollMs);
            }
        };

        if (options_.testHooks && options_.testInjectLockBeforeRestore && isInteractive
            && !testInjectedLockBeforeRestoreOnce_ && (IsIconic(window_) || IsZoomed(window_))) {
            injectConcurrentLockForTest(testInjectedLockBeforeRestoreOnce_);
        }

        if (!stillOwnsAndValid()) {
            outcome = PreFinishOutcome::aborted;
            break;
        }

        // Complete restore from minimized and/or maximized (including minimized-from-maximized)
        // BEFORE positioning so SetWindowPos updates the live normal placement.
        // Always use SW_SHOWNOACTIVATE here so pre-positioning never activates or steals focus
        // before ensureRendererInitialized() and final live-snapshot revalidation.
        if (IsIconic(window_) || IsZoomed(window_)) {
            pendingBackdropPollBudget_.reset();
            if (isRendererReady()) renderer_.invalidateWindowBackdrop();
            WINDOWPLACEMENT wp{sizeof(wp)};
            if (GetWindowPlacement(window_, &wp)) {
                wp.flags &= ~WPF_RESTORETOMAXIMIZED;
                wp.showCmd = SW_SHOWNOACTIVATE;
                SetWindowPlacement(window_, &wp);
            }
        }

        if (!stillOwnsAndValid()) {
            outcome = PreFinishOutcome::aborted;
            break;
        }

        if (preserveVisiblePlacement) {
            if (!wasVisible) {
                pendingBackdropPollBudget_.reset();
                if (isRendererReady()) renderer_.invalidateWindowBackdrop();
            }
            HMONITOR mon = MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST);
            clampWindowToMonitor(mon, nullptr, false);
        } else if (!wasVisible) {
            pendingBackdropPollBudget_.reset();
            if (isRendererReady()) renderer_.invalidateWindowBackdrop();
            clampWindowToMonitor(targetMon, nullptr, true);
            if (wasIconic || wasZoomed) {
                if (isRendererReady()) renderer_.invalidateBackdropCapture(true);
            }
        } else if (shouldFollow) {
            HMONITOR currentMon = MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST);
            if (targetMon && targetMon != currentMon) {
                clampWindowToMonitor(targetMon, nullptr, true);
                if (isRendererReady()) renderer_.invalidateBackdropCapture(true);
            } else {
                clampWindowToMonitor(currentMon, nullptr, false);
            }
        } else {
            HMONITOR mon = MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST);
            clampWindowToMonitor(mon, nullptr, false);
        }

        if (!stillOwnsAndValid()) {
            outcome = PreFinishOutcome::aborted;
            break;
        }

        // Resolve the monitor, DPI and client size before initializing on the first show.
        ensureRendererInitialized();

        if (options_.testHooks && options_.testInjectLockDuringOpen && isInteractive && !testInjectedLockDuringOpenOnce_) {
            injectConcurrentLockForTest(testInjectedLockDuringOpenOnce_);
        }

        if (!stillOwnsAndValid()) {
            outcome = PreFinishOutcome::aborted;
            break;
        }

        req.startTick = GetTickCount64();
        req.deadlineTick = req.startTick + kVirtualDesktopRevealDeadlineMs;
        req.initialDeadlineTick = req.deadlineTick;

        const HWND zOrder = isHud ? HWND_TOPMOST : HWND_NOTOPMOST;
        SetWindowPos(window_, zOrder, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);

        if (!stillOwnsAndValid()) {
            outcome = PreFinishOutcome::aborted;
            break;
        }
        if (GetTickCount64() >= req.deadlineTick) {
            outcome = PreFinishOutcome::failDeadline;
            break;
        }

        const RevealObservation step0Obs = sampleRevealObservation(req, &step0Snap);
        req.hasLastObservation = true;
        req.lastObservation = step0Snap;
        const RevealStepAction step0 = evaluateRevealStep(step0Obs, req.progress);
        if (!stillOwnsAndValid()) {
            outcome = PreFinishOutcome::aborted;
            break;
        }
        if (step0 == RevealStepAction::failDeadline || GetTickCount64() >= req.deadlineTick) {
            outcome = PreFinishOutcome::failDeadline;
            break;
        }
        if (step0 == RevealStepAction::complete) {
            outcome = PreFinishOutcome::completeNow;
            break;
        }

        outcome = PreFinishOutcome::needsPending;
    } while (false);

    switch (outcome) {
    case PreFinishOutcome::completeNow:
        finishReveal(req);
        return;
    case PreFinishOutcome::replayDeferredShow:
        if (!destroying_ && deferredAfterRetire.pending) {
            show(deferredAfterRetire.revealMode,
                 deferredAfterRetire.follow,
                 deferredAfterRetire.preferredMonitor,
                 deferredAfterRetire.expectedSessionId,
                 deferredAfterRetire.expectedOpenSeq,
                 deferredAfterRetire.isNewSessionForHud,
                 deferredAfterRetire.forceRetireBeforeShow);
        }
        return;
    case PreFinishOutcome::failFrameRetirement:
        failReveal(req, RenderFailureStage::frameRetirement);
        if (!destroying_ && deferredAfterRetire.pending
            && deferredAfterRetire.revealMode != WindowRevealMode::hudTopmostNoActivate) {
            show(deferredAfterRetire.revealMode,
                 deferredAfterRetire.follow,
                 deferredAfterRetire.preferredMonitor,
                 deferredAfterRetire.expectedSessionId,
                 deferredAfterRetire.expectedOpenSeq,
                 deferredAfterRetire.isNewSessionForHud,
                 deferredAfterRetire.forceRetireBeforeShow);
        }
        return;
    case PreFinishOutcome::failDeadline:
        failExpiredReveal(req, req.hasLastObservation ? &req.lastObservation : nullptr);
        return;
    case PreFinishOutcome::needsPending:
        break;
    case PreFinishOutcome::aborted:
    default:
        return;
    }

    if (!armPendingRevealTimer(req, kVirtualDesktopRevealPollIntervalMs)) {
        if (stillOwnsAndValid()) {
            if (isHud) {
                logTerminalHudFailureOnce(req.expectedSessionId, req.entryCloseSeq, phase_,
                                          HudPlacementSite::revealTimer, step0Snap,
                                          computeRevealElapsedMs(req, GetTickCount64()),
                                          req.finishRecoveryAttempts);
            }
            failReveal(req, RenderFailureStage::hudDesktopPlacement);
        }
        return;
    }

    const std::uint64_t armedId = pendingReveal_.armId;
    executeRevealAction(gen, armedId);
    if (pendingReveal_.active && pendingReveal_.generation == gen && pendingReveal_.armId == armedId
        && pendingReveal_.deadlineTick > 0 && GetTickCount64() >= pendingReveal_.deadlineTick) {
        const PendingReveal failedReq = pendingReveal_;
        failExpiredReveal(failedReq, nullptr);
    }
}

void App::executeRevealAction(std::uint64_t gen, std::uint64_t armId) {
    if (revealStepInProgress_) return;
    std::optional<PendingReveal> readyToFinish;
    {
        ScopedBoolFlag stepGuard(revealStepInProgress_);
        const auto failRevealDeadline = [&](const HudPlacementSnapshot* knownSnap) {
            if (!pendingReveal_.active || pendingReveal_.generation != gen || pendingReveal_.armId != armId
                || gen != activeRevealGeneration_ || destroying_) {
                return;
            }
            const PendingReveal failedReq = pendingReveal_;
            failExpiredReveal(failedReq, knownSnap);
        };
        const auto stillOwnsValidBeforeDeadline = [&](const HudPlacementSnapshot* knownSnap = nullptr) -> bool {
            if (!pendingReveal_.active || pendingReveal_.generation != gen || pendingReveal_.armId != armId
                || gen != activeRevealGeneration_ || destroying_) {
                return false;
            }
            if (!stillValidToReveal(pendingReveal_)) {
                const bool isHud = (pendingReveal_.revealMode == WindowRevealMode::hudTopmostNoActivate);
                const bool keepVisibleForNoticeOrLock = windowTracker_.userOpenedWindow
                    || phase_ == Phase::locked
                    || hasOutstandingPostedConfirm(pendingReveal_.expectedSessionId, pendingReveal_.entryCloseSeq)
                    || isSessionCancelPendingOrDelivered(pendingReveal_.expectedSessionId, pendingReveal_.entryCloseSeq);
                cancelPendingReveal(isHud && !keepVisibleForNoticeOrLock);
                return false;
            }
            if (pendingReveal_.deadlineTick > 0 && GetTickCount64() >= pendingReveal_.deadlineTick) {
                failRevealDeadline(knownSnap);
                return false;
            }
            return true;
        };

        const auto prepareToFinishReveal = [&]() {
            if (!stillOwnsValidBeforeDeadline()) return;
            if (pendingReveal_.retireBeforeFinishRender && isRendererReady() && renderer_.hasPresentedFrame()) {
                if (!retirePresentedFrameForActiveReveal(gen, armId)) return;
                if (!stillOwnsValidBeforeDeadline()) return;
                pendingReveal_.retireBeforeFinishRender = false;
            }
            readyToFinish = pendingReveal_;
            cancelPendingReveal(false);
        };

        if (!stillOwnsValidBeforeDeadline()) {
            return;
        }

        const PendingReveal reqCopy = pendingReveal_;
        HudPlacementSnapshot obsSnap{};
        const RevealObservation obs = sampleRevealObservation(reqCopy, &obsSnap);
        if (!stillOwnsValidBeforeDeadline(&obsSnap)) {
            return;
        }
        pendingReveal_.hasLastObservation = true;
        pendingReveal_.lastObservation = obsSnap;
        const RevealStepAction action = evaluateRevealStep(obs, pendingReveal_.progress);
        switch (action) {
        case RevealStepAction::failDeadline:
            failRevealDeadline(&obsSnap);
            return;

        case RevealStepAction::complete:
            prepareToFinishReveal();
            break;

        case RevealStepAction::wait:
            return;

        case RevealStepAction::dropTopmostBootstrap: {
            {
                ScopedRenderSuppress suppress(suppressingRender_);
                SetWindowPos(window_, HWND_NOTOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            }
            if (!stillOwnsValidBeforeDeadline()) return;
            pendingReveal_.progress.triedNonTopmostBootstrap = true;
            return;
        }

        case RevealStepAction::promoteTopmost: {
            BOOL promoted = FALSE;
            {
                ScopedRenderSuppress suppress(suppressingRender_);
                promoted = SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0,
                                        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            }
            if (!stillOwnsValidBeforeDeadline()) return;
            if (promoted != FALSE) {
                const PendingReveal postReqCopy = pendingReveal_;
                HudPlacementSnapshot postObsSnap{};
                const RevealObservation postObs = sampleRevealObservation(postReqCopy, &postObsSnap);
                if (!stillOwnsValidBeforeDeadline(&postObsSnap)) return;
                pendingReveal_.hasLastObservation = true;
                pendingReveal_.lastObservation = postObsSnap;
                const RevealStepAction postPromote = evaluateRevealStep(postObs, pendingReveal_.progress);
                if (postPromote == RevealStepAction::failDeadline) {
                    failRevealDeadline(&postObsSnap);
                    return;
                }
                if (postPromote == RevealStepAction::complete) {
                    prepareToFinishReveal();
                    break;
                }
            }
            return;
        }

        case RevealStepAction::migrateRegistry: {
            if (!retirePresentedFrameForActiveReveal(gen, armId)) return;
            if (!stillOwnsValidBeforeDeadline()) return;

            GUID regGuid{};
            const bool haveRegGuid = readRegistryVirtualDesktopId(regGuid);
            if (!stillOwnsValidBeforeDeadline()) return;
            if (!haveRegGuid) {
                pendingReveal_.progress.registryMoveExhausted = true;
                return;
            }
            const ULONGLONG preMoveNow = GetTickCount64();
            const DWORD preMoveElapsedMs = computeRevealElapsedMs(pendingReveal_, preMoveNow);
            if (preMoveElapsedMs >= kVirtualDesktopRegistryMoveCutoffMs
                || pendingReveal_.progress.registryMoveAttempts >= kVirtualDesktopMaxRegistryMoveRetries) {
                pendingReveal_.progress.registryMoveExhausted = true;
                return;
            }
            HRESULT moveHr = E_FAIL;
            const bool moved = moveHwndToVirtualDesktopId(window_, regGuid, &moveHr);
            if (!stillOwnsValidBeforeDeadline()) return;

            const ULONGLONG now = GetTickCount64();
            pendingReveal_.lastMoveAttemptTick = now;
            ++pendingReveal_.progress.registryMoveAttempts;
            if (moved) {
                pendingReveal_.progress.hasMoveTargetGuid = true;
                pendingReveal_.progress.moveTargetGuid = regGuid;
                pendingReveal_.progress.moveSource = RevealMoveSource::registry;
                pendingReveal_.moveRequestedTick = now;
            } else if (moveHr == TYPE_E_ELEMENTNOTFOUND) {
                if (pendingReveal_.progress.registryMoveAttempts >= kVirtualDesktopMaxRegistryMoveRetries) {
                    pendingReveal_.progress.registryMoveExhausted = true;
                }
            } else {
                pendingReveal_.progress.registryMoveExhausted = true;
            }
            return;
        }

        case RevealStepAction::advanceProbe: {
            const auto spawnProbeWindow = [&](DWORD exStyle) -> HWND {
                ScopedRenderSuppress suppress(suppressingRender_);
                HWND probe = CreateWindowExW(
                    exStyle,
                    L"STATIC",
                    L"",
                    WS_POPUP,
                    kVirtualDesktopProbeOriginPx,
                    kVirtualDesktopProbeOriginPx,
                    kVirtualDesktopProbeExtentPx,
                    kVirtualDesktopProbeExtentPx,
                    nullptr,
                    nullptr,
                    instance_,
                    nullptr);
                if (!probe) return nullptr;
                if (SetLayeredWindowAttributes(probe, kProbeColorKey, kProbeAlpha, LWA_ALPHA) == FALSE
                    || SetWindowPos(probe, nullptr,
                                    kVirtualDesktopProbeOriginPx, kVirtualDesktopProbeOriginPx,
                                    kVirtualDesktopProbeExtentPx, kVirtualDesktopProbeExtentPx,
                                    SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW) == FALSE) {
                    DestroyWindow(probe);
                    return nullptr;
                }
                return probe;
            };

            if (pendingReveal_.probeStage == ProbeStage::inactive) {
                HWND probe = spawnProbeWindow(kToolProbeExStyle);
                if (!stillOwnsValidBeforeDeadline()) {
                    if (probe) DestroyWindow(probe);
                    return;
                }
                if (probe) {
                    pendingReveal_.probeHwnd = probe;
                    pendingReveal_.probeStage = ProbeStage::toolWindowPass;
                    pendingReveal_.probePassAttempts = 0;
                    return;
                }
                probe = spawnProbeWindow(kStandardProbeExStyle);
                if (!stillOwnsValidBeforeDeadline()) {
                    if (probe) DestroyWindow(probe);
                    return;
                }
                if (probe) {
                    pendingReveal_.probeHwnd = probe;
                    pendingReveal_.probeStage = ProbeStage::standardWindowPass;
                    pendingReveal_.probePassAttempts = 0;
                } else {
                    pendingReveal_.probeStage = ProbeStage::failed;
                    pendingReveal_.progress.probeFinished = true;
                    pendingReveal_.progress.probeSucceeded = false;
                }
                return;
            }

            if (pendingReveal_.probeStage == ProbeStage::toolWindowPass
                || pendingReveal_.probeStage == ProbeStage::standardWindowPass) {
                HWND probe = pendingReveal_.probeHwnd;
                GUID candidate{};
                const bool found = (probe != nullptr
                    && queryVirtualDesktopPresence(probe) == VirtualDesktopPresence::onCurrent
                    && queryHwndVirtualDesktopId(probe, candidate));
                if (!stillOwnsValidBeforeDeadline()) return;

                if (found) {
                    destroyRevealProbe(pendingReveal_);
                    if (!stillOwnsValidBeforeDeadline()) return;
                    pendingReveal_.probedDesktopGuid = candidate;
                    pendingReveal_.probeStage = ProbeStage::succeeded;
                    pendingReveal_.progress.probeFinished = true;
                    pendingReveal_.progress.probeSucceeded = true;
                    pendingReveal_.progress.registryMoveExhausted = true;
                    return;
                }

                ++pendingReveal_.probePassAttempts;
                if (pendingReveal_.probeStage == ProbeStage::toolWindowPass
                    && pendingReveal_.probePassAttempts >= kVirtualDesktopProbeFirstPassAttempts) {
                    destroyRevealProbe(pendingReveal_);
                    if (!stillOwnsValidBeforeDeadline()) return;
                    HWND fallbackProbe = spawnProbeWindow(kStandardProbeExStyle);
                    if (!stillOwnsValidBeforeDeadline()) {
                        if (fallbackProbe) DestroyWindow(fallbackProbe);
                        return;
                    }
                    if (fallbackProbe) {
                        pendingReveal_.probeHwnd = fallbackProbe;
                        pendingReveal_.probeStage = ProbeStage::standardWindowPass;
                        pendingReveal_.probePassAttempts = 0;
                    } else {
                        pendingReveal_.probeStage = ProbeStage::failed;
                        pendingReveal_.progress.probeFinished = true;
                        pendingReveal_.progress.probeSucceeded = false;
                    }
                } else if (pendingReveal_.probeStage == ProbeStage::standardWindowPass
                           && pendingReveal_.probePassAttempts >= kVirtualDesktopProbeFallbackAttempts) {
                    destroyRevealProbe(pendingReveal_);
                    if (!stillOwnsValidBeforeDeadline()) return;
                    pendingReveal_.probeStage = ProbeStage::failed;
                    pendingReveal_.progress.probeFinished = true;
                    pendingReveal_.progress.probeSucceeded = false;
                }
                return;
            }
            return;
        }

        case RevealStepAction::migrateProbe: {
            if (!retirePresentedFrameForActiveReveal(gen, armId)) return;
            if (!stillOwnsValidBeforeDeadline()) return;

            const bool mainActive = isMainWindowActiveOnDesktop(
                IsWindowVisible(window_) != FALSE,
                IsIconic(window_) != FALSE,
                isHwndCloaked(window_),
                queryVirtualDesktopPresence(window_));
            GUID actualDesktop{};
            const bool alreadyOnProbedDesktop = mainActive
                && queryHwndVirtualDesktopId(window_, actualDesktop)
                && guidsEqual(actualDesktop, pendingReveal_.probedDesktopGuid);
            if (!stillOwnsValidBeforeDeadline()) return;

            if (alreadyOnProbedDesktop) {
                pendingReveal_.progress.hasMoveTargetGuid = true;
                pendingReveal_.progress.moveTargetGuid = pendingReveal_.probedDesktopGuid;
                pendingReveal_.progress.moveSource = RevealMoveSource::probe;
                pendingReveal_.moveRequestedTick = GetTickCount64();
                const bool topmostReady = !pendingReveal_.progress.requireTopmost || isHwndTopmost(window_);
                if (!stillOwnsValidBeforeDeadline()) return;
                if (topmostReady) {
                    prepareToFinishReveal();
                    break;
                }
                return;
            }

            const GUID targetGuid = pendingReveal_.probedDesktopGuid;
            HRESULT moveHr = E_FAIL;
            const bool moved = moveHwndToVirtualDesktopId(window_, targetGuid, &moveHr);
            if (!stillOwnsValidBeforeDeadline()) return;

            const ULONGLONG now = GetTickCount64();
            pendingReveal_.lastMoveAttemptTick = now;
            ++pendingReveal_.progress.probeMoveAttempts;
            if (moved) {
                pendingReveal_.progress.hasMoveTargetGuid = true;
                pendingReveal_.progress.moveTargetGuid = targetGuid;
                pendingReveal_.progress.moveSource = RevealMoveSource::probe;
                pendingReveal_.moveRequestedTick = now;
            } else if (moveHr != TYPE_E_ELEMENTNOTFOUND) {
                pendingReveal_.progress.probeMoveExhausted = true;
            }
            return;
        }

        case RevealStepAction::reprobeDesktop: {
            destroyRevealProbe(pendingReveal_);
            if (!stillOwnsValidBeforeDeadline()) return;
            pendingReveal_.probeStage = ProbeStage::inactive;
            pendingReveal_.probePassAttempts = 0;
            pendingReveal_.probedDesktopGuid = {};
            pendingReveal_.progress = resetRevealProgressForReprobe(pendingReveal_.progress, true);
            pendingReveal_.retireBeforeFinishRender = true;
            return;
        }
        }
    }

    if (readyToFinish.has_value()) {
        finishReveal(*readyToFinish);
    }
}

App::ResumeRevealOutcome App::resumePendingRevealFromFinish(const PendingReveal& req,
                                                            HudPlacementSite site,
                                                            const HudPlacementSnapshot& snap,
                                                            bool forceRetireBeforeFinish,
                                                            bool missingOrChangedProvenance,
                                                            DesktopGuidProofStatus guidProof) {
    if (destroying_ || !window_
        || req.revealMode != WindowRevealMode::hudTopmostNoActivate
        || req.generation != activeRevealGeneration_
        || pendingReveal_.active
        || retiringPresentedFrame_
        || renderInProgress_) {
        return ResumeRevealOutcome::notEligible;
    }
    const auto liveSnap = worker_.snapshot();
    if (!canRevealOrRecoverPreparingHud(req.expectedSessionId, req.entryCloseSeq, liveSnap)) {
        return ResumeRevealOutcome::notEligible;
    }

    const ULONGLONG now = GetTickCount64();
    if (req.deadlineTick > 0 && now >= req.deadlineTick) {
        return ResumeRevealOutcome::notEligible;
    }
    const DWORD elapsedMs = computeRevealElapsedMs(req, now);
    if (!canResumeRevealFromFinish(elapsedMs, req.finishRecoveryAttempts)) {
        return ResumeRevealOutcome::notEligible;
    }

    PendingReveal resumed = req;
    resumed.probeHwnd = nullptr;
    resumed.probeStage = ProbeStage::inactive;
    resumed.probePassAttempts = 0;
    resumed.probedDesktopGuid = {};
    resumed.finishRecoveryAttempts = req.finishRecoveryAttempts + 1;
    resumed.resumedAtElapsedMs = elapsedMs;
    resumed.hasLastObservation = true;
    resumed.lastObservation = snap;
    resumed.progress = prepareProgressForFinishResume(
        req.progress, snap.presence, missingOrChangedProvenance,
        snap.hasActualDesktopGuid, snap.actualDesktopGuid);
    resumed.retireBeforeFinishRender = req.retireBeforeFinishRender
        || forceRetireBeforeFinish
        || missingOrChangedProvenance
        || snap.presence == VirtualDesktopPresence::onOtherDesktop
        || (snap.hasActualDesktopGuid && hasLastPresentedDesktopId_
            && !guidsEqual(snap.actualDesktopGuid, lastPresentedDesktopId_));

    if (!armPendingRevealTimer(resumed, kVirtualDesktopRevealPollIntervalMs)) {
        if (!canRevealOrRecoverPreparingHud(req.expectedSessionId, req.entryCloseSeq, worker_.snapshot())) {
            return ResumeRevealOutcome::notEligible;
        }
        logTerminalHudFailureOnce(req.expectedSessionId, req.entryCloseSeq, phase_,
                                  HudPlacementSite::revealTimer, snap, elapsedMs,
                                  resumed.finishRecoveryAttempts, guidProof);
        return ResumeRevealOutcome::timerFailed;
    }

    const ULONGLONG baselineDeadline = (req.initialDeadlineTick > 0)
        ? req.initialDeadlineTick
        : req.deadlineTick;
    const std::int64_t deadlineDelta =
        static_cast<std::int64_t>(pendingReveal_.deadlineTick) - static_cast<std::int64_t>(baselineDeadline);
    const std::int64_t startDelta =
        static_cast<std::int64_t>(pendingReveal_.startTick) - static_cast<std::int64_t>(req.startTick);
    lastResumedRevealDeadlineDeltaMs_ = (deadlineDelta != 0) ? deadlineDelta : startDelta;
    ++finishRevealRecoveryCount_;
    logHudPlacementDiagnostic(req.expectedSessionId, phase_, HudPlacementOutcome::retryReveal,
                              site, snap, elapsedMs, resumed.finishRecoveryAttempts, guidProof);
    return ResumeRevealOutcome::resumed;
}

void App::finishReveal(const PendingReveal& req) {
    if (req.generation != activeRevealGeneration_ || pendingReveal_.active || destroying_) {
        return;
    }
    ScopedActiveRevealOwner finishOwner(
        activeFinish_,
        ActiveRevealOwner{true, req.generation, req.revealMode, req.expectedSessionId, req.entryCloseSeq});

    const auto isUnexpired = [&]() -> bool {
        return req.deadlineTick == 0 || GetTickCount64() < req.deadlineTick;
    };
    const auto abortIfExpired = [&](const HudPlacementSnapshot* knownSnap = nullptr) -> bool {
        if (isUnexpired()) {
            return false;
        }
        if (req.generation == activeRevealGeneration_ && !pendingReveal_.active && !destroying_) {
            failExpiredReveal(req, knownSnap);
        }
        return true;
    };
    const auto parkDeferredFinishReveal = [&]() {
        if (req.generation == activeRevealGeneration_ && !pendingReveal_.active && !destroying_
            && !abortIfExpired()) {
            deferredFinishReveal_ = req;
            deferredRenderRequested_ = true;
            if (!renderInProgress_) {
                if (rendererState_ == RendererState::initializing) {
                    reentrantPaintDuringInit_ = true;
                } else if (window_ && IsWindowVisible(window_)) {
                    InvalidateRect(window_, nullptr, FALSE);
                }
            }
        }
    };

    if (!stillValidToReveal(req)) {
        return;
    }
    if (abortIfExpired()) {
        return;
    }

    if (req.revealMode == WindowRevealMode::hudTopmostNoActivate) {
        const auto isSameLiveHudSession = [&](InputSnapshot* outLiveSnap = nullptr) -> bool {
            if (req.generation != activeRevealGeneration_ || pendingReveal_.active || destroying_) {
                return false;
            }
            const auto currentLiveSnap = worker_.snapshot();
            if (outLiveSnap) *outLiveSnap = currentLiveSnap;
            return canRevealOrRecoverPreparingHud(req.expectedSessionId, req.entryCloseSeq, currentLiveSnap);
        };

        if (req.isNewSessionForHud) {
            positionedSessionId_ = req.expectedSessionId;
        }
        if (isRendererReady()) {
            renderer_.invalidateBackdropCapture();
        }
        if (veil_ && IsWindowVisible(veil_)) {
            hideWindowNoActivate(veil_, false);
        }

        const HudPlacementSnapshot preSnap = sampleHudPlacementSnapshot(window_);
        InputSnapshot liveSnap{};
        if (!isSameLiveHudSession(&liveSnap)) {
            return;
        }
        if (abortIfExpired(&preSnap)) {
            return;
        }
        const bool preHudHealthy = preSnap.isHudActiveAndTopmost();
        const bool preDestOk = isRevealDestinationSatisfied(
            req.progress, preSnap.hasActualDesktopGuid, preSnap.actualDesktopGuid);
        const bool preProvenancePresent = preSnap.hasActualDesktopGuid && !isNullGuid(preSnap.actualDesktopGuid);
        const DesktopGuidProofStatus preGuidProof = classifySingleGuidProofStatus(preSnap, &req.progress);
        if (!preHudHealthy || !preDestOk || !preProvenancePresent) {
            const bool missingProvenance = !preProvenancePresent;
            const ResumeRevealOutcome resumeRes = resumePendingRevealFromFinish(
                req, HudPlacementSite::finishPreRender, preSnap,
                missingProvenance || !preDestOk, missingProvenance, preGuidProof);
            if (resumeRes == ResumeRevealOutcome::resumed) {
                syncAnimationTimer();
                return;
            }
            if (resumeRes == ResumeRevealOutcome::timerFailed) {
                postTerminalHudCancel(req.expectedSessionId, req.entryCloseSeq,
                                      RenderFailureStage::hudDesktopPlacement);
                return;
            }
            if (!isSameLiveHudSession(&liveSnap)) {
                return;
            }
            logTerminalHudFailureOnce(req.expectedSessionId, req.entryCloseSeq, phase_,
                                      HudPlacementSite::finishPreRender, preSnap,
                                      computeRevealElapsedMs(req, GetTickCount64()),
                                      req.finishRecoveryAttempts, preGuidProof);
            postTerminalHudCancel(req.expectedSessionId, req.entryCloseSeq,
                                  RenderFailureStage::hudDesktopPlacement);
            return;
        }

        const bool needsPriorDesktopRetire = req.retireBeforeFinishRender
            || !hasLastPresentedDesktopId_
            || (preSnap.hasActualDesktopGuid && hasLastPresentedDesktopId_
                && !guidsEqual(preSnap.actualDesktopGuid, lastPresentedDesktopId_));
        if (needsPriorDesktopRetire && isRendererReady() && renderer_.hasPresentedFrame()) {
            const bool cleared = retirePresentedFrameLocked();
            if (deferredShow_.pending) {
                DeferredShowRequest deferred = std::exchange(deferredShow_, {});
                if (cleared) {
                    if (req.isNewSessionForHud
                        && deferred.revealMode == WindowRevealMode::hudTopmostNoActivate
                        && deferred.expectedSessionId == req.expectedSessionId) {
                        deferred.isNewSessionForHud = true;
                    }
                    if (!destroying_) {
                        show(deferred.revealMode,
                             deferred.follow,
                             deferred.preferredMonitor,
                             deferred.expectedSessionId,
                             deferred.expectedOpenSeq,
                             deferred.isNewSessionForHud,
                             deferred.forceRetireBeforeShow);
                    }
                    return;
                }
                if (isSameLiveHudSession()) {
                    postTerminalHudCancel(req.expectedSessionId, req.entryCloseSeq,
                                          RenderFailureStage::frameRetirement);
                }
                if (!destroying_ && deferred.revealMode != WindowRevealMode::hudTopmostNoActivate) {
                    show(deferred.revealMode,
                         deferred.follow,
                         deferred.preferredMonitor,
                         deferred.expectedSessionId,
                         deferred.expectedOpenSeq,
                         deferred.isNewSessionForHud,
                         deferred.forceRetireBeforeShow);
                }
                return;
            }
            if (!cleared) {
                if (isSameLiveHudSession()) {
                    postTerminalHudCancel(req.expectedSessionId, req.entryCloseSeq,
                                          RenderFailureStage::frameRetirement);
                }
                return;
            }
            if (!isSameLiveHudSession(&liveSnap) || abortIfExpired(&preSnap)) {
                return;
            }
        }

        const bool preRenderHasGuid = preSnap.hasActualDesktopGuid;
        const GUID preRenderGuid = preSnap.actualDesktopGuid;

        const RenderFrameResult renderRes = renderCurrentFrame(true);
        if (!isSameLiveHudSession(&liveSnap)) {
            return;
        }
        if (renderRes == RenderFrameResult::deferred) {
            parkDeferredFinishReveal();
            return;
        }
        if (renderRes == RenderFrameResult::failed || !hasVisiblePresentedFrame()) {
            postTerminalHudCancel(req.expectedSessionId, req.entryCloseSeq,
                                  RenderFailureStage::frameRender);
            return;
        }
        if (abortIfExpired(&preSnap)) {
            return;
        }

        const HudPlacementSnapshot postSnap = sampleHudPlacementSnapshot(window_, true, false);
        if (!isSameLiveHudSession(&liveSnap)) {
            return;
        }
        if (abortIfExpired(&postSnap)) {
            return;
        }
        const bool postHudHealthy = postSnap.isHudActiveAndTopmost();
        const bool postDestOk = isRevealDestinationSatisfied(
            req.progress, postSnap.hasActualDesktopGuid, postSnap.actualDesktopGuid);
        const bool provenanceOk = hasConsistentDesktopProvenance(
            preRenderHasGuid, preRenderGuid, postSnap.hasActualDesktopGuid, postSnap.actualDesktopGuid);
        DesktopGuidProofStatus postGuidProof = classifyGuidProofStatus(
            preRenderHasGuid, preRenderGuid,
            postSnap.hasActualDesktopGuid, postSnap.actualDesktopGuid);
        if (postGuidProof == DesktopGuidProofStatus::valid
            && req.progress.hasMoveTargetGuid
            && !guidsEqual(postSnap.actualDesktopGuid, req.progress.moveTargetGuid)) {
            postGuidProof = DesktopGuidProofStatus::mismatched;
        }
        if (!postHudHealthy || !postDestOk || !provenanceOk) {
            const bool missingOrChangedProvenance = !provenanceOk;
            const ResumeRevealOutcome resumeRes = resumePendingRevealFromFinish(
                req, HudPlacementSite::finishPostRender, postSnap,
                missingOrChangedProvenance || !postDestOk, missingOrChangedProvenance, postGuidProof);
            if (resumeRes == ResumeRevealOutcome::resumed) {
                syncAnimationTimer();
                return;
            }
            if (resumeRes == ResumeRevealOutcome::timerFailed) {
                postTerminalHudCancel(req.expectedSessionId, req.entryCloseSeq,
                                      RenderFailureStage::hudDesktopPlacement);
                return;
            }
            if (!isSameLiveHudSession(&liveSnap)) {
                return;
            }
            logTerminalHudFailureOnce(req.expectedSessionId, req.entryCloseSeq, phase_,
                                      HudPlacementSite::finishPostRender, postSnap,
                                      computeRevealElapsedMs(req, GetTickCount64()),
                                      req.finishRecoveryAttempts, postGuidProof);
            postTerminalHudCancel(req.expectedSessionId, req.entryCloseSeq,
                                  RenderFailureStage::hudDesktopPlacement);
            return;
        }

        lastPresentedDesktopId_ = postSnap.actualDesktopGuid;
        hasLastPresentedDesktopId_ = true;

        syncAnimationTimer();
        if (!hasVisiblePresentedFrame()) {
            postTerminalHudCancel(req.expectedSessionId, req.entryCloseSeq,
                                  RenderFailureStage::frameRender);
            return;
        }

        const bool hadPreparingRetry = preparingHudRecovery_.consumeHadRetry(
            req.expectedSessionId, req.entryCloseSeq);
        if (req.finishRecoveryAttempts > 0 || hadPreparingRetry) {
            const int totalRecoveryAttempts = req.finishRecoveryAttempts
                + preparingHudRecovery_.attemptsFor(req.expectedSessionId, req.entryCloseSeq);
            logHudPlacementDiagnostic(req.expectedSessionId, phase_, HudPlacementOutcome::recovered,
                                      HudPlacementSite::finishPostRender, postSnap,
                                      computeRevealElapsedMs(req, GetTickCount64()),
                                      totalRecoveryAttempts, postGuidProof);
        }

        std::uint32_t verifySeq = 0;
        if (stashedVerify_.consume(req.expectedSessionId, req.entryCloseSeq, verifySeq)) {
            confirmHudRenderedChecked(req.expectedSessionId, req.entryCloseSeq, verifySeq);
        }
        return;
    }

    GUID presentedDesktop{};
    const bool havePresentedDesktop = queryHwndVirtualDesktopId(window_, presentedDesktop);
    if (req.generation != activeRevealGeneration_ || pendingReveal_.active || !stillValidToReveal(req)) {
        return;
    }
    if (abortIfExpired()) {
        return;
    }

    const bool needsInteractiveDesktopRetire = (req.retireBeforeFinishRender
        || !hasLastPresentedDesktopId_
        || (havePresentedDesktop && hasLastPresentedDesktopId_
            && !guidsEqual(presentedDesktop, lastPresentedDesktopId_)))
        && isRendererReady()
        && renderer_.hasPresentedFrame();
    if (needsInteractiveDesktopRetire) {
        const bool cleared = retirePresentedFrameLocked();
        if (deferredShow_.pending) {
            const DeferredShowRequest deferred = std::exchange(deferredShow_, {});
            if (!cleared) {
                failReveal(req, RenderFailureStage::frameRetirement);
            }
            if (!destroying_) {
                show(deferred.revealMode,
                     deferred.follow,
                     deferred.preferredMonitor,
                     deferred.expectedSessionId,
                     deferred.expectedOpenSeq,
                     deferred.isNewSessionForHud,
                     deferred.forceRetireBeforeShow);
            }
            return;
        }
        if (!cleared) {
            failReveal(req, RenderFailureStage::frameRetirement);
            return;
        }
        if (req.generation != activeRevealGeneration_ || pendingReveal_.active
            || !stillValidToReveal(req) || abortIfExpired()) {
            return;
        }
    }

    if (req.revealMode == WindowRevealMode::interactiveActivate) {
        isActive_ = true;
        SetForegroundWindow(window_);
    }
    if (req.generation != activeRevealGeneration_ || pendingReveal_.active || destroying_) {
        return;
    }
    const auto postSnap = worker_.snapshot();
    if (postSnap.sessionId != sessionId_ || postSnap.phase != phase_) {
        applyWorkerSnapshot(SnapshotSyncMode::afterExplicitOpen);
    }
    if (req.generation != activeRevealGeneration_ || pendingReveal_.active || destroying_) {
        return;
    }
    if (closeGate_.cancelTokenSeq == req.entryCloseSeq
        && (phase_ == Phase::ready || phase_ == Phase::draining)
        && window_ && IsWindowVisible(window_)) {
        if (abortIfExpired()) {
            return;
        }
        const RenderFrameResult renderRes = renderCurrentFrame();
        if (renderRes == RenderFrameResult::deferred) {
            parkDeferredFinishReveal();
            return;
        }
        if (renderRes == RenderFrameResult::rendered && hasVisiblePresentedFrame()) {
            lastPresentedDesktopId_ = {};
            hasLastPresentedDesktopId_ = false;
            if (req.generation == activeRevealGeneration_
                && !pendingReveal_.active
                && stillValidToReveal(req)
                && isUnexpired()) {
                GUID postDesktop{};
                const bool havePostDesktop = queryHwndVirtualDesktopId(window_, postDesktop);
                if (req.generation == activeRevealGeneration_
                    && !pendingReveal_.active
                    && stillValidToReveal(req)
                    && isUnexpired()
                    && hasConsistentDesktopProvenance(havePresentedDesktop, presentedDesktop,
                                                      havePostDesktop, postDesktop)) {
                    lastPresentedDesktopId_ = postDesktop;
                    hasLastPresentedDesktopId_ = true;
                }
            }
        }
        syncAnimationTimer();
    }
}

void App::failExpiredReveal(const PendingReveal& req, const HudPlacementSnapshot* knownSnap) {
    if (req.revealMode != WindowRevealMode::hudTopmostNoActivate) {
        if (!destroying_ && req.generation == activeRevealGeneration_) {
            if (pendingReveal_.active && pendingReveal_.generation == req.generation
                && (req.armId == 0 || pendingReveal_.armId == req.armId)) {
                cancelPendingReveal(false);
            }
            failReveal(req, RenderFailureStage::hudDesktopPlacement);
        }
        return;
    }
    if (destroying_ || req.generation != activeRevealGeneration_) {
        return;
    }
    HudPlacementSnapshot deadlineSnap{};
    if (knownSnap != nullptr) {
        deadlineSnap = *knownSnap;
    } else if (req.hasLastObservation) {
        deadlineSnap = req.lastObservation;
    } else {
        (void)captureWin32HudPlacementFields(window_, deadlineSnap);
        deadlineSnap.vdmQuerySkipped = true;
    }
    if (pendingReveal_.active && pendingReveal_.generation == req.generation
        && (req.armId == 0 || pendingReveal_.armId == req.armId)) {
        cancelPendingReveal(false);
    }
    if (deferredFinishReveal_.has_value() && deferredFinishReveal_->generation == req.generation) {
        deferredFinishReveal_.reset();
    }
    if (phase_ != Phase::locked) {
        cancelPendingVeilSettle();
    }
    if (canRevealOrRecoverPreparingHud(req.expectedSessionId, req.entryCloseSeq, worker_.snapshot())) {
        logTerminalHudFailureOnce(req.expectedSessionId, req.entryCloseSeq, phase_,
                                  HudPlacementSite::revealDeadline, deadlineSnap,
                                  kVirtualDesktopRevealDeadlineMs, req.finishRecoveryAttempts,
                                  DesktopGuidProofStatus::notChecked);
        if (!window_ || !IsWindowVisible(window_)) {
            hideWindowNoActivate(veil_, false);
            syncAnimationTimer();
        } else if (veil_ && IsWindowVisible(veil_)) {
            hideWindowNoActivate(veil_, false);
        }
        postTerminalHudCancel(req.expectedSessionId, req.entryCloseSeq,
                              RenderFailureStage::hudDesktopPlacement);
    } else if (isSessionCancelRetryPending(req.expectedSessionId, req.entryCloseSeq)) {
        retryPendingTerminalCancel();
    }
}

void App::failReveal(const PendingReveal& req, RenderFailureStage stage) {
    if (destroying_ || req.generation != activeRevealGeneration_) {
        return;
    }
    if (req.revealMode == WindowRevealMode::hudTopmostNoActivate
        && isSessionCancelPendingOrDelivered(req.expectedSessionId, req.entryCloseSeq)) {
        retryPendingTerminalCancel();
        deferredFinishReveal_.reset();
        cancelPendingVeilSettle();
        return;
    }
    deferredFinishReveal_.reset();
    cancelPendingVeilSettle();
    hideWindowNoActivate(veil_, false);
    hideWindowNoActivate(window_, true);
    syncAnimationTimer();
    if (req.revealMode == WindowRevealMode::hudTopmostNoActivate
        && req.generation == activeRevealGeneration_
        && !destroying_
        && closeGate_.cancelTokenSeq == req.entryCloseSeq
        && closeGate_.allowsShowFromWorker(lastAckedCancelToken_)
        && sessionId_ == req.expectedSessionId
        && phase_ == Phase::preparing) {
        const auto liveSnap = worker_.snapshot();
        if (liveSnap.phase == Phase::preparing
            && liveSnap.sessionId == req.expectedSessionId) {
            postTerminalHudCancel(req.expectedSessionId, req.entryCloseSeq, stage);
        }
    }
}

bool App::tryRecoverPreparingHudPlacement(std::uint32_t sid,
                                          std::uint32_t closeSeq,
                                          HudPlacementSite site,
                                          const HudPlacementSnapshot& snap,
                                          bool forceRetireBeforeShow,
                                          DesktopGuidProofStatus guidProof) {
    if (destroying_ || retiringPresentedFrame_ || renderInProgress_ || pendingReveal_.active
        || isHudRevealOwnedForSession(sid, closeSeq)) {
        return false;
    }
    if (!canRevealOrRecoverPreparingHud(sid, closeSeq, worker_.snapshot())) {
        return false;
    }
    if (!preparingHudRecovery_.tryConsume(sid, closeSeq, kMaxPreparingHudPlacementRecoveries)) {
        return false;
    }
    const int attempt = preparingHudRecovery_.attemptsFor(sid, closeSeq);
    logHudPlacementDiagnostic(sid, phase_, HudPlacementOutcome::retryReveal, site, snap, 0, attempt, guidProof);
    const std::uint64_t genBefore = activeRevealGeneration_;
    show(WindowRevealMode::hudTopmostNoActivate, MonitorFollow::none, nullptr, sid, 0, false,
         forceRetireBeforeShow);
    return activeRevealGeneration_ != genBefore;
}

void App::repositionOrVerifyLockedHud(HMONITOR preferredMonitor) {
    if (!window_ || destroying_ || phase_ != Phase::locked) return;
    const std::uint32_t sid = sessionId_;
    const std::uint32_t entryCloseSeq = closeGate_.cancelTokenSeq;
    const std::uint64_t entryGen = activeRevealGeneration_;
    if (sid == 0 || !closeGate_.allowsShowFromWorker(lastAckedCancelToken_)) {
        return;
    }
    if (isSessionCancelPendingOrDelivered(sid, entryCloseSeq)) {
        retryPendingTerminalCancel();
        return;
    }

    const auto stillSameLocked = [&]() -> bool {
        return !destroying_
            && window_ != nullptr
            && entryGen == activeRevealGeneration_
            && !pendingReveal_.active
            && phase_ == Phase::locked
            && sessionId_ == sid
            && closeGate_.cancelTokenSeq == entryCloseSeq
            && closeGate_.allowsShowFromWorker(lastAckedCancelToken_)
            && !isSessionCancelPendingOrDelivered(sid, entryCloseSeq);
    };
    const auto isLiveLocked = [&]() -> bool {
        const auto liveSnap = worker_.snapshot();
        return liveSnap.phase == Phase::locked
            && liveSnap.sessionId == sid
            && closeGate_.allowsShowFromWorker(liveSnap.ackedCancelToken);
    };

    const HudPlacementSnapshot preSnap = sampleHudPlacementSnapshot(
        window_, false, false, /*includeDesktopGuid=*/false, /*skipComWhenWin32Unhealthy=*/true);
    if (!stillSameLocked()) return;
    if (!preSnap.isHudActiveAndTopmost()) {
        cancelPendingVeilSettle();
        if (isLiveLocked()) {
            logTerminalHudFailureOnce(sid, entryCloseSeq, phase_,
                                      HudPlacementSite::lockedTrayOpen, preSnap, 0, 0);
            postTerminalHudCancel(sid, entryCloseSeq, RenderFailureStage::hudDesktopPlacement);
        }
        return;
    }

    if (preferredMonitor) {
        MONITORINFO pmi{sizeof(pmi)};
        if (!GetMonitorInfoW(preferredMonitor, &pmi)) {
            preferredMonitor = nullptr;
        }
    }
    const HMONITOR targetMon = preferredMonitor ? preferredMonitor : preferredActiveMonitor(true);
    const HMONITOR currentMon = MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST);
    {
        ScopedRenderSuppress suppress(suppressingRender_);
        if (targetMon && targetMon != currentMon) {
            clampWindowToMonitor(targetMon, nullptr, true);
            if (isRendererReady()) {
                renderer_.invalidateBackdropCapture(true);
            }
        } else {
            clampWindowToMonitor(currentMon, nullptr, false);
        }
        if (stillSameLocked()) {
            SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            if (showsVeil(activeTargets_) && veil_ && IsWindowVisible(veil_)
                && GetWindow(window_, GW_HWNDNEXT) != veil_) {
                SetWindowPos(veil_, window_, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            }
        }
    }
    if (!stillSameLocked()) return;

    const HudPlacementSnapshot postSnap = sampleHudPlacementSnapshot(
        window_, false, false, /*includeDesktopGuid=*/false, /*skipComWhenWin32Unhealthy=*/true);
    if (!stillSameLocked()) return;
    if (!postSnap.isHudActiveAndTopmost()) {
        cancelPendingVeilSettle();
        if (isLiveLocked()) {
            logTerminalHudFailureOnce(sid, entryCloseSeq, phase_,
                                      HudPlacementSite::lockedTrayOpen, postSnap, 0, 0);
            postTerminalHudCancel(sid, entryCloseSeq, RenderFailureStage::hudDesktopPlacement);
        }
        return;
    }

    const RenderFrameResult res = renderCurrentFrame(true);
    if (res == RenderFrameResult::failed
        || (res == RenderFrameResult::rendered && !hasVisiblePresentedFrame())) {
        if (stillSameLocked() && isLiveLocked()) {
            postTerminalHudCancel(sid, entryCloseSeq, RenderFailureStage::frameRender);
        }
        return;
    }
    if (res == RenderFrameResult::rendered && stillSameLocked()) {
        const HudPlacementSnapshot postRenderSnap = sampleHudPlacementSnapshot(
            window_, false, false, /*includeDesktopGuid=*/false, /*skipComWhenWin32Unhealthy=*/true);
        if (!stillSameLocked()) return;
        if (!postRenderSnap.isHudActiveAndTopmost()) {
            cancelPendingVeilSettle();
            if (isLiveLocked()) {
                logTerminalHudFailureOnce(sid, entryCloseSeq, phase_,
                                          HudPlacementSite::lockedTrayOpen, postRenderSnap, 0, 0);
                postTerminalHudCancel(sid, entryCloseSeq, RenderFailureStage::hudDesktopPlacement);
            }
            return;
        }
        if (showsVeil(activeTargets_)
            && !isVeilSettleActiveForCurrentSession()
            && !isVeilVisibleOnActiveDesktop(veil_, true)) {
            if (stillSameLocked() && isLiveLocked()) {
                postTerminalHudCancel(sid, entryCloseSeq, RenderFailureStage::veilPlacement);
            }
        }
    }
}

void App::openFromTray(HMONITOR preferredMonitor) {
    applyWorkerSnapshot(SnapshotSyncMode::beforeExplicitOpen);
    const bool hudLockActive = (phase_ == Phase::preparing || phase_ == Phase::locked);
    if (!hudLockActive) {
        const std::uint64_t openSeq = windowTracker_.onExplicitOpenReadyOrDraining(sessionId_);
        refreshAutoStart(false);
        recomputeLayout();
        show(WindowRevealMode::interactiveActivate, MonitorFollow::always, preferredMonitor, 0, openSeq);
        return;
    }
    if (!closeGate_.allowsShowFromWorker(lastAckedCancelToken_)) {
        return;
    }
    const std::uint32_t shownSid = sessionId_;
    if (isSessionCancelPendingOrDelivered(shownSid, closeGate_.cancelTokenSeq)) {
        retryPendingTerminalCancel();
        return;
    }
    if (phase_ == Phase::locked) {
        repositionOrVerifyLockedHud(preferredMonitor);
        return;
    }
    show(WindowRevealMode::hudTopmostNoActivate, MonitorFollow::always, preferredMonitor, shownSid, 0, false);
}

void App::hideWindowSurface() {
    ScopedRenderSuppress suppress(suppressingRender_);
    activeRevealGeneration_ = ++revealGenerationSeq_;
    deferredShow_ = {};
    deferredFinishReveal_.reset();
    cancelPendingVeilSettle();
    cancelPendingReveal(false);
    isActive_ = false;
    hovered_ = HitTarget::none;
    pressed_ = HitTarget::none;
    trackingMouse_ = false;
    pendingBackdropPollBudget_.reset();
    backdropFollowupRepaintPosted_ = false;
    if (veil_) hideWindowNoActivate(veil_, false);
    if (window_) hideWindowNoActivate(window_, true);
    if (window_ && GetCapture() == window_) {
        ReleaseCapture();
    }
    if (isRendererReady()) {
        renderer_.setBackdropCaptureActive(false);
        renderer_.invalidateBackdropCapture(true);
        renderer_.invalidateWindowBackdrop();
    }
    clearStaleFocus();
    syncAnimationTimer();
}

void App::hideToTray() {
    ScopedRenderSuppress suppress(suppressingRender_);
    deferredShow_ = {};
    deferredFinishReveal_.reset();
    cancelPendingVeilSettle();
    cancelPendingReveal(false);
    stashedVerify_.clear();
    clearHudSessionLifecycleState(/*preserveCloseCancelRetry=*/true);
    windowTracker_.onExplicitClose();
    cancelShortcutRecording();
    if (page_ != AppPage::main) {
        page_ = AppPage::main;
        settingsScroll_ = 0.0f;
        lockGuardHint_ = false;
        lockNoteErrorText_.clear();
        shortcutFeedback_.clear();
        shortcutFeedbackError_ = false;
        recomputeLayout();
        uia_.notifyPhaseOrStatusChanged();
    }
    const auto token = closeGate_.beginClose();
    if (postWorkerCancel(Issue::cancelled, token)) {
        clearPendingCancelRetry();
    } else {
        pendingCancelRetry_.armCloseAll(Issue::cancelled, token);
        ++closeCancelRetryArmedCount_;
        lastArmedCloseCancelRetryToken_ = token;
        if (window_ && !destroying_) {
            SetTimer(window_, cancelRetryTimerId, kVirtualDesktopRevealPollIntervalMs, nullptr);
        }
    }
    hideWindowSurface();
}

std::wstring App::currentStatusText() const {
    const Shortcut shownShortcut = (phase_ == Phase::ready) ? settings_.lockShortcut : activeShortcut_;
    const std::wstring chord = formatShortcut(shownShortcut);
    if (phase_ == Phase::locked) {
        std::wstring unlock = allowsPointerUnlock(activeTargets_)
            ? (L"Hold " + chord + L" for 2 seconds or click End Cleaning.")
            : (L"Hold " + chord + L" for 2 seconds to unlock.");
        if (activeTargets_.keyboard && bluetoothKeyboards_.hasNotice()) {
            const auto notice = bluetoothKeyboards_.notice();
            return notice.title + L". " + notice.reconnect + L". " + unlock;
        }
        return unlock;
    }
    if (phase_ == Phase::preparing) {
        return activeTargets_.pointer
            ? (L"Release " + chord + L" and any mouse buttons.")
            : (L"Release " + chord + L" to start cleaning.");
    }
    if (issue_ != Issue::none) return issueText(issue_, shownShortcut);
    return L"Press " + chord + L", then release to lock. Hold 2s to unlock.";
}

std::wstring App::currentPrimaryActionText() const {
    if (phase_ == Phase::ready || phase_ == Phase::draining) return L"Start Cleaning";
    if (phase_ == Phase::locked) return L"End Cleaning";
    return L"Cancel";
}

std::wstring App::currentAutoStartSubtext() const {
    if (autoStartStatus_.lastError == AutoStartError::pathTooLong) {
        return L"App path exceeds Windows 260-char Run limit";
    }
    if (autoStartStatus_.lastError == AutoStartError::accessDenied) {
        return L"Permission denied reading or updating startup";
    }
    if (autoStartStatus_.runReadFailed) {
        return L"Startup status couldn't be confirmed";
    }
    switch (autoStartStatus_.visualState()) {
    case AutoStartVisualState::on:
        return L"Starts hidden in tray when you sign in";
    case AutoStartVisualState::disabledByWindows:
        return L"Disabled in Windows Startup Apps";
    case AutoStartVisualState::indeterminate:
        if (autoStartStatus_.runEntryPresent && !autoStartStatus_.runEntryMatchesCommand) {
            return L"Points to a different app location or flags";
        }
        return L"Startup status couldn't be confirmed";
    case AutoStartVisualState::off:
    default:
        return L"Off \u2014 start manually or enable for login";
    }
}

std::wstring App::currentLockNoteText() const {
    if (!lockNoteErrorText_.empty()) return lockNoteErrorText_;
    if (lockGuardHint_) return L"At least one item must stay selected.";
    if (settings_.targets.keyboard && settings_.targets.pointer) {
        return L"Auto-unlocks in 1:00 \u00B7 Hold shortcut for 2s to unlock";
    }
    if (settings_.targets.keyboard) {
        return L"Auto-unlocks in 10:00 \u00B7 Mouse stays active";
    }
    return L"Auto-unlocks in 1:00 \u00B7 Keyboard stays active while wiping trackpad or mouse";
}

std::wstring App::currentShortcutFeedback() const {
    if (!shortcutFeedback_.empty()) return shortcutFeedback_;
    if (recordingShortcut_) return L"Press a combination with Ctrl + another modifier + letter, number, or Space (Esc to cancel).";
    if (!shortcutAvailable_) return L"Current shortcut is in use by another app. Click Change to pick another.";
    return L"Requires Ctrl + another modifier (Alt/Shift) + letter, number, or Space.";
}

bool App::currentShortcutFeedbackIsError() const {
    if (!shortcutFeedback_.empty()) return shortcutFeedbackError_;
    return !recordingShortcut_ && !shortcutAvailable_;
}

GlassViewModel App::buildViewModel() const {
    const LockTargets displayTargets = (phase_ == Phase::ready) ? settings_.targets : activeTargets_;
    const Shortcut displayShortcut = (phase_ == Phase::ready) ? settings_.lockShortcut : activeShortcut_;

    GlassViewModel vm{};
    vm.phase = phase_;
    vm.page = (phase_ == Phase::ready) ? page_ : AppPage::main;
    vm.targets = displayTargets;
    vm.issue = issue_;
    vm.seconds = seconds_;
    vm.holdPercent = hold_;

    const float totalSec = static_cast<float>(timeLimit(displayTargets).count());
    if (phase_ == Phase::locked && totalSec > 0.0f) {
        float smoothSec = static_cast<float>(seconds_);
        if (!reducedMotion_ && lastSecondTick_ > 0 && seconds_ == lastAnchorSeconds_ && seconds_ > 0) {
            const float elapsedSec = static_cast<float>(GetTickCount64() - lastSecondTick_) / 1000.0f;
            smoothSec = std::max(static_cast<float>(seconds_ - 1),
                                 static_cast<float>(seconds_) - std::clamp(elapsedSec, 0.0f, 1.0f));
        }
        vm.remainingRatio = std::clamp(smoothSec / totalSec, 0.0f, 1.0f);
    } else {
        vm.remainingRatio = 1.0f;
    }

    vm.statusText = currentStatusText();
    if (phase_ == Phase::locked && activeTargets_.keyboard) {
        auto notice = bluetoothKeyboards_.notice();
        vm.bluetoothNoticeTitle = std::move(notice.title);
        vm.bluetoothNoticeHint = std::move(notice.reconnect);
    }
    vm.primaryActionText = currentPrimaryActionText();
    vm.shortcutLabel = formatShortcut(displayShortcut);
    vm.shortcutParts = formatShortcutParts(displayShortcut);

    vm.recordingShortcut = recordingShortcut_;
    vm.recordingPreviewParts = recordingPreviewParts_;
    vm.shortcutFeedback = currentShortcutFeedback();
    vm.shortcutFeedbackError = currentShortcutFeedbackIsError();
    vm.canResetShortcut = (settings_.lockShortcut != Shortcut::defaultLock());
    vm.lockNoteText = currentLockNoteText();
    vm.lockNoteError = lockGuardHint_ || !lockNoteErrorText_.empty();

    vm.autoStartSubtext = currentAutoStartSubtext();
    vm.autoStartState = autoStartStatus_.visualState();
    vm.showStartupLink = autoStartStatus_.needsStartupSettingsLink();
    vm.hasLog = !diagnostics_.latestLog().empty();
    vm.diagnosticsIncomplete = diagnostics_.incomplete();

    vm.hovered = hovered_;
    vm.pressed = pressed_;
    vm.focused = focused_;
    vm.showFocusRing = showFocusRing_;

    vm.isActive = isActive_ && (phase_ == Phase::ready || phase_ == Phase::draining);
    vm.isDark = isDark_;
    vm.transparencyEnabled = transparencyEnabled_;
    vm.highContrast = highContrast_;
    vm.reducedMotion = reducedMotion_;
    vm.win11BackdropSupported = win11Backdrop_;
    vm.pulsePhase = pulsePhase_;
    vm.urgencyMix = (phase_ == Phase::locked && seconds_ <= 10)
        ? (reducedMotion_ ? 1.0f : urgencyMix_)
        : (reducedMotion_ ? 0.0f : urgencyMix_);
    vm.togglePos = togglePos_;
    vm.dpi = dpi_;
    return vm;
}

App::RenderFrameResult App::renderCurrentFrame(bool callerHandlesStashedVerify) {
    if (destroying_ || !window_) return RenderFrameResult::failed;
    if (renderInProgress_) {
        deferredRenderRequested_ = true;
        return RenderFrameResult::deferred;
    }
    if (suppressingRender_ || pendingReveal_.active || rendererState_ == RendererState::initializing) {
        return RenderFrameResult::deferred;
    }
    if (deferredFinishReveal_.has_value()) {
        const PendingReveal deferredReq = *std::exchange(deferredFinishReveal_, std::nullopt);
        deferredRenderRequested_ = false;
        if (!destroying_ && !pendingReveal_.active && deferredReq.generation == activeRevealGeneration_) {
            finishReveal(deferredReq);
            return RenderFrameResult::deferred;
        }
    }
    if (!IsWindowVisible(window_)) return RenderFrameResult::failed;
    if (options_.testFailRenderPreparing && phase_ == Phase::preparing) {
        ++renderFailCount_;
        return RenderFrameResult::failed;
    }
    if (options_.testFailRenderLocked && phase_ == Phase::locked) {
        ++renderFailCount_;
        return RenderFrameResult::failed;
    }
    if (!ensureRendererInitialized()) {
        ++renderFailCount_;
        return RenderFrameResult::failed;
    }
    if (destroying_ || !window_) return RenderFrameResult::failed;
    if (suppressingRender_ || pendingReveal_.active) return RenderFrameResult::deferred;
    if (!IsWindowVisible(window_)) return RenderFrameResult::failed;

    const std::uint64_t entryGen = activeRevealGeneration_;
    bool capturedPreRenderGuid = false;
    bool preRenderHasGuid = false;
    GUID preRenderGuid{};
    if (!callerHandlesStashedVerify && !activeFinish_.active
        && phase_ == Phase::preparing && sessionId_ != 0
        && !isHudRevealOwnedForSession(sessionId_, closeGate_.cancelTokenSeq)
        && !isSessionCancelPendingOrDelivered(sessionId_, closeGate_.cancelTokenSeq)
        && closeGate_.allowsShowFromWorker(lastAckedCancelToken_)
        && stashedVerify_.matches(sessionId_, closeGate_.cancelTokenSeq)) {
        preRenderHasGuid = queryHwndVirtualDesktopId(window_, preRenderGuid);
        capturedPreRenderGuid = true;
        if (destroying_ || !window_) return RenderFrameResult::failed;
        if (suppressingRender_ || pendingReveal_.active || entryGen != activeRevealGeneration_) {
            return RenderFrameResult::deferred;
        }
        if (!IsWindowVisible(window_)) return RenderFrameResult::failed;
    }

    bool failedInLoop = false;
    {
        ScopedBoolFlag inProgress(renderInProgress_);
        for (int pass = 0; pass < kMaxDeferredRenderPasses; ++pass) {
            deferredRenderRequested_ = false;
            if (pass > 0) {
                if ((options_.testFailRenderPreparing && phase_ == Phase::preparing)
                    || (options_.testFailRenderLocked && phase_ == Phase::locked)) {
                    ++renderFailCount_;
                    failedInLoop = true;
                    break;
                }
            }
            if (options_.testSimulateDeviceLoss && phase_ == Phase::locked && !simulatedLossFired_) {
                simulatedLossFired_ = true;
                renderer_.simulateDeviceLoss(options_.testSimulateDeviceLossGdi);
            }
            bool ok = false;
            {
                ScopedRenderSuppress suppress(suppressingRender_);
                ok = renderer_.render(buildViewModel(), layout_);
            }
            if (!ok) {
                ++renderFailCount_;
                failedInLoop = true;
                break;
            }
            if (phase_ == Phase::ready || phase_ == Phase::draining) {
                ++readyFramePaintCount_;
            }
            if (options_.testHooks && options_.testInjectTrayOpenDuringRender
                && !testInjectedTrayOpenDuringRenderOnce_ && phase_ == Phase::preparing) {
                testInjectedTrayOpenDuringRenderOnce_ = true;
                openFromTray(nullptr);
            }
            if (deferredShow_.pending || deferredFinishReveal_.has_value()) {
                break;
            }
            if (!deferredRenderRequested_ || destroying_ || suppressingRender_
                || pendingReveal_.active || !window_ || !IsWindowVisible(window_)) {
                break;
            }
        }
    }

    const auto syncPostRenderBackdropFollowup = [&]() {
        if (destroying_ || !window_ || !IsWindowVisible(window_) || !isRendererReady()) {
            return;
        }
        if (renderer_.consumeNeedsBackdropFollowupRepaint()) {
            if (!backdropFollowupRepaintPosted_) {
                backdropFollowupRepaintPosted_ = true;
                if (!PostMessageW(window_, backdropFollowupRepaintMessage, 0, 0)) {
                    backdropFollowupRepaintPosted_ = false;
                }
            }
        }
        if (renderer_.hasPendingHostBackdropEffect() || pendingBackdropPollBudget_.isArmed()) {
            syncAnimationTimer();
        }
    };

    if (deferredShow_.pending) {
        const DeferredShowRequest deferred = std::exchange(deferredShow_, {});
        deferredRenderRequested_ = false;
        const std::uint64_t genBefore = activeRevealGeneration_;
        if (!destroying_) {
            show(deferred.revealMode,
                 deferred.follow,
                 deferred.preferredMonitor,
                 deferred.expectedSessionId,
                 deferred.expectedOpenSeq,
                 deferred.isNewSessionForHud,
                 deferred.forceRetireBeforeShow);
        }
        if (activeRevealGeneration_ != genBefore) {
            ++deferredShowReplayCount_;
            return RenderFrameResult::deferred;
        }
    }

    if (deferredFinishReveal_.has_value()) {
        const PendingReveal deferredReq = *std::exchange(deferredFinishReveal_, std::nullopt);
        deferredRenderRequested_ = false;
        if (!destroying_ && !pendingReveal_.active && deferredReq.generation == activeRevealGeneration_) {
            finishReveal(deferredReq);
            return RenderFrameResult::deferred;
        }
        if (failedInLoop) return RenderFrameResult::failed;
        syncPostRenderBackdropFollowup();
        return RenderFrameResult::rendered;
    }

    if (failedInLoop) {
        deferredRenderRequested_ = false;
        if (!callerHandlesStashedVerify && !activeFinish_.active && !destroying_
            && !suppressingRender_ && !pendingReveal_.active
            && entryGen == activeRevealGeneration_
            && phase_ == Phase::preparing && sessionId_ != 0
            && !isHudRevealOwnedForSession(sessionId_, closeGate_.cancelTokenSeq)
            && !isSessionCancelPendingOrDelivered(sessionId_, closeGate_.cancelTokenSeq)
            && closeGate_.allowsShowFromWorker(lastAckedCancelToken_)
            && stashedVerify_.matches(sessionId_, closeGate_.cancelTokenSeq)) {
            const std::uint32_t sid = sessionId_;
            const std::uint32_t closeSeq = closeGate_.cancelTokenSeq;
            if (canRevealOrRecoverPreparingHud(sid, closeSeq, worker_.snapshot())) {
                postTerminalHudCancel(sid, closeSeq, RenderFailureStage::frameRender);
            }
        }
        return RenderFrameResult::failed;
    }

    if (std::exchange(deferredRenderRequested_, false)
        && !destroying_ && !suppressingRender_ && !pendingReveal_.active
        && window_ && IsWindowVisible(window_)) {
        InvalidateRect(window_, nullptr, FALSE);
    }

    syncPostRenderBackdropFollowup();

    if (!callerHandlesStashedVerify && !activeFinish_.active && !destroying_
        && !suppressingRender_ && !pendingReveal_.active
        && entryGen == activeRevealGeneration_
        && phase_ == Phase::preparing && sessionId_ != 0
        && !isHudRevealOwnedForSession(sessionId_, closeGate_.cancelTokenSeq)
        && !isSessionCancelPendingOrDelivered(sessionId_, closeGate_.cancelTokenSeq)
        && closeGate_.allowsShowFromWorker(lastAckedCancelToken_)
        && stashedVerify_.matches(sessionId_, closeGate_.cancelTokenSeq)) {
        const std::uint32_t sid = sessionId_;
        const std::uint32_t closeSeq = closeGate_.cancelTokenSeq;
        if (!capturedPreRenderGuid) {
            if (window_ && IsWindowVisible(window_)) {
                InvalidateRect(window_, nullptr, FALSE);
            }
            return RenderFrameResult::rendered;
        }
        const bool presentedBeforeVerify = hasVisiblePresentedFrame();
        if (!presentedBeforeVerify) {
            if (canRevealOrRecoverPreparingHud(sid, closeSeq, worker_.snapshot())) {
                postTerminalHudCancel(sid, closeSeq, RenderFailureStage::frameRender);
            }
            return RenderFrameResult::rendered;
        }
        const HudPlacementSnapshot postSnap = sampleHudPlacementSnapshot(window_);
        const auto stillOwnedForVerify = [&]() -> bool {
            return !destroying_
                && !activeFinish_.active
                && !suppressingRender_
                && !pendingReveal_.active
                && entryGen == activeRevealGeneration_
                && phase_ == Phase::preparing
                && sessionId_ == sid
                && closeGate_.cancelTokenSeq == closeSeq
                && closeGate_.allowsShowFromWorker(lastAckedCancelToken_)
                && !isHudRevealOwnedForSession(sid, closeSeq)
                && !isSessionCancelPendingOrDelivered(sid, closeSeq);
        };
        if (stillOwnedForVerify()) {
            const bool provenanceOk = hasConsistentDesktopProvenance(
                preRenderHasGuid, preRenderGuid, postSnap.hasActualDesktopGuid, postSnap.actualDesktopGuid);
            const DesktopGuidProofStatus verifyGuidProof = classifyGuidProofStatus(
                preRenderHasGuid, preRenderGuid, postSnap.hasActualDesktopGuid, postSnap.actualDesktopGuid);
            if (!postSnap.isHudActiveAndTopmost() || !provenanceOk) {
                if (tryRecoverPreparingHudPlacement(sid, closeSeq, HudPlacementSite::renderVerify, postSnap,
                                                    /*forceRetireBeforeShow=*/!provenanceOk, verifyGuidProof)) {
                    return RenderFrameResult::deferred;
                }
                if (stillOwnedForVerify()
                    && canRevealOrRecoverPreparingHud(sid, closeSeq, worker_.snapshot())) {
                    logTerminalHudFailureOnce(sid, closeSeq, phase_,
                                              HudPlacementSite::renderVerify, postSnap, 0,
                                              preparingHudRecovery_.attemptsFor(sid, closeSeq),
                                              verifyGuidProof);
                    postTerminalHudCancel(sid, closeSeq, RenderFailureStage::hudVerify);
                }
            } else {
                const auto liveSnap = worker_.snapshot();
                if (canRevealOrRecoverPreparingHud(sid, closeSeq, liveSnap)) {
                    if (!hasVisiblePresentedFrame()) {
                        postTerminalHudCancel(sid, closeSeq, RenderFailureStage::frameRender);
                    } else {
                        if (postSnap.hasActualDesktopGuid) {
                            lastPresentedDesktopId_ = postSnap.actualDesktopGuid;
                            hasLastPresentedDesktopId_ = true;
                        }
                        std::uint32_t verifySeq = 0;
                        if (stashedVerify_.consume(sid, closeSeq, verifySeq)) {
                            confirmHudRenderedChecked(sid, closeSeq, verifySeq);
                        }
                    }
                }
            }
        }
    }
    return RenderFrameResult::rendered;
}

void App::openSettingsPage() {
    if (phase_ != Phase::ready) return;
    page_ = AppPage::settings;
    settingsScroll_ = 0.0f;
    lockGuardHint_ = false;
    lockNoteErrorText_.clear();
    shortcutFeedback_.clear();
    shortcutFeedbackError_ = false;
    hovered_ = HitTarget::none;
    pressed_ = HitTarget::none;
    refreshAutoStart(false);
    recomputeLayout();
    clearStaleFocus();
    uia_.notifyPhaseOrStatusChanged();
    if (IsWindowVisible(window_)) renderCurrentFrame();
}

void App::closeSettingsPage() {
    cancelShortcutRecording();
    if (page_ == AppPage::main) return;
    page_ = AppPage::main;
    settingsScroll_ = 0.0f;
    lockGuardHint_ = false;
    lockNoteErrorText_.clear();
    shortcutFeedback_.clear();
    shortcutFeedbackError_ = false;
    hovered_ = HitTarget::none;
    pressed_ = HitTarget::none;
    recomputeLayout();
    clearStaleFocus();
    uia_.notifyPhaseOrStatusChanged();
    if (IsWindowVisible(window_)) renderCurrentFrame();
}

void App::toggleLockTarget(bool isKeyboard) {
    if (phase_ != Phase::ready) return;
    LockTargets next = settings_.targets;
    if (isKeyboard) next.keyboard = !next.keyboard;
    else next.pointer = !next.pointer;

    if (!next.any()) {
        lockNoteErrorText_.clear();
        lockGuardHint_ = true;
        if (IsWindowVisible(window_)) renderCurrentFrame();
        return;
    }

    if (!settingsStore_.saveTargets(next)) {
        lockGuardHint_ = false;
        lockNoteErrorText_ = L"Could not save lock preference.";
        if (IsWindowVisible(window_)) renderCurrentFrame();
        return;
    }

    const ToggleState prevKb = settings_.targets.keyboard ? ToggleState_On : ToggleState_Off;
    const ToggleState prevPtr = settings_.targets.pointer ? ToggleState_On : ToggleState_Off;
    lockGuardHint_ = false;
    lockNoteErrorText_.clear();
    settings_.targets = next;
    activeTargets_ = next;
    worker_.setTargets(next);
    recomputeLayout();
    uia_.notifyToggleChanged(UiaNodeId::lockKeyboardToggle, prevKb,
                             next.keyboard ? ToggleState_On : ToggleState_Off);
    uia_.notifyToggleChanged(UiaNodeId::lockPointerToggle, prevPtr,
                             next.pointer ? ToggleState_On : ToggleState_Off);
    if (IsWindowVisible(window_)) renderCurrentFrame();
}

void App::beginShortcutRecording() {
    if (phase_ != Phase::ready || page_ != AppPage::settings) return;
    shortcutFeedback_.clear();
    shortcutFeedbackError_ = false;
    SetForegroundWindow(window_);
    SetFocus(window_);
    worker_.startRecordingShortcut();
}

void App::cancelShortcutRecording() {
    worker_.stopRecordingShortcut();
}

void App::toggleAutoStartAction() {
    if (phase_ != Phase::ready) return;
    const auto prev = toUiaToggleState(autoStartStatus_.visualState());
    const bool turnOn = (autoStartStatus_.visualState() != AutoStartVisualState::on);
    autoStartStatus_ = autoStart_.setEnabled(turnOn);
    const auto nextState = autoStartStatus_.visualState();
    if (reducedMotion_) {
        togglePos_ = (nextState == AutoStartVisualState::on) ? 1.0f
                   : (nextState == AutoStartVisualState::indeterminate ? 0.5f : 0.0f);
    }
    recomputeLayout();
    clearStaleFocus();
    uia_.notifyToggleChanged(UiaNodeId::autoStartToggle, prev, toUiaToggleState(nextState));
    syncAnimationTimer();
    if (IsWindowVisible(window_)) renderCurrentFrame();
}

bool App::isTargetVisible(HitTarget target) const {
    const bool ready = (phase_ == Phase::ready || phase_ == Phase::draining);
    const bool onSettings = ready && (page_ == AppPage::settings);
    const bool onMain = ready && (page_ == AppPage::main);
    switch (target) {
    case HitTarget::settingsButton:
    case HitTarget::lockSummaryCard:
    case HitTarget::viewLog:
        return onMain;
    case HitTarget::backButton:
    case HitTarget::lockKeyboardSwitch:
    case HitTarget::lockPointerSwitch:
    case HitTarget::shortcutRecordButton:
    case HitTarget::shortcutResetButton:
    case HitTarget::autoStartSwitch:
        return onSettings;
    case HitTarget::startupSettings:
        return onSettings && autoStartStatus_.needsStartupSettingsLink();
    case HitTarget::primaryAction:
        return !onSettings && !layout_.primaryActionRect.empty();
    case HitTarget::closeButton:
        return !layout_.closeButtonRect.empty();
    default:
        return false;
    }
}

bool App::isTargetEnabled(HitTarget target) const {
    if (!isTargetVisible(target)) return false;
    switch (target) {
    case HitTarget::settingsButton:
    case HitTarget::lockSummaryCard:
    case HitTarget::backButton:
    case HitTarget::lockKeyboardSwitch:
    case HitTarget::lockPointerSwitch:
    case HitTarget::shortcutRecordButton:
    case HitTarget::autoStartSwitch:
        return phase_ == Phase::ready;
    case HitTarget::shortcutResetButton:
        return phase_ == Phase::ready && !recordingShortcut_
            && settings_.lockShortcut != Shortcut::defaultLock();
    case HitTarget::startupSettings:
        return phase_ == Phase::ready && autoStartStatus_.needsStartupSettingsLink();
    case HitTarget::viewLog:
        return phase_ == Phase::ready && !diagnostics_.latestLog().empty();
    case HitTarget::primaryAction:
        return phase_ != Phase::draining;
    case HitTarget::closeButton:
        return true;
    default:
        return false;
    }
}

void App::clearStaleFocus() {
    if (focused_ == HitTarget::none) return;
    if (!window_ || !IsWindowVisible(window_) || !isTargetEnabled(focused_)) {
        focused_ = HitTarget::none;
        showFocusRing_ = false;
    }
}

void App::invokeTarget(HitTarget target) {
    if (!window_ || !IsWindowVisible(window_) || !isTargetEnabled(target)) return;
    switch (target) {
    case HitTarget::closeButton:
        hideToTray();
        break;
    case HitTarget::settingsButton:
    case HitTarget::lockSummaryCard:
        openSettingsPage();
        break;
    case HitTarget::backButton:
        closeSettingsPage();
        break;
    case HitTarget::primaryAction:
        if (phase_ == Phase::ready) {
            worker_.start(settings_.targets);
        } else if (phase_ == Phase::preparing || phase_ == Phase::locked) {
            (void)worker_.cancelSession(sessionId_, Issue::cancelled);
        }
        break;
    case HitTarget::viewLog:
        openDiagnostics();
        break;
    case HitTarget::lockKeyboardSwitch:
        toggleLockTarget(true);
        break;
    case HitTarget::lockPointerSwitch:
        toggleLockTarget(false);
        break;
    case HitTarget::shortcutRecordButton:
        if (recordingShortcut_) cancelShortcutRecording();
        else beginShortcutRecording();
        break;
    case HitTarget::shortcutResetButton:
        worker_.resetShortcutToDefault();
        break;
    case HitTarget::autoStartSwitch:
        toggleAutoStartAction();
        break;
    case HitTarget::startupSettings:
        AutoStart::openStartupSettings(window_);
        break;
    default:
        break;
    }
}

void App::openDiagnostics() {
    if (phase_ != Phase::ready) return;
    const auto path = diagnostics_.latestLog();
    if (path.empty()) return;
    const auto arguments = L"\"" + path + L"\"";
    wchar_t system[MAX_PATH]{};
    if (const auto size = GetSystemDirectoryW(system, static_cast<UINT>(std::size(system)));
        size && size < std::size(system)) {
        const auto editor = std::wstring(system) + L"\\notepad.exe";
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(window_, L"open", editor.c_str(), arguments.c_str(),
                                                     nullptr, SW_SHOWNORMAL)) > 32) return;
    }
    MessageBoxW(window_, path.c_str(), L"Cleaning log location", MB_OK);
}

std::vector<HitTarget> App::focusableTargets() const {
    static constexpr HitTarget order[] = {
        HitTarget::backButton,
        HitTarget::lockSummaryCard,
        HitTarget::primaryAction,
        HitTarget::lockKeyboardSwitch,
        HitTarget::lockPointerSwitch,
        HitTarget::shortcutRecordButton,
        HitTarget::shortcutResetButton,
        HitTarget::autoStartSwitch,
        HitTarget::startupSettings,
        HitTarget::viewLog,
        HitTarget::settingsButton,
        HitTarget::closeButton
    };
    std::vector<HitTarget> out;
    for (HitTarget t : order) {
        if (isTargetEnabled(t)) out.push_back(t);
    }
    return out;
}

void App::ensureFocusedVisibleInSettings() {
    if (page_ != AppPage::settings || layout_.settingsMaxScroll <= 0.0f) return;
    DipRect targetR{};
    switch (focused_) {
    case HitTarget::lockKeyboardSwitch: targetR = layout_.lockCardRect; break;
    case HitTarget::lockPointerSwitch: targetR = layout_.lockCardRect; break;
    case HitTarget::shortcutRecordButton:
    case HitTarget::shortcutResetButton: targetR = layout_.shortcutCardRect; break;
    case HitTarget::autoStartSwitch:
    case HitTarget::startupSettings: targetR = layout_.autoStartCardRect; break;
    default: return;
    }
    if (targetR.top < layout_.settingsViewportRect.top) {
        settingsScroll_ = std::max(0.0f, settingsScroll_ - (layout_.settingsViewportRect.top - targetR.top));
        recomputeLayout();
    } else if (targetR.bottom > layout_.settingsViewportRect.bottom) {
        settingsScroll_ = std::min(layout_.settingsMaxScroll,
                                   settingsScroll_ + (targetR.bottom - layout_.settingsViewportRect.bottom));
        recomputeLayout();
    }
}

void App::cycleFocus(bool reverse) {
    const auto targets = focusableTargets();
    if (targets.empty()) return;
    showFocusRing_ = true;
    auto it = std::find(targets.begin(), targets.end(), focused_);
    if (it == targets.end()) {
        focused_ = reverse ? targets.back() : targets.front();
    } else {
        const std::ptrdiff_t idx = std::distance(targets.begin(), it);
        const std::ptrdiff_t n = static_cast<std::ptrdiff_t>(targets.size());
        focused_ = targets[static_cast<std::size_t>((idx + (reverse ? -1 : 1) + n) % n)];
    }
    ensureFocusedVisibleInSettings();
    uia_.notifyFocusChanged(hitToUia(focused_));
    if (IsWindowVisible(window_)) renderCurrentFrame();
}

HICON App::trayIconForPhase() const {
    if (phase_ == Phase::locked && trayLocked_) return trayLocked_;
    if (iconSmall_) return iconSmall_;
    return LoadIconW(nullptr, IDI_APPLICATION);
}

void App::addTray() {
    if (isIsolatedTestInstance()) return;
    NOTIFYICONDATAW item{sizeof(item)};
    item.hWnd = window_;
    item.uID = trayId;
    item.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    item.uCallbackMessage = trayMessage;
    item.hIcon = trayIconForPhase();
    wcscpy_s(item.szTip, phase_ == Phase::locked ? L"KeyboardClean \u2014 Cleaning Mode Active" : appName);
    Shell_NotifyIconW(NIM_ADD, &item);
}

void App::updateTray() {
    const bool locked = phase_ == Phase::locked;
    HICON smallIcon = trayIconForPhase();
    HICON bigIcon = locked && lockedBig_ ? lockedBig_ : (iconBig_ ? iconBig_ : smallIcon);
    if (window_) {
        SendMessageW(window_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(bigIcon));
        SendMessageW(window_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));
    }
    if (isIsolatedTestInstance()) return;
    NOTIFYICONDATAW item{sizeof(item)};
    item.hWnd = window_;
    item.uID = trayId;
    item.uFlags = NIF_ICON | NIF_TIP;
    item.hIcon = smallIcon;
    wcscpy_s(item.szTip, locked ? L"KeyboardClean \u2014 Cleaning Mode Active" : appName);
    Shell_NotifyIconW(NIM_MODIFY, &item);
}

void App::trayMenu() {
    applyWorkerSnapshot(SnapshotSyncMode::normal);
    refreshAutoStart(false);
    const std::uint32_t menuSessionId = sessionId_;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    AppendMenuW(menu, MF_STRING, trayOpen, L"Open KeyboardClean");
    if (phase_ == Phase::ready) {
        const std::wstring start = L"Start Cleaning (" + escapeMenuAmpersands(targetsSummary(settings_.targets))
                                 + L")\t" + formatShortcut(settings_.lockShortcut);
        AppendMenuW(menu, MF_STRING, trayStart, start.c_str());
    } else {
        AppendMenuW(menu, phase_ == Phase::draining ? MF_GRAYED : MF_STRING, trayEnd, L"End Cleaning");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (phase_ == Phase::ready ? MF_ENABLED : MF_GRAYED), openSettings, L"Settings...");
    AppendMenuW(menu, MF_STRING | (phase_ == Phase::ready && !diagnostics_.latestLog().empty() ? 0 : MF_GRAYED),
                openLog, L"View Last Cleaning Log");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, trayExit, L"Exit");

    POINT pos{};
    GetCursorPos(&pos);
    const HMONITOR menuMon = MonitorFromPoint(pos, MONITOR_DEFAULTTONEAREST);
    SetForegroundWindow(window_);
    const auto choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pos.x, pos.y, 0, window_, nullptr);
    DestroyMenu(menu);
    if (choice) {
        pendingTrayCommands_.push_back(TrayCommandPayload{static_cast<UINT>(choice), menuMon, menuSessionId});
        if (!PostMessageW(window_, trayCommandMessage, 0, 0)) {
            pendingTrayCommands_.pop_back();
        }
    }
    PostMessageW(window_, WM_NULL, 0, 0);
}

bool App::handleCommand(UINT command, HMONITOR preferredMonitor, std::uint32_t targetSessionId) {
    switch (command) {
    case startButton:
        if (phase_ == Phase::ready) {
            worker_.start(settings_.targets);
        } else if (phase_ == Phase::preparing || phase_ == Phase::locked) {
            (void)worker_.cancelSession(sessionId_, Issue::cancelled);
        }
        return true;
    case trayStart:
        if (phase_ == Phase::ready) {
            worker_.start(settings_.targets, preferredMonitor);
        }
        return true;
    case trayEnd: {
        const std::uint32_t sid = (targetSessionId != 0) ? targetSessionId : sessionId_;
        if (sid != 0) {
            (void)worker_.cancelSession(sid, Issue::cancelled);
        }
        return true;
    }
    case trayOpen:
        openFromTray(preferredMonitor);
        return true;
    case openSettings: {
        applyWorkerSnapshot(SnapshotSyncMode::beforeSettingsOpen);
        if (phase_ != Phase::ready) return true;
        const std::uint64_t openSeq = windowTracker_.onExplicitOpenReadyOrDraining(sessionId_);
        openSettingsPage();
        show(WindowRevealMode::interactiveActivate, MonitorFollow::always, preferredMonitor, 0, openSeq);
        return true;
    }
    case closeSettings:
        if (phase_ != Phase::ready) return true;
        closeSettingsPage();
        return true;
    case toggleLockKeyboard:
        if (phase_ != Phase::ready) return true;
        toggleLockTarget(true);
        return true;
    case toggleLockPointer:
        if (phase_ != Phase::ready) return true;
        toggleLockTarget(false);
        return true;
    case resetShortcut:
        if (phase_ != Phase::ready) return true;
        if (!recordingShortcut_ && settings_.lockShortcut != Shortcut::defaultLock()) {
            worker_.resetShortcutToDefault();
        }
        return true;
    case trayExit:
        DestroyWindow(window_);
        return true;
    case openLog:
        if (phase_ != Phase::ready) return true;
        openDiagnostics();
        return true;
    case toggleAutoStart:
        if (phase_ != Phase::ready) return true;
        toggleAutoStartAction();
        return true;
    case openStartupSettings:
        if (phase_ != Phase::ready) return true;
        AutoStart::openStartupSettings(window_);
        return true;
    case closeToTray:
        hideToTray();
        return true;
    default:
        return false;
    }
}

// --- UiaHostCallback implementation ---
bool App::uiaIsVisible(UiaNodeId id) const {
    if (id == UiaNodeId::root) return true;
    const bool ready = (phase_ == Phase::ready || phase_ == Phase::draining);
    const bool onSettings = ready && (page_ == AppPage::settings);
    if (id == UiaNodeId::countdownText) return phase_ == Phase::locked;
    if (id == UiaNodeId::statusText) return !onSettings && !layout_.statusStripRect.empty();
    return isTargetVisible(uiaToHit(id));
}

bool App::uiaIsEnabled(UiaNodeId id) const {
    if (id == UiaNodeId::root || id == UiaNodeId::countdownText || id == UiaNodeId::statusText) {
        return uiaIsVisible(id);
    }
    return isTargetEnabled(uiaToHit(id));
}

DipRect App::dipRectForNode(UiaNodeId id) const {
    DipRect dr{};
    switch (id) {
    case UiaNodeId::settingsButton: dr = layout_.settingsButtonRect; break;
    case UiaNodeId::backButton: dr = layout_.backButtonRect; break;
    case UiaNodeId::lockSummary: dr = layout_.lockSummaryRect; break;
    case UiaNodeId::statusText: dr = layout_.statusStripRect; break;
    case UiaNodeId::countdownText: dr = layout_.countdownTextRect; break;
    case UiaNodeId::primaryAction: dr = layout_.primaryActionRect; break;
    case UiaNodeId::viewLog: dr = layout_.viewLogRect; break;
    case UiaNodeId::closeButton: dr = layout_.closeButtonRect; break;
    case UiaNodeId::lockKeyboardToggle: dr = layout_.lockKeyboardSwitchRect; break;
    case UiaNodeId::lockPointerToggle: dr = layout_.lockPointerSwitchRect; break;
    case UiaNodeId::shortcutRecordButton: dr = layout_.shortcutRecordRect; break;
    case UiaNodeId::shortcutResetButton: dr = layout_.shortcutResetRect; break;
    case UiaNodeId::autoStartToggle: dr = layout_.autoStartSwitchRect; break;
    case UiaNodeId::startupSettings: dr = layout_.startupSettingsRect; break;
    default: break;
    }
    if (isSettingsScrollNode(id)) {
        return intersectDip(dr, layout_.settingsViewportRect);
    }
    return dr;
}

bool App::uiaIsOffscreen(UiaNodeId id) const {
    if (!uiaIsWindowVisible() || !uiaIsVisible(id)) return true;
    if (id == UiaNodeId::root) return false;
    return dipRectForNode(id).empty();
}

RECT App::uiaScreenRect(UiaNodeId id) const {
    if (!window_) return {};
    if (id == UiaNodeId::root) {
        RECT r{};
        GetWindowRect(window_, &r);
        return r;
    }
    const DipRect dr = dipRectForNode(id);
    if (dr.empty()) return {};
    RECT px = dipToPxRect(dr, dpi_);
    POINT tl{px.left, px.top};
    POINT br{px.right, px.bottom};
    ClientToScreen(window_, &tl);
    ClientToScreen(window_, &br);
    return {tl.x, tl.y, br.x, br.y};
}

std::wstring App::uiaName(UiaNodeId id) const {
    switch (id) {
    case UiaNodeId::settingsButton: return L"Settings";
    case UiaNodeId::backButton: return L"Back";
    case UiaNodeId::lockSummary: return L"Lock Contents: " + std::wstring(targetsSummary(settings_.targets));
    case UiaNodeId::statusText: return currentStatusText();
    case UiaNodeId::countdownText: {
        wchar_t buf[64]{};
        swprintf_s(buf, L"Auto-unlocks in %d:%02d", seconds_ / 60, seconds_ % 60);
        return buf;
    }
    case UiaNodeId::primaryAction: return currentPrimaryActionText();
    case UiaNodeId::viewLog: return L"View Last Cleaning Log";
    case UiaNodeId::closeButton: return L"Close to Tray";
    case UiaNodeId::lockKeyboardToggle: return L"Lock Keyboard";
    case UiaNodeId::lockPointerToggle: return L"Lock Mouse and Trackpad";
    case UiaNodeId::shortcutRecordButton:
        return recordingShortcut_ ? L"Cancel Shortcut Recording"
                                  : (L"Change Lock Shortcut (" + formatShortcut(settings_.lockShortcut) + L")");
    case UiaNodeId::shortcutResetButton: return L"Reset Shortcut to Default";
    case UiaNodeId::autoStartToggle: return L"Launch at Login";
    case UiaNodeId::startupSettings: return L"Open Startup Settings";
    default: return L"KeyboardClean";
    }
}

ToggleState App::uiaToggleState(UiaNodeId id) const {
    switch (id) {
    case UiaNodeId::lockKeyboardToggle: return settings_.targets.keyboard ? ToggleState_On : ToggleState_Off;
    case UiaNodeId::lockPointerToggle: return settings_.targets.pointer ? ToggleState_On : ToggleState_Off;
    case UiaNodeId::autoStartToggle: return toUiaToggleState(autoStartStatus_.visualState());
    default: return ToggleState_Off;
    }
}

void App::uiaSetFocus(UiaNodeId id) {
    if (!window_ || !IsWindowVisible(window_)) return;
    SetFocus(window_);
    if (id == UiaNodeId::root) {
        focused_ = HitTarget::none;
        showFocusRing_ = false;
        uia_.notifyFocusChanged(UiaNodeId::root);
        renderCurrentFrame();
        return;
    }
    const HitTarget t = uiaToHit(id);
    if (t == HitTarget::none) return;
    focused_ = t;
    showFocusRing_ = true;
    ensureFocusedVisibleInSettings();
    uia_.notifyFocusChanged(id);
    renderCurrentFrame();
}

bool App::uiaInvoke(UiaNodeId id) {
    if (!uiaIsWindowVisible() || !uiaIsVisible(id) || !uiaIsEnabled(id)) return false;
    const HitTarget t = uiaToHit(id);
    if (t == HitTarget::none) return false;
    invokeTarget(t);
    return true;
}

bool App::uiaToggle(UiaNodeId id) {
    if (!uiaIsWindowVisible() || !uiaIsVisible(id) || !uiaIsEnabled(id)) return false;
    switch (id) {
    case UiaNodeId::lockKeyboardToggle:
        toggleLockTarget(true);
        return true;
    case UiaNodeId::lockPointerToggle:
        toggleLockTarget(false);
        return true;
    case UiaNodeId::autoStartToggle:
        toggleAutoStartAction();
        return true;
    default:
        return false;
    }
}

UiaNodeId App::uiaHitTestScreenPoint(int xPx, int yPx) const {
    if (!window_ || !uiaIsWindowVisible()) return UiaNodeId::root;
    POINT pt{xPx, yPx};
    ScreenToClient(window_, &pt);
    const float dx = pxToDip(pt.x, dpi_);
    const float dy = pxToDip(pt.y, dpi_);

    // Check interactive and read-only visible UIA nodes in hit-test priority order,
    // including disabled buttons and read-only status/countdown nodes, clipped to scroll viewport.
    constexpr UiaNodeId order[] = {
        UiaNodeId::closeButton,
        UiaNodeId::backButton,
        UiaNodeId::settingsButton,
        UiaNodeId::lockKeyboardToggle,
        UiaNodeId::lockPointerToggle,
        UiaNodeId::shortcutRecordButton,
        UiaNodeId::shortcutResetButton,
        UiaNodeId::startupSettings,
        UiaNodeId::autoStartToggle,
        UiaNodeId::primaryAction,
        UiaNodeId::viewLog,
        UiaNodeId::lockSummary,
        UiaNodeId::countdownText,
        UiaNodeId::statusText
    };
    for (UiaNodeId id : order) {
        if (!uiaIsVisible(id)) continue;
        if (dipRectForNode(id).contains(dx, dy)) return id;
        if (id == UiaNodeId::shortcutRecordButton
            && intersectDip(layout_.shortcutWellRect, layout_.settingsViewportRect).contains(dx, dy)) {
            return id;
        }
    }
    return UiaNodeId::root;
}

void App::applyWorkerSnapshot(SnapshotSyncMode mode) {
    if (pendingCancelRetry_.active()) {
        retryPendingTerminalCancel();
    }
    const auto snap = worker_.snapshot();
    const auto lastPhase = phase_;
    const auto lastIssue = issue_;
    const auto lastPage = page_;
    const auto lastSessionId = sessionId_;
    const auto lastActiveTargets = activeTargets_;
    const auto lastConfiguredShortcut = settings_.lockShortcut;
    const auto lastActiveShortcut = activeShortcut_;
    const bool lastShortcutAvailable = shortcutAvailable_;
    const bool lastRecordingShortcut = recordingShortcut_;
    const auto lastRecordingPreviewParts = recordingPreviewParts_;
    const auto lastShortcutStatus = lastShortcutStatus_;
    const bool shortcutEventChanged = (snap.shortcutEventSeq != lastShortcutEventSeq_);
    const std::uint32_t lastBtSession = (lastPhase == Phase::locked && lastActiveTargets.keyboard)
        ? lastSessionId : 0;

    lastAckedCancelToken_ = snap.ackedCancelToken;
    closeGate_.onWorkerAck(snap.ackedCancelToken);

    const SessionWindowDecision decision = windowTracker_.onSnapshot(
        SessionWindowSnapshot{
            snap.phase,
            snap.issue,
            snap.sessionId,
            snap.sessionStartCancelToken,
            snap.ackedCancelToken
        },
        closeGate_,
        mode);

    // Hide the surface FIRST under ScopedRenderSuppress before mutating Ready/Draining state,
    // recomputing layout, updating proxy controls, or releasing mouse capture.
    if (decision == SessionWindowDecision::dismissToTray) {
        hideWindowSurface();
    }

    phase_ = snap.phase;
    settings_.lockShortcut = snap.configuredShortcut;
    activeTargets_ = snap.sessionTargets;
    activeShortcut_ = snap.sessionShortcut;
    issue_ = snap.issue;
    shortcutAvailable_ = snap.startShortcutAvailable;
    recordingShortcut_ = snap.recordingActive;
    recordingPreviewParts_ = recordingShortcut_
        ? formatModifierParts(snap.recordingPreviewMods)
        : std::vector<std::wstring>{};
    lastShortcutStatus_ = snap.shortcutStatus;

    if (shortcutEventChanged) {
        lastShortcutEventSeq_ = snap.shortcutEventSeq;
        switch (snap.shortcutStatus) {
        case ShortcutUpdateStatus::applied:
            shortcutFeedback_ = (snap.shortcutFromReset ? L"Reset to " : L"Saved ")
                + formatShortcut(snap.configuredShortcut) + L".";
            shortcutFeedbackError_ = false;
            break;
        case ShortcutUpdateStatus::kept:
            shortcutFeedback_ = L"Shortcut kept (" + formatShortcut(snap.configuredShortcut) + L").";
            shortcutFeedbackError_ = false;
            break;
        case ShortcutUpdateStatus::inUse:
            shortcutFeedback_ = snap.shortcutFromReset
                ? (L"Default shortcut (" + formatShortcut(snap.shortcutCandidate) + L") is in use by another app.")
                : (formatShortcut(snap.shortcutCandidate) + L" is already in use by another app.");
            shortcutFeedbackError_ = true;
            break;
        case ShortcutUpdateStatus::saveFailed:
            shortcutFeedback_ = L"Could not save shortcut preference. Previous shortcut kept.";
            shortcutFeedbackError_ = true;
            break;
        case ShortcutUpdateStatus::invalid:
            shortcutFeedback_ = validationMessage(snap.shortcutValidation);
            shortcutFeedbackError_ = true;
            break;
        case ShortcutUpdateStatus::hookFailed:
            shortcutFeedback_ = L"Windows could not start shortcut recording.";
            shortcutFeedbackError_ = true;
            break;
        case ShortcutUpdateStatus::cancelled:
            shortcutFeedback_.clear();
            shortcutFeedbackError_ = false;
            break;
        case ShortcutUpdateStatus::none:
        default:
            break;
        }
    }

    if (phase_ != Phase::ready) {
        page_ = AppPage::main;
    }

    const bool secondsChanged = (snap.seconds != seconds_);
    if (secondsChanged || lastPhase != phase_) {
        lastSecondTick_ = GetTickCount64();
        lastAnchorSeconds_ = snap.seconds;
    }
    seconds_ = snap.seconds;
    hold_ = snap.hold;
    sessionId_ = snap.sessionId;
    stashedVerify_.prune(phase_, sessionId_, closeGate_.cancelTokenSeq);
    if (phase_ != Phase::preparing
        || sessionId_ != postedConfirmSessionId_
        || closeGate_.cancelTokenSeq != postedConfirmCloseSeq_) {
        clearPostedConfirm();
    }
    if (phase_ != Phase::preparing && phase_ != Phase::locked) {
        clearHudSessionLifecycleState(/*preserveCloseCancelRetry=*/true);
    }
    const std::uint32_t nextBtSession = (phase_ == Phase::locked && activeTargets_.keyboard)
        ? sessionId_ : 0;
    bluetoothKeyboards_.setLockedSession(nextBtSession);
    if (lastBtSession != nextBtSession) scheduleBluetoothNotice();

    const bool hasLog = !diagnostics_.latestLog().empty();
    const bool showStartupLink = autoStartStatus_.needsStartupSettingsLink();
    const bool hasBtNotice = bluetoothKeyboards_.hasNotice();
    bool btNoticeContentChanged = false;
    if (phase_ == Phase::locked && activeTargets_.keyboard && hasBtNotice) {
        const auto notice = bluetoothKeyboards_.notice();
        btNoticeContentChanged = (notice.title != lastSyncedBtNoticeTitle_
                                  || notice.reconnect != lastSyncedBtNoticeReconnect_);
    } else {
        btNoticeContentChanged = (!lastSyncedBtNoticeTitle_.empty()
                                  || !lastSyncedBtNoticeReconnect_.empty());
    }

    const bool layoutInputsUnchanged = layoutValid_
        && layoutPhase_ == phase_
        && layoutTargets_ == activeTargets_
        && layoutPage_ == page_
        && layoutHasStartupLink_ == showStartupLink
        && layoutHasLog_ == hasLog
        && layoutHasBluetoothNotice_ == hasBtNotice;

    const bool lockedSameSessionTickOnly =
        lastPhase == Phase::locked
        && phase_ == Phase::locked
        && sessionId_ != 0
        && sessionId_ == lastSessionId
        && activeTargets_ == lastActiveTargets
        && settings_.lockShortcut == lastConfiguredShortcut
        && activeShortcut_ == lastActiveShortcut
        && issue_ == lastIssue
        && page_ == lastPage
        && shortcutAvailable_ == lastShortcutAvailable
        && recordingShortcut_ == lastRecordingShortcut
        && recordingPreviewParts_ == lastRecordingPreviewParts
        && !shortcutEventChanged
        && lastShortcutStatus_ == lastShortcutStatus
        && lastBtSession == nextBtSession
        && layoutInputsUnchanged
        && !btNoticeContentChanged;

    if (lockedSameSessionTickOnly) {
        if (secondsChanged) {
            syncTimeProxy();
        }
    } else {
        recomputeLayout();
        clearStaleFocus();
    }
    if ((lastPhase == Phase::locked) != (phase_ == Phase::locked)) updateTray();

    const bool allowedToShow = closeGate_.allowsShowFromWorker(snap.ackedCancelToken);
    if (phase_ == Phase::preparing || phase_ == Phase::locked) {
        if (allowedToShow) {
            const std::uint32_t shownSid = sessionId_;
            const std::uint32_t entryCloseSeq = closeGate_.cancelTokenSeq;
            const bool isNewSessionForHud = (shownSid != 0 && shownSid != positionedSessionId_);
            if (isSessionCancelPendingOrDelivered(shownSid, entryCloseSeq)) {
                retryPendingTerminalCancel();
                // Terminal HUD cancel already posted or retry-pending for this session; wait for worker ready snapshot.
            } else if (phase_ == Phase::preparing) {
                const bool initialReveal = (shownSid == 0)
                    || (preparingInitialShowSessionId_ != shownSid)
                    || (preparingInitialShowCloseSeq_ != entryCloseSeq);
                if (isHudRevealOwnedForSession(shownSid, entryCloseSeq)
                    || snap.hudConfirmed
                    || hasOutstandingPostedConfirm(shownSid, entryCloseSeq)) {
                    // Coalesce into active reveal or posted confirm.
                } else if (renderInProgress_) {
                    if (initialReveal) {
                        const HMONITOR sessionMon = isNewSessionForHud ? snap.sessionMonitor : nullptr;
                        const bool shouldSelectMonitor = isNewSessionForHud
                            || (shownSid == 0 && lastPhase == Phase::ready)
                            || !IsWindowVisible(window_);
                        const MonitorFollow follow = sessionMon
                            ? MonitorFollow::always
                            : (shouldSelectMonitor ? MonitorFollow::ifInactive : MonitorFollow::none);
                        show(WindowRevealMode::hudTopmostNoActivate, follow, sessionMon,
                             shownSid, 0, isNewSessionForHud);
                    }
                } else {
                    const std::uint64_t entryGen = activeRevealGeneration_;
                    const auto stillSamePreparing = [&]() -> bool {
                        return !destroying_
                            && entryGen == activeRevealGeneration_
                            && !isHudRevealOwnedForSession(shownSid, entryCloseSeq)
                            && !renderInProgress_
                            && phase_ == Phase::preparing
                            && sessionId_ == shownSid
                            && closeGate_.cancelTokenSeq == entryCloseSeq
                            && closeGate_.allowsShowFromWorker(lastAckedCancelToken_)
                            && !hasOutstandingPostedConfirm(shownSid, entryCloseSeq)
                            && !isSessionCancelPendingOrDelivered(shownSid, entryCloseSeq);
                    };

                    if (initialReveal) {
                        const HMONITOR sessionMon = isNewSessionForHud ? snap.sessionMonitor : nullptr;
                        const bool shouldSelectMonitor = isNewSessionForHud
                            || (shownSid == 0 && lastPhase == Phase::ready)
                            || !IsWindowVisible(window_);
                        const MonitorFollow follow = sessionMon
                            ? MonitorFollow::always
                            : (shouldSelectMonitor ? MonitorFollow::ifInactive : MonitorFollow::none);
                        show(WindowRevealMode::hudTopmostNoActivate, follow, sessionMon,
                             shownSid, 0, isNewSessionForHud);
                    } else {
                        const HudPlacementSnapshot hudSnap = sampleHudPlacementSnapshot(window_);
                        if (stillSamePreparing()) {
                            if (!hudSnap.isHudActiveAndTopmost()
                                || !hudSnap.hasActualDesktopGuid
                                || isNullGuid(hudSnap.actualDesktopGuid)) {
                                const bool missingProvenance =
                                    !hudSnap.hasActualDesktopGuid || isNullGuid(hudSnap.actualDesktopGuid);
                                const DesktopGuidProofStatus preGuidProof = classifySingleGuidProofStatus(hudSnap);
                                if (!tryRecoverPreparingHudPlacement(shownSid, entryCloseSeq,
                                                                     HudPlacementSite::applySnapshotPre, hudSnap,
                                                                     /*forceRetireBeforeShow=*/missingProvenance,
                                                                     preGuidProof)) {
                                    if (stillSamePreparing()
                                        && canRevealOrRecoverPreparingHud(shownSid, entryCloseSeq, worker_.snapshot())) {
                                        logTerminalHudFailureOnce(
                                            shownSid, entryCloseSeq, phase_,
                                            HudPlacementSite::applySnapshotPre, hudSnap, 0,
                                            preparingHudRecovery_.attemptsFor(shownSid, entryCloseSeq),
                                            preGuidProof);
                                        postTerminalHudCancel(shownSid, entryCloseSeq,
                                                              RenderFailureStage::hudDesktopPlacement);
                                    }
                                }
                            } else {
                                const bool preHasGuid = hudSnap.hasActualDesktopGuid;
                                const GUID preGuid = hudSnap.actualDesktopGuid;
                                const RenderFrameResult res = renderCurrentFrame(true);
                                if (res == RenderFrameResult::failed
                                    || (res == RenderFrameResult::rendered && !hasVisiblePresentedFrame())) {
                                    if (stillSamePreparing()
                                        && canRevealOrRecoverPreparingHud(shownSid, entryCloseSeq, worker_.snapshot())) {
                                        postTerminalHudCancel(shownSid, entryCloseSeq, RenderFailureStage::frameRender);
                                    }
                                } else if (res == RenderFrameResult::rendered && stillSamePreparing()) {
                                    const HudPlacementSnapshot postSnap = sampleHudPlacementSnapshot(window_);
                                    if (stillSamePreparing()) {
                                        const bool provenanceOk = hasConsistentDesktopProvenance(
                                            preHasGuid, preGuid,
                                            postSnap.hasActualDesktopGuid, postSnap.actualDesktopGuid);
                                        const DesktopGuidProofStatus postGuidProof = classifyGuidProofStatus(
                                            preHasGuid, preGuid,
                                            postSnap.hasActualDesktopGuid, postSnap.actualDesktopGuid);
                                        if (!postSnap.isHudActiveAndTopmost() || !provenanceOk) {
                                            if (!tryRecoverPreparingHudPlacement(shownSid, entryCloseSeq,
                                                                                 HudPlacementSite::applySnapshotPost,
                                                                                 postSnap,
                                                                                 /*forceRetireBeforeShow=*/!provenanceOk,
                                                                                 postGuidProof)) {
                                                if (stillSamePreparing()
                                                    && canRevealOrRecoverPreparingHud(shownSid, entryCloseSeq,
                                                                                      worker_.snapshot())) {
                                                    logTerminalHudFailureOnce(
                                                        shownSid, entryCloseSeq, phase_,
                                                        HudPlacementSite::applySnapshotPost, postSnap, 0,
                                                        preparingHudRecovery_.attemptsFor(shownSid, entryCloseSeq),
                                                        postGuidProof);
                                                    postTerminalHudCancel(shownSid, entryCloseSeq,
                                                                          RenderFailureStage::hudDesktopPlacement);
                                                }
                                            }
                                        } else {
                                            const auto liveSnap = worker_.snapshot();
                                            if (canRevealOrRecoverPreparingHud(shownSid, entryCloseSeq, liveSnap)) {
                                                if (!hasVisiblePresentedFrame()) {
                                                    postTerminalHudCancel(shownSid, entryCloseSeq,
                                                                          RenderFailureStage::frameRender);
                                                } else {
                                                    lastPresentedDesktopId_ = postSnap.actualDesktopGuid;
                                                    hasLastPresentedDesktopId_ = true;
                                                    std::uint32_t verifySeq = 0;
                                                    if (stashedVerify_.consume(shownSid, entryCloseSeq, verifySeq)) {
                                                        confirmHudRenderedChecked(shownSid, entryCloseSeq, verifySeq);
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            } else {
                if (pendingReveal_.active && pendingReveal_.revealMode == WindowRevealMode::hudTopmostNoActivate) {
                    cancelPendingReveal(false);
                }
                if (deferredFinishReveal_ && deferredFinishReveal_->revealMode == WindowRevealMode::hudTopmostNoActivate) {
                    deferredFinishReveal_.reset();
                }
                if (shownSid != 0
                    && (firstLockRecordedSessionId_ != shownSid || firstLockRecordedCloseSeq_ != entryCloseSeq)) {
                    firstLockRecordedSessionId_ = shownSid;
                    firstLockRecordedCloseSeq_ = entryCloseSeq;
                    hudRevealArmCountAtFirstLock_ = hudRevealArmCount_;
                }

                const std::uint64_t entryGen = activeRevealGeneration_;
                const auto stillSameLockedSession = [&]() -> bool {
                    return !destroying_
                        && entryGen == activeRevealGeneration_
                        && !pendingReveal_.active
                        && phase_ == Phase::locked
                        && sessionId_ == shownSid
                        && closeGate_.cancelTokenSeq == entryCloseSeq
                        && closeGate_.allowsShowFromWorker(lastAckedCancelToken_)
                        && !isSessionCancelPendingOrDelivered(shownSid, entryCloseSeq);
                };
                const auto isLiveLockedOnWorker = [&]() -> bool {
                    const auto liveSnap = worker_.snapshot();
                    return liveSnap.phase == Phase::locked
                        && liveSnap.sessionId == shownSid
                        && closeGate_.allowsShowFromWorker(liveSnap.ackedCancelToken);
                };

                const HudPlacementSnapshot hudSnap = sampleHudPlacementSnapshot(
                    window_, false, true, /*includeDesktopGuid=*/false, /*skipComWhenWin32Unhealthy=*/true);
                if (stillSameLockedSession()) {
                    if (!hudSnap.isHudActiveAndTopmost()) {
                        cancelPendingVeilSettle();
                        if (isLiveLockedOnWorker()) {
                            logTerminalHudFailureOnce(shownSid, entryCloseSeq, phase_,
                                                      HudPlacementSite::applySnapshotPre, hudSnap, 0, 0);
                            postTerminalHudCancel(shownSid, entryCloseSeq,
                                                  RenderFailureStage::hudDesktopPlacement);
                        }
                    } else {
                        if (isNewSessionForHud) {
                            positionedSessionId_ = shownSid;
                        }
                        if (secondsChanged) {
                            SetWindowPos(window_, HWND_TOPMOST, 0, 0, 0, 0,
                                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                        }
                        if (showsVeil(activeTargets_) && !isVeilSettleActiveForCurrentSession()) {
                            syncVeil(true);
                        }
                        if (stillSameLockedSession()) {
                            const RenderFrameResult res = renderCurrentFrame(true);
                            if (res == RenderFrameResult::failed
                                || (res == RenderFrameResult::rendered && !hasVisiblePresentedFrame())) {
                                if (stillSameLockedSession() && isLiveLockedOnWorker()) {
                                    postTerminalHudCancel(shownSid, entryCloseSeq,
                                                          RenderFailureStage::frameRender);
                                }
                            } else if (res == RenderFrameResult::rendered && stillSameLockedSession()) {
                                const HudPlacementSnapshot postSnap = sampleHudPlacementSnapshot(
                                    window_, false, false,
                                    /*includeDesktopGuid=*/false, /*skipComWhenWin32Unhealthy=*/true);
                                if (stillSameLockedSession()) {
                                    if (!postSnap.isHudActiveAndTopmost()) {
                                        cancelPendingVeilSettle();
                                        if (isLiveLockedOnWorker()) {
                                            logTerminalHudFailureOnce(shownSid, entryCloseSeq, phase_,
                                                                      HudPlacementSite::applySnapshotPost,
                                                                      postSnap, 0, 0);
                                            postTerminalHudCancel(shownSid, entryCloseSeq,
                                                                  RenderFailureStage::hudDesktopPlacement);
                                        }
                                    } else if (showsVeil(activeTargets_)
                                               && !isVeilSettleActiveForCurrentSession()
                                               && !isVeilVisibleOnActiveDesktop(veil_, true)) {
                                        if (stillSameLockedSession() && isLiveLockedOnWorker()) {
                                            postTerminalHudCancel(shownSid, entryCloseSeq,
                                                                  RenderFailureStage::veilPlacement);
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        } else {
            if (pendingReveal_.active && pendingReveal_.revealMode == WindowRevealMode::hudTopmostNoActivate) {
                cancelPendingReveal(false);
            }
            if (deferredFinishReveal_ && deferredFinishReveal_->revealMode == WindowRevealMode::hudTopmostNoActivate) {
                deferredFinishReveal_.reset();
            }
            syncVeil();
        }
    } else {
        if (pendingReveal_.active && pendingReveal_.revealMode == WindowRevealMode::hudTopmostNoActivate) {
            cancelPendingReveal(false);
        }
        if (deferredFinishReveal_ && deferredFinishReveal_->revealMode == WindowRevealMode::hudTopmostNoActivate) {
            deferredFinishReveal_.reset();
        }
        cancelPendingVeilSettle();
        if (lastPhase == Phase::locked || lastPhase == Phase::preparing
            || decision != SessionWindowDecision::none) {
            simulatedLossFired_ = false;
        }
        if (decision == SessionWindowDecision::dismissToTray) {
            // Surface was already hidden cleanly via hideWindowSurface(); do not paint a Ready frame.
        } else if (decision == SessionWindowDecision::stripHudWithoutHide) {
            if (veil_ && IsWindowVisible(veil_)) {
                hideWindowNoActivate(veil_, false);
            }
            if (window_) {
                SetWindowPos(window_, HWND_NOTOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            }
            if (isRendererReady()) {
                renderer_.invalidateBackdropCapture(true);
            }
            if (window_ && IsWindowVisible(window_) && mode == SnapshotSyncMode::normal) {
                renderCurrentFrame();
            }
        } else if (decision == SessionWindowDecision::showNoticeWindow) {
            if (veil_ && IsWindowVisible(veil_)) {
                hideWindowNoActivate(veil_, false);
            }
            if (window_) {
                SetWindowPos(window_, HWND_NOTOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            }
            if (isRendererReady()) {
                renderer_.invalidateBackdropCapture(true);
            }
            const bool wasVis = window_ && IsWindowVisible(window_) != FALSE;
            const std::uint64_t noticeOpenSeq = windowTracker_.onExplicitOpenReadyOrDraining(sessionId_);
            show(WindowRevealMode::noticeNoActivate,
                 wasVis ? MonitorFollow::none : MonitorFollow::always,
                 snap.sessionMonitor, 0, noticeOpenSeq);
        } else {
            if (lastPhase == Phase::locked || lastPhase == Phase::preparing
                || decision == SessionWindowDecision::dropTopmostOnly) {
                if (window_) {
                    SetWindowPos(window_, HWND_NOTOPMOST, 0, 0, 0, 0,
                                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                }
                if (isRendererReady()) {
                    renderer_.invalidateBackdropCapture(true);
                }
            }
            if (window_ && IsWindowVisible(window_) && mode == SnapshotSyncMode::normal) {
                renderCurrentFrame();
            }
        }
        syncVeil();
    }

    syncAnimationTimer();
    if (lastPhase != phase_ || lastIssue != issue_ || lastPage != page_) {
        uia_.notifyPhaseOrStatusChanged();
    }
}

// --- Window Message Loop ---
LRESULT App::message(UINT code, WPARAM w, LPARAM l) {
    if (taskbarCreated_ && code == taskbarCreated_) {
        releaseVirtualDesktopManager();
        addTray();
        return 0;
    }
    switch (code) {
    case WM_CREATE:
        createProxyControls();
        createVeilWindow();
        renderer_.setBackdropFrameNotificationMessage(backdropFrameMessage);
        recomputeLayout();
        uia_.attach(window_, this);
        taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
        addTray();
        WTSRegisterSessionNotification(window_, NOTIFY_FOR_THIS_SESSION);
        diagnostics_.launch(window_);
        bluetoothKeyboards_.attach(window_);
        if (!worker_.launch(window_, settings_, options_.testLockDuration)) return -1;
        return 0;

    case WM_GETOBJECT:
        if (destroying_) return 0;
        if (LRESULT r = uia_.handleGetObject(w, l); r != 0) return r;
        break;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        if (isRenderSuppressed() || !IsWindowVisible(window_) || rendererState_ == RendererState::initializing) {
            if (rendererState_ == RendererState::initializing) {
                reentrantPaintDuringInit_ = true;
            }
            PAINTSTRUCT ps{};
            BeginPaint(window_, &ps);
            EndPaint(window_, &ps);
            return 0;
        }
        const bool rendererReady = ensureRendererInitialized();
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(window_, &ps);
        if (dc && rendererReady && !isRenderSuppressed() && IsWindowVisible(window_)) {
            if (deferredFinishReveal_.has_value()) {
                EndPaint(window_, &ps);
                renderCurrentFrame();
                return 0;
            }
            if (!renderer_.isUsingGdiFallback()) {
                renderer_.paintGpuBackingZeroAlpha(dc);
                EndPaint(window_, &ps);
                renderCurrentFrame();
                return 0;
            }
            const bool fullSurface = (ps.rcPaint.left <= 0 && ps.rcPaint.top <= 0
                                      && ps.rcPaint.right >= widthPx_ && ps.rcPaint.bottom >= heightPx_);
            const bool painted = renderer_.paintFallbackGdi(dc, buildViewModel(), layout_, fullSurface);
            if (painted && !renderer_.isGdiSurfaceHidden()
                && (phase_ == Phase::ready || phase_ == Phase::draining)) {
                ++readyFramePaintCount_;
            }
        }
        EndPaint(window_, &ps);
        if (isRendererReady() && (renderer_.isGdiSurfaceHidden() || deferredFinishReveal_.has_value())
            && window_ && !isRenderSuppressed() && IsWindowVisible(window_)) {
            renderCurrentFrame();
        }
        return 0;
    }

    case WM_SIZE:
        widthPx_ = std::max<int>(kMinimumWindowExtentPx, static_cast<int>(LOWORD(l)));
        heightPx_ = std::max<int>(kMinimumWindowExtentPx, static_cast<int>(HIWORD(l)));
        if (isRendererReady()) {
            if (!renderer_.resize(widthPx_, heightPx_, dpi_) && IsWindowVisible(window_)) {
                InvalidateRect(window_, nullptr, FALSE);
            }
            renderer_.invalidateBackdropCapture();
        }
        recomputeLayout();
        if (rendererState_ != RendererState::initializing && IsWindowVisible(window_)) {
            if (isRenderSuppressed()) {
                InvalidateRect(window_, nullptr, FALSE);
            } else {
                renderCurrentFrame();
            }
        }
        return 0;

    case WM_MOVE:
        if (!isRenderSuppressed() && rendererState_ != RendererState::initializing && IsWindowVisible(window_)) {
            renderCurrentFrame();
        }
        return 0;

    case WM_EXITSIZEMOVE:
        if (isRendererReady()) renderer_.invalidateBackdropCapture();
        if (!isRenderSuppressed() && rendererState_ != RendererState::initializing && IsWindowVisible(window_)) {
            renderCurrentFrame();
        }
        return 0;

    case WM_DPICHANGED: {
        dpi_ = HIWORD(w);
        pendingBackdropPollBudget_.reset();
        const auto* suggested = reinterpret_cast<const RECT*>(l);
        HMONITOR mon = MonitorFromRect(suggested, MONITOR_DEFAULTTONEAREST);
        loadIconsForDpi(dpi_);
        SendMessageW(window_, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(iconBig_));
        SendMessageW(window_, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(iconSmall_));
        updateTray();
        clampWindowToMonitor(mon, suggested, false);
        if (rendererState_ != RendererState::initializing && IsWindowVisible(window_)) {
            if (isRenderSuppressed()) {
                InvalidateRect(window_, nullptr, FALSE);
            } else {
                renderCurrentFrame();
            }
        }
        return 0;
    }

    case WM_ACTIVATE: {
        const bool nowActive = (LOWORD(w) != WA_INACTIVE);
        isActive_ = nowActive;
        if (!nowActive && recordingShortcut_) {
            cancelShortcutRecording();
        }
        if (nowActive) {
            refreshAutoStart(false);
            recomputeLayout();
            if (isRendererReady()) renderer_.invalidateBackdropCapture();
        }
        if (!isRenderSuppressed() && rendererState_ != RendererState::initializing && IsWindowVisible(window_)) {
            renderCurrentFrame();
        }
        return 0;
    }

    case WM_MOUSEACTIVATE:
        if (phase_ == Phase::preparing || phase_ == Phase::locked) return MA_NOACTIVATE;
        return MA_ACTIVATE;

    case WM_MOUSEWHEEL:
        if (phase_ == Phase::ready && page_ == AppPage::settings && layout_.settingsMaxScroll > 0.0f) {
            const int delta = GET_WHEEL_DELTA_WPARAM(w);
            settingsScroll_ = std::clamp(settingsScroll_ - static_cast<float>(delta) * 0.35f,
                                         0.0f, layout_.settingsMaxScroll);
            recomputeLayout();
            if (IsWindowVisible(window_)) renderCurrentFrame();
            return 0;
        }
        break;

    case WM_NCHITTEST: {
        POINT pt{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
        ScreenToClient(window_, &pt);
        const float dx = pxToDip(pt.x, dpi_);
        const float dy = pxToDip(pt.y, dpi_);
        const LockTargets displayTargets = (phase_ == Phase::ready) ? settings_.targets : activeTargets_;
        const bool canReset = !recordingShortcut_ && settings_.lockShortcut != Shortcut::defaultLock();
        const HitTarget hit = layout_.hitTest(dx, dy, phase_, displayTargets, page_,
                                              autoStartStatus_.needsStartupSettingsLink(),
                                              !diagnostics_.latestLog().empty(), canReset);
        if (hit != HitTarget::none) return HTCLIENT;
        if (phase_ == Phase::locked && activeTargets_.pointer) return HTCLIENT;
        if (!layout_.slabRect.contains(dx, dy)) return HTCLIENT;
        return HTCAPTION;
    }

    case WM_MOUSEMOVE: {
        if (!trackingMouse_) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, window_, 0};
            TrackMouseEvent(&tme);
            trackingMouse_ = true;
        }
        const LockTargets displayTargets = (phase_ == Phase::ready) ? settings_.targets : activeTargets_;
        const bool canReset = !recordingShortcut_ && settings_.lockShortcut != Shortcut::defaultLock();
        const HitTarget hit = layout_.hitTest(pxToDip(GET_X_LPARAM(l), dpi_), pxToDip(GET_Y_LPARAM(l), dpi_),
                                              phase_, displayTargets, page_,
                                              autoStartStatus_.needsStartupSettingsLink(),
                                              !diagnostics_.latestLog().empty(), canReset);
        if (hit != hovered_) {
            hovered_ = hit;
            SetCursor(LoadCursorW(nullptr, hit == HitTarget::none ? IDC_ARROW : IDC_HAND));
            if (IsWindowVisible(window_)) renderCurrentFrame();
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        trackingMouse_ = false;
        if (hovered_ != HitTarget::none) {
            hovered_ = HitTarget::none;
            if (IsWindowVisible(window_)) renderCurrentFrame();
        }
        return 0;

    case WM_LBUTTONDOWN: {
        const LockTargets displayTargets = (phase_ == Phase::ready) ? settings_.targets : activeTargets_;
        const bool canReset = !recordingShortcut_ && settings_.lockShortcut != Shortcut::defaultLock();
        const HitTarget hit = layout_.hitTest(pxToDip(GET_X_LPARAM(l), dpi_), pxToDip(GET_Y_LPARAM(l), dpi_),
                                              phase_, displayTargets, page_,
                                              autoStartStatus_.needsStartupSettingsLink(),
                                              !diagnostics_.latestLog().empty(), canReset);
        showFocusRing_ = false;
        if (recordingShortcut_ && hit != HitTarget::shortcutRecordButton) {
            cancelShortcutRecording();
        }
        if (hit != HitTarget::none) {
            pressed_ = hit;
            SetCapture(window_);
            if (IsWindowVisible(window_)) renderCurrentFrame();
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        const HitTarget wasPressed = pressed_;
        pressed_ = HitTarget::none;
        if (GetCapture() == window_) ReleaseCapture();
        const LockTargets displayTargets = (phase_ == Phase::ready) ? settings_.targets : activeTargets_;
        const bool canReset = !recordingShortcut_ && settings_.lockShortcut != Shortcut::defaultLock();
        const HitTarget hit = layout_.hitTest(pxToDip(GET_X_LPARAM(l), dpi_), pxToDip(GET_Y_LPARAM(l), dpi_),
                                              phase_, displayTargets, page_,
                                              autoStartStatus_.needsStartupSettingsLink(),
                                              !diagnostics_.latestLog().empty(), canReset);
        if (wasPressed != HitTarget::none && hit == wasPressed) {
            invokeTarget(wasPressed);
        } else if (IsWindowVisible(window_)) {
            renderCurrentFrame();
        }
        return 0;
    }

    case WM_CAPTURECHANGED:
        if (pressed_ != HitTarget::none) {
            pressed_ = HitTarget::none;
            if (IsWindowVisible(window_)) renderCurrentFrame();
        }
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(l) == HTCLIENT) {
            SetCursor(LoadCursorW(nullptr, hovered_ == HitTarget::none ? IDC_ARROW : IDC_HAND));
            return TRUE;
        }
        break;

    case WM_SYSKEYDOWN:
        if (recordingShortcut_) return 0;
        if (w == VK_ESCAPE && phase_ == Phase::preparing) {
            (void)worker_.cancelSession(sessionId_, Issue::cancelled);
            return 0;
        }
        break;

    case WM_SYSKEYUP:
    case WM_KEYUP:
    case WM_CHAR:
    case WM_SYSCHAR:
        if (recordingShortcut_) return 0;
        break;

    case WM_KEYDOWN:
        if (recordingShortcut_) return 0;
        switch (w) {
        case VK_ESCAPE:
            if (phase_ == Phase::ready && page_ == AppPage::settings) closeSettingsPage();
            else if (phase_ == Phase::ready) hideToTray();
            else if (phase_ == Phase::preparing) (void)worker_.cancelSession(sessionId_, Issue::cancelled);
            return 0;
        case VK_TAB:
            cycleFocus((GetKeyState(VK_SHIFT) & 0x8000) != 0);
            return 0;
        case VK_RETURN:
        case VK_SPACE:
            // Ignore key auto-repeats (WM_KEYDOWN bit 30 = previous key state was down) so a held
            // Enter/Space key cannot cancel preparation or start a second session after expiry.
            if ((l & 0x40000000) != 0) return 0;
            clearStaleFocus();
            if (focused_ != HitTarget::none) {
                invokeTarget(focused_);
            } else if (phase_ == Phase::ready && page_ == AppPage::main) {
                invokeTarget(HitTarget::primaryAction);
            }
            return 0;
        }
        break;

    case WM_TIMER:
        if (w == revealRetryTimerId) {
            if (retiringPresentedFrame_ || renderInProgress_ || revealStepInProgress_) {
                return 0;
            }
            if (pendingReveal_.active) {
                const ULONGLONG now = GetTickCount64();
                const bool expired = pendingReveal_.deadlineTick > 0 && now >= pendingReveal_.deadlineTick;
                if (!expired && pendingReveal_.earliestStepTick > 0 && now < pendingReveal_.earliestStepTick) {
                    return 0;
                }
                const std::uint64_t dispatchGen = pendingReveal_.generation;
                const std::uint64_t dispatchArmId = pendingReveal_.armId;
                executeRevealAction(dispatchGen, dispatchArmId);
                if (pendingReveal_.active
                    && pendingReveal_.generation == dispatchGen
                    && pendingReveal_.armId == dispatchArmId) {
                    pendingReveal_.earliestStepTick = now + kVirtualDesktopRevealPollIntervalMs;
                }
            } else if (window_) {
                KillTimer(window_, revealRetryTimerId);
            }
            return 0;
        }
        if (w == veilSettleTimerId) {
            if (veilSettleStepInProgress_) {
                return 0;
            }
            if (pendingVeilSettle_.active) {
                const ULONGLONG now = GetTickCount64();
                const bool expired = pendingVeilSettle_.deadlineTick > 0 && now >= pendingVeilSettle_.deadlineTick;
                if (!expired && pendingVeilSettle_.earliestStepTick > 0
                    && now < pendingVeilSettle_.earliestStepTick) {
                    return 0;
                }
                const std::uint64_t dispatchArmId = pendingVeilSettle_.armId;
                stepPendingVeilSettle();
                if (pendingVeilSettle_.active && pendingVeilSettle_.armId == dispatchArmId) {
                    pendingVeilSettle_.earliestStepTick = now + kVirtualDesktopRevealPollIntervalMs;
                }
            } else if (window_) {
                KillTimer(window_, veilSettleTimerId);
            }
            return 0;
        }
        if (w == cancelRetryTimerId) {
            retryPendingTerminalCancel();
            return 0;
        }
        if (w == bluetoothNoticeTimerId) {
            if (bluetoothKeyboards_.advanceNotices(BluetoothKeyboards::Clock::now())) {
                PostMessageW(window_, bluetoothNoticeMessage, 0, 0);
            }
            scheduleBluetoothNotice();
            return 0;
        }
        if (w == animTimerId) {
            const ULONGLONG now = GetTickCount64();
            const float dt = (lastAnimTick_ > 0 && now >= lastAnimTick_)
                ? std::clamp(static_cast<float>(now - lastAnimTick_) / 1000.0f, 0.005f, 0.10f)
                : 0.033f;
            lastAnimTick_ = now;
            pulsePhase_ += dt;
            if (pulsePhase_ > 3600.0f) pulsePhase_ -= 3600.0f;

            const float urgTarget = (phase_ == Phase::locked && seconds_ <= 10) ? 1.0f : 0.0f;
            if (reducedMotion_) {
                urgencyMix_ = urgTarget;
            } else {
                const float step = dt / 0.35f;
                if (urgencyMix_ < urgTarget) urgencyMix_ = std::min(urgTarget, urgencyMix_ + step);
                else if (urgencyMix_ > urgTarget) urgencyMix_ = std::max(urgTarget, urgencyMix_ - step);
            }

            const float target = (autoStartStatus_.visualState() == AutoStartVisualState::on) ? 1.0f
                               : (autoStartStatus_.visualState() == AutoStartVisualState::indeterminate ? 0.5f : 0.0f);
            togglePos_ += (target - togglePos_) * 0.30f;
            if (std::fabs(target - togglePos_) < 0.01f) togglePos_ = target;

            if (!isRenderSuppressed() && rendererState_ != RendererState::initializing && IsWindowVisible(window_)) {
                const std::uint32_t animSid = sessionId_;
                const std::uint32_t animCloseSeq = closeGate_.cancelTokenSeq;
                const std::uint64_t animGen = activeRevealGeneration_;
                const RenderFrameResult animRes = renderCurrentFrame();
                if ((animRes == RenderFrameResult::failed
                     || (animRes == RenderFrameResult::rendered && !hasVisiblePresentedFrame()))
                    && !destroying_ && animGen == activeRevealGeneration_ && !pendingReveal_.active
                    && phase_ == Phase::locked && animSid != 0 && sessionId_ == animSid
                    && closeGate_.cancelTokenSeq == animCloseSeq
                    && !isSessionCancelPendingOrDelivered(animSid, animCloseSeq)) {
                    postTerminalHudCancel(animSid, animCloseSeq, RenderFailureStage::frameRender);
                }
            }
            syncAnimationTimer();
            return 0;
        }
        break;

    case WM_SETTINGCHANGE:
    case WM_THEMECHANGED:
        refreshSystemAppearance();
        pendingBackdropPollBudget_.reset();
        if (isRendererReady()) renderer_.invalidateWindowBackdrop();
        if (rendererState_ != RendererState::initializing && IsWindowVisible(window_)) {
            if (isRenderSuppressed()) {
                InvalidateRect(window_, nullptr, FALSE);
            } else {
                renderCurrentFrame();
            }
        }
        syncAnimationTimer();
        return 0;

    case inputStateMessage:
        applyWorkerSnapshot(SnapshotSyncMode::normal);
        return 0;

    case verifyHudForLockMessage: {
        const auto sid = static_cast<std::uint32_t>(w);
        const auto verifySeq = static_cast<std::uint32_t>(l);
        if (destroying_ || phase_ != Phase::preparing || sid == 0 || sid != sessionId_ || verifySeq == 0
            || !closeGate_.allowsShowFromWorker(lastAckedCancelToken_)) {
            return 0;
        }

        const std::uint32_t entryCloseSeq = closeGate_.cancelTokenSeq;
        stashedVerify_.stash(sid, verifySeq, entryCloseSeq);

        if (hasOutstandingPostedConfirm(sid, entryCloseSeq) && verifySeq != postedConfirmVerifySeq_) {
            const auto checkSnap = worker_.snapshot();
            if (checkSnap.phase == Phase::preparing && !checkSnap.hudConfirmed) {
                clearPostedConfirm();
            }
        }

        if (isSessionCancelPendingOrDelivered(sid, entryCloseSeq)) {
            retryPendingTerminalCancel();
            return 0;
        }
        if (renderInProgress_
            || suppressingRender_
            || isHudRevealOwnedForSession(sid, entryCloseSeq)
            || hasOutstandingPostedConfirm(sid, entryCloseSeq)) {
            if (renderInProgress_) {
                deferredRenderRequested_ = true;
            }
            return 0;
        }

        const std::uint64_t entryGen = activeRevealGeneration_;
        const auto stillOwnedPreparing = [&]() -> bool {
            return entryGen == activeRevealGeneration_
                && !isHudRevealOwnedForSession(sid, entryCloseSeq)
                && !pendingReveal_.active
                && !destroying_
                && closeGate_.cancelTokenSeq == entryCloseSeq
                && closeGate_.allowsShowFromWorker(lastAckedCancelToken_)
                && phase_ == Phase::preparing
                && sid == sessionId_
                && !hasOutstandingPostedConfirm(sid, entryCloseSeq)
                && !isSessionCancelPendingOrDelivered(sid, entryCloseSeq);
        };

        const HudPlacementSnapshot preSnap = sampleHudPlacementSnapshot(window_);
        if (!stillOwnedPreparing()) {
            return 0;
        }
        const bool preProvenancePresent = preSnap.hasActualDesktopGuid && !isNullGuid(preSnap.actualDesktopGuid);
        const DesktopGuidProofStatus preGuidProof = classifySingleGuidProofStatus(preSnap);
        if (!preSnap.isHudActiveAndTopmost() || !preProvenancePresent) {
            if (!tryRecoverPreparingHudPlacement(sid, entryCloseSeq, HudPlacementSite::verifyPreRender, preSnap,
                                                 /*forceRetireBeforeShow=*/!preProvenancePresent, preGuidProof)) {
                if (stillOwnedPreparing()
                    && canRevealOrRecoverPreparingHud(sid, entryCloseSeq, worker_.snapshot())) {
                    logTerminalHudFailureOnce(sid, entryCloseSeq, phase_,
                                              HudPlacementSite::verifyPreRender, preSnap, 0,
                                              preparingHudRecovery_.attemptsFor(sid, entryCloseSeq),
                                              preGuidProof);
                    postTerminalHudCancel(sid, entryCloseSeq, RenderFailureStage::hudVerify);
                }
            }
            return 0;
        }

        const RenderFrameResult renderRes = renderCurrentFrame(true);
        if (!stillOwnedPreparing()) {
            return 0;
        }
        if (renderRes == RenderFrameResult::deferred) {
            return 0;
        }
        if (renderRes == RenderFrameResult::failed || !hasVisiblePresentedFrame()) {
            if (canRevealOrRecoverPreparingHud(sid, entryCloseSeq, worker_.snapshot())) {
                postTerminalHudCancel(sid, entryCloseSeq, RenderFailureStage::frameRender);
            }
            return 0;
        }

        const HudPlacementSnapshot postSnap = sampleHudPlacementSnapshot(window_);
        if (!stillOwnedPreparing()) {
            return 0;
        }
        const bool provenanceOk = hasConsistentDesktopProvenance(
            preSnap.hasActualDesktopGuid, preSnap.actualDesktopGuid,
            postSnap.hasActualDesktopGuid, postSnap.actualDesktopGuid);
        const DesktopGuidProofStatus postGuidProof = classifyGuidProofStatus(
            preSnap.hasActualDesktopGuid, preSnap.actualDesktopGuid,
            postSnap.hasActualDesktopGuid, postSnap.actualDesktopGuid);
        if (!postSnap.isHudActiveAndTopmost() || !provenanceOk) {
            if (!tryRecoverPreparingHudPlacement(sid, entryCloseSeq, HudPlacementSite::verifyPostRender, postSnap,
                                                 /*forceRetireBeforeShow=*/!provenanceOk, postGuidProof)) {
                if (stillOwnedPreparing()
                    && canRevealOrRecoverPreparingHud(sid, entryCloseSeq, worker_.snapshot())) {
                    logTerminalHudFailureOnce(sid, entryCloseSeq, phase_,
                                              HudPlacementSite::verifyPostRender, postSnap, 0,
                                              preparingHudRecovery_.attemptsFor(sid, entryCloseSeq),
                                              postGuidProof);
                    postTerminalHudCancel(sid, entryCloseSeq, RenderFailureStage::hudVerify);
                }
            }
            return 0;
        }

        const auto liveSnap = worker_.snapshot();
        if (!canRevealOrRecoverPreparingHud(sid, entryCloseSeq, liveSnap)) {
            return 0;
        }
        if (!hasVisiblePresentedFrame()) {
            postTerminalHudCancel(sid, entryCloseSeq, RenderFailureStage::frameRender);
            return 0;
        }
        if (postSnap.hasActualDesktopGuid) {
            lastPresentedDesktopId_ = postSnap.actualDesktopGuid;
            hasLastPresentedDesktopId_ = true;
        }
        std::uint32_t confirmedSeq = 0;
        if (stashedVerify_.consume(sid, entryCloseSeq, confirmedSeq)) {
            confirmHudRenderedChecked(sid, entryCloseSeq, confirmedSeq);
        }
        return 0;
    }

    case backdropFrameMessage:
        if (isRendererReady() && !isRenderSuppressed() && IsWindowVisible(window_)) renderCurrentFrame();
        return 0;

    case backdropFollowupRepaintMessage:
        backdropFollowupRepaintPosted_ = false;
        if (isRendererReady() && IsWindowVisible(window_)) {
            if (renderInProgress_) {
                deferredRenderRequested_ = true;
            } else if (!isRenderSuppressed()) {
                renderCurrentFrame();
            }
        }
        return 0;

    case diagnosticsChangedMessage:
        recomputeLayout();
        if (!isRenderSuppressed() && IsWindowVisible(window_)) renderCurrentFrame();
        return 0;

    case queryTestStateMessage:
        switch (w) {
        case queryPendingCancelToken: return static_cast<LRESULT>(closeGate_.pendingCancelToken);
        case queryCancelTokenSeq: return static_cast<LRESULT>(closeGate_.cancelTokenSeq);
        case queryShortcutAvailable: return shortcutAvailable_ ? 1 : 0;
        case queryUsingGdiFallback: return (isRendererReady() && renderer_.isUsingGdiFallback()) ? 1 : 0;
        case queryGpuRecoveryCount: return static_cast<LRESULT>(renderer_.gpuRecoveryCount());
        case queryRenderFailCount: return static_cast<LRESULT>(renderFailCount_);
        case queryVeilVisible:
            return (veil_ && !pendingVeilSettle_.active
                    && isVeilVisibleOnActiveDesktop(veil_, isHwndVisibleOnActiveDesktop(window_))) ? 1 : 0;
        case querySettingsOpen: return (page_ == AppPage::settings) ? 1 : 0;
        case queryLockTargetsMask: return static_cast<LRESULT>(settings_.targets.mask());
        case queryLockShortcutPacked: return static_cast<LRESULT>(settings_.lockShortcut.pack());
        case queryRecordingShortcut: return recordingShortcut_ ? 1 : 0;
        case queryLastShortcutStatus: return static_cast<LRESULT>(lastShortcutStatus_);
        case queryRendererInitialized: return isRendererReady() ? 1 : 0;
        case queryLayoutRecomputeCount: return static_cast<LRESULT>(layoutRecomputeCount_);
        case queryVeilSetWindowPosCount: return static_cast<LRESULT>(veilSetWindowPosCount_);
        case queryUsingWinRtComp: return (isRendererReady() && renderer_.isUsingWinRtComp()) ? 1 : 0;
        case queryGpuFrameCount: return static_cast<LRESULT>(renderer_.gpuFrameCount());
        case queryGpuDeviceGeneration: return static_cast<LRESULT>(renderer_.gpuDeviceGeneration());
        case queryLastPresentedGpuGeneration: return static_cast<LRESULT>(renderer_.lastPresentedGpuGeneration());
        case queryBackdropPixelDiscardCount: return static_cast<LRESULT>(renderer_.backdropPixelDiscardCount());
        case queryPresentedFrameClearCount: return static_cast<LRESULT>(renderer_.presentedFrameClearCount());
        case queryHasPresentedFrame: return (isRendererReady() && renderer_.hasPresentedFrame()) ? 1 : 0;
        case queryReadyFramePaintCount: return static_cast<LRESULT>(readyFramePaintCount_);
        case queryWindowHasCapture: return (window_ && GetCapture() == window_) ? 1 : 0;
        case querySessionId: return static_cast<LRESULT>(sessionId_);
        case queryPendingRevealActive: return pendingReveal_.active ? 1 : 0;
        case queryPendingVeilSettleActive: return pendingVeilSettle_.active ? 1 : 0;
        case queryStashedVerifyActive: return stashedVerify_.active ? 1 : 0;
        case queryDeferredShowReplayCount: return static_cast<LRESULT>(deferredShowReplayCount_);
        case queryFinishRevealRecoveryCount: return static_cast<LRESULT>(finishRevealRecoveryCount_);
        case queryHudRevealArmCount: return static_cast<LRESULT>(hudRevealArmCount_);
        case queryHudRevealArmCountAtFirstLock: return static_cast<LRESULT>(hudRevealArmCountAtFirstLock_);
        case queryLockedPlacementSampleCount: return static_cast<LRESULT>(lockedPlacementSampleCount_);
        case queryLastResumedRevealDeadlineDeltaMs: return static_cast<LRESULT>(lastResumedRevealDeadlineDeltaMs_);
        case queryCloseCancelRetryArmedCount: return static_cast<LRESULT>(closeCancelRetryArmedCount_);
        case queryCloseCancelRetryToken: return static_cast<LRESULT>(lastArmedCloseCancelRetryToken_);
        case queryLastAckedCancelToken: return static_cast<LRESULT>(lastAckedCancelToken_);
        case queryUsingFrostedHostBackdropEffect:
            return (isRendererReady() && renderer_.isUsingFrostedHostBackdropEffect()) ? 1 : 0;
        case queryUsingLuminosityGuardedHostBackdrop:
            return (isRendererReady() && renderer_.isUsingLuminosityGuardedHostBackdrop()) ? 1 : 0;
        case queryLastRenderedFrameLuminosityGuarded:
            return (isRendererReady() && renderer_.lastRenderedFrameLuminosityGuarded()) ? 1 : 0;
        case queryHostBackdropBindCount:
            return static_cast<LRESULT>(isRendererReady() ? renderer_.hostBackdropBindCount() : 0u);
        case queryHasPendingHostBackdropEffect:
            return (isRendererReady() && renderer_.hasPendingHostBackdropEffect()) ? 1 : 0;
        default: return 0;
        }

    case testCancelSessionMessage:
        if (!options_.testHooks) return 0;
        (void)worker_.cancelSession(static_cast<std::uint32_t>(w), static_cast<Issue>(l));
        return 0;

    case testStallUiMessage: {
        if (!options_.testHooks) return 0;
        const DWORD ms = std::min<DWORD>(kMaxTestUiStallMs, static_cast<DWORD>(w));
        signalNamedTestEvent(kTestStallEnteredEventPrefix);
        Sleep(ms);
        signalNamedTestEvent(kTestStallExitedEventPrefix);
        return 0;
    }

    case testEnqueueTrayCommandMessage: {
        if (!options_.testHooks || destroying_) return 0;
        POINT pt{};
        HMONITOR mon = nullptr;
        if (GetCursorPos(&pt)) {
            mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
        }
        pendingTrayCommands_.push_back(TrayCommandPayload{
            static_cast<UINT>(w),
            mon,
            static_cast<std::uint32_t>(l)
        });
        if (!PostMessageW(window_, trayCommandMessage, 0, 0)) {
            pendingTrayCommands_.pop_back();
        }
        return 0;
    }

    case WM_INPUT:
        diagnostics_.rawInput(reinterpret_cast<HRAWINPUT>(l));
        break;

    case WM_DEVICECHANGE: {
        const auto snap = worker_.snapshot();
        const auto keyboardLock = snap.phase == Phase::locked && snap.sessionTargets.keyboard
            ? snap.sessionId : 0;
        if (bluetoothKeyboards_.deviceChanged(w, l, keyboardLock)) {
            scheduleBluetoothNotice();
            PostMessageW(window_, bluetoothNoticeMessage, 0, 0);
        }
        break;
    }

    case bluetoothNoticeMessage:
        if (!destroying_ && phase_ == Phase::locked && activeTargets_.keyboard) {
            recomputeLayout();
            if (!isRenderSuppressed() && IsWindowVisible(window_)) renderCurrentFrame();
            uia_.notifyPhaseOrStatusChanged();
        }
        return 0;

    case trayCommandMessage: {
        if (pendingTrayCommands_.empty()) return 0;
        const TrayCommandPayload payload = pendingTrayCommands_.front();
        pendingTrayCommands_.pop_front();
        if (!destroying_) {
            handleCommand(payload.command, payload.monitor, payload.sessionId);
        }
        return 0;
    }

    case WM_COMMAND: {
        const UINT cmdId = LOWORD(w);
        const std::uint32_t targetSid = (cmdId == trayEnd) ? static_cast<std::uint32_t>(l) : 0u;
        if (handleCommand(cmdId, nullptr, targetSid)) return 0;
        break;
    }

    case trayMessage:
        if (l == WM_LBUTTONUP) {
            POINT pt{};
            HMONITOR clickMon = nullptr;
            if (GetCursorPos(&pt)) {
                clickMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
            }
            openFromTray(clickMon);
        } else if (l == WM_RBUTTONUP) {
            trayMenu();
        }
        return 0;

    case WM_CLOSE:
        hideToTray();
        return 0;

    case WM_WTSSESSION_CHANGE:
        pendingBackdropPollBudget_.reset();
        if (isRendererReady()) {
            renderer_.invalidateBackdropCapture(true);
            renderer_.invalidateWindowBackdrop();
        }
        if (w == WTS_SESSION_LOCK || w == WTS_SESSION_LOGOFF || w == WTS_CONSOLE_DISCONNECT
            || w == WTS_REMOTE_DISCONNECT) {
            (void)worker_.cancel(Issue::sessionChanged, 0);
        }
        return 0;

    case WM_POWERBROADCAST:
        pendingBackdropPollBudget_.reset();
        if (isRendererReady()) {
            renderer_.invalidateBackdropCapture(true);
            renderer_.invalidateWindowBackdrop();
        }
        if (w == PBT_APMSUSPEND || w == PBT_APMRESUMEAUTOMATIC) {
            (void)worker_.cancel(Issue::powerChanged, 0);
        }
        return TRUE;

    case WM_DISPLAYCHANGE:
        for (auto& pending : pendingTrayCommands_) {
            pending.monitor = nullptr;
        }
        (void)worker_.cancel(Issue::displayChanged, 0);
        pendingBackdropPollBudget_.reset();
        if (isRendererReady()) {
            renderer_.invalidateBackdropCapture(true);
            renderer_.invalidateWindowBackdrop();
        }
        if (IsWindowVisible(window_) && !IsIconic(window_)) {
            HMONITOR mon = MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST);
            clampWindowToMonitor(mon, nullptr, false);
            if (isRenderSuppressed()) {
                InvalidateRect(window_, nullptr, FALSE);
            } else {
                renderCurrentFrame();
            }
        }
        syncAnimationTimer();
        return 0;

    case WM_QUERYENDSESSION:
        (void)worker_.cancel(Issue::applicationExit, 0);
        return TRUE;

    case WM_ENDSESSION:
        if (w) worker_.shutdown();
        return 0;

    case WM_DESTROY: {
        destroying_ = true;
        activeRevealGeneration_ = ++revealGenerationSeq_;
        deferredShow_ = {};
        deferredFinishReveal_.reset();
        cancelPendingVeilSettle();
        cancelPendingReveal(false);
        stashedVerify_.clear();
        clearHudSessionLifecycleState(/*preserveCloseCancelRetry=*/false);
        pendingTrayCommands_.clear();
        pendingBackdropPollBudget_.reset();
        backdropFollowupRepaintPosted_ = false;
        KillTimer(window_, bluetoothNoticeTimerId);
        uia_.detachAndDestroy();
        if (animTimerRunning_) {
            KillTimer(window_, animTimerId);
            animTimerRunning_ = false;
        }
        if (veil_) {
            DestroyWindow(veil_);
            veil_ = nullptr;
        }
        veilBoundsApplied_ = false;
        bluetoothKeyboards_.detach();
        worker_.shutdown();
        diagnostics_.shutdown();
        WTSUnRegisterSessionNotification(window_);
        if (!isIsolatedTestInstance()) {
            NOTIFYICONDATAW icon{sizeof(icon)};
            icon.hWnd = window_;
            icon.uID = trayId;
            Shell_NotifyIconW(NIM_DELETE, &icon);
        }
        // A synchronous redraw during initialization can reenter WM_DESTROY.
        // Let the initializer release its resources after that call unwinds.
        if (rendererState_ == RendererState::ready) renderer_.shutdown();
        rendererState_ = RendererState::uninitialized;
        reentrantPaintDuringInit_ = false;
        releaseVirtualDesktopManager();
        PostQuitMessage(0);
        return 0;
    }
    }
    return DefWindowProcW(window_, code, w, l);
}

}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, wchar_t* args, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    constexpr auto watch = std::wstring_view{L"--cursor-watch "};
    if (args && std::wstring_view(args).starts_with(watch)) {
        return clean::CursorLock::watch(args + watch.size());
    }

    const auto options = clean::parseOptions(args);

    DWORD session = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &session) || session == 0) return 2;

    const bool isolatedTestInstance = options.testHooks && !options.testInstanceSuffix.empty();
    const std::wstring mutexName = isolatedTestInstance
        ? (std::wstring(clean::instanceName) + L"." + options.testInstanceSuffix)
        : std::wstring(clean::instanceName);
    HANDLE only = CreateMutexW(nullptr, FALSE, mutexName.c_str());
    if (!only) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (isolatedTestInstance) {
            CloseHandle(only);
            return 3;
        }
        if (options.background) {
            CloseHandle(only);
            return 0;
        }
        HWND primary = nullptr;
        const auto deadline = clean::Clock::now() + std::chrono::milliseconds(3000);
        while (clean::Clock::now() < deadline) {
            primary = FindWindowW(clean::windowClass, nullptr);
            if (primary) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        if (!primary) {
            CloseHandle(only);
            return 3;
        }
        DWORD primaryPid = 0;
        GetWindowThreadProcessId(primary, &primaryPid);
        if (primaryPid) AllowSetForegroundWindow(primaryPid);
        const BOOL posted = PostMessageW(primary, WM_COMMAND, clean::trayOpen, 0);
        CloseHandle(only);
        return posted ? 0 : 3;
    }

    const HRESULT roHr = RoInitialize(RO_INIT_SINGLETHREADED);
    const HRESULT comHr = FAILED(roHr) ? CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED) : S_FALSE;
    const auto status = clean::App(instance, options).run();
    if (SUCCEEDED(roHr)) RoUninitialize();
    else if (SUCCEEDED(comHr)) CoUninitialize();
    CloseHandle(only);
    return status;
}
