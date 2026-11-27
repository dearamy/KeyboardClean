#include "settings.hpp"
#include <cwctype>

namespace clean {
namespace {
constexpr DWORD kCurrentSettingsVersion = 2;
constexpr wchar_t kVersionValue[] = L"SettingsVersion";
constexpr wchar_t kTargetsMaskValue[] = L"LockTargetsMask";
constexpr wchar_t kLockShortcutValue[] = L"LockShortcut";
constexpr wchar_t kLegacyLockPointerValue[] = L"LockPointer";

HKL activeKeyboardLayout() {
    if (HWND fg = GetForegroundWindow()) {
        if (DWORD tid = GetWindowThreadProcessId(fg, nullptr)) {
            if (HKL hkl = GetKeyboardLayout(tid)) return hkl;
        }
    }
    return GetKeyboardLayout(0);
}
}

bool isAltGrConflictOnLayout(std::uint32_t mods, unsigned vk, HKL layout) {
    // On Windows keyboard layouts, Ctrl+Alt (and Ctrl+Alt+Shift) acts as AltGr.
    if ((mods & (modControl | modAlt)) != (modControl | modAlt)) return false;

    const UINT scan = MapVirtualKeyExW(vk, MAPVK_VK_TO_VSC, layout);
    if (scan == 0) return false;

    BYTE state[256]{};
    state[VK_CONTROL] = 0x80;
    state[VK_LCONTROL] = 0x80;
    state[VK_MENU] = 0x80;
    state[VK_RMENU] = 0x80;
    if (mods & modShift) {
        state[VK_SHIFT] = 0x80;
        state[VK_LSHIFT] = 0x80;
    }

    wchar_t chars[8]{};
    // Flag 0x4 preserves dead-key keyboard state on Windows 10 1607+.
    const int count = ToUnicodeEx(vk, scan, state, chars, static_cast<int>(std::size(chars)), 0x4, layout);
    // Negative return indicates a dead key (e.g. AltGr+key accent on European layouts).
    if (count < 0) return true;
    if (count > 0) {
        for (int i = 0; i < count; ++i) {
            if (chars[i] > 0x20 && chars[i] != 0x7F) return true;
        }
    }
    return false;
}

bool isAltGrConflictOnCurrentLayout(std::uint32_t mods, unsigned vk) {
    return isAltGrConflictOnLayout(mods, vk, activeKeyboardLayout());
}

ShortcutValidation validateShortcut(std::uint32_t mods, unsigned vk, bool hasWin, bool checkAltGr) {
    if (hasWin || (mods & ~modAllAllowed) != 0) {
        return ShortcutValidation::disallowedModifier;
    }
    if (!Shortcut::isAllowedKey(vk)) {
        return ShortcutValidation::unsupportedKey;
    }
    if ((mods & modControl) == 0) {
        return ShortcutValidation::needsCtrl;
    }
    if (Shortcut::modifierCount(mods) < 2) {
        return ShortcutValidation::needsTwoModifiers;
    }
    if (checkAltGr && isAltGrConflictOnCurrentLayout(mods, vk)) {
        return ShortcutValidation::altGrConflict;
    }
    return ShortcutValidation::ok;
}

std::wstring validationMessage(ShortcutValidation validation) {
    switch (validation) {
    case ShortcutValidation::ok:
        return L"";
    case ShortcutValidation::needsCtrl:
        return L"Include Ctrl plus another modifier (e.g. Ctrl+Alt+K).";
    case ShortcutValidation::needsTwoModifiers:
        return L"Use at least two modifiers plus a letter, number, or Space.";
    case ShortcutValidation::disallowedModifier:
        return L"Windows key cannot be used for cleaning shortcuts.";
    case ShortcutValidation::unsupportedKey:
        return L"Use a letter (A-Z), number (0-9), or Space as the main key.";
    case ShortcutValidation::altGrConflict:
        return L"That Ctrl+Alt key types a character or accent on your keyboard layout (AltGr).";
    }
    return L"";
}

std::wstring formatKeyName(unsigned vk) {
    if (vk == vkSpace) return L"Space";
    const HKL layout = activeKeyboardLayout();
    const UINT mapped = MapVirtualKeyExW(vk, MAPVK_VK_TO_CHAR, layout) & 0xFFFFu;
    if (mapped > 0x20 && mapped < 0x7F) {
        return std::wstring(1, static_cast<wchar_t>(std::towupper(static_cast<wint_t>(mapped))));
    }
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        return std::wstring(1, static_cast<wchar_t>(vk));
    }
    return L"?";
}

