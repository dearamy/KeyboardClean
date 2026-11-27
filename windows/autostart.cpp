#include "autostart.hpp"
#include <shellapi.h>
#include <algorithm>
#include <vector>

namespace clean {
namespace {

std::wstring trim(std::wstring_view text) {
    std::size_t start = 0;
    while (start < text.size() && (text[start] == L' ' || text[start] == L'\t')) ++start;
    std::size_t end = text.size();
    while (end > start && (text[end - 1] == L' ' || text[end - 1] == L'\t')) --end;
    return std::wstring(text.substr(start, end - start));
}

std::wstring normalizePath(std::wstring_view path) {
    std::wstring normalized(path);
    for (wchar_t& ch : normalized) {
        if (ch == L'/') ch = L'\\';
    }
    if (normalized.starts_with(L"\\\\?\\") && normalized.size() > 4) {
        normalized.erase(0, 4);
    }
    return normalized;
}

bool pathsEqual(std::wstring_view a, std::wstring_view b) {
    const auto na = normalizePath(a);
    const auto nb = normalizePath(b);
    return CompareStringOrdinal(na.c_str(), static_cast<int>(na.size()),
                                nb.c_str(), static_cast<int>(nb.size()), TRUE) == CSTR_EQUAL;
}

bool readRegString(HKEY root, const std::wstring& subKey, const std::wstring& valueName,
                   std::wstring& out, LSTATUS& outStatus) {
    DWORD type = 0;
    DWORD bytes = 0;
    outStatus = RegGetValueW(root, subKey.c_str(), valueName.c_str(), RRF_RT_REG_SZ | RRF_NOEXPAND,
                             &type, nullptr, &bytes);
    if (outStatus != ERROR_SUCCESS) return false;
    if (bytes < sizeof(wchar_t)) {
        out.clear();
        return true;
    }
    std::wstring buffer(bytes / sizeof(wchar_t), L'\0');
    outStatus = RegGetValueW(root, subKey.c_str(), valueName.c_str(), RRF_RT_REG_SZ | RRF_NOEXPAND,
                             &type, buffer.data(), &bytes);
    if (outStatus != ERROR_SUCCESS) return false;
    const std::size_t chars = bytes / sizeof(wchar_t);
    buffer.resize(chars);
    while (!buffer.empty() && buffer.back() == L'\0') buffer.pop_back();
    out = std::move(buffer);
    return true;
}

ApprovalState readApprovalState(HKEY root, const std::wstring& subKey, const std::wstring& valueName) {
    HKEY key = nullptr;
    const LSTATUS openStatus = RegOpenKeyExW(root, subKey.c_str(), 0, KEY_QUERY_VALUE, &key);
    if (openStatus == ERROR_FILE_NOT_FOUND) return ApprovalState::enabled;
    if (openStatus != ERROR_SUCCESS) return ApprovalState::unknown;

    DWORD type = 0;
    DWORD bytes = 0;
    const LSTATUS querySize = RegQueryValueExW(key, valueName.c_str(), nullptr, &type, nullptr, &bytes);
    if (querySize == ERROR_FILE_NOT_FOUND) {
        RegCloseKey(key);
        return ApprovalState::enabled;
    }
    if (querySize != ERROR_SUCCESS || bytes == 0 || bytes > 1024) {
        RegCloseKey(key);
        return AutoStart::decodeStartupApproved(querySize, type, nullptr, bytes);
    }
    std::vector<BYTE> data(bytes);
    const LSTATUS queryData = RegQueryValueExW(key, valueName.c_str(), nullptr, &type, data.data(), &bytes);
    RegCloseKey(key);
    return AutoStart::decodeStartupApproved(queryData, type, data.data(), bytes);
}

}

AutoStart::AutoStart(std::wstring exePath, AutoStartPaths paths)
    : exePath_(exePath.empty() ? currentExecutablePath() : std::move(exePath)),
      paths_(std::move(paths)) {}

std::wstring AutoStart::currentExecutablePath() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (len == 0) return {};
        if (len < path.size()) {
            path.resize(len);
            return path;
        }
        if (path.size() >= 32768) return {};
        path.resize(path.size() * 2);
    }
}

