#pragma once
namespace clean {
inline constexpr wchar_t windowClass[] = L"KeyboardClean.Main";
enum ControlId { keyboardOnly = 100, keyboardAndPointer, startButton, statusText, timeText, trayOpen, trayStart, trayExit };
inline constexpr int openLog = 108;
}
