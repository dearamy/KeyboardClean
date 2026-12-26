#include "app_ui.hpp"
#include "session.hpp"
#include "settings.hpp"
#include "window_placement.hpp"
#include <windows.h>
#include <dwmapi.h>
#include <ole2.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <UIAutomation.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

namespace {
int keys = 0, clicks = 0, rolls = 0, leakedK = 0, conflictHotkeys = 0;
constexpr wchar_t kInputProbeClass[] = L"KeyboardClean.DesktopTest";
constexpr WORD probeKey = VK_F9;
constexpr WORD cleanChord[]{VK_LCONTROL, VK_LMENU, VK_LSHIFT, 'K'};
constexpr WORD customChord[]{VK_LCONTROL, VK_LSHIFT, 'L'};
constexpr WORD conflictChord[]{VK_LCONTROL, VK_LMENU, 'J'};

std::wstring gSettingsKey;

struct RunValueSnapshot {
    bool present = false;
    DWORD type = 0;
    std::vector<BYTE> data;
    bool operator==(const RunValueSnapshot&) const = default;
};

RunValueSnapshot snapshotRealRunValue() {
    RunValueSnapshot snap{};
    DWORD type = 0;
    DWORD bytes = 0;
    const LSTATUS st = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
        L"KeyboardClean",
        RRF_RT_ANY,
        &type,
        nullptr,
        &bytes);
    if (st != ERROR_SUCCESS) return snap;
    snap.present = true;
    snap.type = type;
    snap.data.resize(bytes);
    RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
        L"KeyboardClean",
        RRF_RT_ANY,
        &type,
        snap.data.data(),
        &bytes);
    return snap;
}

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

LRESULT CALLBACK probeProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_HOTKEY) {
        ++conflictHotkeys;
        return 0;
    }
    if (message == WM_KEYDOWN || message == WM_SYSKEYDOWN) {
        if (w == probeKey) ++keys;
        else if (w == 'K' || w == 'L') ++leakedK;
        else if (w == VK_PROCESSKEY) std::cout << "The input method consumed a key." << std::endl;
    }
    if (message == WM_LBUTTONDOWN) ++clicks;
    if (message == WM_MOUSEWHEEL) ++rolls;
    return DefWindowProcW(window, message, w, l);
}

HWND createInputProbe(DWORD exStyle) {
    return CreateWindowExW(exStyle, kInputProbeClass, L"KeyboardClean input verification",
                         WS_OVERLAPPEDWINDOW, 20, 50, 320, 210, nullptr, nullptr,
                         GetModuleHandleW(nullptr), nullptr);
}

void pump() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

constexpr auto kDefaultPollInterval = 20ms;
constexpr auto kFastStatePollInterval = 5ms;

template<class F, class D>
bool until(F predicate, D duration, std::chrono::milliseconds pollInterval = kDefaultPollInterval) {
    const auto end = Clock::now() + duration;
    do {
        pump();
        if (predicate()) return true;
        std::this_thread::sleep_for(pollInterval);
    } while (Clock::now() < end);
    pump();
    return predicate();
}

void pause(std::chrono::milliseconds duration) { until([] { return false; }, duration); }

INPUT keyEvent(WORD code, bool up = false) {
    INPUT event{};
    event.type = INPUT_KEYBOARD;
    const auto scan = MapVirtualKeyW(code, MAPVK_VK_TO_VSC_EX);
    event.ki.wScan = static_cast<WORD>(scan & 0xff);
    event.ki.dwFlags = KEYEVENTF_SCANCODE | (up ? KEYEVENTF_KEYUP : 0);
    if (scan & 0xe000) event.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    return event;
}

void key(WORD code, bool up = false) {
    auto event = keyEvent(code, up);
    require(SendInput(1, &event, sizeof(event)) == 1, "SendInput keyboard failed");
}

template<size_t N>
void sendChord(const WORD (&chord)[N], bool down) {
    std::array<INPUT, N> events{};
    for (size_t i = 0; i < N; ++i) {
        events[i] = keyEvent(chord[down ? i : N - i - 1], !down);
    }
    require(SendInput(static_cast<UINT>(N), events.data(), sizeof(INPUT)) == N, "SendInput chord failed");
}

void shortcut(bool down) { sendChord(cleanChord, down); }

template<size_t N>
struct ChordReleaseGuard {
    const WORD (&chord)[N];
    bool active = false;
    explicit ChordReleaseGuard(const WORD (&c)[N]) : chord(c) {}
    ~ChordReleaseGuard() {
        if (active) {
            try { sendChord(chord, false); } catch (...) {}
        }
    }
};

struct ShortcutReleaseGuard {
    bool active = false;
    ~ShortcutReleaseGuard() {
        if (active) {
            try { shortcut(false); } catch (...) {}
        }
    }
};

struct MouseLeftUpGuard {
    bool active = false;
    ~MouseLeftUpGuard() {
        if (active) {
            try {
                INPUT event{};
                event.type = INPUT_MOUSE;
                event.mi.dwFlags = MOUSEEVENTF_LEFTUP;
                SendInput(1, &event, sizeof(event));
            } catch (...) {}
        }
    }
};

struct ManualResetEventGuard {
    HANDLE handle = nullptr;
    explicit ManualResetEventGuard(const std::wstring& name)
        : handle(CreateEventW(nullptr, TRUE, FALSE, name.c_str())) {
        require(handle != nullptr, "CreateEventW failed for test synchronization event");
        require(ResetEvent(handle) != FALSE, "ResetEvent failed for test synchronization event");
    }
    ~ManualResetEventGuard() {
        if (handle) CloseHandle(handle);
    }
    ManualResetEventGuard(const ManualResetEventGuard&) = delete;
    ManualResetEventGuard& operator=(const ManualResetEventGuard&) = delete;
};

constexpr DWORD kWin11HostBackdropBuild = 22000;
constexpr int kDefaultMonitorDpi = 96;
constexpr int kMonitorDpiTypeEffective = 0; // MDT_EFFECTIVE_DPI
constexpr int kMonitorRectTolerancePx = 2;
constexpr wchar_t kVirtualDesktopsRegPath[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\VirtualDesktops";
constexpr wchar_t kVirtualDesktopIdsRegValue[] = L"VirtualDesktopIDs";
constexpr wchar_t kTestStallEnteredEventPrefix[] = L"Local\\KeyboardClean.TestStallEntered.";
constexpr wchar_t kTestStallExitedEventPrefix[] = L"Local\\KeyboardClean.TestStallExited.";
constexpr DWORD kTestStallEnteredWaitMs = 2000;
constexpr DWORD kTestStallExitedWaitMs = 4000;
constexpr int kMinVirtualDesktopSwitchSteps = 8;
constexpr DWORD kWrongDesktopGuidMask = 0x5A5A5A5Au;
constexpr auto kVeilSettleWaitTimeout = 2s;
constexpr auto kVeilSettleObserveTimeout = 3s;
constexpr auto kDiagnosticsFlushTimeout = 3s;
constexpr wchar_t kDelayRevealTestArgs[] = L"--background --test-hooks --test-delay-reveal-ms 250";
constexpr wchar_t kInjectTrayOpenDuringRenderArgs[] =
    L"--background --test-hooks --test-delay-reveal-ms 150 --test-inject-tray-open-during-render";
constexpr wchar_t kForceVeilSettleTimeoutArgs[] = L"--background --test-hooks --test-force-veil-settle-timeout";
constexpr wchar_t kCloakPostRenderOnceArgs[] =
    L"--background --test-hooks --test-cloak-post-render-once";
constexpr wchar_t kCloakPostRenderDelayedResumeArgs[] =
    L"--background --test-hooks --test-cloak-post-render-once --test-delay-resumed-reveal-ms 250";
constexpr std::uint64_t kDeadlineExpireInitialDelayMs = 200;
constexpr std::uint64_t kDeadlineExpireResumedDelayMs = 580;
static_assert(kDeadlineExpireInitialDelayMs < clean::kVirtualDesktopRevealDeadlineMs,
              "Initial delay for deadline-expiry test must complete before the original reveal deadline");
static_assert(kDeadlineExpireResumedDelayMs < clean::kVirtualDesktopRevealDeadlineMs,
              "Resumed delay must stay below a single deadline so a buggy deadline reset would recover and lock");
static_assert(kDeadlineExpireInitialDelayMs + kDeadlineExpireResumedDelayMs > clean::kVirtualDesktopRevealDeadlineMs,
              "Combined initial + resumed delay must exceed the original reveal deadline");
constexpr LONG kPlacementPreserveOffsetPx = 48;
std::wstring makeCloakPostRenderDeadlineExpireArgs() {
    return L"--background --test-hooks --test-delay-reveal-ms "
        + std::to_wstring(kDeadlineExpireInitialDelayMs)
        + L" --test-cloak-post-render-once --test-delay-resumed-reveal-ms "
        + std::to_wstring(kDeadlineExpireResumedDelayMs);
}
constexpr wchar_t kLoseHudOnFirstLockArgs[] =
    L"--background --test-hooks --test-lose-hud-on-first-lock";
constexpr int kFailHudCancelPostCount = 4;
constexpr int kFailCloseCancelPostCount = 2;
std::wstring makeFailCancelPostOnCloseArgs() {
    return L"--background --test-hooks --test-lose-hud-on-first-lock --test-fail-hud-cancel-post-count "
        + std::to_wstring(kFailHudCancelPostCount)
        + L" --test-fail-close-cancel-post-count "
        + std::to_wstring(kFailCloseCancelPostCount);
}
constexpr wchar_t kDiagnosticsSubdirApp[] = L"KeyboardClean";
constexpr wchar_t kDiagnosticsSubdirLogs[] = L"Logs";
constexpr std::wstring_view kDiagnosticsFilePrefix = L"cleaning-";
constexpr std::wstring_view kDiagnosticsFileExtension = L".jsonl";
constexpr std::string_view kSessionEndedEventToken = "\"event\":\"session_ended\"";
constexpr std::string_view kRenderFailedToken = "render_failed";
constexpr std::string_view kRenderFailedReasonToken = "\"reason\":\"render_failed\"";
constexpr std::string_view kCancelledReasonToken = "\"reason\":\"cancelled\"";
constexpr std::string_view kVeilPlacementStageToken = "\"failure_stage\":\"veil_placement\"";
constexpr std::string_view kHudDesktopPlacementStageToken = "\"failure_stage\":\"hud_desktop_placement\"";
constexpr std::string_view kPhaseChangedEventToken = "\"event\":\"phase_changed\"";
constexpr std::string_view kLockedPhaseToken = "\"phase\":\"locked\"";
constexpr std::string_view kHudPlacementDiagnosticEventToken = "\"event\":\"hud_placement_diagnostic\"";
constexpr std::string_view kOutcomeRetryRevealToken = "\"outcome\":\"retry_reveal\"";
constexpr std::string_view kOutcomeRecoveredToken = "\"outcome\":\"recovered\"";
constexpr std::string_view kOutcomeFailedToken = "\"outcome\":\"failed\"";
constexpr std::string_view kSiteFinishPostRenderToken = "\"site\":\"finish_post_render\"";
constexpr std::string_view kSiteApplySnapshotPreToken = "\"site\":\"apply_snapshot_pre\"";
constexpr std::string_view kSiteRevealDeadlineToken = "\"site\":\"reveal_deadline\"";
constexpr std::string_view kVdmQuerySkippedTrueToken = "\"vdm_query_skipped\":true";
constexpr std::string_view kGuidProofNotCheckedToken = "\"guid_proof\":\"not_checked\"";
constexpr std::string_view kRevealElapsedMsField = "\"reveal_elapsed_ms\":";
constexpr std::string_view kElapsedMsField = "\"elapsed_ms\":";
using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOEXW*);

bool isWin11Host() {
    static const bool win11 = []() -> bool {
        if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
            auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"));
            if (fn) {
                OSVERSIONINFOEXW info{};
                info.dwOSVersionInfoSize = sizeof(info);
                if (fn(&info) == 0) {
                    return info.dwBuildNumber >= kWin11HostBackdropBuild;
                }
            }
        }
        return false;
    }();
    return win11;
}

INPUT vkKeyEvent(WORD vk, bool up = false) {
    INPUT event{};
    event.type = INPUT_KEYBOARD;
    event.ki.wVk = vk;
    const auto scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC_EX);
    event.ki.wScan = static_cast<WORD>(scan & 0xff);
    event.ki.dwFlags = up ? KEYEVENTF_KEYUP : 0;
    if ((scan & 0xe000) != 0 || vk == VK_LWIN || vk == VK_RWIN || vk == VK_LEFT || vk == VK_RIGHT) {
        event.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    }
    return event;
}

bool tryTapWinCtrlKey(WORD mainVk) noexcept {
    INPUT down[] = {
        vkKeyEvent(VK_LWIN, false),
        vkKeyEvent(VK_LCONTROL, false),
        vkKeyEvent(mainVk, false)
    };
    INPUT up[] = {
        vkKeyEvent(mainVk, true),
        vkKeyEvent(VK_LCONTROL, true),
        vkKeyEvent(VK_LWIN, true)
    };
    const UINT downCount = static_cast<UINT>(std::size(down));
    const UINT upCount = static_cast<UINT>(std::size(up));
    const bool downOk = SendInput(downCount, down, sizeof(INPUT)) == downCount;
    Sleep(40);
    const bool upOk = SendInput(upCount, up, sizeof(INPUT)) == upCount;
    return downOk && upOk;
}

void tapWinCtrlKey(WORD mainVk) {
    require(tryTapWinCtrlKey(mainVk), "SendInput Win+Ctrl virtual-desktop chord failed");
}

std::wstring formatGuidBraced(const GUID& g) {
    wchar_t buf[64]{};
    swprintf_s(buf,
               L"{%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x}",
               g.Data1,
               static_cast<unsigned int>(g.Data2),
               static_cast<unsigned int>(g.Data3),
               static_cast<unsigned int>(g.Data4[0]),
               static_cast<unsigned int>(g.Data4[1]),
               static_cast<unsigned int>(g.Data4[2]),
               static_cast<unsigned int>(g.Data4[3]),
               static_cast<unsigned int>(g.Data4[4]),
               static_cast<unsigned int>(g.Data4[5]),
               static_cast<unsigned int>(g.Data4[6]),
               static_cast<unsigned int>(g.Data4[7]));
    return buf;
}

bool isHwndCloakedIndependent(HWND hwnd) {
    if (!hwnd) return true;
    DWORD cloaked = 0;
    if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))) {
        return true;
    }
    return cloaked != 0;
}

bool isHwndOnCurrentDesktopIndependent(IVirtualDesktopManager* vdm, HWND hwnd) {
    if (!vdm || !hwnd) return false;
    BOOL onCurrent = FALSE;
    return SUCCEEDED(vdm->IsWindowOnCurrentVirtualDesktop(hwnd, &onCurrent)) && onCurrent != FALSE;
}

bool isToolWindowOnCurrentDesktopIndependent(IVirtualDesktopManager* vdm, HWND veil, HWND mainHud) {
    if (!vdm || !veil || !mainHud) return false;
    if (IsWindowVisible(veil) == FALSE || IsIconic(veil) != FALSE || isHwndCloakedIndependent(veil)) {
        return false;
    }
    constexpr LONG_PTR kRequiredVeilExStyle = WS_EX_TOOLWINDOW | WS_EX_TOPMOST;
    if ((GetWindowLongPtrW(veil, GWL_EXSTYLE) & kRequiredVeilExStyle) != kRequiredVeilExStyle) {
        return false;
    }
    if (GetWindow(mainHud, GW_HWNDNEXT) != veil) {
        return false;
    }
    BOOL onCurrent = FALSE;
    const HRESULT hr = vdm->IsWindowOnCurrentVirtualDesktop(veil, &onCurrent);
    return SUCCEEDED(hr) ? (onCurrent != FALSE) : (hr == TYPE_E_ELEMENTNOTFOUND);
}

ULONGLONG currentUtcFileTime() noexcept {
    FILETIME utc{};
    GetSystemTimePreciseAsFileTime(&utc);
    ULARGE_INTEGER value{};
    value.LowPart = utc.dwLowDateTime;
    value.HighPart = utc.dwHighDateTime;
    return value.QuadPart;
}

bool parseUnsigned64(std::wstring_view text, ULONGLONG& out) noexcept {
    if (text.empty()) return false;
    ULONGLONG value = 0;
    constexpr ULONGLONG kDecimalRadix = 10;
    for (const wchar_t ch : text) {
        if (ch < L'0' || ch > L'9') return false;
        const ULONGLONG digit = static_cast<ULONGLONG>(ch - L'0');
        if (value > ((std::numeric_limits<ULONGLONG>::max)() - digit) / kDecimalRadix) {
            return false;
        }
        value = value * kDecimalRadix + digit;
    }
    out = value;
    return true;
}

std::optional<std::filesystem::path> findLatestSessionLogForPid(DWORD childPid,
                                                                ULONGLONG minTimestampUtc = 0) {
    wchar_t* localAppData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)) || !localAppData) {
        return std::nullopt;
    }
    std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> pathGuard(localAppData, CoTaskMemFree);
    const std::filesystem::path logDir =
        std::filesystem::path(pathGuard.get()) / kDiagnosticsSubdirApp / kDiagnosticsSubdirLogs;
    const std::wstring pidToken = std::to_wstring(childPid);

    std::optional<std::filesystem::path> latestPath;
    ULONGLONG latestTimestamp = 0;
    ULONGLONG latestSequence = 0;

    std::error_code ec;
    for (std::filesystem::directory_iterator it(logDir, ec), end; !ec && it != end; it.increment(ec)) {
        const auto path = it->path();
        const std::wstring name = path.filename().native();
        if (!name.starts_with(kDiagnosticsFilePrefix) || path.extension() != kDiagnosticsFileExtension) {
            continue;
        }
        const std::wstring stem = path.stem().native();
        if (!stem.starts_with(kDiagnosticsFilePrefix)) {
            continue;
        }
        const std::wstring_view id = std::wstring_view(stem).substr(kDiagnosticsFilePrefix.size());
        const std::size_t firstDash = id.find(L'-');
        if (firstDash == std::wstring_view::npos) continue;
        const std::size_t secondDash = id.find(L'-', firstDash + 1);
        if (secondDash == std::wstring_view::npos || id.find(L'-', secondDash + 1) != std::wstring_view::npos) {
            continue;
        }
        if (id.compare(firstDash + 1, secondDash - firstDash - 1, pidToken) != 0) {
            continue;
        }
        ULONGLONG timestamp = 0;
        ULONGLONG sequence = 0;
        if (!parseUnsigned64(id.substr(0, firstDash), timestamp)
            || !parseUnsigned64(id.substr(secondDash + 1), sequence)) {
            continue;
        }
        if (timestamp < minTimestampUtc) {
            continue;
        }
        if (!latestPath.has_value()
            || timestamp > latestTimestamp
            || (timestamp == latestTimestamp && sequence > latestSequence)) {
            latestPath = path;
            latestTimestamp = timestamp;
            latestSequence = sequence;
        }
    }
    return latestPath;
}

std::size_t findLogLinePosition(std::string_view logText,
                                std::initializer_list<std::string_view> requiredTokens,
                                std::size_t searchFrom = 0) {
    std::size_t lineStart = searchFrom;
    while (lineStart < logText.size()) {
        const std::size_t lineEnd = logText.find('\n', lineStart);
        const std::string_view line = (lineEnd == std::string_view::npos)
            ? logText.substr(lineStart)
            : logText.substr(lineStart, lineEnd - lineStart);
        bool allPresent = true;
        for (const std::string_view token : requiredTokens) {
            if (line.find(token) == std::string_view::npos) {
                allPresent = false;
                break;
            }
        }
        if (allPresent) {
            return lineStart;
        }
        if (lineEnd == std::string_view::npos) {
            break;
        }
        lineStart = lineEnd + 1;
    }
    return std::string_view::npos;
}

std::size_t countLogLinesMatching(std::string_view logText,
                                  std::initializer_list<std::string_view> requiredTokens) {
    std::size_t count = 0;
    std::size_t searchFrom = 0;
    while (searchFrom < logText.size()) {
        const std::size_t matchPos = findLogLinePosition(logText, requiredTokens, searchFrom);
        if (matchPos == std::string_view::npos) {
            break;
        }
        ++count;
        const std::size_t lineEnd = logText.find('\n', matchPos);
        if (lineEnd == std::string_view::npos) {
            break;
        }
        searchFrom = lineEnd + 1;
    }
    return count;
}

bool parseUintFieldFromLogLine(std::string_view logText,
                               std::size_t linePos,
                               std::string_view key,
                               std::uint64_t& outValue) noexcept {
    if (linePos >= logText.size() || key.empty()) {
        return false;
    }
    const std::size_t lineEnd = logText.find('\n', linePos);
    const std::string_view line = (lineEnd == std::string_view::npos)
        ? logText.substr(linePos)
        : logText.substr(linePos, lineEnd - linePos);
    const std::size_t keyPos = line.find(key);
    if (keyPos == std::string_view::npos) {
        return false;
    }
    std::size_t pos = keyPos + key.size();
    if (pos >= line.size() || line[pos] < '0' || line[pos] > '9') {
        return false;
    }
    constexpr std::uint64_t kDecimalRadix = 10;
    std::uint64_t value = 0;
    while (pos < line.size() && line[pos] >= '0' && line[pos] <= '9') {
        const std::uint64_t digit = static_cast<std::uint64_t>(line[pos] - '0');
        if (value > ((std::numeric_limits<std::uint64_t>::max)() - digit) / kDecimalRadix) {
            return false;
        }
        value = value * kDecimalRadix + digit;
        ++pos;
    }
    if (pos < line.size() && line[pos] != ',' && line[pos] != '}' && line[pos] != '\r') {
        return false;
    }
    outValue = value;
    return true;
}

