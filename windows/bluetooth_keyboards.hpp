#pragma once

#include <windows.h>
#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace clean {
struct BluetoothKeyboard {
    std::wstring instanceId;
    std::wstring name;
};

struct BluetoothKeyboardNotice {
    std::wstring title;
    std::wstring reconnect;
};

class BluetoothKeyboards {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr auto noticeDelay = std::chrono::milliseconds{500};

    BluetoothKeyboards() = default;
    ~BluetoothKeyboards() { detach(); }
    BluetoothKeyboards(const BluetoothKeyboards&) = delete;
    BluetoothKeyboards& operator=(const BluetoothKeyboards&) = delete;

    void attach(HWND window);
    void detach();
    bool deviceChanged(WPARAM event, LPARAM data, std::uint32_t lockedSession);
    void setLockedSession(std::uint32_t session);

    bool connected(std::wstring path, BluetoothKeyboard keyboard);
    bool disconnected(std::wstring_view path, Clock::time_point now = Clock::now());
    bool advanceNotices(Clock::time_point now);
    [[nodiscard]] std::optional<Clock::time_point> nextNoticeDeadline() const;
    [[nodiscard]] bool hasNotice() const;
    [[nodiscard]] BluetoothKeyboardNotice notice() const;

private:
    struct Interface {
        std::wstring path;
        BluetoothKeyboard keyboard;
    };
    struct Disconnection {
        BluetoothKeyboard keyboard;
        Clock::time_point deadline;
        bool shown = false;
    };
    bool refreshConnectedInterfaces();

    HDEVNOTIFY notification_ = nullptr;
    std::uint32_t lockedSession_ = 0;
    std::vector<Interface> interfaces_;
    std::vector<Disconnection> missing_;
};
}
