#pragma once
#include "session.hpp"
#include <windows.h>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace clean {
inline constexpr UINT diagnosticsChangedMessage = WM_APP + 3;

[[nodiscard]] std::string formatSessionEndJson(std::wstring_view sessionId,
                                               ULONGLONG elapsedMs,
                                               std::optional<std::int64_t> relativeToLockMs,
                                               Issue issue,
                                               RenderFailureStage failureStage,
                                               bool incomplete);

struct InputCounts {
    unsigned keyboard = 0;
    unsigned media = 0;
    unsigned system = 0;
    unsigned pointer = 0;
};

class Diagnostics {
public:
    Diagnostics();
    ~Diagnostics();
    bool launch(HWND window);
    void shutdown();
    void transition(Phase phase, LockTargets targets, Issue issue,
                    RenderFailureStage failureStage = RenderFailureStage::none) noexcept;
    void counted(ULONGLONG from, ULONGLONG until, InputCounts counts) noexcept;
    void rawInput(HRAWINPUT input) noexcept;
    bool incomplete() const;
    std::wstring latestLog() const;

private:
    static void CALLBACK windowEvent(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);
    void observe(DWORD event, HWND window, DWORD eventTime) noexcept;

    struct State;
    std::unique_ptr<State> state_;
    HWINEVENTHOOK foreground_ = nullptr;
    HWINEVENTHOOK shown_ = nullptr;
};
}
