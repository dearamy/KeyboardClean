#include "bluetooth_keyboards.hpp"
#include <cfgmgr32.h>
#include <dbt.h>
#include <initguid.h>
#include <devpkey.h>
#include <ntddkbd.h>
#include <algorithm>
#include <cstddef>
#include <cwchar>
#include <optional>
#include <utility>

namespace clean {
namespace {
bool sameName(std::wstring_view a, std::wstring_view b) {
    return a.size() == b.size()
        && CompareStringOrdinal(a.data(), static_cast<int>(a.size()),
                                b.data(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

bool startsWith(std::wstring_view text, std::wstring_view prefix) {
    return sameName(text.substr(0, prefix.size()), prefix);
}

bool isMouseOnly(DEVINST peer) {
    // Some Bluetooth mice expose a keyboard interface for their shortcut buttons.
    wchar_t categories[256]{};
    ULONG bytes = sizeof(categories);
    DEVPROPTYPE type = DEVPROP_TYPE_EMPTY;
    if (CM_Get_DevNode_PropertyW(peer, &DEVPKEY_DeviceContainer_Category, &type,
                                 reinterpret_cast<PBYTE>(categories), &bytes, 0) != CR_SUCCESS
        || type != DEVPROP_TYPE_STRING_LIST) {
        return false;
    }

    bool mouse = false;
    for (const wchar_t* category = categories; *category; category += std::wcslen(category) + 1) {
        if (sameName(category, L"Input.Keyboard")) return false;
        if (sameName(category, L"Input.Mouse")) mouse = true;
    }
    return mouse;
}

std::optional<BluetoothKeyboard> describeBluetoothKeyboard(const wchar_t* path) {
    wchar_t instance[MAX_DEVICE_ID_LEN]{};
    ULONG bytes = sizeof(instance);
    DEVPROPTYPE type = DEVPROP_TYPE_EMPTY;
    if (CM_Get_Device_Interface_PropertyW(path, &DEVPKEY_Device_InstanceId, &type,
                                         reinterpret_cast<PBYTE>(instance), &bytes, 0) != CR_SUCCESS
        || type != DEVPROP_TYPE_STRING) {
        return {};
    }

    DEVINST node{};
    if (CM_Locate_DevNodeW(&node, instance, CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) return {};
    do {
        if (CM_Get_Device_IDW(node, instance, MAX_DEVICE_ID_LEN, 0) != CR_SUCCESS) return {};
        // The peer ID identifies the original Bluetooth slot, including all its HID interfaces.
        if (startsWith(instance, L"BTHLE\\DEV_") || startsWith(instance, L"BTHENUM\\DEV_")) {
            if (isMouseOnly(node)) return {};
            wchar_t name[256]{};
            bytes = sizeof(name);
            if (CM_Get_DevNode_PropertyW(node, &DEVPKEY_Device_FriendlyName, &type,
                                         reinterpret_cast<PBYTE>(name), &bytes, 0) != CR_SUCCESS
                || type != DEVPROP_TYPE_STRING) {
                name[0] = L'\0';
            }
            return BluetoothKeyboard{instance, name};
        }
    } while (CM_Get_Parent(&node, node, 0) == CR_SUCCESS);
    return {};
}

std::vector<wchar_t> currentKeyboardInterfaces() {
    GUID keyboardClass = GUID_DEVINTERFACE_KEYBOARD;
    for (int attempt = 0; attempt < 3; ++attempt) {
        ULONG size = 0;
        if (CM_Get_Device_Interface_List_SizeW(&size, &keyboardClass, nullptr,
                                              CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS) break;
        std::vector<wchar_t> paths(size);
        const auto result = CM_Get_Device_Interface_ListW(&keyboardClass, nullptr, paths.data(), size,
                                                         CM_GET_DEVICE_INTERFACE_LIST_PRESENT);
        if (result == CR_SUCCESS) return paths;
        if (result != CR_BUFFER_SMALL) break;
    }
    return {};
}

wchar_t defaultSlotKey(std::wstring_view name) {
    if (name.empty() || name.back() < L'1' || name.back() > L'3') return L'\0';
    const auto model = name.substr(0, name.size() - 1);
    // Q101 uses these slot numbers. The MQ80 manual documents the same default keys.
    if (sameName(model, L"IQUNIX Q101 BT") || sameName(model, L"IQUNIX MQ80 BT")
        || sameName(model, L"IQUNIX MQ80 KB BT")) {
        return name.back();
    }
    return L'\0';
}

std::wstring_view q101UnitId(const BluetoothKeyboard& keyboard) {
    constexpr std::wstring_view model = L"IQUNIX Q101 BT";
    constexpr std::wstring_view blePeer = L"BTHLE\\DEV_";
    if (keyboard.name.size() != model.size() + 1 || !startsWith(keyboard.name, model)
        || !defaultSlotKey(keyboard.name) || !startsWith(keyboard.instanceId, blePeer)) {
        return {};
    }

    const std::wstring_view peer(keyboard.instanceId);
    const auto end = peer.find(L'\\', blePeer.size());
    const auto address = peer.substr(blePeer.size(), end == peer.npos ? peer.npos : end - blePeer.size());
    // Match Q101 slots with the shared unit suffix and a D-prefixed BLE
    // address that encodes the slot digit, as observed on the BT1/BT2 pair.
    if (address.size() != 12 || (address[0] != L'D' && address[0] != L'd')
        || address[1] != keyboard.name.back() || !std::ranges::all_of(address, [](wchar_t value) {
            return (value >= L'0' && value <= L'9') || (value >= L'a' && value <= L'f')
                || (value >= L'A' && value <= L'F');
        })) {
        return {};
    }
    return address.substr(4);
}

bool sameKeyboard(const BluetoothKeyboard& left, const BluetoothKeyboard& right) {
    if (sameName(left.instanceId, right.instanceId)) return true;
    const auto unitId = q101UnitId(left);
    return !unitId.empty() && sameName(unitId, q101UnitId(right));
}
}

void BluetoothKeyboards::attach(HWND window) {
    DEV_BROADCAST_DEVICEINTERFACE_W filter{};
    filter.dbcc_size = sizeof(filter);
    filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    filter.dbcc_classguid = GUID_DEVINTERFACE_KEYBOARD;
    notification_ = RegisterDeviceNotificationW(window, &filter, DEVICE_NOTIFY_WINDOW_HANDLE);
    if (!notification_) return;

    refreshConnectedInterfaces();
}

bool BluetoothKeyboards::refreshConnectedInterfaces() {
    const auto paths = currentKeyboardInterfaces();
    if (paths.empty()) return false;
    bool changed = false;
    for (const wchar_t* p = paths.data(); *p; p += std::wcslen(p) + 1) {
        if (auto keyboard = describeBluetoothKeyboard(p)) {
            changed |= connected(p, std::move(*keyboard));
        }
    }
    return changed;
}

void BluetoothKeyboards::detach() {
    if (notification_) {
        UnregisterDeviceNotification(notification_);
        notification_ = nullptr;
    }
    interfaces_.clear();
    setLockedSession(0);
}

bool BluetoothKeyboards::deviceChanged(WPARAM event, LPARAM data, std::uint32_t lockedSession) {
    if (!notification_ || !data || (event != DBT_DEVICEARRIVAL && event != DBT_DEVICEREMOVECOMPLETE)) {
        return false;
    }
    const auto* change = reinterpret_cast<const DEV_BROADCAST_DEVICEINTERFACE_W*>(data);
    constexpr auto nameOffset = offsetof(DEV_BROADCAST_DEVICEINTERFACE_W, dbcc_name);
    if (change->dbcc_size < nameOffset + sizeof(wchar_t)
        || change->dbcc_devicetype != DBT_DEVTYP_DEVICEINTERFACE
        || change->dbcc_classguid != GUID_DEVINTERFACE_KEYBOARD) {
        return false;
    }
    const auto nameLength = (change->dbcc_size - nameOffset) / sizeof(wchar_t);
    if (!std::wmemchr(change->dbcc_name, L'\0', nameLength)) return false;

    setLockedSession(lockedSession);
    if (event == DBT_DEVICEREMOVECOMPLETE) return disconnected(change->dbcc_name);
    if (auto keyboard = describeBluetoothKeyboard(change->dbcc_name)) {
        return connected(change->dbcc_name, std::move(*keyboard));
    }
    return false;
}

void BluetoothKeyboards::setLockedSession(std::uint32_t session) {
    if (session == lockedSession_) return;
    lockedSession_ = session;
    missing_.clear();
}

bool BluetoothKeyboards::connected(std::wstring path, BluetoothKeyboard keyboard) {
    const bool recovered = std::erase_if(missing_, [&](const auto& missing) {
        return sameKeyboard(missing.keyboard, keyboard);
    }) != 0;
    const auto existing = std::ranges::find_if(interfaces_, [&](const auto& input) {
        return sameName(input.path, path);
    });
    if (existing == interfaces_.end()) {
        interfaces_.push_back({std::move(path), std::move(keyboard)});
    } else {
        existing->keyboard = std::move(keyboard);
    }
    return recovered;
}

bool BluetoothKeyboards::disconnected(std::wstring_view path, Clock::time_point now) {
    const auto existing = std::ranges::find_if(interfaces_, [&](const auto& input) {
        return sameName(input.path, path);
    });
    if (existing == interfaces_.end()) return false;
    auto keyboard = std::move(existing->keyboard);
    interfaces_.erase(existing);
    if (lockedSession_ == 0 || std::ranges::any_of(interfaces_, [&](const auto& input) {
            return sameKeyboard(input.keyboard, keyboard);
        })) {
        return false;
    }
    missing_.push_back({std::move(keyboard), now + noticeDelay});
    return true;
}

std::optional<BluetoothKeyboards::Clock::time_point> BluetoothKeyboards::nextNoticeDeadline() const {
    std::optional<Clock::time_point> deadline;
    for (const auto& missing : missing_) {
        if (!missing.shown && (!deadline || missing.deadline < *deadline)) deadline = missing.deadline;
    }
    return deadline;
}

bool BluetoothKeyboards::advanceNotices(Clock::time_point now) {
    const auto deadline = nextNoticeDeadline();
    if (!deadline || now < *deadline) return false;
    // A slot can reappear before its arrival message reaches the window.
    bool changed = notification_ && refreshConnectedInterfaces();
    for (auto& missing : missing_) {
        if (!missing.shown && now >= missing.deadline) {
            missing.shown = true;
            changed = true;
        }
    }
    return changed;
}

bool BluetoothKeyboards::hasNotice() const {
    return std::ranges::any_of(missing_, &Disconnection::shown);
}

BluetoothKeyboardNotice BluetoothKeyboards::notice() const {
    const auto first = std::ranges::find_if(missing_, &Disconnection::shown);
    if (first == missing_.end()) return {};
    const auto& keyboard = first->keyboard;
    std::wstring title = keyboard.name.empty() ? L"Bluetooth keyboard" : keyboard.name;
    title += L" disconnected";
    const auto shown = std::ranges::count_if(missing_, &Disconnection::shown);
    if (shown > 1) {
        title += L" (+" + std::to_wstring(shown - 1) + L" more)";
    }

    if (const wchar_t key = defaultSlotKey(keyboard.name)) {
        return {std::move(title), std::wstring(L"Tap Fn + ") + key + L" to reconnect"};
    }
    return {std::move(title), L"Switch the keyboard back to this PC"};
}
}
