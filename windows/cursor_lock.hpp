#pragma once
#include <windows.h>
#include <chrono>
#include <memory>
#include <optional>

namespace clean {
class CursorLock {
public:
    enum class Preparation { pending, ready, failed };

    CursorLock() = default;
    CursorLock(const CursorLock&) = delete;
    CursorLock& operator=(const CursorLock&) = delete;
    ~CursorLock() { release(); }

    void prepare();
    [[nodiscard]] Preparation preparation() const;
    bool acquire(std::optional<std::chrono::steady_clock::time_point> deadline = std::nullopt);
    void release();
    static int watch(const wchar_t* arguments);
private:
    struct Watch;
    std::shared_ptr<Watch> watch_;
    RECT original_{};
    RECT pinned_{};
    bool active_ = false;
};
}
