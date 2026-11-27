#include "cursor_lock.hpp"
#include <cstdint>
#include <sstream>
#include <string>

namespace clean {
namespace {
void restoreIfPinned(const RECT& pin, const RECT& original) {
    RECT current{};
    if (GetClipCursor(&current) && EqualRect(&current, &pin)) ClipCursor(&original);
}
}

bool CursorLock::acquire(std::optional<std::chrono::steady_clock::time_point> deadline) {
    if (deadline && std::chrono::steady_clock::now() >= *deadline) return false;
    POINT point{};
    if (!GetCursorPos(&point) || !GetClipCursor(&original_)) return false;
    pinned_ = {point.x, point.y, point.x + 1, point.y + 1};
    HANDLE owner = nullptr;
    auto process = GetCurrentProcess();
    if (!DuplicateHandle(process, process, process, &owner, SYNCHRONIZE, TRUE, 0)) return false;
    SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
    released_ = CreateEventW(&security, TRUE, FALSE, nullptr);
    wchar_t path[32768]{};
    const auto length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    if (!released_ || !length || length >= std::size(path)) {
        CloseHandle(owner);
        release();
        return false;
    }
    std::wostringstream command;
    command << L'"' << path << L"\" --cursor-watch " << reinterpret_cast<std::uintptr_t>(owner)
            << L' ' << reinterpret_cast<std::uintptr_t>(released_)
            << L' ' << original_.left << L' ' << original_.top << L' ' << original_.right << L' ' << original_.bottom
            << L' ' << pinned_.left << L' ' << pinned_.top;
    auto line = command.str();
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION child{};
    const bool created = CreateProcessW(path, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                                        nullptr, nullptr, &startup, &child) != FALSE;
    CloseHandle(owner);
    if (!created) {
        release();
        return false;
    }
    CloseHandle(child.hThread);
    watcher_ = child.hProcess;
    if (deadline && std::chrono::steady_clock::now() >= *deadline) {
        // Deadline crossed during watcher launch: exit cleanly without calling ClipCursor!
        release();
        return false;
    }
    active_ = ClipCursor(&pinned_) != FALSE;
    if (!active_) release();
    return active_;
}

void CursorLock::release() {
    if (active_) restoreIfPinned(pinned_, original_);
    active_ = false;
    if (released_) {
        SetEvent(released_);
        CloseHandle(released_);
        released_ = nullptr;
    }
    if (watcher_) {
        CloseHandle(watcher_);
        watcher_ = nullptr;
    }
}

int CursorLock::watch(const wchar_t* arguments) {
    std::wistringstream input(arguments);
    std::uintptr_t owner = 0, released = 0;
    RECT original{}, pin{};
    if (!(input >> owner >> released >> original.left >> original.top >> original.right >> original.bottom
                >> pin.left >> pin.top) || !owner || !released) return 2;
    pin.right = pin.left + 1;
    pin.bottom = pin.top + 1;
    const HANDLE handles[] = {reinterpret_cast<HANDLE>(released), reinterpret_cast<HANDLE>(owner)};
    const auto result = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
    if (result == WAIT_OBJECT_0 + 1) restoreIfPinned(pin, original);
    for (auto handle : handles) CloseHandle(handle);
    return result == WAIT_FAILED ? 2 : 0;
}
}
