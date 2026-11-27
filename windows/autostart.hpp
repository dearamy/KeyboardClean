#pragma once
#include <windows.h>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace clean {

enum class ApprovalState { enabled, disabledByWindows, unknown };
enum class AutoStartError { none, invalidPath, pathTooLong, accessDenied, registryFailed };
enum class AutoStartVisualState { off, on, indeterminate, disabledByWindows };

struct AutoStartPaths {
    HKEY root = HKEY_CURRENT_USER;
    std::wstring runKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    std::wstring approvedKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";
    std::wstring prefKey = L"Software\\KeyboardClean";
    std::wstring valueName = L"KeyboardClean";
    std::wstring prefValueName = L"AutoStart";
};

struct AutoStartStatus {
    bool runEntryPresent = false;
    bool runReadFailed = false;
    bool runEntryMatchesCommand = false;
    ApprovalState approval = ApprovalState::enabled;
    std::optional<bool> savedPreference;
    bool preferenceReadFailed = false;
    AutoStartError lastError = AutoStartError::none;
    std::wstring storedCommand;

    [[nodiscard]] AutoStartVisualState visualState() const {
        if (runReadFailed) return AutoStartVisualState::indeterminate;
        if (!runEntryPresent) return AutoStartVisualState::off;
        if (approval == ApprovalState::disabledByWindows) return AutoStartVisualState::disabledByWindows;
        if (approval == ApprovalState::unknown || !runEntryMatchesCommand) return AutoStartVisualState::indeterminate;
        return AutoStartVisualState::on;
    }

    [[nodiscard]] bool needsStartupSettingsLink() const {
        if (runReadFailed) return true;
        return runEntryPresent && (approval == ApprovalState::disabledByWindows || approval == ApprovalState::unknown);
    }
};

class AutoStart {
public:
    static constexpr std::size_t maxRunCommandLength = 260;

    explicit AutoStart(std::wstring exePath = {}, AutoStartPaths paths = {});

    [[nodiscard]] static std::wstring currentExecutablePath();
    [[nodiscard]] static std::wstring formatCommand(std::wstring_view exePath, AutoStartError* error = nullptr);
    [[nodiscard]] static bool commandMatchesCurrentExe(std::wstring_view storedCommand, std::wstring_view currentExePath);
    [[nodiscard]] static ApprovalState decodeStartupApproved(DWORD regStatus, DWORD regType, const BYTE* data, DWORD bytes);

    [[nodiscard]] AutoStartStatus query() const;
    AutoStartStatus setEnabled(bool enable);
    AutoStartStatus syncOnInteractiveLaunch();

    static bool openStartupSettings(HWND owner);

    [[nodiscard]] const std::wstring& exePath() const { return exePath_; }
    [[nodiscard]] const AutoStartPaths& paths() const { return paths_; }

private:
    static AutoStartError mapWinError(LSTATUS status);
    LSTATUS writePreference(bool enabled) const;

    std::wstring exePath_;
    AutoStartPaths paths_;
};

}