bool readCompletedChildSessionLog(DWORD childPid,
                                  std::string& outContent,
                                  ULONGLONG minTimestampUtc = 0) {
    const auto path = findLatestSessionLogForPid(childPid, minTimestampUtc);
    if (!path.has_value()) {
        return false;
    }
    std::ifstream input(*path, std::ios::binary);
    if (!input) {
        return false;
    }
    std::string content((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    if (input.bad()) {
        return false;
    }
    const std::size_t endLinePos = findLogLinePosition(content, {kSessionEndedEventToken});
    if (endLinePos == std::string_view::npos || content.find('\n', endLinePos) == std::string::npos) {
        return false;
    }
    outContent = std::move(content);
    return true;
}

bool childLogContainsSessionEndedRow(DWORD childPid,
                                     std::string_view requiredSubstr1,
                                     std::string_view requiredSubstr2,
                                     ULONGLONG minTimestampUtc = 0) {
    std::string content;
    if (!readCompletedChildSessionLog(childPid, content, minTimestampUtc)) {
        return false;
    }
    return findLogLinePosition(content, {kSessionEndedEventToken, requiredSubstr1, requiredSubstr2})
        != std::string_view::npos;
}

bool probeCurrentDesktopGuid(IVirtualDesktopManager* vdm, GUID& out) {
    if (!vdm) return false;
    const auto tryProbe = [&](DWORD exStyle, int maxAttempts) -> bool {
        HWND tmp = CreateWindowExW(
            exStyle,
            L"STATIC",
            L"",
            WS_POPUP,
            clean::kVirtualDesktopProbeOriginPx,
            clean::kVirtualDesktopProbeOriginPx,
            clean::kVirtualDesktopProbeExtentPx,
            clean::kVirtualDesktopProbeExtentPx,
            nullptr,
            nullptr,
            GetModuleHandleW(nullptr),
            nullptr);
        if (!tmp) return false;
        SetLayeredWindowAttributes(tmp, 0, 0, LWA_ALPHA);
        SetWindowPos(tmp, nullptr,
                     clean::kVirtualDesktopProbeOriginPx,
                     clean::kVirtualDesktopProbeOriginPx,
                     clean::kVirtualDesktopProbeExtentPx,
                     clean::kVirtualDesktopProbeExtentPx,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        bool found = false;
        for (int attempt = 0; attempt < maxAttempts; ++attempt) {
            MSG msg{};
            while (PeekMessageW(&msg, tmp, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            GUID candidate{};
            if (isHwndOnCurrentDesktopIndependent(vdm, tmp)
                && SUCCEEDED(vdm->GetWindowDesktopId(tmp, &candidate))
                && !clean::isNullGuid(candidate)) {
                out = candidate;
                found = true;
                break;
            }
            if (attempt + 1 < maxAttempts) {
                Sleep(clean::kVirtualDesktopProbePollDelayMs);
            }
        }
        DestroyWindow(tmp);
        return found;
    };

    constexpr DWORD kToolProbeExStyle =
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
    if (tryProbe(kToolProbeExStyle, clean::kVirtualDesktopProbeFirstPassAttempts)) {
        return true;
    }
    constexpr DWORD kStandardProbeExStyle = WS_EX_LAYERED | WS_EX_TRANSPARENT;
    return tryProbe(kStandardProbeExStyle, clean::kVirtualDesktopProbeFallbackAttempts);
}

std::vector<GUID> snapshotVirtualDesktopIds() {
    std::vector<GUID> ids;
    DWORD bytes = 0;
    if (RegGetValueW(HKEY_CURRENT_USER,
                     kVirtualDesktopsRegPath,
                     kVirtualDesktopIdsRegValue,
                     RRF_RT_REG_BINARY,
                     nullptr,
                     nullptr,
                     &bytes) != ERROR_SUCCESS
        || bytes == 0
        || (bytes % sizeof(GUID)) != 0) {
        return ids;
    }
    std::vector<BYTE> buf(bytes);
    DWORD readBytes = bytes;
    if (RegGetValueW(HKEY_CURRENT_USER,
                     kVirtualDesktopsRegPath,
                     kVirtualDesktopIdsRegValue,
                     RRF_RT_REG_BINARY,
                     nullptr,
                     buf.data(),
                     &readBytes) != ERROR_SUCCESS
        || readBytes == 0
        || (readBytes % sizeof(GUID)) != 0) {
        return ids;
    }
    const std::size_t count = readBytes / sizeof(GUID);
    ids.resize(count);
    std::memcpy(ids.data(), buf.data(), readBytes);
    return ids;
}

bool containsGuid(const std::vector<GUID>& list, const GUID& target) {
    for (const auto& item : list) {
        if (clean::guidsEqual(item, target)) {
            return true;
        }
    }
    return false;
}

int queryMonitorEffectiveDpi(HMONITOR hMon) {
    using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    static const GetDpiForMonitorFn fn = []() -> GetDpiForMonitorFn {
        HMODULE shcore = LoadLibraryW(L"Shcore.dll");
        if (!shcore) return nullptr;
        return reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(shcore, "GetDpiForMonitor"));
    }();
    if (fn) {
        UINT dpiX = 0;
        UINT dpiY = 0;
        if (SUCCEEDED(fn(hMon, kMonitorDpiTypeEffective, &dpiX, &dpiY)) && dpiX >= 1u) {
            return static_cast<int>(dpiX);
        }
    }
    return kDefaultMonitorDpi;
}

bool rectMatchesWithin(const RECT& actual, const RECT& expected, int tolerancePx) {
    return std::abs(actual.left - expected.left) <= tolerancePx
        && std::abs(actual.top - expected.top) <= tolerancePx
        && std::abs(actual.right - expected.right) <= tolerancePx
        && std::abs(actual.bottom - expected.bottom) <= tolerancePx;
}

struct MonitorEntry {
    HMONITOR handle = nullptr;
    RECT work{};
    RECT monitor{};
    bool isPrimary = false;
    int dpi = kDefaultMonitorDpi;
};

std::vector<MonitorEntry> enumerateMonitors() {
    std::vector<MonitorEntry> list;
    EnumDisplayMonitors(
        nullptr,
        nullptr,
        [](HMONITOR hMon, HDC, LPRECT, LPARAM data) -> BOOL {
            auto* out = reinterpret_cast<std::vector<MonitorEntry>*>(data);
            MONITORINFO mi{sizeof(mi)};
            if (GetMonitorInfoW(hMon, &mi)) {
                out->push_back(MonitorEntry{
                    hMon,
                    mi.rcWork,
                    mi.rcMonitor,
                    (mi.dwFlags & MONITORINFOF_PRIMARY) != 0,
                    queryMonitorEffectiveDpi(hMon)
                });
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&list));
    return list;
}

void mouse(DWORD flags, LONG dx = 0, LONG dy = 0, DWORD data = 0) {
    INPUT event{};
    event.type = INPUT_MOUSE;
    event.mi.dx = dx;
    event.mi.dy = dy;
    event.mi.mouseData = data;
    event.mi.dwFlags = flags;
    require(SendInput(1, &event, sizeof(event)) == 1, "SendInput mouse failed");
}

std::wstring dlgText(HWND window, int id) {
    wchar_t text[256]{};
    GetDlgItemTextW(window, id, text, static_cast<int>(std::size(text)));
    return text;
}

bool hasText(HWND window, int id, const wchar_t* prefix) {
    return dlgText(window, id).starts_with(prefix);
}

bool isTopmost(HWND window) {
    return IsWindow(window) && ((GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0);
}

bool locked(HWND window) {
    return IsWindow(window) && hasText(window, clean::timeText, L"Auto-unlocks in");
}

bool ready(HWND window) {
    return IsWindow(window) && hasText(window, clean::startButton, L"Start Cleaning")
        && IsWindowEnabled(GetDlgItem(window, clean::startButton));
}

LRESULT sendMessageChecked(HWND window, UINT msg, WPARAM w, LPARAM l, const char* err) {
    constexpr auto kMessageTimeout = 2000ms;
    if (msg == WM_COMMAND || msg == clean::trayMessage
        || (msg == clean::queryTestStateMessage && w == clean::queryVeilVisible)) {
        // These handlers can call IVirtualDesktopManager. Synchronous cross-thread sends
        // can fail that COM call with RPC_E_CANTCALLOUT_ININPUTSYNCCALL.
        // Callbacks run on the sending thread. Ignore late replies after a timeout.
        static thread_local ULONG_PTR request = 0;
        static thread_local std::optional<LRESULT> reply;
        reply.reset();
        require(SendMessageCallbackW(window, msg, w, l, [](HWND, UINT, ULONG_PTR id, LRESULT value) {
            if (id == request) reply = value;
        }, ++request) != FALSE, err);
        require(until([] { return reply.has_value(); }, kMessageTimeout, kFastStatePollInterval), err);
        return *reply;
    }
    DWORD_PTR result = 0;
    require(SendMessageTimeoutW(window, msg, w, l, SMTO_ABORTIFHUNG,
                                static_cast<UINT>(kMessageTimeout.count()), &result) != 0, err);
    return static_cast<LRESULT>(result);
}

LRESULT queryState(HWND window, clean::TestStateQuery q) {
    return sendMessageChecked(window, clean::queryTestStateMessage, q, 0,
                              "KeyboardClean did not answer test state query");
}

bool preparingHudPresented(HWND hud) {
    // The hidden controls already have text while desktop placement may still
    // temporarily demote the window. Exercise commands on the first visible frame.
    return IsWindowVisible(hud) && hasText(hud, clean::statusText, L"Release ")
        && queryState(hud, clean::queryPendingRevealActive) == 0
        && queryState(hud, clean::queryHasPresentedFrame) == 1;
}

HWND waitForVeilSettled(IVirtualDesktopManager* vdm, HWND hud, const char* failureMessage) {
    HWND settledVeil = nullptr;
    require(until([&] {
        HWND v = FindWindowW(clean::veilWindowClass, nullptr);
        if (v != nullptr
            && queryState(hud, clean::queryPendingVeilSettleActive) == 0
            && queryState(hud, clean::queryVeilVisible) == 1
            && isToolWindowOnCurrentDesktopIndependent(vdm, v, hud)) {
            settledVeil = v;
            return true;
        }
        return false;
    }, kVeilSettleWaitTimeout), failureMessage);
    return settledVeil;
}

void command(HWND window, int id) {
    sendMessageChecked(window, WM_COMMAND, static_cast<WPARAM>(id), 0,
                       "KeyboardClean did not answer its window command");
}

void setTargets(HWND window, clean::LockTargets desired) {
    const auto current = clean::LockTargets::fromMask(static_cast<std::uint32_t>(queryState(window, clean::queryLockTargetsMask)));
    if (current == desired) return;
    // Enable any target we want ON before disabling any target we want OFF (so we never hit empty-target guard)
    if (desired.keyboard && !current.keyboard) command(window, clean::toggleLockKeyboard);
    if (desired.pointer && !current.pointer) command(window, clean::toggleLockPointer);
    if (!desired.keyboard && current.keyboard) command(window, clean::toggleLockKeyboard);
    if (!desired.pointer && current.pointer) command(window, clean::toggleLockPointer);
    require(until([&] {
        return queryState(window, clean::queryLockTargetsMask) == static_cast<LRESULT>(desired.mask());
    }, 2s), "Could not switch lock targets");
}

struct PrimaryProcess {
    HANDLE process = nullptr;
    HWND window = nullptr;
    DWORD pid = 0;

    PrimaryProcess(const wchar_t* path, const std::wstring& extraArgs, bool forceStartupShowNormal = false) {
        std::wstring cmd = L"\"" + std::wstring(path) + L"\" --no-autostart --settings-key \"" + gSettingsKey + L"\"";
        if (!extraArgs.empty()) cmd += L" " + extraArgs;
        STARTUPINFOW startup{sizeof(startup)};
        if (forceStartupShowNormal) {
            startup.dwFlags = STARTF_USESHOWWINDOW;
            startup.wShowWindow = SW_SHOWNORMAL;
        }
        PROCESS_INFORMATION info{};
        require(CreateProcessW(path, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &info),
                "Could not launch KeyboardClean.exe");
        CloseHandle(info.hThread);
        process = info.hProcess;
        pid = info.dwProcessId;
        if (!until([&] {
            HWND candidate = FindWindowW(clean::windowClass, nullptr);
            DWORD wpid = 0;
            if (candidate) GetWindowThreadProcessId(candidate, &wpid);
            if (wpid == pid) window = candidate;
            return window != nullptr;
        }, 5s)) {
            TerminateProcess(process, 1);
            CloseHandle(process);
            process = nullptr;
            throw std::runtime_error("KeyboardClean primary window did not appear");
        }
    }

    ~PrimaryProcess() {
        if (!process) return;
        if (IsWindow(window)) PostMessageW(window, WM_COMMAND, clean::trayExit, 0);
        if (WaitForSingleObject(process, 2500) == WAIT_TIMEOUT) TerminateProcess(process, 1);
        WaitForSingleObject(process, 2500);
        CloseHandle(process);
    }
};

DWORD launchSecondInstance(const wchar_t* path, const std::wstring& extraArgs) {
    std::wstring cmd = L"\"" + std::wstring(path) + L"\" --no-autostart --settings-key \"" + gSettingsKey + L"\"";
    if (!extraArgs.empty()) cmd += L" " + extraArgs;
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION info{};
    require(CreateProcessW(path, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &info),
            "Could not launch second KeyboardClean.exe");
    CloseHandle(info.hThread);
    const DWORD wait = WaitForSingleObject(info.hProcess, 5000);
    DWORD exitCode = 999;
    if (wait != WAIT_OBJECT_0) {
        TerminateProcess(info.hProcess, 1);
        CloseHandle(info.hProcess);
        throw std::runtime_error("Second instance did not exit in time");
    }
    GetExitCodeProcess(info.hProcess, &exitCode);
    CloseHandle(info.hProcess);
    return exitCode;
}

void focus(HWND window) {
    ShowWindow(window, SW_SHOWNORMAL);
    SetForegroundWindow(window);
    if (GetForegroundWindow() != window) {
        DWORD target = GetWindowThreadProcessId(window, nullptr);
        DWORD current = GetWindowThreadProcessId(GetForegroundWindow(), nullptr);
        if (target && current && current != target && AttachThreadInput(target, current, TRUE)) {
            SetForegroundWindow(window);
            AttachThreadInput(target, current, FALSE);
        }
    }
    require(until([&] { return GetForegroundWindow() == window; }, 1s),
            "Could not bring the controlled test window to the front. No input was sent.");
    if (GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId()) {
        SetFocus(window);
        require(GetFocus() == window, "The controlled test window did not have keyboard focus.");
    }
}

POINT position() {
    POINT point{};
    require(GetCursorPos(&point) != FALSE, "Cannot read cursor position");
    return point;
}

RECT clip() {
    RECT bounds{};
    require(GetClipCursor(&bounds) != FALSE, "Cannot read cursor bounds");
    return bounds;
}

void sendProbe(HWND probe, bool expectUnlocked = false) {
    require(GetForegroundWindow() == probe, "Test window lost focus. No typing was sent.");
    POINT click{85, 65};
    require(ClientToScreen(probe, &click) && SetCursorPos(click.x, click.y), "Could not target the mouse probe");
    if (expectUnlocked) {
        require(GetForegroundWindow() == probe && WindowFromPoint(position()) == probe,
                "Another window covers the unlocked probe. No click was sent.");
    }
    MouseLeftUpGuard release;
    release.active = true;
    mouse(MOUSEEVENTF_LEFTDOWN);
    pause(40ms);
    mouse(MOUSEEVENTF_LEFTUP);
    release.active = false;
    pause(45ms);
    mouse(MOUSEEVENTF_WHEEL, 0, 0, WHEEL_DELTA);
    pause(100ms);
    require(GetForegroundWindow() == probe, "Test window lost focus after mouse input.");
    SetFocus(probe);
    key(probeKey);
    pause(50ms);
    key(probeKey, true);
    pause(130ms);
}

IUIAutomationElement* findByAutomationId(IUIAutomation* uia, IUIAutomationElement* root, const wchar_t* id) {
    VARIANT v{};
    v.vt = VT_BSTR;
    v.bstrVal = SysAllocString(id);
    IUIAutomationCondition* cond = nullptr;
    require(SUCCEEDED(uia->CreatePropertyCondition(UIA_AutomationIdPropertyId, v, &cond)) && cond,
            "CreatePropertyCondition failed");
    VariantClear(&v);
    IUIAutomationElement* found = nullptr;
    const HRESULT hr = root->FindFirst(TreeScope_Descendants, cond, &found);
    cond->Release();
    return SUCCEEDED(hr) ? found : nullptr;
}

void invokeUiaElement(IUIAutomationElement* el, const char* errMsg) {
    IUIAutomationInvokePattern* inv = nullptr;
    require(SUCCEEDED(el->GetCurrentPatternAs(UIA_InvokePatternId, IID_IUIAutomationInvokePattern,
                                              reinterpret_cast<void**>(&inv))) && inv, errMsg);
    const HRESULT hr = inv->Invoke();
    inv->Release();
    require(SUCCEEDED(hr), errMsg);
}

void toggleUiaElement(IUIAutomationElement* el, const char* errMsg) {
    IUIAutomationTogglePattern* tog = nullptr;
    require(SUCCEEDED(el->GetCurrentPatternAs(UIA_TogglePatternId, IID_IUIAutomationTogglePattern,
                                              reinterpret_cast<void**>(&tog))) && tog, errMsg);
    const HRESULT hr = tog->Toggle();
    tog->Release();
    require(SUCCEEDED(hr), errMsg);
}

void testBackgroundAndSecondInstance(const wchar_t* exe, HWND probe) {
    focus(probe);
    {
        PrimaryProcess bg(exe, L"--background");
        pause(200ms);
        require(!IsWindowVisible(bg.window), "Background first launch unexpectedly showed window");
        require(GetForegroundWindow() == probe, "Background first launch changed foreground");
        require(queryState(bg.window, clean::queryRendererInitialized) == 0,
                "Background launch initialized renderer before first show");
        require(queryState(bg.window, clean::queryUsingGdiFallback) == 0,
                "Background launch triggered GDI fallback before first show");
        sendMessageChecked(bg.window, WM_PAINT, 0, 0, "Background window did not answer hidden WM_PAINT");
        require(queryState(bg.window, clean::queryRendererInitialized) == 0,
                "Hidden WM_PAINT unexpectedly initialized renderer");
        require(queryState(bg.window, clean::queryUsingGdiFallback) == 0,
                "Hidden WM_PAINT unexpectedly triggered GDI fallback");

        require(launchSecondInstance(exe, L"--background") == 0, "Background second instance did not exit 0");
        pause(150ms);
        require(!IsWindowVisible(bg.window), "Background second instance showed primary window");
        require(GetForegroundWindow() == probe, "Background second instance changed foreground");
        require(queryState(bg.window, clean::queryRendererInitialized) == 0,
                "Background second instance unexpectedly initialized renderer");

        require(launchSecondInstance(exe, L"") == 0, "Interactive second instance did not exit 0");
        require(until([&] { return IsWindowVisible(bg.window) != FALSE; }, 2s),
                "Interactive second instance did not show primary window");
        require(queryState(bg.window, clean::queryRendererInitialized) == 1,
                "First interactive show did not initialize renderer");

        PostMessageW(bg.window, WM_CLOSE, 0, 0);
        require(until([&] { return !IsWindowVisible(bg.window); }, 2s), "WM_CLOSE did not hide window");
        require(WaitForSingleObject(bg.process, 100) == WAIT_TIMEOUT, "WM_CLOSE terminated process");
        require(until([&] { return queryState(bg.window, clean::queryPendingCancelToken) == 0; }, 2s),
                "Close acknowledgement did not clear pendingCancelToken");

        // Genuine lock shortcut from hidden must show visible HUD and lock
        focus(probe);
        shortcut(true);
        shortcut(false);
        require(until([&] { return locked(bg.window) && IsWindowVisible(bg.window); }, 4s),
                "Lock shortcut from hidden did not produce visible locked HUD");

        PostMessageW(bg.window, WM_CLOSE, 0, 0);
        require(until([&] { return ready(bg.window) && !IsWindowVisible(bg.window); }, 3s),
                "WM_CLOSE while locked did not unlock and hide");
        pause(250ms);
        require(!IsWindowVisible(bg.window), "Window popped back up after closing while locked");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s),
            "Background test instance did not exit cleanly");

    // Never-shown --background instance must shut down cleanly without initializing GPU
    {
        PrimaryProcess bgExit(exe, L"--background");
        pause(150ms);
        require(!IsWindowVisible(bgExit.window), "Background-exit instance unexpectedly showed window");
        require(queryState(bgExit.window, clean::queryRendererInitialized) == 0,
                "Background-exit instance unexpectedly initialized renderer");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s),
            "Never-shown background instance did not exit cleanly");

    // Fresh --background instance whose first show is via lock shortcut, plus preparing/locked tray & settings guards
    focus(probe);
    {
        PrimaryProcess bgLock(exe, L"--background");
        pause(150ms);
        require(!IsWindowVisible(bgLock.window), "Background lock instance unexpectedly showed window");
        require(queryState(bgLock.window, clean::queryRendererInitialized) == 0,
                "Background lock instance initialized renderer before first show");

        ShortcutReleaseGuard releaseGuard;

        shortcut(true);
        releaseGuard.active = true;
        require(until([&] { return preparingHudPresented(bgLock.window); }, 2s),
                "Lock shortcut from fresh background did not present the preparing HUD");
        require(queryState(bgLock.window, clean::queryRendererInitialized) == 1,
                "Preparing HUD first show did not initialize renderer");
        require(isTopmost(bgLock.window) && GetForegroundWindow() == probe,
                "Preparing HUD did not stay non-activating topmost");

        command(bgLock.window, clean::openSettings);
        command(bgLock.window, clean::trayOpen);
        sendMessageChecked(bgLock.window, clean::trayMessage, 0, WM_LBUTTONUP,
                           "Preparing HUD did not answer tray left-click");
        require(queryState(bgLock.window, clean::querySettingsOpen) == 0,
                "openSettings opened Settings during preparing");
        require(isTopmost(bgLock.window) && GetForegroundWindow() == probe,
                "Tray/settings commands during preparing stole focus or dropped topmost");

        releaseGuard.active = false;
        shortcut(false);
        require(until([&] { return locked(bgLock.window) && IsWindowVisible(bgLock.window); }, 4s),
                "Fresh background preparing HUD did not transition to locked");
        require(isTopmost(bgLock.window) && GetForegroundWindow() == probe,
                "Locked HUD did not stay non-activating topmost");

        const auto targetsBefore = queryState(bgLock.window, clean::queryLockTargetsMask);
        command(bgLock.window, clean::openSettings);
        command(bgLock.window, clean::toggleLockKeyboard);
        command(bgLock.window, clean::toggleLockPointer);
        command(bgLock.window, clean::trayOpen);
        sendMessageChecked(bgLock.window, clean::trayMessage, 0, WM_LBUTTONUP,
                           "Locked HUD did not answer tray left-click");
        require(launchSecondInstance(exe, L"") == 0, "Second instance during lock did not exit 0");
        pause(150ms);
        require(locked(bgLock.window), "Tray/settings commands unexpectedly ended lock");
        require(queryState(bgLock.window, clean::querySettingsOpen) == 0,
                "openSettings opened Settings while locked");
        require(queryState(bgLock.window, clean::queryLockTargetsMask) == targetsBefore,
                "Lock target toggle mutated settings while locked");
        require(isTopmost(bgLock.window) && GetForegroundWindow() == probe,
                "Tray/second-instance/settings commands while locked stole focus or dropped topmost");

        PostMessageW(bgLock.window, WM_CLOSE, 0, 0);
        require(until([&] { return ready(bgLock.window) && !IsWindowVisible(bgLock.window); }, 3s),
                "WM_CLOSE while locked did not unlock and hide");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s),
            "Background lock test instance did not exit cleanly");

    // STARTF_USESHOWWINDOW (SW_SHOWNORMAL) + --background: first non-activating HUD show must NOT steal focus
    focus(probe);
    {
        PrimaryProcess bgStartupShow(exe, L"--background", true);
        pause(150ms);
        require(!IsWindowVisible(bgStartupShow.window),
                "STARTF_USESHOWWINDOW background launch unexpectedly showed window");
        require(GetForegroundWindow() == probe,
                "STARTF_USESHOWWINDOW background launch changed foreground");
        require(queryState(bgStartupShow.window, clean::queryRendererInitialized) == 0,
                "STARTF_USESHOWWINDOW background launch initialized renderer before first show");

        ShortcutReleaseGuard releaseGuard;
        shortcut(true);
        releaseGuard.active = true;
        require(until([&] { return preparingHudPresented(bgStartupShow.window); }, 2s),
                "Lock shortcut from STARTF_USESHOWWINDOW background did not present the preparing HUD");
        require(isTopmost(bgStartupShow.window) && GetForegroundWindow() == probe,
                "Preparing HUD stole focus or dropped topmost under STARTF_USESHOWWINDOW");

        releaseGuard.active = false;
        shortcut(false);
        require(until([&] {
            return locked(bgStartupShow.window) && IsWindowVisible(bgStartupShow.window);
        }, 4s), "STARTF_USESHOWWINDOW preparing HUD did not transition to locked");
        require(isTopmost(bgStartupShow.window) && GetForegroundWindow() == probe,
                "Locked HUD stole focus or dropped topmost under STARTF_USESHOWWINDOW");

        PostMessageW(bgStartupShow.window, WM_CLOSE, 0, 0);
        require(until([&] {
            return ready(bgStartupShow.window) && !IsWindowVisible(bgStartupShow.window);
        }, 3s), "WM_CLOSE while locked (STARTF_USESHOWWINDOW) did not unlock and hide");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s),
            "STARTF_USESHOWWINDOW background test instance did not exit cleanly");
    std::cout << "PASS: background lazy init, STARTF_USESHOWWINDOW non-activating HUD, second-instance handoff, preparing/locked tray guards, and close gate" << std::endl;
}

void testRenderFailureAndDeviceLoss(const wchar_t* exe) {
    const RECT original = clip();
    const bool win11 = isWin11Host();

    // Native resize check: must keep WinRT Composition (on Win11), avoid GDI fallback, and render fresh frames
    {
        PrimaryProcess app(exe, L"");
        require(until([&] {
            return IsWindowVisible(app.window)
                && ready(app.window)
                && queryState(app.window, clean::queryHasPresentedFrame) == 1;
        }, 3s), "Native resize app did not become visible & presented");
        require(queryState(app.window, clean::queryUsingGdiFallback) == 0,
                "Interactive launch unexpectedly entered GDI fallback");
        if (win11) {
            require(queryState(app.window, clean::queryUsingWinRtComp) == 1,
                    "Win11 interactive launch did not initialize WinRT Composition");
        }

        constexpr int kCompactWidthPx = 520;
        constexpr int kCompactHeightPx = 430;
        constexpr int kNominalWidthPx = 680;
        constexpr int kNominalHeightPx = 588;
        const LRESULT framesBeforeResize = queryState(app.window, clean::queryGpuFrameCount);
        require(SetWindowPos(app.window, nullptr, 0, 0, kCompactWidthPx, kCompactHeightPx,
                             SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) != FALSE,
                "Compact SetWindowPos resize failed");
        RECT compactRect{};
        require(GetWindowRect(app.window, &compactRect) != FALSE
                && (compactRect.right - compactRect.left) == kCompactWidthPx
                && (compactRect.bottom - compactRect.top) == kCompactHeightPx,
                "Compact native resize did not apply expected window dimensions");
        pause(80ms);
        require(SetWindowPos(app.window, nullptr, 0, 0, kNominalWidthPx, kNominalHeightPx,
                             SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE) != FALSE,
                "Nominal SetWindowPos resize failed");
        RECT nominalRect{};
        require(GetWindowRect(app.window, &nominalRect) != FALSE
                && (nominalRect.right - nominalRect.left) == kNominalWidthPx
                && (nominalRect.bottom - nominalRect.top) == kNominalHeightPx,
                "Nominal native resize did not apply expected window dimensions");
        require(until([&] {
            return queryState(app.window, clean::queryGpuFrameCount) > framesBeforeResize;
        }, 2s), "Native resize did not produce fresh GPU frames");
        require(queryState(app.window, clean::queryUsingGdiFallback) == 0,
                "Native resize unexpectedly entered GDI fallback");
        if (win11) {
            require(queryState(app.window, clean::queryUsingWinRtComp) == 1,
                    "Native resize lost WinRT Composition on Win11");
        }
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s), "Cleanup wait failed");

    {
        PrimaryProcess app(exe, L"--test-fail-render-preparing");
        require(until([&] { return ready(app.window); }, 3s), "Preparing-fail app did not reach ready");
        setTargets(app.window, clean::LockTargets::both());
        command(app.window, clean::startButton);
        require(until([&] {
            return IsWindowVisible(app.window)
                && !isTopmost(app.window)
                && hasText(app.window, clean::statusText, L"KeyboardClean could not display")
                && ready(app.window);
        }, 4s), "Preparing render failure did not abort cleanly before lock");
        const RECT afterClip = clip();
        require(EqualRect(&original, &afterClip), "Preparing render failure left cursor confined");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s), "Cleanup wait failed");

    {
        PrimaryProcess app(exe, L"--test-fail-render-locked");
        require(until([&] { return ready(app.window); }, 3s), "Locked-fail app did not reach ready");
        setTargets(app.window, clean::LockTargets::both());
        command(app.window, clean::startButton);
        require(until([&] {
            return IsWindowVisible(app.window)
                && !isTopmost(app.window)
                && hasText(app.window, clean::statusText, L"KeyboardClean could not display")
                && ready(app.window);
        }, 4s), "Locked render failure did not cancel lock immediately");
        const RECT afterClip = clip();
        require(EqualRect(&original, &afterClip), "Locked render failure left cursor confined");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s), "Cleanup wait failed");

    {
        PrimaryProcess app(exe, L"--test-simulate-device-loss");
        require(until([&] {
            return IsWindowVisible(app.window)
                && ready(app.window)
                && queryState(app.window, clean::queryHasPresentedFrame) == 1;
        }, 3s), "Device-loss app did not reach visible presented ready state");
        require(queryState(app.window, clean::queryUsingGdiFallback) == 0,
                "Device-loss test started in GDI fallback before loss");
        if (win11) {
            require(queryState(app.window, clean::queryUsingWinRtComp) == 1,
                    "Device-loss test did not start on WinRT Composition on Win11");
        }
        const LRESULT recBefore = queryState(app.window, clean::queryGpuRecoveryCount);
        const LRESULT genBefore = queryState(app.window, clean::queryGpuDeviceGeneration);

        setTargets(app.window, clean::LockTargets::keyboardOnly());
        command(app.window, clean::startButton);
        require(until([&] { return locked(app.window); }, 4s), "Device-loss test did not lock");
        require(until([&] {
            const LRESULT recNow = queryState(app.window, clean::queryGpuRecoveryCount);
            const LRESULT genNow = queryState(app.window, clean::queryGpuDeviceGeneration);
            const LRESULT presentedGen = queryState(app.window, clean::queryLastPresentedGpuGeneration);
            return recNow > recBefore
                && genNow > genBefore
                && presentedGen == genNow
                && queryState(app.window, clean::queryHasPresentedFrame) == 1;
        }, 3s), "Simulated device loss did not recover and present a frame on the new GPU generation");
        require(queryState(app.window, clean::queryUsingGdiFallback) == 0,
                "Simulated device loss fell back to GDI instead of recovering GPU pipeline");
        if (win11) {
            require(queryState(app.window, clean::queryUsingWinRtComp) == 1,
                    "Simulated device loss failed to recover WinRT Composition on Win11");
        }
        command(app.window, clean::startButton);
        require(until([&] { return ready(app.window); }, 3s), "Could not unlock after device-loss recovery");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s), "Cleanup wait failed");

    {
        PrimaryProcess app(exe, L"--test-simulate-device-loss-gdi");
        require(until([&] { return ready(app.window); }, 3s), "GDI-fallback app did not reach ready");
        setTargets(app.window, clean::LockTargets::keyboardOnly());
        command(app.window, clean::startButton);
        require(until([&] { return locked(app.window); }, 4s), "GDI-fallback test did not lock");
        require(until([&] { return queryState(app.window, clean::queryUsingGdiFallback) != 0; }, 3s),
                "Forced GDI fallback did not engage");
        command(app.window, clean::startButton);
        require(until([&] { return ready(app.window); }, 3s), "Could not unlock in GDI fallback");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s), "Cleanup wait failed");
    std::cout << "PASS: native WinRT resize, render failure gate (preparing & locked), and device-loss recovery/GDI fallback" << std::endl;
}