std::wstring AutoStart::formatCommand(std::wstring_view exePath, AutoStartError* error) {
    if (error) *error = AutoStartError::none;
    if (exePath.empty() || exePath.find(L'"') != std::wstring_view::npos) {
        if (error) *error = AutoStartError::invalidPath;
        return {};
    }
    std::wstring command;
    command.reserve(exePath.size() + 16);
    command.push_back(L'"');
    command.append(exePath);
    command.append(L"\" --background");
    if (command.size() > maxRunCommandLength) {
        if (error) *error = AutoStartError::pathTooLong;
        return {};
    }
    return command;
}

bool AutoStart::commandMatchesCurrentExe(std::wstring_view storedCommand, std::wstring_view currentExePath) {
    if (currentExePath.empty()) return false;
    const std::wstring trimmed = trim(storedCommand);
    if (trimmed.empty()) return false;

    std::wstring_view exePart;
    std::wstring_view rest;
    if (trimmed.front() == L'"') {
        const std::size_t closing = trimmed.find(L'"', 1);
        if (closing == std::wstring::npos) return false;
        exePart = std::wstring_view(trimmed).substr(1, closing - 1);
        rest = std::wstring_view(trimmed).substr(closing + 1);
    } else {
        const std::size_t space = trimmed.find_first_of(L" \t");
        if (space == std::wstring::npos) return false;
        exePart = std::wstring_view(trimmed).substr(0, space);
        rest = std::wstring_view(trimmed).substr(space + 1);
    }

    if (!pathsEqual(exePart, currentExePath)) return false;

    // Require exact "--background" token in arguments.
    std::size_t pos = 0;
    while (pos < rest.size()) {
        while (pos < rest.size() && (rest[pos] == L' ' || rest[pos] == L'\t')) ++pos;
        if (pos >= rest.size()) break;
        const std::size_t end = rest.find_first_of(L" \t", pos);
        const std::wstring_view token = (end == std::wstring_view::npos)
            ? rest.substr(pos) : rest.substr(pos, end - pos);
        if (token == L"--background") return true;
        if (end == std::wstring_view::npos) break;
        pos = end + 1;
    }
    return false;
}

ApprovalState AutoStart::decodeStartupApproved(DWORD regStatus, DWORD regType, const BYTE* data, DWORD bytes) {
    if (regStatus == ERROR_FILE_NOT_FOUND) return ApprovalState::enabled;
    if (regStatus != ERROR_SUCCESS || regType != REG_BINARY || !data || bytes != 12) {
        return ApprovalState::unknown;
    }
    const BYTE flag = data[0];
    if (flag == 0x02 || flag == 0x06) return ApprovalState::enabled;
    if (flag == 0x03 || flag == 0x05 || flag == 0x07) return ApprovalState::disabledByWindows;
    return ApprovalState::unknown;
}

AutoStartError AutoStart::mapWinError(LSTATUS status) {
    if (status == ERROR_SUCCESS) return AutoStartError::none;
    if (status == ERROR_ACCESS_DENIED) return AutoStartError::accessDenied;
    return AutoStartError::registryFailed;
}

