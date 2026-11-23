#pragma once
#include <bitset>
#include <chrono>
#include <optional>
#include <string_view>

namespace clean {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

enum class Mode { keyboard, both };
enum class Phase { ready, preparing, locked, draining };
enum class End { timeout, shortcut };
enum class Issue { none, releaseInput, shortcutUnavailable, desktopUnavailable, keyboardHook, mouseHook, cursor, sessionChanged, powerChanged, displayChanged, timedOut, shortcutUnlock, cancelled, applicationExit };

inline constexpr unsigned shortcutKey = 0x4b; // K
inline constexpr unsigned leftShift = 0xa0, rightShift = 0xa1;
inline constexpr unsigned leftControl = 0xa2, rightControl = 0xa3;
inline constexpr unsigned leftAlt = 0xa4, rightAlt = 0xa5;
inline constexpr auto holdTime = 2s;
inline constexpr auto timeLimit(Mode mode) { return mode == Mode::both ? 60s : 600s; }
inline constexpr std::wstring_view modeName(Mode mode) {
    return mode == Mode::both ? L"Keyboard, Trackpad & Mouse" : L"Keyboard Only";
}

class Timeline {
public:
    Timeline(Mode mode, Clock::time_point now) : deadline_(now + timeLimit(mode)) {}
    void key(unsigned vk, bool down, Clock::time_point now) {
        if (vk >= keys_.size()) return;
        if (auto reason = ended(now)) finished_ = reason;
        const bool wasDown = keys_[vk];
        keys_.set(vk, down);
        if (vk == shortcutKey && down && !wasDown && chord() && keys_.count() == 4) {
            heldSince_ = now;
        } else if (!chord() || (down && !wasDown)) {
            heldSince_.reset();
        }
    }
    [[nodiscard]] std::optional<End> ended(Clock::time_point now) const {
        if (finished_) return finished_;
        if (now >= deadline_) return End::timeout;
        if (heldSince_ && now - *heldSince_ >= holdTime) return End::shortcut;
        return {};
    }
    [[nodiscard]] int seconds(Clock::time_point now) const {
        return now >= deadline_ ? 0 : static_cast<int>(std::chrono::ceil<std::chrono::seconds>(deadline_ - now).count());
    }
    [[nodiscard]] int progress(Clock::time_point now) const {
        if (!heldSince_) return 0;
        const auto percent = std::chrono::duration_cast<std::chrono::milliseconds>(now - *heldSince_).count() / 20;
        return static_cast<int>(percent < 100 ? percent : 100);
    }
    [[nodiscard]] const std::bitset<256>& pressed() const { return keys_; }
private:
    [[nodiscard]] bool chord() const {
        return keys_[shortcutKey] && (keys_[leftControl] || keys_[rightControl])
            && (keys_[leftAlt] || keys_[rightAlt]) && (keys_[leftShift] || keys_[rightShift]);
    }
    Clock::time_point deadline_;
    std::bitset<256> keys_;
    std::optional<Clock::time_point> heldSince_;
    std::optional<End> finished_;
};

template<class Platform>
Issue acquire(Mode mode, Platform& input) {
    if (!input.installKeyboard()) return Issue::keyboardHook;
    if (mode == Mode::keyboard) return Issue::none;
    if (!input.installMouse()) {
        input.releaseAll();
        return Issue::mouseHook;
    }
    if (!input.pinCursor()) {
        input.releaseAll();
        return Issue::cursor;
    }
    return Issue::none;
}
}