bool navigateToVirtualDesktop(IVirtualDesktopManager* vdm, const GUID& targetDesktop, bool preferRight = false) {
    GUID cur{};
    if (probeCurrentDesktopGuid(vdm, cur) && clean::guidsEqual(cur, targetDesktop)) {
        return true;
    }
    const int maxSteps = std::max<int>(
        kMinVirtualDesktopSwitchSteps,
        static_cast<int>(snapshotVirtualDesktopIds().size()) + 1);
    const std::array<WORD, 2> dirs = preferRight
        ? std::array<WORD, 2>{static_cast<WORD>(VK_RIGHT), static_cast<WORD>(VK_LEFT)}
        : std::array<WORD, 2>{static_cast<WORD>(VK_LEFT), static_cast<WORD>(VK_RIGHT)};
    for (const WORD dir : dirs) {
        GUID prev{};
        probeCurrentDesktopGuid(vdm, prev);
        int stalledSteps = 0;
        for (int step = 0; step < maxSteps; ++step) {
            if (!tryTapWinCtrlKey(dir)) break;
            GUID after{};
            const bool changed = until([&] {
                GUID now{};
                if (probeCurrentDesktopGuid(vdm, now)
                    && !clean::isNullGuid(now)
                    && !clean::guidsEqual(now, prev)) {
                    after = now;
                    return true;
                }
                return false;
            }, 1200ms);
            if (changed) {
                if (clean::guidsEqual(after, targetDesktop)) {
                    pause(150ms);
                    return true;
                }
                prev = after;
                stalledSteps = 0;
            } else {
                if (++stalledSteps >= 2) break;
            }
        }
    }
    return probeCurrentDesktopGuid(vdm, cur) && clean::guidsEqual(cur, targetDesktop);
}

struct ExistingDesktopChoice {
    GUID id{};
    bool preferRight = true;
};

ExistingDesktopChoice selectDistinctExistingDesktop(const std::vector<GUID>& desktops, const GUID& desktop1Guid) {
    std::size_t origIdx = desktops.size();
    for (std::size_t i = 0; i < desktops.size(); ++i) {
        if (clean::guidsEqual(desktops[i], desktop1Guid)) {
            origIdx = i;
            break;
        }
    }
    if (origIdx + 1 < desktops.size()
        && !clean::isNullGuid(desktops[origIdx + 1])
        && !clean::guidsEqual(desktops[origIdx + 1], desktop1Guid)) {
        return {desktops[origIdx + 1], true};
    }
    if (origIdx > 0 && origIdx < desktops.size()
        && !clean::isNullGuid(desktops[origIdx - 1])
        && !clean::guidsEqual(desktops[origIdx - 1], desktop1Guid)) {
        return {desktops[origIdx - 1], false};
    }
    for (const auto& candidate : desktops) {
        if (!clean::isNullGuid(candidate) && !clean::guidsEqual(candidate, desktop1Guid)) {
            return {candidate, true};
        }
    }
    return {};
}

// Strictly non-destructive RAII guard: switches only with Win+Ctrl+Left/Right and NEVER
// creates (Win+Ctrl+D) or closes (Win+Ctrl+F4) any virtual desktop.
class DesktopReturnGuard {
public:
    DesktopReturnGuard(IVirtualDesktopManager* vdm, const GUID& originalDesktop, HWND probe)
        : vdm_(vdm), originalDesktop_(originalDesktop), probe_(probe) {}

    ~DesktopReturnGuard() {
        try {
            (void)returnToOriginalInternal();
        } catch (...) {
        }
    }

    DesktopReturnGuard(const DesktopReturnGuard&) = delete;
    DesktopReturnGuard& operator=(const DesktopReturnGuard&) = delete;

    void switchToExistingDesktop(const GUID& targetDesktop, bool preferRight) {
        require(!clean::isNullGuid(targetDesktop) && !clean::guidsEqual(targetDesktop, originalDesktop_),
                "Pre-existing Desktop 2 GUID must be distinct from Desktop 1");
        returnPreferRight_ = !preferRight;
        switched_ = true;
        require(navigateToVirtualDesktop(vdm_, targetDesktop, preferRight),
                "Could not switch non-destructively to pre-existing Desktop 2");
    }

    void returnAndVerifyOriginalDesktop() {
        require(returnToOriginalInternal(),
                "Failed to return to original Desktop 1 after non-destructive virtual-desktop test");
    }

private:
    bool returnToOriginalInternal() {
        if (!switched_) return true;
        const bool backOnOrig = navigateToVirtualDesktop(vdm_, originalDesktop_, returnPreferRight_);
        if (probe_ && vdm_ && !clean::isNullGuid(originalDesktop_)) {
            vdm_->MoveWindowToDesktop(probe_, originalDesktop_);
            until([&] {
                return isHwndOnCurrentDesktopIndependent(vdm_, probe_)
                    && !isHwndCloakedIndependent(probe_);
            }, 2s);
        }
        if (backOnOrig) {
            switched_ = false;
        }
        return backOnOrig;
    }

    IVirtualDesktopManager* vdm_ = nullptr;
    GUID originalDesktop_{};
    HWND probe_ = nullptr;
    bool returnPreferRight_ = false;
    bool switched_ = false;
};

class TempVirtualDesktopGuard {
public:
    TempVirtualDesktopGuard(IVirtualDesktopManager* vdm, const GUID& originalDesktop, HWND probe)
        : vdm_(vdm), originalDesktop_(originalDesktop), probe_(probe) {}

    ~TempVirtualDesktopGuard() {
        try {
            cleanupBestEffort();
        } catch (...) {
        }
    }

    TempVirtualDesktopGuard(const TempVirtualDesktopGuard&) = delete;
    TempVirtualDesktopGuard& operator=(const TempVirtualDesktopGuard&) = delete;

    GUID createTempDesktop() {
        preExistingDesktops_ = snapshotVirtualDesktopIds();
        require(preExistingDesktops_.size() == 1 && containsGuid(preExistingDesktops_, originalDesktop_),
                "TempVirtualDesktopGuard requires an isolated single-desktop session before Win+Ctrl+D");
        tapWinCtrlKey('D');
        GUID candidate{};
        const bool createdAndOwned = until([&] {
            GUID cur{};
            if (!probeCurrentDesktopGuid(vdm_, cur)
                || clean::isNullGuid(cur)
                || clean::guidsEqual(cur, originalDesktop_)
                || containsGuid(preExistingDesktops_, cur)) {
                return false;
            }
            const auto afterIds = snapshotVirtualDesktopIds();
            if (afterIds.size() != preExistingDesktops_.size() + 1
                || !containsGuid(afterIds, cur)) {
                return false;
            }
            candidate = cur;
            return true;
        }, 3s);
        require(createdAndOwned,
                "Win+Ctrl+D did not positively create and switch to a newly owned temporary Desktop 2");
        tempDesktop_ = candidate;
        created_ = true;
        pause(150ms);
        return tempDesktop_;
    }

    void closeAndVerifyOriginalDesktop() {
        if (!created_) return;
        const bool closed = closeTempDesktopInternal();
        require(closed, "Failed to cleanly close temporary Desktop 2 and return to original Desktop 1");
    }

private:
    bool closeTempDesktopInternal() {
        if (!created_) return true;
        if (probe_ && vdm_ && !clean::isNullGuid(originalDesktop_)) {
            vdm_->MoveWindowToDesktop(probe_, originalDesktop_);
        }
        // Navigate strictly to tempDesktop_ and re-verify positive ownership before sending Win+Ctrl+F4.
        if (navigateToVirtualDesktop(vdm_, tempDesktop_, true)) {
            GUID cur{};
            if (probeCurrentDesktopGuid(vdm_, cur)
                && !clean::isNullGuid(cur)
                && !containsGuid(preExistingDesktops_, cur)
                && clean::guidsEqual(cur, tempDesktop_)
                && !clean::guidsEqual(cur, originalDesktop_)) {
                if (tryTapWinCtrlKey(VK_F4)) {
                    const bool leftTemp = until([&] {
                        GUID now{};
                        if (!probeCurrentDesktopGuid(vdm_, now)
                            || clean::isNullGuid(now)
                            || clean::guidsEqual(now, tempDesktop_)) {
                            return false;
                        }
                        const auto remainingIds = snapshotVirtualDesktopIds();
                        return !containsGuid(remainingIds, tempDesktop_);
                    }, 3s);
                    if (leftTemp) {
                        created_ = false;
                    }
                }
            }
        }
        const bool backOnOrig = navigateToVirtualDesktop(vdm_, originalDesktop_, false);
        if (probe_ && vdm_ && !clean::isNullGuid(originalDesktop_)) {
            vdm_->MoveWindowToDesktop(probe_, originalDesktop_);
            until([&] {
                return isHwndOnCurrentDesktopIndependent(vdm_, probe_) && !isHwndCloakedIndependent(probe_);
            }, 2s);
        }
        return !created_ && backOnOrig;
    }

    void cleanupBestEffort() {
        if (!created_) return;
        until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 2s);
        (void)closeTempDesktopInternal();
    }

    IVirtualDesktopManager* vdm_ = nullptr;
    GUID originalDesktop_{};
    GUID tempDesktop_{};
    std::vector<GUID> preExistingDesktops_;
    HWND probe_ = nullptr;
    bool created_ = false;
};

