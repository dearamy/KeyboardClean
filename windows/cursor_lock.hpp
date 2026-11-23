#pragma once
#include <windows.h>

namespace clean {
class CursorLock {
public:
    ~CursorLock() { release(); }
    bool acquire();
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
