#pragma once
#include "glass_theme.hpp"
#include <windows.h>
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace clean {

inline constexpr int kMinimumWindowExtentPx = 1;
inline constexpr int kMinimumValidDpi = 1;
inline constexpr int kVirtualDesktopComRetryCount = 2;
inline constexpr int kVirtualDesktopProbeOriginPx = -32000;
inline constexpr int kVirtualDesktopProbeExtentPx = 1;
inline constexpr int kVirtualDesktopProbeFirstPassAttempts = 2;
inline constexpr int kVirtualDesktopProbeFallbackAttempts = 8;
inline constexpr DWORD kVirtualDesktopProbePollDelayMs = 5;
inline constexpr DWORD kVirtualDesktopUncloakRetryDelayMs = 5;

inline constexpr std::size_t kBareGuidLength = 36;
inline constexpr std::size_t kBracedGuidLength = 38;
inline constexpr std::size_t kGuidData4Size = 8;
inline constexpr std::size_t kGuidDashOffset0 = 8;
inline constexpr std::size_t kGuidDashOffset1 = 13;
inline constexpr std::size_t kGuidDashOffset2 = 18;
inline constexpr std::size_t kGuidDashOffset3 = 23;
inline constexpr std::size_t kGuidData1Offset = 0;
inline constexpr std::size_t kGuidData1Digits = 8;
inline constexpr std::size_t kGuidData2Offset = 9;
inline constexpr std::size_t kGuidData2Digits = 4;
inline constexpr std::size_t kGuidData3Offset = 14;
inline constexpr std::size_t kGuidData3Digits = 4;
inline constexpr std::size_t kGuidData4HighOffset = 19;
inline constexpr std::size_t kGuidData4LowOffset = 24;
inline constexpr std::size_t kGuidData4HighByteCount = 2;
inline constexpr std::size_t kGuidByteHexDigits = 2;
inline constexpr int kHexAlphaValueBase = 10;
inline constexpr unsigned int kBitsPerHexNibble = 4;

enum class VirtualDesktopMoveSource {
    alreadyOnCurrent,
    registryGuid,
    ownWindowGuid,
    probeWindowGuid,
    failed
};

[[nodiscard]] constexpr bool guidsEqual(const GUID& a, const GUID& b) noexcept {
    if (a.Data1 != b.Data1 || a.Data2 != b.Data2 || a.Data3 != b.Data3) {
        return false;
    }
    for (std::size_t i = 0; i < kGuidData4Size; ++i) {
        if (a.Data4[i] != b.Data4[i]) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] constexpr bool isNullGuid(const GUID& guid) noexcept {
    constexpr GUID kZeroGuid{};
    return guidsEqual(guid, kZeroGuid);
}

[[nodiscard]] constexpr int parseHexNibble(wchar_t ch) noexcept {
    if (ch >= L'0' && ch <= L'9') return static_cast<int>(ch - L'0');
    if (ch >= L'a' && ch <= L'f') return static_cast<int>(ch - L'a') + kHexAlphaValueBase;
    if (ch >= L'A' && ch <= L'F') return static_cast<int>(ch - L'A') + kHexAlphaValueBase;
    return -1;
}

template<typename UInt>
[[nodiscard]] constexpr bool parseHexField(std::wstring_view text, std::size_t offset,
                                           std::size_t digits, UInt& out) noexcept {
    if (offset + digits > text.size()) return false;
    UInt value = 0;
    for (std::size_t i = 0; i < digits; ++i) {
        const int nibble = parseHexNibble(text[offset + i]);
        if (nibble < 0) return false;
        value = static_cast<UInt>((value << kBitsPerHexNibble) | static_cast<UInt>(nibble));
    }
    out = value;
    return true;
}

[[nodiscard]] constexpr bool parseGuidString(std::wstring_view text, GUID& out) noexcept {
    if (text.size() == kBracedGuidLength) {
        if (text.front() != L'{' || text.back() != L'}') return false;
        text = text.substr(1, kBareGuidLength);
    } else if (text.size() != kBareGuidLength) {
        return false;
    }

    if (text[kGuidDashOffset0] != L'-'
        || text[kGuidDashOffset1] != L'-'
        || text[kGuidDashOffset2] != L'-'
        || text[kGuidDashOffset3] != L'-') {
        return false;
    }

    GUID parsed{};
    std::uint32_t data1 = 0;
    std::uint16_t data2 = 0;
    std::uint16_t data3 = 0;
    if (!parseHexField(text, kGuidData1Offset, kGuidData1Digits, data1)
        || !parseHexField(text, kGuidData2Offset, kGuidData2Digits, data2)
        || !parseHexField(text, kGuidData3Offset, kGuidData3Digits, data3)) {
        return false;
    }
    parsed.Data1 = static_cast<unsigned long>(data1);
    parsed.Data2 = static_cast<unsigned short>(data2);
    parsed.Data3 = static_cast<unsigned short>(data3);

    for (std::size_t i = 0; i < kGuidData4HighByteCount; ++i) {
        std::uint8_t byteVal = 0;
        if (!parseHexField(text, kGuidData4HighOffset + i * kGuidByteHexDigits, kGuidByteHexDigits, byteVal)) {
            return false;
        }
        parsed.Data4[i] = byteVal;
    }
    for (std::size_t i = kGuidData4HighByteCount; i < kGuidData4Size; ++i) {
        const std::size_t lowIndex = i - kGuidData4HighByteCount;
        std::uint8_t byteVal = 0;
        if (!parseHexField(text, kGuidData4LowOffset + lowIndex * kGuidByteHexDigits, kGuidByteHexDigits, byteVal)) {
            return false;
        }
        parsed.Data4[i] = byteVal;
    }

    out = parsed;
    return true;
}

[[nodiscard]] inline RECT computeMonitorTargetRect(const RECT& workArea, int dpi,
                                                   const RECT* currentOrSuggestedPx, bool center) {
    const int workWidth = std::max<int>(kMinimumWindowExtentPx, static_cast<int>(workArea.right - workArea.left));
    const int workHeight = std::max<int>(kMinimumWindowExtentPx, static_cast<int>(workArea.bottom - workArea.top));
    const DipSize dip = GlassLayout::windowSizeForWorkArea(workArea, dpi);
    const int targetWidth = std::min<int>(workWidth, std::max<int>(kMinimumWindowExtentPx, dipToPx(dip.width, dpi)));
    const int targetHeight = std::min<int>(workHeight, std::max<int>(kMinimumWindowExtentPx, dipToPx(dip.height, dpi)));

    int targetX = static_cast<int>(workArea.left) + (workWidth - targetWidth) / 2;
    int targetY = static_cast<int>(workArea.top) + (workHeight - targetHeight) / 2;
    if (!center && currentOrSuggestedPx != nullptr) {
        const int maxX = std::max<int>(static_cast<int>(workArea.left), static_cast<int>(workArea.right) - targetWidth);
        const int maxY = std::max<int>(static_cast<int>(workArea.top), static_cast<int>(workArea.bottom) - targetHeight);
        targetX = std::clamp<int>(static_cast<int>(currentOrSuggestedPx->left), static_cast<int>(workArea.left), maxX);
        targetY = std::clamp<int>(static_cast<int>(currentOrSuggestedPx->top), static_cast<int>(workArea.top), maxY);
    }
    return RECT{targetX, targetY, targetX + targetWidth, targetY + targetHeight};
}

[[nodiscard]] constexpr bool shouldRecomputeForPostMoveDpi(int previousDpi, int postMoveDpi) noexcept {
    return postMoveDpi >= kMinimumValidDpi && postMoveDpi != previousDpi;
}

[[nodiscard]] constexpr bool needsDesktopBackdropRetire(
    bool wasVisible,
    bool wasOnCurrentDesktop,
    bool wasCloaked,
    bool hasActiveDesktopId,
    const GUID& lastPresentedDesktopId,
    const GUID& activeDesktopId) noexcept {
    if (wasVisible && (!wasOnCurrentDesktop || wasCloaked)) {
        return true;
    }
    if (hasActiveDesktopId
        && !isNullGuid(lastPresentedDesktopId)
        && !isNullGuid(activeDesktopId)
        && !guidsEqual(lastPresentedDesktopId, activeDesktopId)) {
        return true;
    }
    return false;
}

}