AutoStartStatus AutoStart::query() const {
    AutoStartStatus status;

    LSTATUS runStatus = ERROR_SUCCESS;
    std::wstring cmd;
    if (readRegString(paths_.root, paths_.runKey, paths_.valueName, cmd, runStatus)) {
        status.runEntryPresent = true;
        status.storedCommand = std::move(cmd);
        status.runEntryMatchesCommand = commandMatchesCurrentExe(status.storedCommand, exePath_);
    } else if (runStatus == ERROR_FILE_NOT_FOUND) {
        status.runEntryPresent = false;
    } else {
        status.runReadFailed = true;
        status.lastError = mapWinError(runStatus);
    }

    status.approval = readApprovalState(paths_.root, paths_.approvedKey, paths_.valueName);

    DWORD pref = 0;
    DWORD prefBytes = sizeof(pref);
    const LSTATUS prefStatus = RegGetValueW(paths_.root, paths_.prefKey.c_str(), paths_.prefValueName.c_str(),
                                            RRF_RT_REG_DWORD, nullptr, &pref, &prefBytes);
    if (prefStatus == ERROR_SUCCESS) {
        status.savedPreference = (pref != 0);
    } else if (prefStatus != ERROR_FILE_NOT_FOUND) {
        status.preferenceReadFailed = true;
        if (status.lastError == AutoStartError::none) status.lastError = mapWinError(prefStatus);
    }

    return status;
}

LSTATUS AutoStart::writePreference(bool enabled) const {
    const DWORD value = enabled ? 1u : 0u;
    return RegSetKeyValueW(paths_.root, paths_.prefKey.c_str(), paths_.prefValueName.c_str(),
                           REG_DWORD, &value, sizeof(value));
}

AutoStartStatus AutoStart::setEnabled(bool enable) {
    AutoStartError opError = AutoStartError::none;

    if (enable) {
        const auto command = formatCommand(exePath_, &opError);
        if (opError != AutoStartError::none) {
            auto result = query();
            result.lastError = opError;
            return result;
        }
        const DWORD bytes = static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t));
        const LSTATUS runWrite = RegSetKeyValueW(paths_.root, paths_.runKey.c_str(), paths_.valueName.c_str(),
                                                 REG_SZ, command.c_str(), bytes);
        if (runWrite != ERROR_SUCCESS) {
            auto result = query();
            result.lastError = mapWinError(runWrite);
            return result;
        }
        const LSTATUS prefWrite = writePreference(true);
        if (prefWrite != ERROR_SUCCESS) opError = mapWinError(prefWrite);
    } else {
        HKEY key = nullptr;
        LSTATUS delStatus = RegOpenKeyExW(paths_.root, paths_.runKey.c_str(), 0, KEY_SET_VALUE, &key);
        if (delStatus == ERROR_SUCCESS) {
            delStatus = RegDeleteValueW(key, paths_.valueName.c_str());
            RegCloseKey(key);
        }
        if (delStatus != ERROR_SUCCESS && delStatus != ERROR_FILE_NOT_FOUND) {
            auto result = query();
            result.lastError = mapWinError(delStatus);
            return result;
        }
        const LSTATUS prefWrite = writePreference(false);
        if (prefWrite != ERROR_SUCCESS) opError = mapWinError(prefWrite);
    }

    auto result = query();
    if (opError != AutoStartError::none) result.lastError = opError;
    return result;
}

AutoStartStatus AutoStart::syncOnInteractiveLaunch() {
    const auto current = query();
    // Defer all automatic writes if Run/Preference reads failed or approval is not confirmed enabled.
    if (current.runReadFailed || current.preferenceReadFailed || current.approval != ApprovalState::enabled) {
        return current;
    }

    // First-run default: ONLY when preference was explicitly ERROR_FILE_NOT_FOUND and Run is confirmed absent.
    if (!current.savedPreference.has_value() && !current.runEntryPresent) {
        return setEnabled(true);
    }

    // Moved executable path repair: ONLY when saved pref is true, Run exists with mismatch, and approval is enabled.
    if (current.savedPreference == true && current.runEntryPresent && !current.runEntryMatchesCommand) {
        return setEnabled(true);
    }

    return current;
}

bool AutoStart::openStartupSettings(HWND owner) {
    const auto res = reinterpret_cast<INT_PTR>(
        ShellExecuteW(owner, L"open", L"ms-settings:startupapps", nullptr, nullptr, SW_SHOWNORMAL));
    return res > 32;
}

}
