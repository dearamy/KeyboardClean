#pragma once
#include "session.hpp"
#include <windows.h>
#include <string>
#include <vector>

namespace clean {

enum class ShortcutValidation {
    ok,
    needsCtrl,
    needsTwoModifiers,
    disallowedModifier,
    unsupportedKey,
    altGrConflict
};

enum class ShortcutUpdateStatus : std::uint32_t {
    none = 0,
    applied = 1,
    kept = 2,
    inUse = 3,
    saveFailed = 4,
    invalid = 5,
    cancelled = 6,
    hookFailed = 7
};

struct AppSettings {
    LockTargets targets = LockTargets::both();
    Shortcut lockShortcut = Shortcut::defaultLock();

    [[nodiscard]] bool operator==(const AppSettings&) const = default;
};

ShortcutValidation validateShortcut(std::uint32_t mods, unsigned vk, bool hasWin = false, bool checkAltGr = true);
bool isAltGrConflictOnLayout(std::uint32_t mods, unsigned vk, HKL layout);
bool isAltGrConflictOnCurrentLayout(std::uint32_t mods, unsigned vk);
std::wstring validationMessage(ShortcutValidation validation);
std::wstring formatKeyName(unsigned vk);
std::vector<std::wstring> formatShortcutParts(const Shortcut& shortcut);
std::vector<std::wstring> formatModifierParts(std::uint32_t mods);
std::wstring formatShortcut(const Shortcut& shortcut);
UINT toWin32Modifiers(std::uint32_t mods);

class SettingsStore {
public:
    explicit SettingsStore(std::wstring subKey = L"Software\\KeyboardClean", HKEY root = HKEY_CURRENT_USER);

    [[nodiscard]] AppSettings load() const;
    bool save(const AppSettings& settings) const;
    bool saveTargets(LockTargets targets) const;
    bool saveShortcut(Shortcut shortcut) const;

    [[nodiscard]] const std::wstring& subKey() const { return subKey_; }

private:
    bool readDword(const wchar_t* name, DWORD& out) const;
    bool writeDword(const wchar_t* name, DWORD value) const;

    HKEY root_ = HKEY_CURRENT_USER;
    std::wstring subKey_;
};

}
