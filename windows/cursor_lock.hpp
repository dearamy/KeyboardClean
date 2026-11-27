#pragma once
#include <windows.h>
#include <chrono>
#include <optional>

namespace clean {
class CursorLock {
public:
    ~CursorLock() { release(); }
    bool acquire(std::optional<std::chrono::steady_clock::time_point> deadline = std::nullopt);
    void release();
    static int watch(const wchar_t* arguments);
private:
    RECT original_{};
    RECT pinned_{};
    HANDLE watcher_ = nullptr;
    HANDLE released_ = nullptr;
    bool active_ = false;
};
}