void testMultiMonitorAndVirtualDesktops(const wchar_t* exe, HWND probe,
                                        bool allowVirtualDesktopShortcuts,
                                        bool disposableVirtualDesktopSession) {
    const auto monitors = enumerateMonitors();
    require(!monitors.empty(), "EnumDisplayMonitors returned no monitors");
    const bool win11 = isWin11Host();

    IVirtualDesktopManager* vdm = nullptr;
    require(SUCCEEDED(CoCreateInstance(CLSID_VirtualDesktopManager, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_PPV_ARGS(&vdm))) && vdm,
            "Could not create IVirtualDesktopManager");
    struct VdmReleaseGuard {
        IVirtualDesktopManager* ptr = nullptr;
        ~VdmReleaseGuard() { if (ptr) ptr->Release(); }
    } vdmGuard{vdm};

    MonitorEntry primaryMon = monitors.front();
    for (const auto& m : monitors) {
        if (m.isPrimary) {
            primaryMon = m;
            break;
        }
    }

    RECT savedProbeRect{};
    require(GetWindowRect(probe, &savedProbeRect) != FALSE, "Could not save probe window rect");
    const POINT savedCursor = position();

    struct ProbeRestoreGuard {
        HWND probe = nullptr;
        RECT rect{};
        POINT cursor{};
        ~ProbeRestoreGuard() {
            if (probe && IsWindow(probe)) {
                SetWindowPos(probe, HWND_TOPMOST, rect.left, rect.top,
                             std::max(1L, rect.right - rect.left),
                             std::max(1L, rect.bottom - rect.top),
                             SWP_NOACTIVATE);
            }
            SetCursorPos(cursor.x, cursor.y);
        }
    } probeRestore{probe, savedProbeRect, savedCursor};

    const int probeW = std::max(1L, savedProbeRect.right - savedProbeRect.left);
    const int probeH = std::max(1L, savedProbeRect.bottom - savedProbeRect.top);
    const auto placeProbeOnMonitor = [&](const MonitorEntry& mon, const char* errMsg) {
        const int x = mon.work.left + std::max(0, static_cast<int>((mon.work.right - mon.work.left) - probeW) / 2);
        const int y = mon.work.top + std::max(0, static_cast<int>((mon.work.bottom - mon.work.top) - probeH) / 2);
        require(SetWindowPos(probe, HWND_TOPMOST, x, y, probeW, probeH, SWP_NOACTIVATE) != FALSE, errMsg);
        focus(probe);
        require(MonitorFromWindow(probe, MONITOR_DEFAULTTONEAREST) == mon.handle, errMsg);
    };

    // 1. Multi-monitor placement, real per-monitor DPI transitions, and virtual-screen veil coverage
    if (monitors.size() >= 2) {
        MonitorEntry mon1 = primaryMon;
        MonitorEntry mon2{};
        bool foundMixedDpi = false;
        for (const auto& m : monitors) {
            if (m.handle != primaryMon.handle && m.dpi != primaryMon.dpi) {
                mon1 = primaryMon;
                mon2 = m;
                foundMixedDpi = true;
                break;
            }
        }
        if (!foundMixedDpi) {
            for (std::size_t i = 0; i < monitors.size() && !foundMixedDpi; ++i) {
                for (std::size_t j = i + 1; j < monitors.size(); ++j) {
                    if (monitors[i].dpi != monitors[j].dpi) {
                        mon1 = monitors[i];
                        mon2 = monitors[j];
                        foundMixedDpi = true;
                        break;
                    }
                }
            }
        }
        if (!foundMixedDpi) {
            for (const auto& m : monitors) {
                if (m.handle != mon1.handle) {
                    mon2 = m;
                    break;
                }
            }
        }
        require(mon2.handle != nullptr, "Could not select secondary monitor");

        const int mon1CenterX = (mon1.work.left + mon1.work.right) / 2;
        const int mon1CenterY = (mon1.work.top + mon1.work.bottom) / 2;
        placeProbeOnMonitor(mon1, "Could not place probe onto Monitor 1 before multi-monitor test");
        require(SetCursorPos(mon1CenterX, mon1CenterY) != FALSE, "Could not move cursor to Monitor 1");

        {
            PrimaryProcess app(exe, L"");
            require(until([&] {
                return IsWindowVisible(app.window)
                    && ready(app.window)
                    && queryState(app.window, clean::queryHasPresentedFrame) == 1;
            }, 3s), "Multi-monitor test app did not reach visible presented ready state");
            require(MonitorFromWindow(app.window, MONITOR_DEFAULTTONEAREST) == mon1.handle,
                    "Multi-monitor test app did not deterministically start on Monitor 1");
            require(static_cast<int>(GetDpiForWindow(app.window)) == mon1.dpi,
                    "Multi-monitor test app did not start at Monitor 1 native DPI");
            setTargets(app.window, clean::LockTargets::both());

            const LRESULT framesBeforeMon2 = queryState(app.window, clean::queryGpuFrameCount);
            placeProbeOnMonitor(mon2, "Could not move probe to Monitor 2");

            shortcut(true);
            shortcut(false);
            require(until([&] { return locked(app.window) && IsWindowVisible(app.window); }, 4s),
                    "Global lock shortcut on Monitor 2 did not produce visible locked HUD");

            RECT hudRect{};
            require(GetWindowRect(app.window, &hudRect) != FALSE, "Could not query HUD rect on Monitor 2");
            const RECT expectedMon2Rect = clean::computeMonitorTargetRect(mon2.work, mon2.dpi, nullptr, true);
            require(MonitorFromWindow(app.window, MONITOR_DEFAULTTONEAREST) == mon2.handle,
                    "Locked HUD did not land on Monitor 2");
            require(static_cast<int>(GetDpiForWindow(app.window)) == mon2.dpi,
                    "Locked HUD did not adopt Monitor 2 native DPI");
            require(rectMatchesWithin(hudRect, expectedMon2Rect, kMonitorRectTolerancePx),
                    "Locked HUD rect on Monitor 2 did not match DPI-scaled centered target within 2px");
            require(until([&] {
                return queryState(app.window, clean::queryGpuFrameCount) > framesBeforeMon2;
            }, 2s), "Locked HUD did not render fresh GPU frame on Monitor 2");
            require(queryState(app.window, clean::queryUsingGdiFallback) == 0,
                    "Monitor 2 lock unexpectedly entered GDI fallback");
            if (win11) {
                require(queryState(app.window, clean::queryUsingWinRtComp) == 1,
                        "Monitor 2 lock lost WinRT Composition on Win11");
            }

            HWND veil = waitForVeilSettled(
                vdm, app.window,
                "Fullscreen veil did not settle visibly, topmost, directly below HUD, and uncloaked on multi-monitor lock");
            RECT veilRect{};
            require(GetWindowRect(veil, &veilRect) != FALSE, "Could not query fullscreen veil rect");
            const RECT expectedVirtual{
                GetSystemMetrics(SM_XVIRTUALSCREEN),
                GetSystemMetrics(SM_YVIRTUALSCREEN),
                GetSystemMetrics(SM_XVIRTUALSCREEN) + GetSystemMetrics(SM_CXVIRTUALSCREEN),
                GetSystemMetrics(SM_YVIRTUALSCREEN) + GetSystemMetrics(SM_CYVIRTUALSCREEN)
            };
            require(EqualRect(&veilRect, &expectedVirtual),
                    "Fullscreen veil did not cover the entire multi-monitor virtual screen");

            PostMessageW(app.window, WM_CLOSE, 0, 0);
            require(until([&] { return ready(app.window) && !IsWindowVisible(app.window); }, 3s),
                    "WM_CLOSE did not unlock and hide multi-monitor lock");

            const LRESULT framesBeforeMon1 = queryState(app.window, clean::queryGpuFrameCount);
            require(SetCursorPos(mon1CenterX, mon1CenterY) != FALSE, "Could not move cursor to Monitor 1");
            command(app.window, clean::trayOpen);
            require(until([&] { return IsWindowVisible(app.window) && ready(app.window); }, 3s),
                    "trayOpen did not reopen Ready window on Monitor 1");
            require(MonitorFromWindow(app.window, MONITOR_DEFAULTTONEAREST) == mon1.handle,
                    "Ready window did not open on Monitor 1 where cursor is located");
            require(static_cast<int>(GetDpiForWindow(app.window)) == mon1.dpi,
                    "Ready window did not adopt Monitor 1 native DPI on return");
            RECT mon1Rect{};
            require(GetWindowRect(app.window, &mon1Rect) != FALSE, "Could not query Ready rect on Monitor 1");
            const RECT expectedMon1Rect = clean::computeMonitorTargetRect(mon1.work, mon1.dpi, nullptr, true);
            require(rectMatchesWithin(mon1Rect, expectedMon1Rect, kMonitorRectTolerancePx),
                    "Ready window rect on Monitor 1 did not match DPI-scaled centered target within 2px");
            require(until([&] {
                return queryState(app.window, clean::queryGpuFrameCount) > framesBeforeMon1;
            }, 2s), "trayOpen return to Monitor 1 did not render a fresh GPU frame");
            require(queryState(app.window, clean::queryUsingGdiFallback) == 0,
                    "Monitor 1 trayOpen unexpectedly entered GDI fallback");
            if (win11) {
                require(queryState(app.window, clean::queryUsingWinRtComp) == 1,
                        "Monitor 1 trayOpen lost WinRT Composition on Win11");
            }
        }
        require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s),
                "Multi-monitor test instance did not exit cleanly");

        // Restore probe back to primary monitor before virtual-desktop check
        SetWindowPos(probe, HWND_TOPMOST, savedProbeRect.left, savedProbeRect.top,
                     probeW, probeH, SWP_NOACTIVATE);
        std::cout << "PASS: multi-monitor HUD placement, real DPI verification, virtual-screen veil, and trayOpen Monitor 1 return" << std::endl;
        if (mon1.dpi == mon2.dpi) {
            std::cout << "INFO: attached monitors share the same DPI (" << mon1.dpi
                      << " dpi); mixed-DPI placement math is additionally verified deterministically in CleaningSession"
                      << std::endl;
        }
    } else {
        std::cout << "INFO: single-monitor host detected; multi-monitor placement assertions skipped" << std::endl;
    }

    // 2. Virtual-desktop verification on Monitor 1:
    //    - Default: non-mutating Desktop 1 check (zero VD shortcuts)
    //    - --allow-virtual-desktop-shortcuts: strictly non-destructive switching across 2 pre-existing desktops (zero Win+Ctrl+D / Win+Ctrl+F4)
    //    - --disposable-virtual-desktop-session: isolated single-desktop disposable Win+Ctrl+D / Win+Ctrl+F4 round-trip
    focus(probe);
    if (MonitorFromWindow(probe, MONITOR_DEFAULTTONEAREST) != primaryMon.handle) {
        placeProbeOnMonitor(primaryMon, "Could not move probe onto Monitor 1 before virtual-desktop test");
    }
    const int primaryCenterX = (primaryMon.work.left + primaryMon.work.right) / 2;
    const int primaryCenterY = (primaryMon.work.top + primaryMon.work.bottom) / 2;
    SetCursorPos(primaryCenterX, primaryCenterY);

    GUID desktop1Guid{};
    require(until([&] {
        GUID id{};
        if (SUCCEEDED(vdm->GetWindowDesktopId(probe, &id)) && !clean::isNullGuid(id)) {
            desktop1Guid = id;
            return true;
        }
        return false;
    }, 2s), "Could not query Desktop 1 GUID from probe window");
    const std::wstring desktop1GuidStr = formatGuidBraced(desktop1Guid);
    const HMONITOR probeMon1 = MonitorFromWindow(probe, MONITOR_DEFAULTTONEAREST);

    if (!allowVirtualDesktopShortcuts && !disposableVirtualDesktopSession) {
        GUID wrongDesktopGuid = desktop1Guid;
        wrongDesktopGuid.Data1 ^= kWrongDesktopGuidMask;
        if (clean::isNullGuid(wrongDesktopGuid)) {
            wrongDesktopGuid.Data1 = 1u;
        }
        {
            PrimaryProcess app(exe, L"--test-override-desktop-id " + formatGuidBraced(wrongDesktopGuid));
            require(until([&] {
                return IsWindowVisible(app.window)
                    && ready(app.window)
                    && isHwndOnCurrentDesktopIndependent(vdm, app.window)
                    && !isHwndCloakedIndependent(app.window)
                    && queryState(app.window, clean::queryHasPresentedFrame) == 1
                    && queryState(app.window, clean::queryGpuFrameCount) > 0;
            }, 4s), "Virtual-desktop safety test app did not present visibly & uncloaked on Desktop 1");
            setTargets(app.window, clean::LockTargets::both());

            focus(probe);
            SetCursorPos(primaryCenterX, primaryCenterY);
            shortcut(true);
            shortcut(false);
            require(until([&] { return locked(app.window) && IsWindowVisible(app.window); }, 4s),
                    "Lock shortcut on Desktop 1 did not produce visible locked HUD under wrong-desktop override");
            require(isHwndOnCurrentDesktopIndependent(vdm, app.window) && !isHwndCloakedIndependent(app.window),
                    "Locked HUD was cloaked or off-desktop on Desktop 1");
            require(isTopmost(app.window),
                    "Locked HUD was not topmost on Desktop 1");
            require(GetForegroundWindow() == probe,
                    "Locked HUD on Desktop 1 unexpectedly stole foreground focus from probe");

            waitForVeilSettled(
                vdm, app.window,
                "Fullscreen veil did not settle visibly, topmost, directly below HUD, and uncloaked on Desktop 1");

            PostMessageW(app.window, WM_CLOSE, 0, 0);
            require(until([&] {
                return ready(app.window)
                    && !IsWindowVisible(app.window)
                    && queryState(app.window, clean::queryPendingCancelToken) == 0;
            }, 3s), "WM_CLOSE on Desktop 1 did not unlock and hide");

            command(app.window, clean::trayOpen);
            require(until([&] {
                return IsWindowVisible(app.window)
                    && ready(app.window)
                    && isHwndOnCurrentDesktopIndependent(vdm, app.window)
                    && !isHwndCloakedIndependent(app.window)
                    && queryState(app.window, clean::queryHasPresentedFrame) == 1;
            }, 4s), "trayOpen on Desktop 1 did not reopen Ready window visibly and uncloaked");
        }
        require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s),
                "Desktop 1 virtual-desktop test instance did not exit cleanly");
        focus(probe);
        std::cout << "PASS: Desktop 1 uncloaked HUD/veil/trayOpen membership with wrong-desktop GUID override" << std::endl;
        std::cout << "INFO: pass --allow-virtual-desktop-shortcuts for non-destructive switching across 2 pre-existing desktops, or --disposable-virtual-desktop-session in an isolated single-desktop disposable session" << std::endl;
        return;
    }

    const auto existingDesktops = snapshotVirtualDesktopIds();
    const bool useExistingNonDestructive = allowVirtualDesktopShortcuts && existingDesktops.size() >= 2;
    if (!useExistingNonDestructive) {
        if (!disposableVirtualDesktopSession) {
            require(false,
                    "Need >= 2 existing virtual desktops for non-destructive --allow-virtual-desktop-shortcuts, or pass --disposable-virtual-desktop-session in an isolated single-desktop disposable session");
        }
        require(existingDesktops.size() == 1 && containsGuid(existingDesktops, desktop1Guid),
                "--disposable-virtual-desktop-session requires an isolated single-desktop session (refusing Win+Ctrl+D / Win+Ctrl+F4 when multiple desktops exist; use --allow-virtual-desktop-shortcuts instead)");
    }

    const auto runTwoDesktopRoundTrip = [&](auto&& enterDesktop2, bool returnPreferRight) {
        PrimaryProcess app(exe, L"--test-override-desktop-id " + desktop1GuidStr);
        require(until([&] {
            return IsWindowVisible(app.window)
                && ready(app.window)
                && isHwndOnCurrentDesktopIndependent(vdm, app.window)
                && !isHwndCloakedIndependent(app.window)
                && queryState(app.window, clean::queryHasPresentedFrame) == 1
                && queryState(app.window, clean::queryGpuFrameCount) > 0;
        }, 4s), "Virtual-desktop test app did not present visibly & uncloaked on Desktop 1");
        setTargets(app.window, clean::LockTargets::both());

        const HMONITOR monBefore = MonitorFromWindow(app.window, MONITOR_DEFAULTTONEAREST);
        require(monBefore == probeMon1, "Virtual-desktop test app did not start on Monitor 1");
        const LRESULT clearBefore = queryState(app.window, clean::queryPresentedFrameClearCount);
        const LRESULT discardBefore = queryState(app.window, clean::queryBackdropPixelDiscardCount);
        const LRESULT framesBefore = queryState(app.window, clean::queryGpuFrameCount);

        const GUID desktop2Guid = enterDesktop2();
        require(!clean::isNullGuid(desktop2Guid) && !clean::guidsEqual(desktop2Guid, desktop1Guid),
                "Desktop 2 GUID matches Desktop 1");

        // Move probe to Desktop 2 (same physical Monitor 1) and focus it
        require(SUCCEEDED(vdm->MoveWindowToDesktop(probe, desktop2Guid)),
                "Could not move probe window to Desktop 2");
        require(until([&] {
            return isHwndOnCurrentDesktopIndependent(vdm, probe) && !isHwndCloakedIndependent(probe);
        }, 2s), "Probe window did not land uncloaked on Desktop 2");
        focus(probe);
        require(MonitorFromWindow(probe, MONITOR_DEFAULTTONEAREST) == monBefore,
                "Probe window changed physical monitor when moved to Desktop 2");
        SetCursorPos(primaryCenterX, primaryCenterY);

        // Trigger full lock shortcut on Desktop 2 despite --test-override-desktop-id pointing at Desktop 1!
        shortcut(true);
        shortcut(false);
        require(until([&] { return locked(app.window) && IsWindowVisible(app.window); }, 5s),
                "Global lock shortcut on Desktop 2 did not produce visible locked HUD");
        require(queryState(app.window, clean::queryPresentedFrameClearCount) > clearBefore,
                "Virtual-desktop switch did not retire Desktop 1 composed frame before reveal");
        require(queryState(app.window, clean::queryBackdropPixelDiscardCount) > discardBefore,
                "Same-monitor virtual-desktop switch did not discard cached backdrop pixels");
        require(until([&] {
            return queryState(app.window, clean::queryGpuFrameCount) > framesBefore
                && queryState(app.window, clean::queryHasPresentedFrame) == 1;
        }, 2s), "HUD did not present a fresh GPU frame on Desktop 2");
        require(MonitorFromWindow(app.window, MONITOR_DEFAULTTONEAREST) == monBefore,
                "Virtual-desktop lock did not remain on the same physical monitor");
        require(isHwndOnCurrentDesktopIndependent(vdm, app.window) && !isHwndCloakedIndependent(app.window),
                "Locked HUD did not land uncloaked on Desktop 2");
        require(isTopmost(app.window),
                "Locked HUD was not topmost on Desktop 2");
        require(GetForegroundWindow() == probe,
                "Locked HUD on Desktop 2 unexpectedly stole foreground focus from probe");

        waitForVeilSettled(
            vdm, app.window,
            "Fullscreen veil did not settle visibly, topmost, directly below HUD, and uncloaked on Desktop 2");

        PostMessageW(app.window, WM_CLOSE, 0, 0);
        require(until([&] {
            return ready(app.window)
                && !IsWindowVisible(app.window)
                && queryState(app.window, clean::queryVeilVisible) == 0
                && queryState(app.window, clean::queryPendingCancelToken) == 0;
        }, 3s), "WM_CLOSE on Desktop 2 did not unlock and hide");
        focus(probe);
        {
            const int vdKeysBefore = keys;
            const int vdClicksBefore = clicks;
            sendProbe(probe);
            require(keys > vdKeysBefore && clicks > vdClicksBefore,
                    "WM_CLOSE unlock on Desktop 2 did not restore keyboard and mouse input on probe");
        }

        // Second shortcut from auto-hidden state on Desktop 2 must re-enter locked cleanly and restore input
        SetCursorPos(primaryCenterX, primaryCenterY);
        shortcut(true);
        shortcut(false);
        require(until([&] { return locked(app.window) && IsWindowVisible(app.window); }, 5s),
                "Second global lock shortcut on Desktop 2 did not produce visible locked HUD");
        require(isHwndOnCurrentDesktopIndependent(vdm, app.window) && !isHwndCloakedIndependent(app.window),
                "Second locked HUD did not land uncloaked on Desktop 2");
        require(isTopmost(app.window),
                "Second locked HUD was not topmost on Desktop 2");
        require(GetForegroundWindow() == probe,
                "Second locked HUD on Desktop 2 unexpectedly stole foreground focus from probe");
        waitForVeilSettled(
            vdm, app.window,
            "Second fullscreen veil did not settle visibly, topmost, directly below HUD, and uncloaked on Desktop 2");

        PostMessageW(app.window, WM_CLOSE, 0, 0);
        require(until([&] {
            return ready(app.window)
                && !IsWindowVisible(app.window)
                && queryState(app.window, clean::queryVeilVisible) == 0
                && queryState(app.window, clean::queryPendingCancelToken) == 0;
        }, 3s), "Second WM_CLOSE on Desktop 2 did not unlock and hide");
        focus(probe);
        {
            const int vdKeysBefore2 = keys;
            const int vdClicksBefore2 = clicks;
            sendProbe(probe);
            require(keys > vdKeysBefore2 && clicks > vdClicksBefore2,
                    "Second WM_CLOSE unlock on Desktop 2 did not restore keyboard and mouse input on probe");
        }

        // Also verify trayOpen on Desktop 2
        command(app.window, clean::trayOpen);
        require(until([&] {
            return IsWindowVisible(app.window)
                && ready(app.window)
                && isHwndOnCurrentDesktopIndependent(vdm, app.window)
                && !isHwndCloakedIndependent(app.window)
                && queryState(app.window, clean::queryHasPresentedFrame) == 1;
        }, 4s), "trayOpen on Desktop 2 did not show Ready window visibly and uncloaked on Desktop 2");

        // Switch back to Desktop 1, move probe back, and verify trayOpen retires Desktop 2's composed frame
        require(navigateToVirtualDesktop(vdm, desktop1Guid, returnPreferRight),
                "Could not switch back to Desktop 1");
        require(SUCCEEDED(vdm->MoveWindowToDesktop(probe, desktop1Guid)),
                "Could not move probe back to Desktop 1");
        require(until([&] {
            return isHwndOnCurrentDesktopIndependent(vdm, probe) && !isHwndCloakedIndependent(probe);
        }, 2s), "Probe did not land uncloaked back on Desktop 1");
        focus(probe);
        SetCursorPos(primaryCenterX, primaryCenterY);

        const LRESULT clear2 = queryState(app.window, clean::queryPresentedFrameClearCount);
        const LRESULT frames2 = queryState(app.window, clean::queryGpuFrameCount);
        command(app.window, clean::trayOpen);
        require(until([&] {
            return IsWindowVisible(app.window)
                && ready(app.window)
                && isHwndOnCurrentDesktopIndependent(vdm, app.window)
                && !isHwndCloakedIndependent(app.window);
        }, 4s), "trayOpen on Desktop 1 did not migrate app visibly and uncloaked back to Desktop 1");
        require(queryState(app.window, clean::queryPresentedFrameClearCount) > clear2,
                "Returning to Desktop 1 did not retire Desktop 2 composed frame");
        require(until([&] {
            return queryState(app.window, clean::queryGpuFrameCount) > frames2
                && queryState(app.window, clean::queryHasPresentedFrame) == 1;
        }, 2s), "App did not render a fresh GPU frame after migrating back to Desktop 1");
    };

    if (useExistingNonDestructive) {
        const ExistingDesktopChoice choice = selectDistinctExistingDesktop(existingDesktops, desktop1Guid);
        require(!clean::isNullGuid(choice.id) && !clean::guidsEqual(choice.id, desktop1Guid),
                "Could not select a distinct pre-existing Desktop 2 GUID");
        DesktopReturnGuard desktopGuard(vdm, desktop1Guid, probe);
        runTwoDesktopRoundTrip([&]() -> GUID {
            desktopGuard.switchToExistingDesktop(choice.id, choice.preferRight);
            return choice.id;
        }, !choice.preferRight);
        require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s),
                "Virtual-desktop test instance did not exit cleanly");
        desktopGuard.returnAndVerifyOriginalDesktop();
        focus(probe);
        std::cout << "PASS: non-destructive two-virtual-desktop migration across pre-existing desktops, wrong-GUID probe fallback, composed frame retirement, and veil visibility" << std::endl;
    } else {
        TempVirtualDesktopGuard desktopGuard(vdm, desktop1Guid, probe);
        runTwoDesktopRoundTrip([&]() -> GUID {
            return desktopGuard.createTempDesktop();
        }, false);
        require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s),
                "Virtual-desktop test instance did not exit cleanly");
        desktopGuard.closeAndVerifyOriginalDesktop();
        focus(probe);
        std::cout << "PASS: disposable two-virtual-desktop migration, wrong-GUID probe fallback, composed frame retirement, and veil visibility" << std::endl;
    }
}

