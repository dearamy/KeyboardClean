#include "cursor_lock.hpp"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace clean {
namespace {
struct WatchState {
    RECT original;
    RECT pinned;
    volatile LONG armed;
};

void restoreIfPinned(const RECT& pin, const RECT& original) {
    RECT current{};
    if (GetClipCursor(&current) && EqualRect(&current, &pin)) ClipCursor(&original);
}

HANDLE launchWatcher(HANDLE owner, HANDLE released, HANDLE ready, HANDLE mapping) {
    wchar_t path[32768]{};
    const auto length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    if (!length || length >= std::size(path)) return nullptr;

    std::wostringstream command;
    command << L'"' << path << L"\" --cursor-watch " << reinterpret_cast<std::uintptr_t>(owner)
            << L' ' << reinterpret_cast<std::uintptr_t>(released)
            << L' ' << reinterpret_cast<std::uintptr_t>(ready)
            << L' ' << reinterpret_cast<std::uintptr_t>(mapping);
    auto line = command.str();

    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    if (!bytes) return nullptr;
    std::vector<std::byte> attributes(bytes);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributes.data());
    if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &bytes)) return nullptr;

    HANDLE inherited[] = {owner, released, ready, mapping};
    PROCESS_INFORMATION child{};
    const bool created = UpdateProcThreadAttribute(startup.lpAttributeList, 0,
        PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited, sizeof(inherited), nullptr, nullptr)
        && CreateProcessW(path, line.data(), nullptr, nullptr, TRUE,
                          CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                          &startup.StartupInfo, &child);
    DeleteProcThreadAttributeList(startup.lpAttributeList);
    if (!created) return nullptr;
    CloseHandle(child.hThread);
    return child.hProcess;
}
}

struct CursorLock::Watch {
    HANDLE owner = nullptr;
    HANDLE released = nullptr;
    HANDLE ready = nullptr;
    HANDLE mapping = nullptr;
    WatchState* state = nullptr;
    std::atomic<HANDLE> process{nullptr};
    std::atomic<bool> failed{false};

    ~Watch() {
        if (state) UnmapViewOfFile(state);
        for (HANDLE handle : {process.load(), mapping, ready, released, owner}) {
            if (handle) CloseHandle(handle);
        }
    }
};

void CursorLock::prepare() {
    if (watch_) return;
    try {
        auto watch = std::make_shared<Watch>();
        const auto owner = GetCurrentProcess();
        if (!DuplicateHandle(owner, owner, owner, &watch->owner, SYNCHRONIZE, TRUE, 0)) return;
        SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
        watch->released = CreateEventW(&security, TRUE, FALSE, nullptr);
        watch->ready = CreateEventW(&security, TRUE, FALSE, nullptr);
        watch->mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, &security, PAGE_READWRITE,
                                            0, sizeof(WatchState), nullptr);
        if (!watch->released || !watch->ready || !watch->mapping) return;
        watch->state = static_cast<WatchState*>(MapViewOfFile(watch->mapping, FILE_MAP_WRITE, 0, 0, sizeof(WatchState)));
        if (!watch->state) return;
        *watch->state = {};

        // A slow CreateProcess must not block input polling or cancellation.
        // The shared handles stay alive even if the session cancels during startup.
        std::thread([watch] {
            try {
                if (WaitForSingleObject(watch->released, 0) != WAIT_TIMEOUT) return;
                const auto process = launchWatcher(watch->owner, watch->released, watch->ready, watch->mapping);
                if (process) watch->process.store(process);
                else watch->failed.store(true);
            } catch (...) {
                watch->failed.store(true);
            }
        }).detach();
        watch_ = std::move(watch);
    } catch (...) {
        // The worker reports a failed preparation and leaves input available.
    }
}

CursorLock::Preparation CursorLock::preparation() const {
    if (!watch_ || watch_->failed.load()) return Preparation::failed;
    const auto process = watch_->process.load();
    if (!process) return Preparation::pending;
    if (WaitForSingleObject(process, 0) != WAIT_TIMEOUT) return Preparation::failed;
    switch (WaitForSingleObject(watch_->ready, 0)) {
    case WAIT_OBJECT_0: return Preparation::ready;
    case WAIT_TIMEOUT: return Preparation::pending;
    default: return Preparation::failed;
    }
}

bool CursorLock::acquire(std::optional<std::chrono::steady_clock::time_point> deadline) {
    if (preparation() != Preparation::ready) return false;
    POINT point{};
    if (!GetCursorPos(&point) || !GetClipCursor(&original_)) return false;
    if (deadline && std::chrono::steady_clock::now() >= *deadline) return false;
    pinned_ = {point.x, point.y, point.x + 1, point.y + 1};
    watch_->state->original = original_;
    watch_->state->pinned = pinned_;
    InterlockedExchange(&watch_->state->armed, 1);
    active_ = ClipCursor(&pinned_) != FALSE;
    if (!active_) InterlockedExchange(&watch_->state->armed, 0);
    return active_;
}

void CursorLock::release() {
    if (active_) restoreIfPinned(pinned_, original_);
    active_ = false;
    if (watch_) {
        InterlockedExchange(&watch_->state->armed, 0);
        SetEvent(watch_->released);
        watch_.reset();
    }
}

int CursorLock::watch(const wchar_t* arguments) {
    std::wistringstream input(arguments);
    std::uintptr_t owner = 0, released = 0, ready = 0, mapping = 0;
    if (!(input >> owner >> released >> ready >> mapping) || !owner || !released || !ready || !mapping) return 2;
    auto* state = static_cast<WatchState*>(
        MapViewOfFile(reinterpret_cast<HANDLE>(mapping), FILE_MAP_WRITE, 0, 0, sizeof(WatchState)));
    if (!state) return 2;
    if (!SetEvent(reinterpret_cast<HANDLE>(ready))) {
        UnmapViewOfFile(state);
        return 2;
    }
    const HANDLE handles[] = {reinterpret_cast<HANDLE>(released), reinterpret_cast<HANDLE>(owner)};
    const auto result = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
    if (result == WAIT_OBJECT_0 + 1 && InterlockedCompareExchange(&state->armed, 0, 0)) {
        restoreIfPinned(state->pinned, state->original);
    }
    UnmapViewOfFile(state);
    return result == WAIT_FAILED ? 2 : 0;
}
}