std::vector<std::wstring> formatModifierParts(std::uint32_t mods) {
    std::vector<std::wstring> parts;
    if (mods & modControl) parts.push_back(L"Ctrl");
    if (mods & modAlt) parts.push_back(L"Alt");
    if (mods & modShift) parts.push_back(L"Shift");
    return parts;
}

std::vector<std::wstring> formatShortcutParts(const Shortcut& shortcut) {
    const Shortcut s = shortcut.isValid() ? shortcut : Shortcut::defaultLock();
    auto parts = formatModifierParts(s.modifiers);
    parts.push_back(formatKeyName(s.vk));
    return parts;
}

std::wstring formatShortcut(const Shortcut& shortcut) {
    const auto parts = formatShortcutParts(shortcut);
    std::wstring out;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out.push_back(L'+');
        out += parts[i];
    }
    return out;
}

UINT toWin32Modifiers(std::uint32_t mods) {
    UINT out = 0;
    if (mods & modControl) out |= MOD_CONTROL;
    if (mods & modAlt) out |= MOD_ALT;
    if (mods & modShift) out |= MOD_SHIFT;
    return out;
}

SettingsStore::SettingsStore(std::wstring subKey, HKEY root)
    : root_(root),
      subKey_(subKey.empty() ? L"Software\\KeyboardClean" : std::move(subKey)) {}

bool SettingsStore::readDword(const wchar_t* name, DWORD& out) const {
    DWORD value = 0;
    DWORD bytes = sizeof(value);
    if (RegGetValueW(root_, subKey_.c_str(), name, RRF_RT_REG_DWORD, nullptr, &value, &bytes) == ERROR_SUCCESS) {
        out = value;
        return true;
    }
    return false;
}

bool SettingsStore::writeDword(const wchar_t* name, DWORD value) const {
    return RegSetKeyValueW(root_, subKey_.c_str(), name, REG_DWORD, &value, sizeof(value)) == ERROR_SUCCESS;
}

AppSettings SettingsStore::load() const {
    AppSettings settings{};

    DWORD rawMask = 0;
    if (readDword(kTargetsMaskValue, rawMask)) {
        if ((rawMask & ~3u) == 0) {
            const LockTargets parsed = LockTargets::fromMask(rawMask);
            if (parsed.any()) settings.targets = parsed;
        }
    } else {
        DWORD legacyLockPointer = 1;
        if (readDword(kLegacyLockPointerValue, legacyLockPointer) && legacyLockPointer == 0) {
            settings.targets = LockTargets::keyboardOnly();
        }
    }

    DWORD rawShortcut = 0;
    if (readDword(kLockShortcutValue, rawShortcut)) {
        const Shortcut parsed = Shortcut::unpack(rawShortcut);
        if (parsed.isValid()) {
            settings.lockShortcut = parsed;
        }
    }

    return settings;
}

bool SettingsStore::save(const AppSettings& settings) const {
    if (!settings.targets.any() || !settings.lockShortcut.isValid()) return false;
    const bool okVer = writeDword(kVersionValue, kCurrentSettingsVersion);
    const bool okTargets = writeDword(kTargetsMaskValue, settings.targets.mask());
    const bool okShortcut = writeDword(kLockShortcutValue, settings.lockShortcut.pack());
    return okVer && okTargets && okShortcut;
}

bool SettingsStore::saveTargets(LockTargets targets) const {
    if (!targets.any()) return false;
    const bool okVer = writeDword(kVersionValue, kCurrentSettingsVersion);
    const bool okTargets = writeDword(kTargetsMaskValue, targets.mask());
    return okVer && okTargets;
}

bool SettingsStore::saveShortcut(Shortcut shortcut) const {
    if (!shortcut.isValid()) return false;
    const bool okVer = writeDword(kVersionValue, kCurrentSettingsVersion);
    const bool okShortcut = writeDword(kLockShortcutValue, shortcut.pack());
    return okVer && okShortcut;
}

}