void testUiAutomationAndSettings(const wchar_t* exe, HWND probe) {
    IUIAutomation* uia = nullptr;
    require(SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
                                       IID_IUIAutomation, reinterpret_cast<void**>(&uia))) && uia,
            "Could not create IUIAutomation");
    IUIAutomationElement* retainedStart = nullptr;
    {
        PrimaryProcess app(exe, L"");
        require(until([&] { return IsWindowVisible(app.window) && ready(app.window); }, 3s),
                "UIA app did not become visible & ready");
        setTargets(app.window, clean::LockTargets::both());

        IUIAutomationElement* root = nullptr;
        require(SUCCEEDED(uia->ElementFromHandle(app.window, &root)) && root, "UIA ElementFromHandle failed");

        retainedStart = findByAutomationId(uia, root, L"PrimaryActionButton");
        require(retainedStart != nullptr, "Could not find PrimaryActionButton in UIA tree");

        IUIAutomationElement* settingsBtn = findByAutomationId(uia, root, L"SettingsButton");
        require(settingsBtn != nullptr, "Could not find SettingsButton in UIA tree");
        invokeUiaElement(settingsBtn, "Could not invoke SettingsButton");
        settingsBtn->Release();
        require(until([&] { return queryState(app.window, clean::querySettingsOpen) == 1; }, 2s),
                "Settings page did not open via UIA");

        // Retained Start button must reject invoke while hidden on Settings page
        IUIAutomationInvokePattern* hiddenInv = nullptr;
        if (SUCCEEDED(retainedStart->GetCurrentPatternAs(UIA_InvokePatternId, IID_IUIAutomationInvokePattern,
                                                         reinterpret_cast<void**>(&hiddenInv))) && hiddenInv) {
            const HRESULT hr = hiddenInv->Invoke();
            hiddenInv->Release();
            require(FAILED(hr), "Retained Start fragment invoked while hidden on Settings page");
        }

        // Toggle Keyboard OFF -> pointerOnly (mask 2), verify guard blocks turning Pointer OFF too
        IUIAutomationElement* kbTog = findByAutomationId(uia, root, L"LockKeyboardToggle");
        IUIAutomationElement* ptrTog = findByAutomationId(uia, root, L"LockPointerToggle");
        require(kbTog && ptrTog, "Could not find lock target toggles in Settings UIA tree");
        toggleUiaElement(kbTog, "Could not toggle LockKeyboardToggle");
        require(until([&] { return queryState(app.window, clean::queryLockTargetsMask) == 2; }, 2s),
                "LockKeyboardToggle did not switch to pointerOnly");
        toggleUiaElement(ptrTog, "Could not invoke LockPointerToggle");
        pause(120ms);
        require(queryState(app.window, clean::queryLockTargetsMask) == 2,
                "Empty lock targets guard failed to keep last target enabled");
        toggleUiaElement(kbTog, "Could not re-enable LockKeyboardToggle");
        require(until([&] { return queryState(app.window, clean::queryLockTargetsMask) == 3; }, 2s),
                "LockKeyboardToggle did not restore both");
        kbTog->Release();
        ptrTog->Release();

        // Record custom shortcut Ctrl+Shift+L via UIA + real keyboard input
        IUIAutomationElement* recBtn = findByAutomationId(uia, root, L"ShortcutRecordButton");
        require(recBtn != nullptr, "Could not find ShortcutRecordButton");
        focus(app.window);
        invokeUiaElement(recBtn, "Could not start shortcut recording");
        require(until([&] { return queryState(app.window, clean::queryRecordingShortcut) == 1; }, 2s),
                "Shortcut recording did not activate");
        sendChord(customChord, true);
        pause(40ms);
        sendChord(customChord, false);
        const auto expectedCustom = clean::Shortcut{clean::modControl | clean::modShift, 'L'}.pack();
        require(until([&] {
            return queryState(app.window, clean::queryLockShortcutPacked) == static_cast<LRESULT>(expectedCustom)
                && queryState(app.window, clean::queryRecordingShortcut) == 0;
        }, 3s), "Custom shortcut Ctrl+Shift+L was not recorded and saved");

        // Conflict test: reserve Ctrl+Alt+J on probe, try recording it -> must reject without triggering probe!
        constexpr int conflictId = 555;
        require(RegisterHotKey(probe, conflictId, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'J'),
                "Could not reserve Ctrl+Alt+J for conflict test");
        const int hotkeysBefore = conflictHotkeys;
        focus(app.window);
        invokeUiaElement(recBtn, "Could not restart shortcut recording");
        require(until([&] { return queryState(app.window, clean::queryRecordingShortcut) == 1; }, 2s),
                "Shortcut recording did not reactivate");
        sendChord(conflictChord, true);
        pause(40ms);
        sendChord(conflictChord, false);
        require(until([&] {
            return queryState(app.window, clean::queryLastShortcutStatus)
                == static_cast<LRESULT>(clean::ShortcutUpdateStatus::inUse);
        }, 2s), "Conflicting shortcut did not report inUse status");
        require(conflictHotkeys == hotkeysBefore,
                "Recording a conflicting shortcut triggered another app's WM_HOTKEY");
        require(queryState(app.window, clean::queryLockShortcutPacked) == static_cast<LRESULT>(expectedCustom),
                "Conflicting shortcut unexpectedly replaced working shortcut");
        UnregisterHotKey(probe, conflictId);
        // Cancel recording with Escape
        key(VK_ESCAPE);
        pause(30ms);
        key(VK_ESCAPE, true);
        require(until([&] { return queryState(app.window, clean::queryRecordingShortcut) == 0; }, 2s),
                "Escape did not cancel shortcut recording");
        recBtn->Release();

        // Stale focus check: focus a Settings toggle, hide to tray, verify Space does not toggle hidden control
        IUIAutomationElement* autoTog = findByAutomationId(uia, root, L"LaunchAtLoginToggle");
        require(autoTog != nullptr, "Could not find LaunchAtLoginToggle");
        require(SUCCEEDED(autoTog->SetFocus()), "Could not focus LaunchAtLoginToggle");
        autoTog->Release();
        PostMessageW(app.window, WM_CLOSE, 0, 0);
        require(until([&] { return !IsWindowVisible(app.window); }, 2s), "Hide from settings failed");
        SendMessageW(app.window, WM_KEYDOWN, VK_SPACE, 0);
        pause(120ms);
        require(!locked(app.window), "Stale keyboard activation while hidden started cleaning");
        command(app.window, clean::trayOpen);
        require(until([&] { return IsWindowVisible(app.window) != FALSE && queryState(app.window, clean::querySettingsOpen) == 0; }, 2s),
                "Reopen to Main View after hiding from Settings failed");

        // Test new custom shortcut Ctrl+Shift+L locks and 2s-holds to unlock with immediate drain auto-hide!
        focus(probe);
        sendChord(customChord, true);
        sendChord(customChord, false);
        require(until([&] { return locked(app.window) && IsWindowVisible(app.window); }, 4s),
                "Custom shortcut Ctrl+Shift+L did not start cleaning");
        {
            const int leakBefore = leakedK;
            ChordReleaseGuard guard(customChord);
            sendChord(customChord, true);
            guard.active = true;
            require(until([&] {
                return !locked(app.window)
                    && !IsWindowVisible(app.window)
                    && queryState(app.window, clean::queryVeilVisible) == 0;
            }, 3s), "Custom shortcut 2s hold did not hide HUD and veil immediately while draining");
            for (int r = 0; r < 6; ++r) {
                pause(60ms);
                key('L', false);
            }
            require(leakedK == leakBefore, "Custom shortcut hold leaked L while draining");
            guard.active = false;
            sendChord(customChord, false);
            require(until([&] { return ready(app.window); }, 2s) && !IsWindowVisible(app.window),
                    "Custom shortcut release did not reach hidden ready state");
            require(leakedK == leakBefore, "Custom shortcut release leaked L");
        }

        // Trigger custom shortcut a SECOND time from hidden, then cleanly end it BEFORE resetShortcut!
        focus(probe);
        sendChord(customChord, true);
        sendChord(customChord, false);
        require(until([&] { return locked(app.window) && IsWindowVisible(app.window); }, 4s),
                "Second custom shortcut Ctrl+Shift+L from hidden did not start cleaning");
        {
            const int leakBefore = leakedK;
            ChordReleaseGuard guard(customChord);
            sendChord(customChord, true);
            guard.active = true;
            require(until([&] {
                return !locked(app.window)
                    && !IsWindowVisible(app.window)
                    && queryState(app.window, clean::queryVeilVisible) == 0;
            }, 3s), "Second custom shortcut 2s hold did not hide HUD and veil immediately while draining");
            guard.active = false;
            sendChord(customChord, false);
            require(until([&] { return ready(app.window); }, 2s) && !IsWindowVisible(app.window),
                    "Second custom shortcut release did not reach hidden ready state");
            require(leakedK == leakBefore, "Second custom shortcut unlock leaked L");
        }

        // Reset shortcut back to default
        command(app.window, clean::resetShortcut);
        require(until([&] {
            return queryState(app.window, clean::queryLockShortcutPacked)
                == static_cast<LRESULT>(clean::Shortcut::defaultLock().pack());
        }, 3s), "Reset shortcut did not restore default");
        require(!IsWindowVisible(app.window), "resetShortcut unexpectedly showed hidden window");

        // Reopen then hide to tray -> invoking retained Start fragment must fail
        command(app.window, clean::trayOpen);
        require(until([&] { return IsWindowVisible(app.window) != FALSE && ready(app.window); }, 2s),
                "trayOpen after custom shortcut auto-hide failed");
        PostMessageW(app.window, WM_CLOSE, 0, 0);
        require(until([&] { return !IsWindowVisible(app.window); }, 2s), "UIA hide-to-tray failed");
        IUIAutomationInvokePattern* inv = nullptr;
        if (SUCCEEDED(retainedStart->GetCurrentPatternAs(UIA_InvokePatternId, IID_IUIAutomationInvokePattern,
                                                         reinterpret_cast<void**>(&inv))) && inv) {
            const HRESULT hr = inv->Invoke();
            inv->Release();
            require(FAILED(hr), "Retained Start fragment unexpectedly invoked while hidden");
        }
        pause(150ms);
        require(!locked(app.window), "Hidden retained Start fragment triggered lock");

        command(app.window, clean::trayOpen);
        require(until([&] { return IsWindowVisible(app.window) != FALSE; }, 2s), "Reopen failed");
        BSTR name = nullptr;
        require(SUCCEEDED(retainedStart->get_CurrentName(&name)) && name, "Retained fragment unusable after reopen");
        SysFreeString(name);
        root->Release();
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s), "UIA exit wait failed");

    BSTR deadName = nullptr;
    const HRESULT postExitHr = retainedStart->get_CurrentName(&deadName);
    if (deadName) SysFreeString(deadName);
    require(FAILED(postExitHr), "Retained UIA element unexpectedly succeeded after exit");
    retainedStart->Release();
    uia->Release();
    std::cout << "PASS: UIA Settings toggles, empty-target guard, custom shortcut record/conflict/unlock, and lifecycle" << std::endl;
}

void testAutoHideAndSessionEdgeCases(const wchar_t* exe, HWND probe) {
    const RECT original = clip();
    constexpr WPARAM kTestUiStallMs = 2800;
    constexpr auto kTestStallRecoveryBudget = 2600ms;
    constexpr auto kDrainingSettingsPreStallHold = 1300ms;
    constexpr WPARAM kDrainingSettingsStallMs = 1300;
    constexpr auto kDrainingUnlockWait = 1200ms;

    // (a) Held-chord Esc during Preparing cancels cleanly and auto-hides to tray
    {
        PrimaryProcess app(exe, L"");
        require(until([&] { return IsWindowVisible(app.window) && ready(app.window); }, 3s),
                "Esc-during-preparing app did not reach visible ready state");
        setTargets(app.window, clean::LockTargets::both());
        focus(app.window);
        require(GetForegroundWindow() == app.window, "Could not focus app window before preparing Esc test");

        ShortcutReleaseGuard releaseGuard;
        shortcut(true);
        releaseGuard.active = true;
        require(until([&] {
            return hasText(app.window, clean::statusText, L"Release ")
                && IsWindowVisible(app.window)
                && GetForegroundWindow() == app.window;
        }, 2s), "Held shortcut did not enter preparing HUD while app window had focus");

        key(VK_ESCAPE, false);
        pause(30ms);
        key(VK_ESCAPE, true);
        require(until([&] {
            return !IsWindowVisible(app.window) && ready(app.window);
        }, 2s), "Physical Escape during preparing did not cancel and auto-hide to tray");
        require(queryState(app.window, clean::queryVeilVisible) == 0,
                "Veil unexpectedly visible after preparing Escape cancel");

        releaseGuard.active = false;
        shortcut(false);
        pause(150ms);
        require(!IsWindowVisible(app.window) && ready(app.window),
                "Window unexpectedly reappeared after releasing chord post-Escape");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s),
            "Esc-during-preparing test instance did not exit cleanly");

    // (b) Shortcut launched from hidden --background --test-fail-render-preparing shows non-topmost, non-activating notice window
    focus(probe);
    {
        PrimaryProcess app(exe, L"--background --test-fail-render-preparing");
        pause(150ms);
        require(!IsWindowVisible(app.window), "Hidden render-fail test unexpectedly showed window on launch");
        shortcut(true);
        shortcut(false);
        require(until([&] {
            return IsWindowVisible(app.window)
                && !isTopmost(app.window)
                && ready(app.window)
                && hasText(app.window, clean::statusText, L"KeyboardClean could not display");
        }, 4s), "Render failure from hidden background did not reveal non-topmost error notice window");
        require(GetForegroundWindow() == probe,
                "Worker-generated error notice unexpectedly stole foreground focus from probe");
        const RECT afterClip = clip();
        require(EqualRect(&original, &afterClip), "Hidden preparing render failure left cursor confined");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s),
            "Hidden render-fail test instance did not exit cleanly");

    // (c) Held mouse capture on HUD when session ends releases capture cleanly with ZERO Ready frame paints
    focus(probe);
    {
        PrimaryProcess app(exe, L"");
        require(until([&] { return IsWindowVisible(app.window) && ready(app.window); }, 3s),
                "Mouse-capture test app did not reach visible ready state");
        setTargets(app.window, clean::LockTargets::keyboardOnly());
        focus(probe);
        command(app.window, clean::startButton);
        require(until([&] { return locked(app.window) && IsWindowVisible(app.window); }, 4s),
                "Mouse-capture test did not enter keyboard-only locked HUD");

        RECT button{};
        require(GetWindowRect(GetDlgItem(app.window, clean::startButton), &button) != FALSE
                && button.right > button.left && button.bottom > button.top,
                "Could not query End Cleaning button rect for capture test");
        require(SetCursorPos((button.left + button.right) / 2, (button.top + button.bottom) / 2) != FALSE,
                "Could not position cursor on End Cleaning button");

        MouseLeftUpGuard mouseGuard;
        mouse(MOUSEEVENTF_LEFTDOWN);
        mouseGuard.active = true;
        require(until([&] {
            return queryState(app.window, clean::queryWindowHasCapture) == 1;
        }, 2s), "Holding left button on End Cleaning did not acquire window capture");

        const DWORD appThreadId = GetWindowThreadProcessId(app.window, nullptr);
        GUITHREADINFO gti{sizeof(gti)};
        require(appThreadId != 0 && GetGUIThreadInfo(appThreadId, &gti) != FALSE
                && gti.hwndCapture == app.window,
                "GetGUIThreadInfo did not report HUD capture while mouse held down");

        const LRESULT readyPaintsBefore = queryState(app.window, clean::queryReadyFramePaintCount);
        command(app.window, clean::startButton);
        require(until([&] {
            return !IsWindowVisible(app.window) && ready(app.window);
        }, 3s), "Ending keyboard-only session with held capture did not auto-hide to tray");
        require(queryState(app.window, clean::queryWindowHasCapture) == 0,
                "Window still held mouse capture after auto-hide");
        GUITHREADINFO gtiAfter{sizeof(gtiAfter)};
        require(GetGUIThreadInfo(appThreadId, &gtiAfter) != FALSE && gtiAfter.hwndCapture != app.window,
                "GetGUIThreadInfo still reported capture on hidden HUD window");
        require(queryState(app.window, clean::queryReadyFramePaintCount) == readyPaintsBefore,
                "Auto-hide painted a Ready frame while dismissing captured HUD");
        pause(150ms);
        require(!IsWindowVisible(app.window)
                && queryState(app.window, clean::queryReadyFramePaintCount) == readyPaintsBefore,
                "Auto-hidden window painted a Ready frame or reappeared during settle window");

        mouseGuard.active = false;
        mouse(MOUSEEVENTF_LEFTUP);
        pause(100ms);
        require(!IsWindowVisible(app.window) && ready(app.window),
                "Releasing mouse after auto-hide unexpectedly showed window or started lock");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s),
            "Mouse-capture test instance did not exit cleanly");

    // (d) Stale trayEnd does NOT start a new session
    // (e) Late cancelSession(sid, Issue::renderFailed) during draining preserves tail filtering & shortcutUnlock
    // (f) Explicit trayOpen during draining stays open after draining -> ready
    focus(probe);
    {
        PrimaryProcess app(exe, L"--test-hooks");
        require(until([&] { return IsWindowVisible(app.window) && ready(app.window); }, 3s),
                "Session edge-case app did not reach visible ready state");
        setTargets(app.window, clean::LockTargets::keyboardOnly());
        command(app.window, clean::startButton);
        require(until([&] { return locked(app.window) && IsWindowVisible(app.window); }, 4s),
                "Stale trayEnd setup did not lock");
        const LRESULT staleSid = queryState(app.window, clean::querySessionId);
        require(staleSid > 0, "Locked session did not report non-zero sessionId");

        command(app.window, clean::startButton);
        require(until([&] { return ready(app.window) && !IsWindowVisible(app.window); }, 3s),
                "Stale trayEnd setup did not unlock and auto-hide");
        sendMessageChecked(app.window, clean::testEnqueueTrayCommandMessage,
                           static_cast<WPARAM>(clean::trayEnd),
                           static_cast<LPARAM>(staleSid),
                           "Window did not answer testEnqueueTrayCommandMessage for stale trayEnd");
        pause(200ms);
        require(ready(app.window) && !locked(app.window) && !IsWindowVisible(app.window),
                "Stale trayEnd unexpectedly started a new session or showed window");

        // (e) Late cancelSession(sid, Issue::renderFailed) during draining
        setTargets(app.window, clean::LockTargets::both());
        focus(probe);
        shortcut(true);
        shortcut(false);
        require(until([&] { return locked(app.window) && IsWindowVisible(app.window); }, 4s),
                "Draining cancelSession test did not lock");
        const LRESULT drainingSid = queryState(app.window, clean::querySessionId);
        require(drainingSid > staleSid, "New session did not advance sessionId");

        const int leakBefore = leakedK;
        {
            ShortcutReleaseGuard releaseGuard;
            shortcut(true);
            releaseGuard.active = true;
            require(until([&] {
                return !locked(app.window)
                    && !IsWindowVisible(app.window)
                    && queryState(app.window, clean::queryVeilVisible) == 0;
            }, 3s), "2s hold did not enter hidden draining state before late cancelSession");

            sendMessageChecked(app.window, clean::testCancelSessionMessage,
                               static_cast<WPARAM>(drainingSid),
                               static_cast<LPARAM>(clean::Issue::renderFailed),
                               "Window did not answer testCancelSessionMessage during draining");
            for (int r = 0; r < 6; ++r) {
                pause(60ms);
                key('K', false);
            }
            require(leakedK == leakBefore, "Late cancelSession during draining broke tail key suppression");

            releaseGuard.active = false;
            shortcut(false);
        }
        require(until([&] { return ready(app.window); }, 2s),
                "Draining did not reach ready after chord release");
        require(!IsWindowVisible(app.window),
                "Late renderFailed cancelSession during draining unexpectedly showed notice window");
        require(!hasText(app.window, clean::statusText, L"KeyboardClean could not display")
                && hasText(app.window, clean::statusText, L"Unlocked with "),
                "Late renderFailed cancelSession during draining overwrote shortcutUnlock status");
        require(leakedK == leakBefore, "Late cancelSession draining release leaked K");

        // (f1) Queued openSettings arriving as worker enters draining must hide cleanly,
        // reject Settings, and stay hidden across draining -> ready
        focus(probe);
        shortcut(true);
        shortcut(false);
        require(until([&] { return locked(app.window) && IsWindowVisible(app.window); }, 4s),
                "Draining openSettings test did not lock");
        {
            const RECT confined = clip();
            require(confined.right - confined.left == 1 && confined.bottom - confined.top == 1,
                    "Draining openSettings test did not confine cursor");
            ShortcutReleaseGuard releaseGuard;
            shortcut(true);
            releaseGuard.active = true;
            pause(kDrainingSettingsPreStallHold);
            require(locked(app.window), "Hold unlocked earlier than expected before openSettings stall");

            ManualResetEventGuard enteredEv(kTestStallEnteredEventPrefix + std::to_wstring(app.pid));
            ManualResetEventGuard exitedEv(kTestStallExitedEventPrefix + std::to_wstring(app.pid));
            require(PostMessageW(app.window, clean::testStallUiMessage, kDrainingSettingsStallMs, 0) != FALSE,
                    "PostMessageW testStallUiMessage failed for draining openSettings test");
            require(WaitForSingleObject(enteredEv.handle, kTestStallEnteredWaitMs) == WAIT_OBJECT_0,
                    "UI thread did not signal entry into stall for draining openSettings test");

            require(until([&] {
                const RECT cur = clip();
                return EqualRect(&original, &cur) != FALSE;
            }, kDrainingUnlockWait),
                    "Worker did not reach draining and release cursor while UI was stalled");
            require(WaitForSingleObject(exitedEv.handle, 0) == WAIT_TIMEOUT,
                    "UI stall exited before draining openSettings could preempt inputStateMessage");

            command(app.window, clean::openSettings);
            require(WaitForSingleObject(exitedEv.handle, kTestStallExitedWaitMs) == WAIT_OBJECT_0,
                    "UI thread did not signal exit from stall after draining openSettings");
            require(queryState(app.window, clean::querySettingsOpen) == 0,
                    "Queued openSettings during draining unexpectedly opened Settings");
            require(!IsWindowVisible(app.window),
                    "Queued openSettings during draining swallowed HUD auto-hide");
            require(queryState(app.window, clean::queryVeilVisible) == 0,
                    "Veil stayed visible after queued openSettings during draining");

            command(app.window, clean::openSettings);
            require(queryState(app.window, clean::querySettingsOpen) == 0 && !IsWindowVisible(app.window),
                    "openSettings while draining unexpectedly opened Settings or revealed window");

            releaseGuard.active = false;
            shortcut(false);
        }
        require(until([&] { return ready(app.window); }, 2s),
                "Draining openSettings test did not finish reaching ready");
        pause(150ms);
        require(!IsWindowVisible(app.window) && ready(app.window)
                && queryState(app.window, clean::querySettingsOpen) == 0,
                "Window unexpectedly showed or opened Settings across draining -> ready");

        // (f2) Explicit trayOpen during draining stays open after draining -> ready
        focus(probe);
        shortcut(true);
        shortcut(false);
        require(until([&] { return locked(app.window) && IsWindowVisible(app.window); }, 4s),
                "Draining trayOpen test did not lock");
        {
            ShortcutReleaseGuard releaseGuard;
            shortcut(true);
            releaseGuard.active = true;
            require(until([&] {
                return !locked(app.window)
                    && !IsWindowVisible(app.window)
                    && queryState(app.window, clean::queryVeilVisible) == 0;
            }, 3s), "2s hold did not enter hidden draining state before trayOpen");

            command(app.window, clean::trayOpen);
            require(until([&] { return IsWindowVisible(app.window) != FALSE; }, 2s),
                    "Explicit trayOpen during draining did not show window");

            releaseGuard.active = false;
            shortcut(false);
        }
        require(until([&] { return ready(app.window); }, 2s),
                "Draining with open window did not finish reaching ready");
        pause(200ms);
        require(IsWindowVisible(app.window) != FALSE && !isTopmost(app.window) && ready(app.window),
                "Explicit trayOpen during draining was unexpectedly auto-hidden on draining -> ready");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s),
            "Session edge-case test instance did not exit cleanly");

    // (g) Nested lock HUD during openFromTray show(true) must NOT be demoted or lose focus
    focus(probe);
    {
        PrimaryProcess app(exe, L"--background --test-hooks --test-inject-lock-during-open");
        pause(150ms);
        require(!IsWindowVisible(app.window) && GetForegroundWindow() == probe,
                "Nested-lock test background instance unexpectedly showed window or stole focus");

        command(app.window, clean::trayOpen);
        require(until([&] {
            return IsWindowVisible(app.window)
                && (locked(app.window) || hasText(app.window, clean::statusText, L"Release "));
        }, 3s), "Nested lock HUD during openFromTray did not appear");
        pause(150ms);
        require(locked(app.window) || hasText(app.window, clean::statusText, L"Release "),
                "Nested lock HUD was cleared after openFromTray unwound");
        require(isTopmost(app.window), "Nested lock HUD was demoted from HWND_TOPMOST by outer show(true)");
        require(GetForegroundWindow() == probe, "Outer show(true) stole foreground focus from probe during nested lock HUD");

        PostMessageW(app.window, WM_CLOSE, 0, 0);
        require(until([&] { return ready(app.window) && !IsWindowVisible(app.window); }, 3s),
                "WM_CLOSE did not cleanly dismiss nested lock HUD");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s),
            "Nested-lock test instance did not exit cleanly");

    // (g2) Minimized window restored during concurrent lock must NOT steal foreground focus
    focus(probe);
    {
        PrimaryProcess app(exe, L"--test-hooks --test-inject-lock-before-restore");
        require(until([&] { return IsWindowVisible(app.window) && ready(app.window); }, 3s),
                "Minimized nested-lock test app did not reach visible ready state");
        ShowWindow(app.window, SW_MINIMIZE);
        require(until([&] { return IsIconic(app.window) != FALSE; }, 2s),
                "Could not minimize app window for pre-restore concurrent lock test");
        focus(probe);
        require(GetForegroundWindow() == probe, "Could not focus probe before minimized trayOpen test");

        command(app.window, clean::trayOpen);
        require(until([&] {
            return IsWindowVisible(app.window)
                && !IsIconic(app.window)
                && (locked(app.window) || hasText(app.window, clean::statusText, L"Release "));
        }, 3s), "Concurrent lock HUD during minimized trayOpen did not appear");
        pause(150ms);
        require(locked(app.window) || hasText(app.window, clean::statusText, L"Release "),
                "Concurrent lock HUD was cleared after minimized trayOpen unwound");
        require(isTopmost(app.window), "Concurrent lock HUD during minimized trayOpen was not topmost");
        require(GetForegroundWindow() == probe,
                "Restoring minimized window during concurrent lock stole foreground focus from probe");

        PostMessageW(app.window, WM_CLOSE, 0, 0);
        require(until([&] { return ready(app.window) && !IsWindowVisible(app.window); }, 3s),
                "WM_CLOSE did not cleanly dismiss minimized concurrent lock HUD");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s),
            "Minimized nested-lock test instance did not exit cleanly");

    // (h) Worker-independent 2s lock deadline restores keyboard & cursor strictly while UI thread is stalled
    focus(probe);
    {
        PrimaryProcess app(exe, L"--test-hooks --test-lock-duration-ms 2000");
        require(until([&] { return IsWindowVisible(app.window) && ready(app.window); }, 3s),
                "UI-stall deadline app did not reach ready");
        setTargets(app.window, clean::LockTargets::both());
        focus(probe);
        POINT probePt{85, 65};
        require(ClientToScreen(probe, &probePt) && SetCursorPos(probePt.x, probePt.y),
                "Could not position cursor on probe before UI-stall test");

        command(app.window, clean::startButton);
        require(until([&] { return locked(app.window); }, 4s),
                "UI-stall test did not lock");
        const RECT confined = clip();
        require(confined.right - confined.left == 1 && confined.bottom - confined.top == 1,
                "UI-stall test did not confine cursor");
        require(GetForegroundWindow() == probe, "UI-stall lock unexpectedly stole focus from probe");

        ManualResetEventGuard enteredEv(kTestStallEnteredEventPrefix + std::to_wstring(app.pid));
        ManualResetEventGuard exitedEv(kTestStallExitedEventPrefix + std::to_wstring(app.pid));
        require(PostMessageW(app.window, clean::testStallUiMessage, kTestUiStallMs, 0) != FALSE,
                "PostMessageW testStallUiMessage failed");
        require(WaitForSingleObject(enteredEv.handle, kTestStallEnteredWaitMs) == WAIT_OBJECT_0,
                "UI thread did not signal entry into testStallUiMessage stall");
        const auto stallStart = Clock::now();

        require(until([&] {
            const RECT cur = clip();
            return EqualRect(&original, &cur) != FALSE;
        }, kTestStallRecoveryBudget),
                "Worker-independent 2s deadline did not restore cursor bounds while UI thread was stalled");

        const int keysBefore = keys;
        const int clicksBefore = clicks;
        sendProbe(probe);
        require(keys > keysBefore && clicks > clicksBefore,
                "Worker-independent 2s deadline did not restore keyboard and mouse input while UI thread was stalled");
        const auto elapsed = Clock::now() - stallStart;
        require(elapsed <= kTestStallRecoveryBudget,
                "Cursor and keyboard recovery did not complete within 2.6s while UI thread was stalled");
        require(WaitForSingleObject(exitedEv.handle, 0) == WAIT_TIMEOUT,
                "UI thread exited stall before cursor and input recovery completed");

        require(WaitForSingleObject(exitedEv.handle, kTestStallExitedWaitMs) == WAIT_OBJECT_0,
                "UI thread did not signal exit from testStallUiMessage stall");
        require(until([&] { return ready(app.window) && !IsWindowVisible(app.window); }, 4s),
                "UI thread did not finish auto-hiding after stall completed");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, 3s),
            "UI-stall deadline test instance did not exit cleanly");

    std::cout << "PASS: auto-hide & session edge cases (Esc preparing, hidden renderFailed notice, held capture zero-Ready-paint, stale trayEnd, draining cancelSession/openSettings/trayOpen, nested & minimized show(true) HUD guards, worker-independent deadline during UI stall)" << std::endl;
}

constexpr auto kBackgroundSettlePause = 150ms;
constexpr auto kUnlockHideTimeout = 3s;
constexpr auto kLockEnterTimeout = 4s;

auto createRevealDesktopManager() {
    IVirtualDesktopManager* vdm = nullptr;
    const HRESULT hr = CoCreateInstance(CLSID_VirtualDesktopManager, nullptr, CLSCTX_INPROC_SERVER,
                                        IID_PPV_ARGS(&vdm));
    auto release = [](IVirtualDesktopManager* manager) { manager->Release(); };
    std::unique_ptr<IVirtualDesktopManager, decltype(release)> manager(vdm, release);
    require(SUCCEEDED(hr) && manager,
            "Could not create IVirtualDesktopManager for reveal/veil settle lifecycle test");
    return manager;
}

void verifyProbeInputRestored(HWND probe, const RECT& original,
                              const char* clipErr, const char* fgErr, const char* inputErr) {
    const RECT afterClip = clip();
    require(EqualRect(&original, &afterClip) != FALSE, clipErr);
    require(GetForegroundWindow() == probe, fgErr);
    const int keysBefore = keys;
    const int clicksBefore = clicks;
    sendProbe(probe, /*expectUnlocked=*/true);
    require(keys > keysBefore && clicks > clicksBefore, inputErr);
}

void verifyFirstHotkeyLifecycle(HWND hud, HWND probe, IVirtualDesktopManager* vdm, const RECT& original) {
    constexpr LONG kConfinedCursorExtentPx = 1;
    constexpr auto kCountdownTickTimeout = 2s;

    ShortcutReleaseGuard releaseGuard;
    releaseGuard.active = true;
    shortcut(true);
    shortcut(false);
    releaseGuard.active = false;
    require(until([&] { return locked(hud) && IsWindowVisible(hud); }, kLockEnterTimeout),
            "Hidden --background first shortcut did not enter visible locked HUD");
    require(isTopmost(hud), "First locked HUD from hidden --background was not WS_EX_TOPMOST");
    require(GetForegroundWindow() == probe,
            "First locked HUD from hidden --background stole foreground focus from probe");
    require(isHwndOnCurrentDesktopIndependent(vdm, hud) && !isHwndCloakedIndependent(hud),
            "First locked HUD from hidden --background was cloaked or off-desktop");
    waitForVeilSettled(
        vdm, hud,
        "First locked fullscreen veil did not settle visibly, topmost, directly below HUD, and uncloaked");
    require(queryState(hud, clean::queryPendingRevealActive) == 0,
            "Pending reveal timer remained active after entering locked");
    require(queryState(hud, clean::queryHasPresentedFrame) == 1,
            "First hidden shortcut lock did not present a frame");
    const RECT confined = clip();
    require((confined.right - confined.left) == kConfinedCursorExtentPx
            && (confined.bottom - confined.top) == kConfinedCursorExtentPx,
            "First hidden shortcut lock did not confine cursor");

    RECT before{}, after{};
    require(GetWindowRect(hud, &before), "Cannot read initial countdown bounds");
    const auto initialTime = dlgText(hud, clean::timeText);
    require(until([&] {
        return locked(hud) && dlgText(hud, clean::timeText) != initialTime;
    }, kCountdownTickTimeout), "First hotkey showed a countdown that did not tick");
    require(GetWindowRect(hud, &after) && EqualRect(&before, &after),
            "First countdown tick moved or resized the HUD");
    require(isTopmost(hud) && GetForegroundWindow() == probe,
            "First countdown tick lost topmost status or stole focus");

    require(PostMessageW(hud, WM_CLOSE, 0, 0), "Could not close HUD after first hidden shortcut lock");
    require(until([&] {
        return ready(hud)
            && !IsWindowVisible(hud)
            && queryState(hud, clean::queryVeilVisible) == 0
            && queryState(hud, clean::queryPendingCancelToken) == 0;
    }, kUnlockHideTimeout), "WM_CLOSE after first hidden shortcut lock did not unlock and auto-hide to tray");
    verifyProbeInputRestored(probe, original,
        "First hidden shortcut unlock did not restore cursor bounds",
        "First hidden shortcut unlock changed foreground away from probe",
        "First hidden shortcut unlock did not restore keyboard and mouse input on probe");
}

void testFirstHotkeyFromBackground(const wchar_t* exe, HWND topmostProbe) {
    constexpr wchar_t kFirstHotkeyArgs[] = L"--background --test-lock-duration-ms 5000";
    ShowWindow(topmostProbe, SW_HIDE);
    const HWND probe = createInputProbe(0);
    require(probe != nullptr, "Could not create non-topmost foreground probe");
    struct ProbeGuard {
        HWND window;
        ~ProbeGuard() { DestroyWindow(window); }
    } probeGuard{probe};

    const auto vdm = createRevealDesktopManager();
    const RECT original = clip();
    {
        // Start the hidden child before showing the probe so it cannot inherit the probe's foreground rights.
        PrimaryProcess app(exe, kFirstHotkeyArgs);
        pause(kBackgroundSettlePause);
        require(!IsWindowVisible(app.window), "First-hotkey background launch unexpectedly showed its window");
        require(queryState(app.window, clean::queryRendererInitialized) == 0,
                "First-hotkey background launch initialized the renderer before the shortcut");
        setTargets(app.window, clean::LockTargets::both());
        focus(probe);
        require(!isTopmost(probe) && !IsWindowVisible(topmostProbe),
                "First-hotkey regression requires a normal foreground probe and a hidden topmost probe");
        verifyFirstHotkeyLifecycle(app.window, probe, vdm.get(), original);
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, kUnlockHideTimeout),
            "First-hotkey test instance did not exit cleanly");
    std::cout << "PASS: first hidden background hotkey with a non-topmost foreground probe" << std::endl;
}

void testRevealAndVeilSettleLifecycle(const wchar_t* exe, HWND probe) {
    constexpr auto kPreparingAppearTimeout = 2s;
    constexpr auto kVeilTimeoutAbortWait = 5s;
    constexpr auto kFirstLockFailLogTimeout = 5s;

    const RECT original = clip();
    const auto desktopManager = createRevealDesktopManager();
    IVirtualDesktopManager* vdm = desktopManager.get();

    // 1. Forced veil settle expiry (--test-force-veil-settle-timeout):
    //    must first observe active veil settle, then abort to ready with renderFailed notice visible,
    //    log reason=render_failed + failure_stage=veil_placement in child diagnostics JSONL,
    //    and immediately restore keyboard & mouse input.
    focus(probe);
    {
        const ULONGLONG launchUtc = currentUtcFileTime();
        PrimaryProcess app(exe, kForceVeilSettleTimeoutArgs);
        DWORD childPid = 0;
        GetWindowThreadProcessId(app.window, &childPid);
        require(childPid != 0, "Could not obtain child PID for forced veil-settle-timeout run");
        pause(kBackgroundSettlePause);
        require(!IsWindowVisible(app.window) && GetForegroundWindow() == probe,
                "Forced veil-settle-timeout background launch unexpectedly showed window or stole focus");
        setTargets(app.window, clean::LockTargets::both());
        focus(probe);

        shortcut(true);
        shortcut(false);
        require(until([&] { return queryState(app.window, clean::queryPendingVeilSettleActive) == 1; },
                      kVeilSettleObserveTimeout),
                "Forced veil-timeout run did not observe pending veil settle");
        require(until([&] {
            return IsWindowVisible(app.window) != FALSE
                && !isTopmost(app.window)
                && ready(app.window)
                && hasText(app.window, clean::statusText, L"KeyboardClean could not display")
                && queryState(app.window, clean::queryVeilVisible) == 0
                && queryState(app.window, clean::queryPendingRevealActive) == 0
                && queryState(app.window, clean::queryPendingVeilSettleActive) == 0;
        }, kVeilTimeoutAbortWait), "Forced veil settle timeout did not abort to ready with non-topmost renderFailed notice");
        require(GetForegroundWindow() == probe,
                "Forced veil settle timeout error notice unexpectedly stole foreground focus from probe");
        const RECT afterClip = clip();
        require(EqualRect(&original, &afterClip) != FALSE,
                "Forced veil settle timeout left cursor bounds confined");
        require(until([&] {
            return childLogContainsSessionEndedRow(
                childPid, kRenderFailedReasonToken, kVeilPlacementStageToken, launchUtc);
        }, kDiagnosticsFlushTimeout),
                "Forced veil settle timeout diagnostics log missing session_ended row with reason=render_failed and failure_stage=veil_placement");

        const int keysBefore = keys;
        const int clicksBefore = clicks;
        sendProbe(probe);
        require(keys > keysBefore && clicks > clicksBefore,
                "Forced veil settle timeout did not immediately restore keyboard and mouse input on probe");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, kUnlockHideTimeout),
            "Forced veil-settle-timeout test instance did not exit cleanly");

    // 2. Hidden --background first reveal -> locked topmost HUD without focus theft + settled veil
    //    -> auto-hide on unlock & input restoration.
    focus(probe);
    {
        PrimaryProcess app(exe, L"--background --test-hooks");
        pause(kBackgroundSettlePause);
        require(!IsWindowVisible(app.window) && GetForegroundWindow() == probe,
                "Hidden reveal lifecycle launch unexpectedly showed window or stole focus");
        setTargets(app.window, clean::LockTargets::both());
        focus(probe);

        verifyFirstHotkeyLifecycle(app.window, probe, vdm, original);
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, kUnlockHideTimeout),
            "Hidden reveal lifecycle test instance did not exit cleanly");

    // 3. Delayed reveal (--test-delay-reveal-ms 250) + preparing-phase trayOpen:
    //    proves an outstanding verifySeq is stashed inside an active PendingReveal BEFORE trayOpen replaces it,
    //    and that the session still transitions cleanly to locked with settled veil and restores input on WM_CLOSE.
    focus(probe);
    {
        PrimaryProcess app(exe, kDelayRevealTestArgs);
        pause(kBackgroundSettlePause);
        require(!IsWindowVisible(app.window) && GetForegroundWindow() == probe,
                "Delayed-reveal trayOpen background launch unexpectedly showed window or stole focus");
        setTargets(app.window, clean::LockTargets::both());
        focus(probe);

        shortcut(true);
        shortcut(false);
        require(until([&] {
            return queryState(app.window, clean::queryPendingRevealActive) == 1
                && queryState(app.window, clean::queryStashedVerifyActive) == 1;
        }, kPreparingAppearTimeout),
                "Delayed reveal did not observe active PendingReveal with stashed verifySeq before trayOpen");

        command(app.window, clean::trayOpen);

        require(until([&] { return locked(app.window) && IsWindowVisible(app.window); }, kLockEnterTimeout),
                "trayOpen during active PendingReveal lost stashed verifySeq or prevented transition to locked");
        require(isTopmost(app.window),
                "Locked HUD after delayed-reveal trayOpen was not WS_EX_TOPMOST");
        require(GetForegroundWindow() == probe,
                "Locked HUD after delayed-reveal trayOpen stole foreground focus from probe");
        require(isHwndOnCurrentDesktopIndependent(vdm, app.window) && !isHwndCloakedIndependent(app.window),
                "Locked HUD after delayed-reveal trayOpen was cloaked or off-desktop");
        waitForVeilSettled(
            vdm, app.window,
            "Fullscreen veil after delayed-reveal trayOpen did not settle visibly, topmost, directly below HUD, and uncloaked");
        require(queryState(app.window, clean::queryPendingRevealActive) == 0
                && queryState(app.window, clean::queryStashedVerifyActive) == 0,
                "Pending reveal or stashed verifySeq remained active after entering locked");

        PostMessageW(app.window, WM_CLOSE, 0, 0);
        require(until([&] {
            return ready(app.window)
                && !IsWindowVisible(app.window)
                && queryState(app.window, clean::queryVeilVisible) == 0
                && queryState(app.window, clean::queryPendingCancelToken) == 0;
        }, kUnlockHideTimeout), "WM_CLOSE after delayed-reveal trayOpen lock did not unlock and auto-hide to tray");
        const RECT restored2 = clip();
        require(EqualRect(&original, &restored2) != FALSE,
                "Delayed-reveal trayOpen unlock did not restore cursor bounds");
        require(GetForegroundWindow() == probe,
                "Delayed-reveal trayOpen unlock changed foreground away from probe");
        {
            const int keysBefore2 = keys;
            const int clicksBefore2 = clicks;
            sendProbe(probe);
            require(keys > keysBefore2 && clicks > clicksBefore2,
                    "Delayed-reveal trayOpen unlock did not restore keyboard and mouse input on probe");
        }
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, kUnlockHideTimeout),
            "Delayed-reveal trayOpen test instance did not exit cleanly");

    // 4. Delayed reveal + synchronous in-render openFromTray (--test-inject-tray-open-during-render):
    //    proves a same-session openFromTray replacement invoked while renderInProgress_ == true
    //    with a stashed verifySeq coalesces into deferredShow_, replays show() + finishReveal()
    //    with fresh ownership and deadline after the outer render unwinds, confirms verifySeq
    //    to enter locked with topmost HUD and settled veil, and restores keyboard & mouse input on WM_CLOSE.
    focus(probe);
    {
        PrimaryProcess app(exe, kInjectTrayOpenDuringRenderArgs);
        pause(kBackgroundSettlePause);
        require(!IsWindowVisible(app.window) && GetForegroundWindow() == probe,
                "In-render trayOpen background launch unexpectedly showed window or stole focus");
        setTargets(app.window, clean::LockTargets::both());
        focus(probe);

        shortcut(true);
        shortcut(false);
        require(until([&] {
            return queryState(app.window, clean::queryPendingRevealActive) == 1
                && queryState(app.window, clean::queryStashedVerifyActive) == 1;
        }, kPreparingAppearTimeout),
                "In-render trayOpen test did not observe active PendingReveal with stashed verifySeq before reveal completion");

        require(until([&] { return locked(app.window) && IsWindowVisible(app.window); }, kLockEnterTimeout),
                "In-render openFromTray during renderInProgress_ lost stashed verifySeq or prevented transition to locked");
        require(queryState(app.window, clean::queryDeferredShowReplayCount) == 1,
                "In-render trayOpen test did not defer and replay the injected openFromTray request");
        require(isTopmost(app.window),
                "Locked HUD after in-render trayOpen was not WS_EX_TOPMOST");
        require(GetForegroundWindow() == probe,
                "Locked HUD after in-render trayOpen stole foreground focus from probe");
        require(isHwndOnCurrentDesktopIndependent(vdm, app.window) && !isHwndCloakedIndependent(app.window),
                "Locked HUD after in-render trayOpen was cloaked or off-desktop");
        waitForVeilSettled(
            vdm, app.window,
            "Fullscreen veil after in-render trayOpen did not settle visibly, topmost, directly below HUD, and uncloaked");
        require(queryState(app.window, clean::queryPendingRevealActive) == 0
                && queryState(app.window, clean::queryStashedVerifyActive) == 0,
                "Pending reveal or stashed verifySeq remained active after entering locked via deferred finishReveal");
        require(queryState(app.window, clean::queryHasPresentedFrame) == 1,
                "Locked HUD after in-render trayOpen did not present a frame");

        PostMessageW(app.window, WM_CLOSE, 0, 0);
        require(until([&] {
            return ready(app.window)
                && !IsWindowVisible(app.window)
                && queryState(app.window, clean::queryVeilVisible) == 0
                && queryState(app.window, clean::queryPendingCancelToken) == 0;
        }, kUnlockHideTimeout), "WM_CLOSE after in-render trayOpen lock did not unlock and auto-hide to tray");
        const RECT restored3 = clip();
        require(EqualRect(&original, &restored3) != FALSE,
                "In-render trayOpen unlock did not restore cursor bounds");
        require(GetForegroundWindow() == probe,
                "In-render trayOpen unlock changed foreground away from probe");
        {
            const int keysBefore3 = keys;
            const int clicksBefore3 = clicks;
            sendProbe(probe);
            require(keys > keysBefore3 && clicks > clicksBefore3,
                    "In-render trayOpen unlock did not restore keyboard and mouse input on probe");
        }
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, kUnlockHideTimeout),
            "In-render trayOpen test instance did not exit cleanly");

    // 5a. Transient post-render cloak (--test-cloak-post-render-once):
    //     must recover within the remaining reveal budget rather than aborting with render_failed,
    //     enter visible topmost locked HUD with settled veil, emit ordered retry_reveal -> recovered
    //     -> locked -> cancelled diagnostics rows, and restore input on WM_CLOSE.
    focus(probe);
    {
        const ULONGLONG launchUtc = currentUtcFileTime();
        PrimaryProcess app(exe, kCloakPostRenderOnceArgs);
        const DWORD childPid = app.pid;
        require(childPid != 0, "Could not obtain child PID for post-render cloak recovery test");
        pause(kBackgroundSettlePause);
        require(!IsWindowVisible(app.window) && GetForegroundWindow() == probe,
                "Post-render cloak recovery background launch unexpectedly showed window or stole focus");
        setTargets(app.window, clean::LockTargets::both());
        focus(probe);

        shortcut(true);
        shortcut(false);
        require(until([&] { return locked(app.window) && IsWindowVisible(app.window); }, kLockEnterTimeout),
                "Transient post-render cloak did not recover to visible locked HUD within reveal budget");
        require(queryState(app.window, clean::queryFinishRevealRecoveryCount) == 1,
                "Transient post-render cloak did not record exactly one finish-reveal recovery");
        require(isTopmost(app.window),
                "Recovered locked HUD after transient post-render cloak was not WS_EX_TOPMOST");
        require(GetForegroundWindow() == probe,
                "Recovered locked HUD after transient post-render cloak stole foreground focus from probe");
        require(isHwndOnCurrentDesktopIndependent(vdm, app.window) && !isHwndCloakedIndependent(app.window),
                "Recovered locked HUD after transient post-render cloak was cloaked or off-desktop");
        waitForVeilSettled(
            vdm, app.window,
            "Fullscreen veil after transient post-render cloak recovery did not settle visibly, topmost, directly below HUD, and uncloaked");
        require(queryState(app.window, clean::queryPendingRevealActive) == 0
                && queryState(app.window, clean::queryStashedVerifyActive) == 0,
                "Pending reveal or stashed verifySeq remained active after post-render cloak recovery");
        require(queryState(app.window, clean::queryHasPresentedFrame) == 1,
                "Recovered locked HUD after transient post-render cloak did not present a frame");

        PostMessageW(app.window, WM_CLOSE, 0, 0);
        require(until([&] {
            return ready(app.window)
                && !IsWindowVisible(app.window)
                && queryState(app.window, clean::queryVeilVisible) == 0
                && queryState(app.window, clean::queryPendingCancelToken) == 0;
        }, kUnlockHideTimeout), "WM_CLOSE after post-render cloak recovery lock did not unlock and auto-hide to tray");
        verifyProbeInputRestored(probe, original,
            "Post-render cloak recovery unlock did not restore cursor bounds",
            "Post-render cloak recovery unlock changed foreground away from probe",
            "Post-render cloak recovery unlock did not restore keyboard and mouse input on probe");

        std::string logText;
        require(until([&] {
            return readCompletedChildSessionLog(childPid, logText, launchUtc);
        }, kDiagnosticsFlushTimeout),
                "Post-render cloak recovery diagnostics log did not flush session_ended row");
        const std::size_t posRetry = findLogLinePosition(
            logText, {kHudPlacementDiagnosticEventToken, kOutcomeRetryRevealToken, kSiteFinishPostRenderToken});
        const std::size_t posRecovered = findLogLinePosition(
            logText, {kHudPlacementDiagnosticEventToken, kOutcomeRecoveredToken});
        const std::size_t posLocked = findLogLinePosition(
            logText, {kPhaseChangedEventToken, kLockedPhaseToken});
        const std::size_t posEnded = findLogLinePosition(
            logText, {kSessionEndedEventToken, kCancelledReasonToken});
        require(posRetry != std::string_view::npos,
                "Post-render cloak recovery log missing hud_placement_diagnostic retry_reveal at finish_post_render");
        require(posRecovered != std::string_view::npos && posRecovered > posRetry,
                "Post-render cloak recovery log missing recovered diagnostic after retry_reveal");
        std::uint64_t recoveredRevealElapsedMs = 0;
        require(parseUintFieldFromLogLine(logText, posRecovered, kRevealElapsedMsField, recoveredRevealElapsedMs)
                && recoveredRevealElapsedMs < clean::kVirtualDesktopRevealDeadlineMs,
                "Post-render cloak recovery did not complete within the original reveal deadline");
        require(posLocked != std::string_view::npos && posLocked > posRecovered,
                "Post-render cloak recovery log missing locked phase_changed row after recovered diagnostic");
        require(posEnded != std::string_view::npos && posEnded > posLocked,
                "Post-render cloak recovery log missing cancelled session_ended row after locked phase");
        require(logText.find(kRenderFailedToken) == std::string::npos,
                "Post-render cloak recovery log unexpectedly contained render_failed");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, kUnlockHideTimeout),
            "Post-render cloak recovery test instance did not exit cleanly");

    // 5b. Controlled WM_CLOSE during resumed finish-reveal recovery
    //     (--test-cloak-post-render-once --test-delay-resumed-reveal-ms 250):
    //     must cancel cleanly before entering locked, stay hidden in ready, keep input unlocked,
    //     and log retry_reveal + cancelled without ever crossing into locked or phase_changed.
    focus(probe);
    {
        const ULONGLONG launchUtc = currentUtcFileTime();
        PrimaryProcess app(exe, kCloakPostRenderDelayedResumeArgs);
        const DWORD childPid = app.pid;
        require(childPid != 0, "Could not obtain child PID for delayed resumed-reveal WM_CLOSE test");
        pause(kBackgroundSettlePause);
        require(!IsWindowVisible(app.window) && GetForegroundWindow() == probe,
                "Delayed resumed-reveal background launch unexpectedly showed window or stole focus");
        setTargets(app.window, clean::LockTargets::both());
        focus(probe);

        shortcut(true);
        shortcut(false);
        require(until([&] {
            return queryState(app.window, clean::queryFinishRevealRecoveryCount) == 1
                && queryState(app.window, clean::queryPendingRevealActive) == 1;
        }, kPreparingAppearTimeout),
                "Delayed resumed-reveal run did not observe active PendingReveal after finish-reveal recovery");

        PostMessageW(app.window, WM_CLOSE, 0, 0);
        require(until([&] {
            return ready(app.window)
                && !IsWindowVisible(app.window)
                && queryState(app.window, clean::queryPendingRevealActive) == 0
                && queryState(app.window, clean::queryVeilVisible) == 0
                && queryState(app.window, clean::queryPendingCancelToken) == 0;
        }, kUnlockHideTimeout),
                "WM_CLOSE during resumed finish-reveal did not cancel cleanly to hidden ready state");
        verifyProbeInputRestored(probe, original,
            "WM_CLOSE during resumed finish-reveal left cursor bounds confined",
            "WM_CLOSE during resumed finish-reveal changed foreground away from probe",
            "WM_CLOSE during resumed finish-reveal did not keep keyboard and mouse unlocked on probe");
        require(ready(app.window)
                && !IsWindowVisible(app.window)
                && queryState(app.window, clean::queryPendingRevealActive) == 0,
                "Cancelled resumed finish-reveal unexpectedly resurfaced after delay window");

        std::string logText;
        require(until([&] {
            return readCompletedChildSessionLog(childPid, logText, launchUtc);
        }, kDiagnosticsFlushTimeout),
                "Delayed resumed-reveal WM_CLOSE diagnostics log did not flush session_ended row");
        const std::size_t posRetry = findLogLinePosition(
            logText, {kHudPlacementDiagnosticEventToken, kOutcomeRetryRevealToken, kSiteFinishPostRenderToken});
        const std::size_t posEnded = findLogLinePosition(
            logText, {kSessionEndedEventToken, kCancelledReasonToken});
        require(posRetry != std::string_view::npos,
                "Delayed resumed-reveal WM_CLOSE log missing retry_reveal diagnostic at finish_post_render");
        require(posEnded != std::string_view::npos && posEnded > posRetry,
                "Delayed resumed-reveal WM_CLOSE log missing cancelled session_ended row after retry_reveal");
        require(logText.find(kLockedPhaseToken) == std::string::npos,
                "Delayed resumed-reveal WM_CLOSE log unexpectedly recorded locked phase");
        require(logText.find(kPhaseChangedEventToken) == std::string::npos,
                "Delayed resumed-reveal WM_CLOSE log unexpectedly recorded phase_changed");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, kUnlockHideTimeout),
            "Delayed resumed-reveal WM_CLOSE test instance did not exit cleanly");

    // 5c. HUD placement loss on the very first locked snapshot (--test-lose-hud-on-first-lock):
    //     must fail fast with render_failed + failure_stage=hud_desktop_placement without arming
    //     any new HUD reveal at or after entering locked, log failed at apply_snapshot_pre with
    //     no retry_reveal, and immediately restore cursor bounds & keyboard/mouse input.
    focus(probe);
    {
        const ULONGLONG launchUtc = currentUtcFileTime();
        PrimaryProcess app(exe, kLoseHudOnFirstLockArgs);
        const DWORD childPid = app.pid;
        require(childPid != 0, "Could not obtain child PID for first-lock HUD placement loss test");
        pause(kBackgroundSettlePause);
        require(!IsWindowVisible(app.window) && GetForegroundWindow() == probe,
                "First-lock HUD loss background launch unexpectedly showed window or stole focus");
        setTargets(app.window, clean::LockTargets::both());
        focus(probe);

        shortcut(true);
        shortcut(false);
        std::string logText;
        require(until([&] {
            return readCompletedChildSessionLog(childPid, logText, launchUtc)
                && findLogLinePosition(
                       logText,
                       {kSessionEndedEventToken, kRenderFailedReasonToken, kHudDesktopPlacementStageToken})
                       != std::string_view::npos;
        }, kFirstLockFailLogTimeout),
                "First-lock HUD loss diagnostics log missing session_ended row with reason=render_failed and failure_stage=hud_desktop_placement");
        require(until([&] {
            return ready(app.window)
                && queryState(app.window, clean::queryVeilVisible) == 0
                && queryState(app.window, clean::queryPendingRevealActive) == 0;
        }, kUnlockHideTimeout),
                "First-lock HUD placement loss did not abort to ready with veil hidden and no pending reveal");
        require(queryState(app.window, clean::queryFinishRevealRecoveryCount) == 0,
                "First-lock HUD placement loss unexpectedly incremented finish-reveal recovery count");
        require(queryState(app.window, clean::queryHudRevealArmCount)
                == queryState(app.window, clean::queryHudRevealArmCountAtFirstLock),
                "First-lock HUD placement loss unexpectedly armed a HUD reveal at or after entering locked");
        require(queryState(app.window, clean::queryLockedPlacementSampleCount) == 1,
                "First-lock HUD placement loss ran additional locked placement samples after establishing loss");
        const std::size_t posFailed = findLogLinePosition(
            logText, {kHudPlacementDiagnosticEventToken, kOutcomeFailedToken, kSiteApplySnapshotPreToken,
                      kVdmQuerySkippedTrueToken, kGuidProofNotCheckedToken});
        require(posFailed != std::string_view::npos,
                "First-lock HUD placement loss log missing failed diagnostic at apply_snapshot_pre with vdm_query_skipped=true and guid_proof=not_checked");
        require(countLogLinesMatching(logText, {kHudPlacementDiagnosticEventToken}) == 1,
                "First-lock HUD placement loss log did not emit exactly one hud_placement_diagnostic row");
        require(logText.find(kOutcomeRetryRevealToken) == std::string::npos,
                "First-lock HUD placement loss log unexpectedly recorded retry_reveal");
        verifyProbeInputRestored(probe, original,
            "First-lock HUD placement loss left cursor bounds confined",
            "First-lock HUD placement loss error notice unexpectedly stole foreground focus from probe",
            "First-lock HUD placement loss did not immediately restore keyboard and mouse input on probe");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, kUnlockHideTimeout),
            "First-lock HUD placement loss test instance did not exit cleanly");

    // 5d. Post-render cloak whose resumed reveal exceeds the original 700ms deadline
    //     (--test-delay-reveal-ms 200 --test-cloak-post-render-once --test-delay-resumed-reveal-ms 580):
    //     initial reveal takes >= 200ms before post-render cloak fires, so resumed hold lasts until >= 780ms.
    //     Under the original 700ms deadline it must expire at ~700ms with reveal_deadline and never enter locked;
    //     under a buggy reset deadline (>= 900ms) it would uncloak at ~780ms and enter locked, failing this test.
    //     Also verifies showNoticeWindow preserves the visible HUD's placement through frame retirement.
    focus(probe);
    {
        const ULONGLONG launchUtc = currentUtcFileTime();
        PrimaryProcess app(exe, makeCloakPostRenderDeadlineExpireArgs());
        const DWORD childPid = app.pid;
        require(childPid != 0, "Could not obtain child PID for late-failure deadline expiry test");
        pause(kBackgroundSettlePause);
        require(!IsWindowVisible(app.window) && GetForegroundWindow() == probe,
                "Late-failure deadline expiry background launch unexpectedly showed window or stole focus");
        setTargets(app.window, clean::LockTargets::both());
        focus(probe);

        shortcut(true);
        shortcut(false);
        require(until([&] {
            return queryState(app.window, clean::queryFinishRevealRecoveryCount) == 1
                && queryState(app.window, clean::queryPendingRevealActive) == 1
                && IsWindowVisible(app.window) != FALSE;
        }, kPreparingAppearTimeout, kFastStatePollInterval),
                "Late-failure deadline expiry did not observe visible HUD during resumed reveal");
        RECT hudRectBeforeExpiry{};
        require(GetWindowRect(app.window, &hudRectBeforeExpiry) != FALSE,
                "Could not query visible HUD rect during resumed reveal before deadline expiry");
        const HMONITOR hudMon = MonitorFromWindow(app.window, MONITOR_DEFAULTTONEAREST);
        MONITORINFO hudMi{sizeof(hudMi)};
        if (hudMon && GetMonitorInfoW(hudMon, &hudMi)) {
            const LONG winW = hudRectBeforeExpiry.right - hudRectBeforeExpiry.left;
            const LONG winH = hudRectBeforeExpiry.bottom - hudRectBeforeExpiry.top;
            const LONG minX = hudMi.rcWork.left;
            const LONG maxX = std::max<LONG>(minX, hudMi.rcWork.right - winW);
            const LONG minY = hudMi.rcWork.top;
            const LONG maxY = std::max<LONG>(minY, hudMi.rcWork.bottom - winH);
            LONG movedX = std::clamp<LONG>(hudRectBeforeExpiry.left + kPlacementPreserveOffsetPx, minX, maxX);
            if (movedX == hudRectBeforeExpiry.left) {
                movedX = std::clamp<LONG>(hudRectBeforeExpiry.left - kPlacementPreserveOffsetPx, minX, maxX);
            }
            LONG movedY = std::clamp<LONG>(hudRectBeforeExpiry.top + kPlacementPreserveOffsetPx, minY, maxY);
            if (movedY == hudRectBeforeExpiry.top) {
                movedY = std::clamp<LONG>(hudRectBeforeExpiry.top - kPlacementPreserveOffsetPx, minY, maxY);
            }
            if (movedX != hudRectBeforeExpiry.left || movedY != hudRectBeforeExpiry.top) {
                require(SetWindowPos(app.window, nullptr, movedX, movedY, 0, 0,
                                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE) != FALSE,
                        "Could not reposition visible HUD within monitor work area before deadline expiry");
                require(GetWindowRect(app.window, &hudRectBeforeExpiry) != FALSE,
                        "Could not re-query repositioned HUD rect before deadline expiry");
            }
        }
        std::string logText;
        require(until([&] {
            return readCompletedChildSessionLog(childPid, logText, launchUtc)
                && findLogLinePosition(
                       logText,
                       {kSessionEndedEventToken, kRenderFailedReasonToken, kHudDesktopPlacementStageToken})
                       != std::string_view::npos;
        }, kFirstLockFailLogTimeout),
                "Late-failure deadline expiry log missing session_ended row with reason=render_failed and failure_stage=hud_desktop_placement");
        require(until([&] {
            return ready(app.window)
                && IsWindowVisible(app.window) != FALSE
                && queryState(app.window, clean::queryPendingRevealActive) == 0
                && queryState(app.window, clean::queryVeilVisible) == 0;
        }, kUnlockHideTimeout),
                "Late-failure deadline expiry did not abort to visible ready notice with no pending reveal and veil hidden");
        RECT noticeRectAfterExpiry{};
        require(GetWindowRect(app.window, &noticeRectAfterExpiry) != FALSE,
                "Could not query notice window rect after late-failure deadline expiry");
        require(std::abs(noticeRectAfterExpiry.left - hudRectBeforeExpiry.left) <= kMonitorRectTolerancePx
                && std::abs(noticeRectAfterExpiry.top - hudRectBeforeExpiry.top) <= kMonitorRectTolerancePx,
                "Late-failure deadline expiry notice window did not preserve visible HUD placement");
        require(queryState(app.window, clean::queryFinishRevealRecoveryCount) == 1,
                "Late-failure deadline expiry did not record exactly one finish-reveal recovery");
        require(queryState(app.window, clean::queryLastResumedRevealDeadlineDeltaMs) == 0,
                "Resumed reveal unexpectedly shifted deadlineTick away from the original reveal deadline");

        const std::size_t posRetry = findLogLinePosition(
            logText, {kHudPlacementDiagnosticEventToken, kOutcomeRetryRevealToken, kSiteFinishPostRenderToken});
        const std::size_t posFailed = findLogLinePosition(
            logText, {kHudPlacementDiagnosticEventToken, kOutcomeFailedToken, kSiteRevealDeadlineToken});
        const std::size_t posEnded = findLogLinePosition(
            logText, {kSessionEndedEventToken, kRenderFailedReasonToken, kHudDesktopPlacementStageToken});
        require(posRetry != std::string_view::npos,
                "Late-failure deadline expiry log missing retry_reveal at finish_post_render");
        require(posFailed != std::string_view::npos && posFailed > posRetry,
                "Late-failure deadline expiry log missing failed diagnostic at reveal_deadline after retry_reveal");
        require(posEnded != std::string_view::npos && posEnded > posFailed,
                "Late-failure deadline expiry log missing session_ended row after reveal_deadline failure");
        require(countLogLinesMatching(logText, {kHudPlacementDiagnosticEventToken, kOutcomeFailedToken}) == 1,
                "Late-failure deadline expiry log emitted duplicate failed diagnostics");

        std::uint64_t retryRevealElapsedMs = 0;
        std::uint64_t retrySessionElapsedMs = 0;
        std::uint64_t failedRevealElapsedMs = 0;
        std::uint64_t failedSessionElapsedMs = 0;
        std::uint64_t endedElapsedMs = 0;
        require(parseUintFieldFromLogLine(logText, posRetry, kRevealElapsedMsField, retryRevealElapsedMs)
                && retryRevealElapsedMs >= kDeadlineExpireInitialDelayMs
                && retryRevealElapsedMs < clean::kVirtualDesktopRevealDeadlineMs,
                "Late-failure deadline expiry retry_reveal was outside [initialDelay, revealDeadline)");
        require(parseUintFieldFromLogLine(logText, posRetry, kElapsedMsField, retrySessionElapsedMs),
                "Late-failure deadline expiry retry_reveal row missing elapsed_ms");
        require(parseUintFieldFromLogLine(logText, posFailed, kRevealElapsedMsField, failedRevealElapsedMs)
                && failedRevealElapsedMs == clean::kVirtualDesktopRevealDeadlineMs,
                "Late-failure deadline expiry failed diagnostic did not report reveal_elapsed_ms == reveal deadline");
        require(parseUintFieldFromLogLine(logText, posFailed, kElapsedMsField, failedSessionElapsedMs)
                && failedSessionElapsedMs >= retrySessionElapsedMs
                && failedSessionElapsedMs < retrySessionElapsedMs + kDeadlineExpireResumedDelayMs,
                "Late-failure deadline expiry failed diagnostic occurred at or after resumed hold window (budget reset?)");
        require(parseUintFieldFromLogLine(logText, posEnded, kElapsedMsField, endedElapsedMs)
                && endedElapsedMs >= retrySessionElapsedMs
                && endedElapsedMs < retrySessionElapsedMs + kDeadlineExpireResumedDelayMs,
                "Late-failure deadline expiry session_ended occurred at or after resumed hold window (budget reset?)");
        require(logText.find(kLockedPhaseToken) == std::string::npos,
                "Late-failure deadline expiry log unexpectedly recorded locked phase");
        require(logText.find(kPhaseChangedEventToken) == std::string::npos,
                "Late-failure deadline expiry log unexpectedly recorded phase_changed");
        verifyProbeInputRestored(probe, original,
            "Late-failure deadline expiry left cursor bounds confined",
            "Late-failure deadline expiry error notice unexpectedly stole foreground focus from probe",
            "Late-failure deadline expiry did not immediately restore keyboard and mouse input on probe");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, kUnlockHideTimeout),
            "Late-failure deadline expiry test instance did not exit cleanly");

    // 5e. Injected cancel-post failures across hudSession -> WM_CLOSE (closeAll) transfer:
    //     first-lock HUD loss fails cancelSession post and arms hudSession retry; WM_CLOSE then
    //     calls hideToTray() whose initial cancel() post also fails via an independent close-post
    //     budget, transferring retry to closeAll until cancelRetryTimerId posts cancel() cleanly,
    //     acks the close token, hides HUD/veil, and restores cursor & keyboard/mouse input.
    focus(probe);
    {
        PrimaryProcess app(exe, makeFailCancelPostOnCloseArgs());
        pause(kBackgroundSettlePause);
        require(!IsWindowVisible(app.window) && GetForegroundWindow() == probe,
                "Cancel-post failure background launch unexpectedly showed window or stole focus");
        setTargets(app.window, clean::LockTargets::both());
        focus(probe);

        shortcut(true);
        shortcut(false);
        require(until([&] {
            return queryState(app.window, clean::queryLockedPlacementSampleCount) == 1
                && locked(app.window);
        }, kLockEnterTimeout, kFastStatePollInterval),
                "Cancel-post failure run did not observe failed HUD cancel post while still locked");

        PostMessageW(app.window, WM_CLOSE, 0, 0);
        require(until([&] {
            return ready(app.window)
                && !IsWindowVisible(app.window)
                && queryState(app.window, clean::queryVeilVisible) == 0
                && queryState(app.window, clean::queryPendingCancelToken) == 0;
        }, kUnlockHideTimeout),
                "WM_CLOSE with injected cancel-post failures did not retry closeAll cancel to hidden ready state");
        require(queryState(app.window, clean::queryCloseCancelRetryArmedCount) >= 1,
                "WM_CLOSE with injected close cancel-post failures did not arm closeAll retry");
        const LRESULT armedCloseToken = queryState(app.window, clean::queryCloseCancelRetryToken);
        require(armedCloseToken > 0,
                "WM_CLOSE with injected close cancel-post failures did not record armed close retry token");
        require(queryState(app.window, clean::queryLastAckedCancelToken) >= armedCloseToken,
                "Worker did not acknowledge the armed closeAll cancel retry token");
        verifyProbeInputRestored(probe, original,
            "WM_CLOSE with injected cancel-post failures left cursor bounds confined",
            "WM_CLOSE with injected cancel-post failures changed foreground away from probe",
            "WM_CLOSE with injected cancel-post failures did not restore keyboard and mouse input on probe");
    }
    require(until([] { return FindWindowW(clean::windowClass, nullptr) == nullptr; }, kUnlockHideTimeout),
            "Cancel-post failure test instance did not exit cleanly");

    std::cout << "PASS: forced veil settle expiry & failure_stage log, hidden first reveal, delayed-reveal trayOpen and in-render deferred finishReveal stashed verifySeq preservation, post-render cloak recovery (5a), WM_CLOSE during resumed reveal (5b), first-lock HUD loss fail-fast (5c), late-failure original deadline expiry (5d), closeAll cancel-post retry (5e), and input restoration" << std::endl;
}

void testMainFlows(const wchar_t* exe, HWND probe, bool recoveryOnly) {
    const RECT original = clip();

    // Startup shortcut conflict & recovery
    constexpr int conflictK = 123;
    require(RegisterHotKey(probe, conflictK, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, 'K'),
            "The test could not temporarily reserve K");
    PrimaryProcess app(exe, L"");
    require(until([&] {
        return hasText(app.window, clean::statusText, L"The shortcut is in use")
            && queryState(app.window, clean::queryShortcutAvailable) == 0;
    }, 3s), "The app did not report the conflicting K shortcut");
    UnregisterHotKey(probe, conflictK);
    require(until([&] {
        return hasText(app.window, clean::statusText, L"Press Ctrl+Alt+Shift+K")
            && queryState(app.window, clean::queryShortcutAvailable) == 1;
    }, 3s), "The app did not recover when K became available");
    std::cout << "PASS: conflicting shortcut reported and rearmed" << std::endl;

    POINT click{85, 65};
    require(ClientToScreen(probe, &click), "Could not locate the mouse probe");
    const LONG x = click.x, y = click.y;

    if (!recoveryOnly) {
        // 1. Both (Keyboard + Pointer)
        setTargets(app.window, clean::LockTargets::both());
        require(until([&] { return ready(app.window); }, 3s), "App did not reach ready");
        focus(probe);
        require(SetCursorPos(x, y), "Could not position cursor on probe");
        sendProbe(probe);
        require(keys > 0 && clicks > 0 && rolls > 0, "Probe did not receive baseline input");

        shortcut(true);
        shortcut(false);
        require(until([&] { return locked(app.window); }, 4s), "Global shortcut did not start full lock");
        require(until([&] {
            return queryState(app.window, clean::queryPendingVeilSettleActive) == 0
                && queryState(app.window, clean::queryVeilVisible) == 1;
        }, kVeilSettleWaitTimeout), "Ambient veil did not settle and appear in full lock");
        const auto pinned = position();
        const RECT restricted = clip();
        require(restricted.right - restricted.left == 1 && restricted.bottom - restricted.top == 1,
                "Cursor was not confined to a single pixel");
        const int initialKeys = keys, initialClicks = clicks, initialRolls = rolls;
        mouse(MOUSEEVENTF_MOVE, 80, 60);
        sendProbe(probe);
        const auto after = position();
        require(pinned.x == after.x && pinned.y == after.y, "Cursor moved during full lock");
        require(keys == initialKeys && clicks == initialClicks && rolls == initialRolls,
                "Full lock leaked keys, clicks, or scroll");

        // Steady locked countdown ticks and hold progress must update timeText without recomputing layout or churning veil
        pause(200ms);
        const std::wstring timeBefore = dlgText(app.window, clean::timeText);
        const LRESULT layoutsBeforeTick = queryState(app.window, clean::queryLayoutRecomputeCount);
        const LRESULT veilPosBeforeTick = queryState(app.window, clean::queryVeilSetWindowPosCount);
        require(until([&] { return dlgText(app.window, clean::timeText) != timeBefore; }, 2s),
                "Locked countdown tick did not update timeText");
        require(queryState(app.window, clean::queryLayoutRecomputeCount) == layoutsBeforeTick,
                "Locked countdown tick unexpectedly recomputed layout");
        require(queryState(app.window, clean::queryVeilSetWindowPosCount) == veilPosBeforeTick,
                "Locked countdown tick unexpectedly called veil SetWindowPos");
        std::cout << "PASS: full lock (veil, keyboard, mouse, scroll, cursor confinement, tick fast-path)" << std::endl;

        // Short hold ignored; 2s hold + holding past unlock (>1.2s of repeats) does not leak K
        const LRESULT layoutsBeforeHold = queryState(app.window, clean::queryLayoutRecomputeCount);
        const LRESULT veilPosBeforeHold = queryState(app.window, clean::queryVeilSetWindowPosCount);
        shortcut(true);
        pause(500ms);
        shortcut(false);
        require(locked(app.window), "Short hold unexpectedly unlocked");
        require(queryState(app.window, clean::queryLayoutRecomputeCount) == layoutsBeforeHold,
                "Locked hold progress unexpectedly recomputed layout");
        require(queryState(app.window, clean::queryVeilSetWindowPosCount) == veilPosBeforeHold,
                "Locked hold progress unexpectedly called veil SetWindowPos");
        pause(130ms);
        const int leakBefore = leakedK;
        {
            ShortcutReleaseGuard releaseGuard;
            shortcut(true);
            releaseGuard.active = true;
            require(until([&] {
                return !locked(app.window)
                    && !IsWindowVisible(app.window)
                    && queryState(app.window, clean::queryVeilVisible) == 0;
            }, 3s), "Two-second hold did not hide HUD and veil immediately while draining");
            // Simulate holding primary key with repeats for 1.3s past unlock (beyond old 1s cap)
            for (int r = 0; r < 13; ++r) {
                pause(100ms);
                key('K', false);
            }
            require(leakedK == leakBefore, "Holding unlock key past threshold leaked K while draining");
            require(!IsWindowVisible(app.window), "Window unexpectedly reappeared while draining");
            releaseGuard.active = false;
            shortcut(false);
        }
        require(until([&] { return ready(app.window); }, 2s) && !IsWindowVisible(app.window),
                "Two-second hold did not finish into hidden ready state");
        require(leakedK == leakBefore, "Holding unlock key past threshold leaked K to foreground");
        require(queryState(app.window, clean::queryVeilVisible) == 0, "Ambient veil stayed visible after unlock");
        const RECT restored = clip();
        require(EqualRect(&original, &restored), "Cursor bounds were not restored");
        SetCursorPos(x, y);
        sendProbe(probe);
        require(keys > initialKeys && clicks > initialClicks && rolls > initialRolls, "Input did not resume");
        std::cout << "PASS: short hold ignored, 2s hold with immediate drain auto-hide, and input recovery" << std::endl;

        // 2. Pointer-only lock: pointer frozen & blocked, NO veil, keyboard STILL types into probe, 2s hold unlocks without leaking K!
        setTargets(app.window, clean::LockTargets::pointerOnly());
        focus(probe);
        require(SetCursorPos(x, y), "Could not position cursor for pointer-only");
        shortcut(true);
        shortcut(false);
        require(until([&] { return locked(app.window) && IsWindowVisible(app.window); }, 4s),
                "Pointer-only lock did not start");
        require(queryState(app.window, clean::queryVeilVisible) == 0, "Pointer-only must NOT show ambient veil");
        const auto ptrPinned = position();
        const int ptrKeysBefore = keys, ptrClicksBefore = clicks, ptrRollsBefore = rolls, ptrLeakBefore = leakedK;
        mouse(MOUSEEVENTF_MOVE, 60, 40);
        sendProbe(probe);
        const auto ptrAfter = position();
        require(ptrPinned.x == ptrAfter.x && ptrPinned.y == ptrAfter.y, "Cursor moved during pointer-only lock");
        require(clicks == ptrClicksBefore && rolls == ptrRollsBefore, "Pointer-only lock leaked clicks or scroll");
        require(keys > ptrKeysBefore, "Pointer-only lock unexpectedly blocked normal typing!");

        {
            ShortcutReleaseGuard releaseGuard;
            shortcut(true);
            releaseGuard.active = true;
            require(until([&] {
                return !locked(app.window)
                    && !IsWindowVisible(app.window)
                    && queryState(app.window, clean::queryVeilVisible) == 0;
            }, 3s), "Pointer-only 2s hold did not hide HUD immediately while draining");
            pause(200ms);
            key('K', false);
            pause(80ms);
            require(leakedK == ptrLeakBefore, "Pointer-only draining leaked K into foreground editor!");
            releaseGuard.active = false;
            shortcut(false);
        }
        require(until([&] { return ready(app.window); }, 2s) && !IsWindowVisible(app.window),
                "Pointer-only 2s hold did not unlock into hidden ready state");
        require(leakedK == ptrLeakBefore, "Pointer-only unlock leaked K into foreground editor!");
        std::cout << "PASS: pointer-only lock blocks mouse/cursor, allows typing, hides veil, and auto-hides cleanly" << std::endl;

        // 3. 60-second automatic timeout
        setTargets(app.window, clean::LockTargets::both());
        command(app.window, clean::startButton);
        require(until([&] { return locked(app.window) && IsWindowVisible(app.window); }, 4s),
                "Could not start the timer test");
        const auto timerStart = Clock::now();
        require(until([&] { return ready(app.window) && !IsWindowVisible(app.window); }, 65s),
                "Lock did not auto-unlock and auto-hide after 60s");
        require(IsWindow(app.window), "App exited before timeout verification");
        require(!IsWindowVisible(app.window), "Window stayed visible after 60s timeout");
        const double elapsed = std::chrono::duration<double>(Clock::now() - timerStart).count();
        if (elapsed < 59.5 || elapsed > 61.5 || !hasText(app.window, clean::statusText, L"Timer finished")) {
            wchar_t status[256]{};
            GetDlgItemTextW(app.window, clean::statusText, status, static_cast<int>(std::size(status)));
            std::wcerr << L"Timer ended at " << elapsed << L" seconds. " << status << std::endl;
            throw std::runtime_error("Pointer-enabled timeout was not 60 seconds");
        }
        SetCursorPos(x, y);
        const int timedKeys = keys, timedClicks = clicks;
        sendProbe(probe);
        require(keys > timedKeys && clicks > timedClicks, "Input did not resume after timeout");
        std::cout << "PASS: automatic unlock, auto-hide, and input recovery after " << elapsed << " seconds" << std::endl;
    }

    // 4. Keyboard-only target + non-activating click-to-unlock
    setTargets(app.window, clean::LockTargets::keyboardOnly());
    command(app.window, clean::startButton);
    require(until([&] { return locked(app.window) && IsWindowVisible(app.window); }, 4s),
            "Could not start keyboard-only lock");
    require(queryState(app.window, clean::queryVeilVisible) == 0, "Veil should stay hidden in keyboard-only lock");
    const RECT keyboardClip = clip();
    require(EqualRect(&original, &keyboardClip), "Keyboard-only lock confined the cursor");
    focus(probe);
    const int keyboardKeys = keys, keyboardClicks = clicks;
    sendProbe(probe);
    require(keys == keyboardKeys && clicks > keyboardClicks, "Keyboard-only lock filtered the wrong input");

    RECT button{};
    GetWindowRect(GetDlgItem(app.window, clean::startButton), &button);
    SetCursorPos((button.left + button.right) / 2, (button.top + button.bottom) / 2);
    mouse(MOUSEEVENTF_LEFTDOWN);
    mouse(MOUSEEVENTF_LEFTUP);
    require(until([&] { return ready(app.window) && !IsWindowVisible(app.window); }, 3s),
            "The mouse End Cleaning button did not unlock and auto-hide");
    require(!IsWindowVisible(app.window) && ready(app.window), "Keyboard-only End Cleaning did not stay auto-hidden");
    require(GetForegroundWindow() == probe, "End Cleaning click stole foreground focus from probe");
    std::cout << "PASS: keyboard-only lock preserves mouse clicks and non-activating click-to-unlock auto-hide" << std::endl;

    // 5. Forced exit restores cursor bounds and input
    setTargets(app.window, clean::LockTargets::both());
    command(app.window, clean::startButton);
    require(until([&] { return locked(app.window); }, 4s), "Could not start forced-exit test");
    require(TerminateProcess(app.process, 0), "Could not stop controlled test process");
    require(until([&] {
        const RECT current = clip();
        return EqualRect(&original, &current) != FALSE;
    }, 5s), "Forced exit left the cursor confined");
    focus(probe);
    SetCursorPos(x, y);
    const int crashKeys = keys, crashClicks = clicks;
    sendProbe(probe);
    require(keys > crashKeys && clicks > crashClicks, "Input did not resume after forced exit");
    std::cout << "PASS: forced exit restores cursor bounds and input" << std::endl;
}

void runAll(const wchar_t* exe, HWND probe, bool recoveryOnly, bool firstHotkeyOnly,
            bool allowVirtualDesktopShortcuts, bool disposableVirtualDesktopSession) {
    require(FindWindowW(clean::windowClass, nullptr) == nullptr,
            "Close any running KeyboardClean instance before testing");
    const auto runBefore = snapshotRealRunValue();
    testFirstHotkeyFromBackground(exe, probe);
    if (!firstHotkeyOnly) {
        testBackgroundAndSecondInstance(exe, probe);
        testRenderFailureAndDeviceLoss(exe);
        testMultiMonitorAndVirtualDesktops(exe, probe, allowVirtualDesktopShortcuts, disposableVirtualDesktopSession);
        testUiAutomationAndSettings(exe, probe);
        testAutoHideAndSessionEdgeCases(exe, probe);
        testRevealAndVeilSettleLifecycle(exe, probe);
        testMainFlows(exe, probe, recoveryOnly);
    }
    const auto runAfter = snapshotRealRunValue();
    require(runBefore == runAfter, "Isolated --settings-key test modified real HKCU Run key");
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc < 2) return 2;
    bool recoveryOnly = false;
    bool firstHotkeyOnly = false;
    bool allowVirtualDesktopShortcuts = false;
    bool disposableVirtualDesktopSession = false;
    for (int i = 2; i < argc; ++i) {
        const std::wstring_view arg(argv[i]);
        if (arg == L"--recovery-only") {
            recoveryOnly = true;
        } else if (arg == L"--first-hotkey-only") {
            firstHotkeyOnly = true;
        } else if (arg == L"--allow-virtual-desktop-shortcuts") {
            allowVirtualDesktopShortcuts = true;
        } else if (arg == L"--disposable-virtual-desktop-session") {
            disposableVirtualDesktopSession = true;
        } else {
            return 2;
        }
    }
    gSettingsKey = L"Software\\KeyboardClean\\DesktopTest_" + std::to_wstring(GetCurrentProcessId());
    RegDeleteTreeW(HKEY_CURRENT_USER, gSettingsKey.c_str());

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    WNDCLASSW type{};
    type.hInstance = GetModuleHandleW(nullptr);
    type.lpszClassName = kInputProbeClass;
    type.lpfnWndProc = probeProc;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    if (!RegisterClassW(&type)) {
        if (SUCCEEDED(comHr)) CoUninitialize();
        RegDeleteTreeW(HKEY_CURRENT_USER, gSettingsKey.c_str());
        return 2;
    }
    const HWND probe = createInputProbe(WS_EX_TOPMOST);
    if (!probe) {
        if (SUCCEEDED(comHr)) CoUninitialize();
        RegDeleteTreeW(HKEY_CURRENT_USER, gSettingsKey.c_str());
        return 2;
    }
    int status = 0;
    try {
        runAll(argv[1], probe, recoveryOnly, firstHotkeyOnly,
               allowVirtualDesktopShortcuts, disposableVirtualDesktopSession);
    } catch (const std::exception& error) {
        std::cerr << "FAIL: " << error.what() << std::endl;
        status = 1;
    }
    DestroyWindow(probe);
    if (SUCCEEDED(comHr)) CoUninitialize();
    RegDeleteTreeW(HKEY_CURRENT_USER, gSettingsKey.c_str());
    return status;
}
