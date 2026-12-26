#include "app_ui.hpp"
#include "glass_renderer.hpp"
#include "liquid_glass_shader.hpp"
#include "liquid_glass_bytecode.hpp"
#include <windows.h>
#include <dwmapi.h>
#include <objbase.h>
#include <roapi.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace clean;

namespace {

constexpr wchar_t kWindowClassName[] = L"KeyboardCleanGdiRetirementTestWindow";
constexpr wchar_t kWindowTitle[] = L"KeyboardClean GDI Retirement Test";
constexpr wchar_t kWinRtTestWindowClassName[] = L"KeyboardCleanWinRtQuitTestWindow";
constexpr wchar_t kWinRtTestWindowTitle[] = L"KeyboardClean WinRT Quit Test";
constexpr wchar_t kWinRtBackdropTestWindowClassName[] = L"KeyboardCleanWinRtBackdropTestWindow";
constexpr wchar_t kWinRtBackdropTestWindowTitle[] = L"KeyboardClean WinRT Backdrop Test";
constexpr wchar_t kWinRtFaultTestWindowClassName[] = L"KeyboardCleanWinRtFaultTestWindow";
constexpr wchar_t kWinRtFaultTestWindowTitle[] = L"KeyboardClean WinRT Fault Test";
constexpr wchar_t kCalibBgWindowClassName[] = L"KeyboardCleanBlurCalibSplitBgWindow";
constexpr wchar_t kCalibBgWindowTitle[] = L"KeyboardClean Blur Calibration Split Backdrop";
constexpr wchar_t kCalibTargetWindowClassName[] = L"KeyboardCleanBlurCalibTargetWindow";
constexpr wchar_t kCalibTargetWindowTitle[] = L"KeyboardClean Blur Calibration Target";
constexpr int kWindowOriginX = 80;
constexpr int kWindowOriginY = 80;
constexpr int kWindowWidthPx = 320;
constexpr int kWindowHeightPx = 240;
constexpr int kResizeMicroWidthPx = 200;
constexpr int kResizeMicroHeightPx = 200;
constexpr int kWindowDpi = 96;
constexpr int kHighDpi = 144;
constexpr float kDpiBaseFloat = 96.0f;
constexpr int kPendingSuccessPolls = 2;
constexpr int kStalePendingPolls = 3;
constexpr int kNoPendingPolls = 0;
constexpr int kNeverResolvePendingPolls = -1;
constexpr UINT_PTR kIdleBackdropPollTimerId = 41;
constexpr UINT kIdleBackdropPollIntervalMs = 33;
constexpr ULONGLONG kIdlePendingTimeoutMs = 150;
constexpr ULONGLONG kIdlePostExpiryQuietMs = 150;
constexpr ULONGLONG kIdleLoopSafetyTimeoutMs = 1500;
constexpr int kMaxDwmOptOutRetryFailures = 3;
constexpr int kDwmOptOutPostCapFrames = 3;
constexpr int kPersistentMapFaultFrames = 3;
constexpr int kBrushBindFailuresForBlurOnlyStepDown = 2;
constexpr int kTotalBrushBindRetryBudget = 6;
constexpr DWORD kAppLaunchTimeoutMs = 4000;
constexpr UINT kAppQueryTimeoutMs = 500;
constexpr DWORD kAppStatePollMs = 15;
constexpr DWORD kAppIdleSettleMs = 60;
constexpr DWORD kAppIdleSpinCheckMs = 200;
constexpr DWORD kAppCloseTimeoutMs = 3000;
constexpr DWORD kAppTerminateWaitMs = 1000;
constexpr DWORD kAppExpectedExitCode = 0;
constexpr int kAppChildFailCountTransient = 1;
constexpr int kAppChildFailCountStepDown = 2;
constexpr wchar_t kAppExeFileName[] = L"KeyboardClean.exe";
constexpr wchar_t kAppSuffixTransientPrefix[] = L"putbrush1_";
constexpr wchar_t kAppSuffixStepDownPrefix[] = L"putbrush2_";
constexpr std::uint8_t kBlackChannelByte = 0u;
constexpr std::uint8_t kWhiteChannelByte = 255u;
constexpr std::uint32_t kMinInitialHostBackdropBindCount = 1;
constexpr DWORD kHostBackdropSettlePollMs = 10;
constexpr ULONGLONG kHostBackdropSettleTimeoutMs = 2000;
constexpr int kParityFrameWidthPx = 680;
constexpr int kParityFrameHeightPx = 588;
constexpr int kParityFrameWidth144Px = 1020;
constexpr int kParityFrameHeight144Px = 882;
constexpr int kGraphPatchSizePx = 128;
constexpr int kGraphPatchCenterPx = kGraphPatchSizePx / 2;
constexpr int kSplitEdgePatchWidthPx = 256;
constexpr int kSplitEdgePatchHeightPx = 128;
constexpr int kSplitEdgeSeamX = kSplitEdgePatchWidthPx / 2;
constexpr int kSplitEdgeBandTopY = 48;
constexpr int kSplitEdgeBandBottomY = 80;
constexpr int kSplitEdgeLeftPlateauBegin = 8;
constexpr int kSplitEdgeLeftPlateauEnd = 48;
constexpr int kSplitEdgeRightPlateauBegin = 208;
constexpr int kSplitEdgeRightPlateauEnd = 248;
constexpr int kWarpSplitLeftPlateauBeginDip = 80;
constexpr int kWarpSplitLeftPlateauEndDip = 180;
constexpr int kWarpSplitRightPlateauBeginDip = 500;
constexpr int kWarpSplitRightPlateauEndDip = 600;
constexpr int kWarpSplitBandHalfHeightDip = 16;
constexpr double kEdgeLowFraction = 0.10;
constexpr double kEdgeMidFraction = 0.50;
constexpr double kEdgeHighFraction = 0.90;
constexpr double kEdgeMinSpan = 1e-4;
constexpr double kEdgeInterpEpsilon = 1e-9;
constexpr double kWinRtMinSpreadDip = 16.0;
constexpr double kWinRtMaxSpreadDip = 34.0;
constexpr double kMaxWinRtDpiSpreadDeltaDip = 1.5;
constexpr double kMaxWarpDpiSpreadDeltaDip = 2.5;
constexpr double kMaxWinRtVsCaptureSpreadDeltaDip = 3.5;
constexpr int kCalibBgWidthPx = 1120;
constexpr int kCalibBgHeightPx = 960;
constexpr int kCalibPlateauNearDip = 120;
constexpr int kCalibPlateauFarDip = 180;
constexpr float kCalibBandCtaPadDip = 26.0f;
constexpr float kCalibBandFooterPadDip = 22.0f;
constexpr float kCalibMinBandHeightDip = 12.0f;
constexpr DWORD kCalibBgSettleSleepMs = 120;
constexpr DWORD kCalibModeSettleSleepMs = 80;
constexpr ULONGLONG kCalibCaptureWaitTimeoutMs = 1500;
constexpr DWORD kCalibCapturePollMs = 40;
constexpr UINT kCalibBackdropReadyMsg = WM_APP + 77;
constexpr std::string_view kCalibFlagArg = "--calibrate-blur";
constexpr double kCalibMaxLivePlateauDeltaRgb = 2.0;
constexpr double kCalibOwnGaussianSpreadDip = 26.15;
constexpr double kCalibWinRtLightUpperMarginPx = 8.0;
constexpr double kCalibWinRtDarkGammaStretch = 1.22;
constexpr double kCalibWinRtDarkUpperMarginPx = 8.0;
constexpr double kCalibCaptureMinSpreadDip = 22.0;
constexpr double kCalibCaptureMaxSpreadDip = 36.0;
constexpr double kCalibMaxCaptureDpiDeltaDip = 1.5;
constexpr int kCalibReportDecimalPrecision = 2;
constexpr std::uint32_t kCalibHexDarkGray = 0x404040u;
constexpr std::uint32_t kCalibHexPureBlue = 0x0000FFu;
constexpr double kRec709LumaRDouble = 0.2126;
constexpr double kRec709LumaGDouble = 0.7152;
constexpr double kRec709LumaBDouble = 0.0722;
constexpr std::size_t kBgraBytesPerPixel = 4;
constexpr std::size_t kBgraBlueOffset = 0;
constexpr std::size_t kBgraGreenOffset = 1;
constexpr std::size_t kBgraRedOffset = 2;
constexpr std::size_t kBgraAlphaOffset = 3;
constexpr std::size_t kBgraRgbChannelCount = 3;
constexpr UINT kFullscreenTriangleVertices = 3u;
constexpr UINT kFullSampleMask = 0xFFFFFFFFu;
constexpr std::size_t kConstantBufferAlignMask = 15u;
constexpr float kChannelMaxFloat = 255.0f;
constexpr float kDefaultDpiScale = 1.0f;
constexpr float kFullUvScale = 1.0f;
constexpr float kPixelCenterOffset = 0.5f;
constexpr float kParitySlabInteriorInsetDip = 10.0f;
constexpr float kMaxParityChannelDelta = 2.0f / kChannelMaxFloat;
constexpr int kBlurScanStartX = 56;
constexpr int kBlurScanEndX = 72;
constexpr int kBlurFarLeftX = 4;
constexpr int kBlurFarRightX = kGraphPatchSizePx - 5;
constexpr int kMaxBlurAdjacentStepDelta = 12;
constexpr int kMinBlurRampSpan = 24;
constexpr int kMinBlurDistinctLevels = 8;
constexpr std::uint32_t kParityHexBlack = 0x000000u;
constexpr std::uint32_t kParityHexWhite = 0xFFFFFFu;
constexpr std::uint32_t kParityHexMidGray = 0x808080u;
constexpr std::uint32_t kParityHexRed = 0xFF0000u;
constexpr std::uint32_t kParityHexGreen = 0x00FF00u;
constexpr std::uint32_t kParityHexBlue = 0x0000FFu;
constexpr std::uint32_t kParityHexCyan = 0x00FFFFu;
constexpr std::uint32_t kParityHexMagenta = 0xFF00FFu;
constexpr std::uint32_t kParityHexYellow = 0xFFFF00u;
constexpr std::uint32_t kParityHexOrange = 0xFF8800u;
constexpr std::uint32_t kParityHexTeal = 0x0088AAu;
constexpr std::uint32_t kParityHexDeepSlate = 0x102030u;
constexpr std::uint32_t kParityHexWarmCream = 0xFFF4E0u;
constexpr std::uint32_t kParityHexCharcoal = 0x121212u;
constexpr std::array<std::uint32_t, 14> kProductionGraphParityHexes = {
    kParityHexBlack,
    kParityHexWhite,
    kParityHexMidGray,
    kParityHexRed,
    kParityHexGreen,
    kParityHexBlue,
    kParityHexCyan,
    kParityHexMagenta,
    kParityHexYellow,
    kParityHexOrange,
    kParityHexTeal,
    kParityHexDeepSlate,
    kParityHexWarmCream,
    kParityHexCharcoal
};
constexpr int kSampleX = 12;
constexpr int kSampleY = 12;
constexpr int kDisjointPatchExtentPx = 24;
constexpr COLORREF kOldMarkerColor = RGB(0xFF, 0x00, 0xFF);
constexpr BYTE kHiddenAlpha = 0;
constexpr BYTE kOpaqueAlpha = 255;
constexpr std::uint32_t kExpectedClearCount = 1;
constexpr int kTestQuitExitCode = 73;
constexpr UINT kGdiQuitTestPostedMessage = WM_APP + 1;
constexpr int kMaxPumpMessages = 64;
constexpr UINT kShowWindowFlags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW;
constexpr UINT kHideWindowFlags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_HIDEWINDOW;

void expect(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

class ScopedRuntimeInit {
public:
    ScopedRuntimeInit() {
        const HRESULT roHr = RoInitialize(RO_INIT_SINGLETHREADED);
        roInitialized_ = SUCCEEDED(roHr);
        expect(roInitialized_, "RoInitialize(RO_INIT_SINGLETHREADED) failed");

        const HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        coInitialized_ = SUCCEEDED(coHr);
        expect(coInitialized_, "CoInitializeEx(COINIT_APARTMENTTHREADED) failed");
    }

    ~ScopedRuntimeInit() {
        if (coInitialized_) {
            CoUninitialize();
        }
        if (roInitialized_) {
            RoUninitialize();
        }
    }

    ScopedRuntimeInit(const ScopedRuntimeInit&) = delete;
    ScopedRuntimeInit& operator=(const ScopedRuntimeInit&) = delete;

private:
    bool roInitialized_ = false;
    bool coInitialized_ = false;
};

class ScopedWindowClass {
public:
    ScopedWindowClass(HINSTANCE instance, WNDPROC proc, const wchar_t* className = kWindowClassName)
        : instance_(instance), className_(className) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = proc;
        wc.hInstance = instance_;
        wc.lpszClassName = className_;
        atom_ = RegisterClassExW(&wc);
        expect(atom_ != 0, "RegisterClassExW failed for renderer test window");
    }

    ~ScopedWindowClass() {
        if (atom_ != 0) {
            UnregisterClassW(className_, instance_);
        }
    }

    ScopedWindowClass(const ScopedWindowClass&) = delete;
    ScopedWindowClass& operator=(const ScopedWindowClass&) = delete;

private:
    HINSTANCE instance_ = nullptr;
    const wchar_t* className_ = nullptr;
    ATOM atom_ = 0;
};

class ScopedHwnd {
public:
    explicit ScopedHwnd(HWND hwnd) : hwnd_(hwnd) {
        expect(hwnd_ != nullptr, "CreateWindowExW failed for GDI retirement test window");
    }

    ~ScopedHwnd() {
        if (hwnd_ != nullptr) {
            DestroyWindow(hwnd_);
        }
    }

    ScopedHwnd(const ScopedHwnd&) = delete;
    ScopedHwnd& operator=(const ScopedHwnd&) = delete;

    [[nodiscard]] HWND get() const { return hwnd_; }

private:
    HWND hwnd_ = nullptr;
};

class ScopedWindowDc {
public:
    explicit ScopedWindowDc(HWND hwnd) : hwnd_(hwnd), dc_(GetDC(hwnd)) {
        expect(dc_ != nullptr, "GetDC failed for GDI retirement test window");
    }

    ~ScopedWindowDc() {
        if (dc_ != nullptr) {
            ReleaseDC(hwnd_, dc_);
        }
    }

    ScopedWindowDc(const ScopedWindowDc&) = delete;
    ScopedWindowDc& operator=(const ScopedWindowDc&) = delete;

    [[nodiscard]] HDC get() const { return dc_; }

private:
    HWND hwnd_ = nullptr;
    HDC dc_ = nullptr;
};

class ScopedBeginPaint {
public:
    explicit ScopedBeginPaint(HWND hwnd) : hwnd_(hwnd), dc_(BeginPaint(hwnd, &ps_)) {
        expect(dc_ != nullptr, "BeginPaint failed for disjoint update-region test");
    }

    ~ScopedBeginPaint() {
        if (dc_ != nullptr) {
            EndPaint(hwnd_, &ps_);
        }
    }

    ScopedBeginPaint(const ScopedBeginPaint&) = delete;
    ScopedBeginPaint& operator=(const ScopedBeginPaint&) = delete;

    [[nodiscard]] HDC dc() const { return dc_; }
    [[nodiscard]] const PAINTSTRUCT& paintStruct() const { return ps_; }

private:
    HWND hwnd_ = nullptr;
    PAINTSTRUCT ps_{};
    HDC dc_ = nullptr;
};

class ScopedBrush {
public:
    explicit ScopedBrush(COLORREF color) : brush_(CreateSolidBrush(color)) {
        expect(brush_ != nullptr, "CreateSolidBrush failed");
    }

    ~ScopedBrush() {
        if (brush_ != nullptr) {
            DeleteObject(brush_);
        }
    }

    ScopedBrush(const ScopedBrush&) = delete;
    ScopedBrush& operator=(const ScopedBrush&) = delete;

    [[nodiscard]] HBRUSH get() const { return brush_; }

private:
    HBRUSH brush_ = nullptr;
};

class ScopedRegion {
public:
    explicit ScopedRegion(HRGN rgn) : rgn_(rgn) {
        expect(rgn_ != nullptr, "CreateRectRgn failed for clipped GetDC test");
    }

    ~ScopedRegion() {
        if (rgn_ != nullptr) {
            DeleteObject(rgn_);
        }
    }

    ScopedRegion(const ScopedRegion&) = delete;
    ScopedRegion& operator=(const ScopedRegion&) = delete;

    [[nodiscard]] HRGN get() const { return rgn_; }

private:
    HRGN rgn_ = nullptr;
};

class ScopedTimerGuard {
public:
    ScopedTimerGuard(HWND hwnd, UINT_PTR id, bool& running) noexcept
        : hwnd_(hwnd), id_(id), running_(running) {}

    ~ScopedTimerGuard() {
        if (running_ && hwnd_ != nullptr) {
            KillTimer(hwnd_, id_);
            running_ = false;
        }
    }

    ScopedTimerGuard(const ScopedTimerGuard&) = delete;
    ScopedTimerGuard& operator=(const ScopedTimerGuard&) = delete;

private:
    HWND hwnd_ = nullptr;
    UINT_PTR id_ = 0;
    bool& running_;
};

[[nodiscard]] std::optional<std::size_t> findOpIndex(
    const std::vector<HostBackdropOp>& ops,
    HostBackdropOp target) noexcept {
    for (std::size_t i = 0; i < ops.size(); ++i) {
        if (ops[i] == target) {
            return i;
        }
    }
    return std::nullopt;
}

[[nodiscard]] std::optional<std::size_t> findLastOpIndex(
    const std::vector<HostBackdropOp>& ops,
    HostBackdropOp target) noexcept {
    for (std::size_t i = ops.size(); i > 0; --i) {
        if (ops[i - 1] == target) {
            return i - 1;
        }
    }
    return std::nullopt;
}

void expectPrePresentBindOrder(const std::vector<HostBackdropOp>& ops, const char* message) {
    const auto idxBind = findOpIndex(ops, HostBackdropOp::bindBrush);
    const auto idxGeom = findOpIndex(ops, HostBackdropOp::updateGeometry);
    const auto idxCommit = findOpIndex(ops, HostBackdropOp::commitPrePresent);
    const auto idxPresent = findOpIndex(ops, HostBackdropOp::present);
    expect(idxBind.has_value() && idxGeom.has_value() && idxCommit.has_value() && idxPresent.has_value()
           && *idxBind < *idxGeom && *idxGeom < *idxCommit && *idxCommit < *idxPresent,
           message);
}

void expectPostPresentBindOrder(const std::vector<HostBackdropOp>& ops, const char* message) {
    const auto idxPresent = findOpIndex(ops, HostBackdropOp::present);
    const auto idxFlush = findOpIndex(ops, HostBackdropOp::dwmFlush);
    const auto idxCommit = findOpIndex(ops, HostBackdropOp::commitPostPresent);
    expect(idxPresent.has_value() && idxFlush.has_value() && idxCommit.has_value()
           && *idxPresent < *idxFlush && *idxFlush < *idxCommit,
           message);
}

void expectPostPresentDwmOptOutOrder(const std::vector<HostBackdropOp>& ops, const char* message) {
    const auto idxPresent = findOpIndex(ops, HostBackdropOp::present);
    const auto idxFlush = findOpIndex(ops, HostBackdropOp::dwmFlush);
    const auto idxCommit = findOpIndex(ops, HostBackdropOp::commitPostPresent);
    const auto idxOptOut = findOpIndex(ops, HostBackdropOp::dwmOptOut);
    expect(idxPresent.has_value() && idxFlush.has_value() && idxCommit.has_value() && idxOptOut.has_value()
           && *idxPresent < *idxFlush && *idxFlush < *idxCommit && *idxCommit < *idxOptOut,
           message);
}

void expectPostPresentGeometryUpdateOrder(const std::vector<HostBackdropOp>& ops, const char* message) {
    const auto idxPresent = findOpIndex(ops, HostBackdropOp::present);
    const auto idxFlush = findOpIndex(ops, HostBackdropOp::dwmFlush);
    const auto idxGeom = findOpIndex(ops, HostBackdropOp::updateGeometry);
    const auto idxCommit = findOpIndex(ops, HostBackdropOp::commitPostPresent);
    expect(idxPresent.has_value() && idxFlush.has_value() && idxGeom.has_value() && idxCommit.has_value()
           && *idxPresent < *idxFlush && *idxFlush < *idxGeom && *idxGeom < *idxCommit,
           message);
}

struct EdgeSpreadMetrics {
    double x10 = 0.0;
    double x90 = 0.0;
    double spreadPx = 0.0;
    double leftVal = 0.0;
    double rightVal = 0.0;
};

[[nodiscard]] std::vector<double> extractHorizontalLumaProfile(
    const std::vector<std::uint8_t>& bgra,
    int width,
    int height,
    int yBegin,
    int yEnd) {
    expect(width > 0 && height > 0 && yBegin >= 0 && yEnd > yBegin && yEnd <= height,
           "Invalid vertical band for horizontal luma profile extraction");
    const std::size_t expectedBytes =
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * kBgraBytesPerPixel;
    expect(bgra.size() == expectedBytes,
           "BGRA buffer size mismatch in extractHorizontalLumaProfile");

    std::vector<double> profile(static_cast<std::size_t>(width), 0.0);
    const double rowCount = static_cast<double>(yEnd - yBegin);
    for (int y = yBegin; y < yEnd; ++y) {
        const std::size_t rowOff =
            static_cast<std::size_t>(y) * static_cast<std::size_t>(width) * kBgraBytesPerPixel;
        for (int x = 0; x < width; ++x) {
            const std::size_t pxOff = rowOff + static_cast<std::size_t>(x) * kBgraBytesPerPixel;
            const double b = static_cast<double>(bgra[pxOff + kBgraBlueOffset]);
            const double g = static_cast<double>(bgra[pxOff + kBgraGreenOffset]);
            const double r = static_cast<double>(bgra[pxOff + kBgraRedOffset]);
            profile[static_cast<std::size_t>(x)] +=
                kRec709LumaRDouble * r + kRec709LumaGDouble * g + kRec709LumaBDouble * b;
        }
    }
    for (double& v : profile) {
        v /= rowCount;
    }
    return profile;
}

[[nodiscard]] EdgeSpreadMetrics measureEdgeSpread10To90(
    const std::vector<double>& profile,
    int leftBegin,
    int leftEnd,
    int rightBegin,
    int rightEnd,
    const char* context) {
    const int n = static_cast<int>(profile.size());
    expect(n >= 4 && leftBegin >= 0 && leftEnd > leftBegin
           && rightBegin > leftEnd && rightEnd > rightBegin && rightEnd <= n,
           context);

    double leftSum = 0.0;
    for (int x = leftBegin; x < leftEnd; ++x) {
        leftSum += profile[static_cast<std::size_t>(x)];
    }
    double rightSum = 0.0;
    for (int x = rightBegin; x < rightEnd; ++x) {
        rightSum += profile[static_cast<std::size_t>(x)];
    }

    EdgeSpreadMetrics out{};
    out.leftVal = leftSum / static_cast<double>(leftEnd - leftBegin);
    out.rightVal = rightSum / static_cast<double>(rightEnd - rightBegin);
    const double span = out.rightVal - out.leftVal;
    expect(span > kEdgeMinSpan, context);

    const double t10 = out.leftVal + kEdgeLowFraction * span;
    const double t50 = out.leftVal + kEdgeMidFraction * span;
    const double t90 = out.leftVal + kEdgeHighFraction * span;

    const auto interpolateCrossing = [&](int x, double threshold) -> double {
        const double v0 = profile[static_cast<std::size_t>(x)];
        const double v1 = profile[static_cast<std::size_t>(x + 1)];
        const double denom = v1 - v0;
        const double frac = (std::fabs(denom) > kEdgeInterpEpsilon) ? ((threshold - v0) / denom) : 0.0;
        return static_cast<double>(x) + std::clamp(frac, 0.0, 1.0);
    };

    // Anchor at the 50% crossing inside [leftEnd, rightBegin), then walk outward so any
    // tiny micro-grain ripple in the far-field plateaus never corrupts x10 or x90.
    int midIdx = -1;
    for (int x = leftEnd; x < rightBegin; ++x) {
        if (profile[static_cast<std::size_t>(x)] >= t50) {
            midIdx = x;
            break;
        }
    }
    expect(midIdx >= leftEnd, context);

    std::optional<double> foundX10;
    const int x10Start = std::max(leftBegin, midIdx - 1);
    for (int x = x10Start; x >= leftBegin; --x) {
        const double v0 = profile[static_cast<std::size_t>(x)];
        const double v1 = profile[static_cast<std::size_t>(x + 1)];
        if (v0 <= t10 && v1 >= t10) {
            foundX10 = interpolateCrossing(x, t10);
            break;
        }
    }
    if (!foundX10.has_value()) {
        for (int x = leftBegin; x + 1 < rightEnd; ++x) {
            const double v0 = profile[static_cast<std::size_t>(x)];
            const double v1 = profile[static_cast<std::size_t>(x + 1)];
            if (v0 <= t10 && v1 >= t10) {
                foundX10 = interpolateCrossing(x, t10);
                break;
            }
        }
    }

    std::optional<double> foundX90;
    const int x90Start = std::max(leftBegin, midIdx - 1);
    for (int x = x90Start; x + 1 < rightEnd; ++x) {
        const double v0 = profile[static_cast<std::size_t>(x)];
        const double v1 = profile[static_cast<std::size_t>(x + 1)];
        if (v0 <= t90 && v1 >= t90) {
            foundX90 = interpolateCrossing(x, t90);
            break;
        }
    }

    expect(foundX10.has_value() && foundX90.has_value() && *foundX90 >= *foundX10, context);
    out.x10 = *foundX10;
    out.x90 = *foundX90;
    out.spreadPx = out.x90 - out.x10;
    return out;
}

[[nodiscard]] float sdRoundedBoxDip(float px, float py, const DipRect& rect, float radius) noexcept {
    constexpr float kHalf = 0.5f;
    const float cx = kHalf * (rect.left + rect.right);
    const float cy = kHalf * (rect.top + rect.bottom);
    const float bx = std::max(kHalf, kHalf * (rect.right - rect.left));
    const float by = std::max(kHalf, kHalf * (rect.bottom - rect.top));
    const float rr = std::min(radius, std::min(bx, by));
    const float qx = std::fabs(px - cx) - (bx - rr);
    const float qy = std::fabs(py - cy) - (by - rr);
    const float ox = std::max(qx, 0.0f);
    const float oy = std::max(qy, 0.0f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.0f) - rr;
}

LRESULT CALLBACK testWindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_ERASEBKGND) {
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

void pumpMessages() {
    MSG msg{};
    for (int i = 0; i < kMaxPumpMessages && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE); ++i) {
        if (msg.message == WM_QUIT) {
            PostQuitMessage(static_cast<int>(msg.wParam));
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

void pumpThreadAndMessageOnlyWindows() {
    pumpMessages();
    const DWORD selfTid = GetCurrentThreadId();
    for (HWND hw = FindWindowExW(HWND_MESSAGE, nullptr, nullptr, nullptr);
         hw != nullptr;
         hw = FindWindowExW(HWND_MESSAGE, hw, nullptr, nullptr)) {
        if (GetWindowThreadProcessId(hw, nullptr) != selfTid) {
            continue;
        }
        MSG msg{};
        for (int i = 0; i < kMaxPumpMessages && PeekMessageW(&msg, hw, 0, 0, PM_REMOVE); ++i) {
            if (msg.message == WM_QUIT) {
                PostQuitMessage(static_cast<int>(msg.wParam));
                return;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}

void renderUntilHostBackdropSettled(
    GlassRenderer& renderer,
    const GlassViewModel& vm,
    const GlassLayout& layout,
    const char* context) {
    expect(renderer.render(vm, layout), context);
    const ULONGLONG deadline = GetTickCount64() + kHostBackdropSettleTimeoutMs;
    while (renderer.hasPendingHostBackdropEffect() && GetTickCount64() < deadline) {
        pumpThreadAndMessageOnlyWindows();
        Sleep(kHostBackdropSettlePollMs);
        pumpThreadAndMessageOnlyWindows();
        expect(renderer.render(vm, layout), context);
    }
    expect(!renderer.hasPendingHostBackdropEffect(),
           (std::string(context) + " (host backdrop effect remained pending past deadline)").c_str());
}

GlassViewModel makeViewModel(bool isDark) {
    GlassViewModel vm{};
    vm.phase = Phase::ready;
    vm.page = AppPage::main;
    vm.targets = LockTargets::both();
    vm.isDark = isDark;
    vm.highContrast = false;
    vm.transparencyEnabled = false;
    vm.dpi = kWindowDpi;
    vm.primaryActionText = L"Start Cleaning";
    vm.shortcutLabel = L"Ctrl+Alt+U";
    return vm;
}

GlassViewModel makeTransparentViewModel(bool isDark, bool transparent = true, bool highContrast = false) {
    GlassViewModel vm{};
    vm.phase = Phase::ready;
    vm.page = AppPage::main;
    vm.targets = LockTargets::both();
    vm.isDark = isDark;
    vm.highContrast = highContrast;
    vm.transparencyEnabled = transparent;
    vm.dpi = kWindowDpi;
    vm.primaryActionText = L"Start Cleaning";
    vm.shortcutLabel = L"Ctrl+Alt+U";
    return vm;
}

HWND createTestPopupHwnd(HINSTANCE instance, const wchar_t* className, const wchar_t* title) {
    return CreateWindowExW(
        0,
        className,
        title,
        WS_POPUP,
        kWindowOriginX,
        kWindowOriginY,
        kWindowWidthPx,
        kWindowHeightPx,
        nullptr,
        nullptr,
        instance,
        nullptr);
}

GlassLayout makeLayout() {
    return GlassLayout::compute(
        static_cast<float>(kWindowWidthPx),
        static_cast<float>(kWindowHeightPx),
        Phase::ready,
        LockTargets::both(),
        AppPage::main,
        false,
        false);
}

void expectLayeredAlpha(HWND hwnd, BYTE expectedAlpha, const char* message) {
    BYTE alpha = 0;
    DWORD flags = 0;
    expect(GetLayeredWindowAttributes(hwnd, nullptr, &alpha, &flags) != FALSE, message);
    expect((flags & LWA_ALPHA) != 0, message);
    expect(alpha == expectedAlpha, message);
}

bool paintFallbackWithDisjointComplexClip(
    HWND hwnd, GlassRenderer& renderer, const GlassViewModel& vm, const GlassLayout& layout) {
    ScopedWindowDc dc(hwnd);
    ScopedRegion topLeftRgn(CreateRectRgn(0, 0, kDisjointPatchExtentPx, kDisjointPatchExtentPx));
    ScopedRegion bottomRightRgn(CreateRectRgn(
        kWindowWidthPx - kDisjointPatchExtentPx,
        kWindowHeightPx - kDisjointPatchExtentPx,
        kWindowWidthPx,
        kWindowHeightPx));
    ScopedRegion complexRgn(CreateRectRgn(0, 0, 0, 0));
    expect(CombineRgn(complexRgn.get(), topLeftRgn.get(), bottomRightRgn.get(), RGN_OR) == COMPLEXREGION,
           "CombineRgn must produce COMPLEXREGION for disjoint corner rects");
    expect(SelectClipRgn(dc.get(), complexRgn.get()) == COMPLEXREGION,
           "SelectClipRgn on GetDC must select COMPLEXREGION");

    RECT clipBox{};
    expect(GetClipBox(dc.get(), &clipBox) == COMPLEXREGION,
           "GetClipBox on clipped GetDC must report COMPLEXREGION");
    expect(clipBox.left <= 0 && clipBox.top <= 0
           && clipBox.right >= kWindowWidthPx && clipBox.bottom >= kWindowHeightPx,
           "Clipped GetDC COMPLEXREGION clip box must span full client bounds");

    const bool painted = renderer.paintFallbackGdi(dc.get(), vm, layout, true);
    expect(SelectClipRgn(dc.get(), nullptr) != ERROR,
           "Clearing GetDC clip region failed");
    return painted;
}

void testGdiFallbackRetirementLifecycle() {
    ScopedRuntimeInit runtimeInit;

    HINSTANCE instance = GetModuleHandleW(nullptr);
    ScopedWindowClass registeredWindowClass(instance, testWindowProc);
    ScopedHwnd window(CreateWindowExW(
        0,
        kWindowClassName,
        kWindowTitle,
        WS_POPUP,
        kWindowOriginX,
        kWindowOriginY,
        kWindowWidthPx,
        kWindowHeightPx,
        nullptr,
        nullptr,
        instance,
        nullptr));
    HWND hwnd = window.get();

    GlassRenderer renderer;
    expect(renderer.initialize(hwnd, kWindowWidthPx, kWindowHeightPx, kWindowDpi),
           "GlassRenderer::initialize failed");
    expect(renderer.simulateDeviceLoss(true), "simulateDeviceLoss(true) failed");
    expect(renderer.isUsingGdiFallback(), "Renderer must enter GDI fallback after simulateDeviceLoss(true)");

    const GlassLayout layout = makeLayout();
    const GlassViewModel lightVm = makeViewModel(false);
    const GlassViewModel darkVm = makeViewModel(true);

    expect(SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, kShowWindowFlags) != FALSE,
           "Initial SetWindowPos(SWP_SHOWWINDOW) failed");
    pumpMessages();

    // First-entry GDI fallback (!isGdiSurfaceHidden && !hasPresentedFrame):
    // clipped COMPLEXREGION full-surface paint must fail and NOT mark hasPresentedFrame.
    expect(!renderer.isGdiSurfaceHidden(), "isGdiSurfaceHidden must be false on initial GDI fallback entry");
    expect(!renderer.hasPresentedFrame(), "hasPresentedFrame must be false before initial GDI render");
    expect(!paintFallbackWithDisjointComplexClip(hwnd, renderer, lightVm, layout),
           "Initial clipped GetDC COMPLEXREGION paintFallbackGdi(fullSurfacePaint=true) must return false");
    expect(!renderer.hasPresentedFrame(),
           "Initial clipped GetDC COMPLEXREGION paint must keep hasPresentedFrame == false");
    expect(!renderer.isGdiSurfaceHidden(),
           "Initial clipped GetDC COMPLEXREGION paint must keep isGdiSurfaceHidden == false");

    // Partial paint on first entry (!isGdiSurfaceHidden && !hasPresentedFrame) must NOT mark hasPresentedFrame.
    {
        ScopedWindowDc dc(hwnd);
        expect(renderer.paintFallbackGdi(dc.get(), lightVm, layout, false),
               "Initial partial paintFallbackGdi(fullSurfacePaint=false) must succeed");
    }
    expect(!renderer.hasPresentedFrame(),
           "Initial partial paintFallbackGdi(fullSurfacePaint=false) must keep hasPresentedFrame == false");
    expect(!renderer.isGdiSurfaceHidden(),
           "Initial partial paintFallbackGdi(fullSurfacePaint=false) must keep isGdiSurfaceHidden == false");

    expect(renderer.render(lightVm, layout), "Initial light GDI fallback render failed");
    expect(renderer.hasPresentedFrame(), "hasPresentedFrame must be true after initial GDI render");

    // Paint recognizable old pixels onto the full client rect and verify pixel readback.
    {
        ScopedWindowDc dc(hwnd);
        ScopedBrush markerBrush(kOldMarkerColor);
        const RECT clientRect{0, 0, kWindowWidthPx, kWindowHeightPx};
        expect(FillRect(dc.get(), &clientRect, markerBrush.get()) != 0,
               "FillRect with marker color failed");
        expect(GdiFlush() != FALSE, "GdiFlush after marker FillRect failed");

        const COLORREF oldPixel = GetPixel(dc.get(), kSampleX, kSampleY);
        expect(oldPixel != CLR_INVALID, "GetPixel for old marker pixel returned CLR_INVALID");
        expect(oldPixel == kOldMarkerColor, "Old marker pixel readback did not match kOldMarkerColor");
    }

    // Hide HWND and retire presented GDI pixels.
    expect(SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, kHideWindowFlags) != FALSE,
           "SetWindowPos(SWP_HIDEWINDOW) failed");
    pumpMessages();

    expect(renderer.clearPresentedFrame(), "clearPresentedFrame must succeed in GDI fallback while hidden");
    expect(!renderer.hasPresentedFrame(), "hasPresentedFrame must be false after clearPresentedFrame");
    expect(renderer.presentedFrameClearCount() == kExpectedClearCount,
           "presentedFrameClearCount must increment to 1");
    expect(renderer.isGdiSurfaceHidden(), "isGdiSurfaceHidden must be true after clearPresentedFrame");
    expect((GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_LAYERED) != 0,
           "WS_EX_LAYERED must be set after GDI clearPresentedFrame");
    expectLayeredAlpha(hwnd, kHiddenAlpha, "Hidden GDI window must report LWA_ALPHA == 0 after clearPresentedFrame");

    // Re-show HWND: prior to a fresh full paint, surface must remain hidden at alpha 0.
    expect(SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, kShowWindowFlags) != FALSE,
           "Re-show SetWindowPos(SWP_SHOWWINDOW) failed");
    pumpMessages();

    expectLayeredAlpha(hwnd, kHiddenAlpha, "Re-shown GDI window must stay at LWA_ALPHA == 0 before fresh full paint");
    expect(renderer.isGdiSurfaceHidden(), "isGdiSurfaceHidden must remain true after re-show before fresh paint");
    expect(!renderer.hasPresentedFrame(), "hasPresentedFrame must remain false after re-show before fresh paint");

    // Partial/clipped paint must NOT restore opacity or mark a presented frame.
    {
        ScopedWindowDc dc(hwnd);
        expect(renderer.paintFallbackGdi(dc.get(), darkVm, layout, false),
               "Partial paintFallbackGdi(fullSurfacePaint=false) must succeed");
    }
    expectLayeredAlpha(hwnd, kHiddenAlpha, "Partial GDI paint must keep LWA_ALPHA == 0");
    expect(renderer.isGdiSurfaceHidden(), "Partial GDI paint must keep isGdiSurfaceHidden == true");
    expect(!renderer.hasPresentedFrame(), "Partial GDI paint must keep hasPresentedFrame == false");

    // Real disjoint BeginPaint update region whose bounding rcPaint spans the full client rect
    // must STILL keep the GDI surface hidden because GetClipBox reports COMPLEXREGION.
    {
        expect(ValidateRect(hwnd, nullptr) != FALSE,
               "ValidateRect before disjoint invalidate failed");
        const RECT topLeftRect{0, 0, kDisjointPatchExtentPx, kDisjointPatchExtentPx};
        const RECT bottomRightRect{
            kWindowWidthPx - kDisjointPatchExtentPx,
            kWindowHeightPx - kDisjointPatchExtentPx,
            kWindowWidthPx,
            kWindowHeightPx
        };
        expect(InvalidateRect(hwnd, &topLeftRect, FALSE) != FALSE,
               "InvalidateRect(topLeftRect) failed");
        expect(InvalidateRect(hwnd, &bottomRightRect, FALSE) != FALSE,
               "InvalidateRect(bottomRightRect) failed");

        ScopedBeginPaint paint(hwnd);
        const RECT& rcPaint = paint.paintStruct().rcPaint;
        expect(rcPaint.left <= 0 && rcPaint.top <= 0
               && rcPaint.right >= kWindowWidthPx && rcPaint.bottom >= kWindowHeightPx,
               "Disjoint BeginPaint rcPaint must span full client bounds");
        expect(!renderer.paintFallbackGdi(paint.dc(), darkVm, layout, true),
               "Disjoint BeginPaint paintFallbackGdi(fullSurfacePaint=true) must return false");
    }
    expectLayeredAlpha(hwnd, kHiddenAlpha, "Disjoint BeginPaint must keep LWA_ALPHA == 0");
    expect(renderer.isGdiSurfaceHidden(), "Disjoint BeginPaint must keep isGdiSurfaceHidden == true");
    expect(!renderer.hasPresentedFrame(), "Disjoint BeginPaint must keep hasPresentedFrame == false");

    // Clipped GetDC simulating COMPLEXREGION (two disjoint corner rects spanning full client bounds)
    // must report failure for full-surface paint and keep the GDI surface hidden.
    expect(!paintFallbackWithDisjointComplexClip(hwnd, renderer, darkVm, layout),
           "Clipped GetDC COMPLEXREGION paintFallbackGdi(fullSurfacePaint=true) must return false");
    expectLayeredAlpha(hwnd, kHiddenAlpha, "Clipped GetDC COMPLEXREGION must keep LWA_ALPHA == 0");
    expect(renderer.isGdiSurfaceHidden(), "Clipped GetDC COMPLEXREGION must keep isGdiSurfaceHidden == true");
    expect(!renderer.hasPresentedFrame(), "Clipped GetDC COMPLEXREGION must keep hasPresentedFrame == false");

    // Full render must paint fresh dark pixels, restore alpha to 255, and mark frame presented.
    expect(renderer.render(darkVm, layout), "Fresh full dark GDI render failed");
    expect(renderer.hasPresentedFrame(), "hasPresentedFrame must be true after fresh full GDI render");
    expect(!renderer.isGdiSurfaceHidden(), "isGdiSurfaceHidden must be false after fresh full GDI render");
    expectLayeredAlpha(hwnd, kOpaqueAlpha, "Full GDI render must restore LWA_ALPHA == 255");

    const COLORREF expectedSlabColor = GlassPalette::make(true, false, false).slabWashMid.toColorRef();
    {
        ScopedWindowDc dc(hwnd);
        expect(GdiFlush() != FALSE, "GdiFlush before fresh pixel readback failed");
        const COLORREF newPixel = GetPixel(dc.get(), kSampleX, kSampleY);
        expect(newPixel != CLR_INVALID, "GetPixel for fresh GDI frame returned CLR_INVALID");
        expect(newPixel != kOldMarkerColor, "Fresh GDI frame must not retain old marker pixels");
        expect(newPixel == expectedSlabColor,
               "Fresh GDI frame pixel at sample coordinate must match dark slabWashMid");
    }

    // A queued thread message stays observable even with other posted work ahead of it.
    expect(PostMessageW(hwnd, kGdiQuitTestPostedMessage, 0, 0) != FALSE,
           "GDI quit test could not post a window message");
    expect(PostThreadMessageW(GetCurrentThreadId(), WM_QUIT, kTestQuitExitCode, 0) != FALSE,
           "GDI quit test could not queue WM_QUIT");
    MSG quitMsg{};
    expect(!renderer.clearPresentedFrame(), "GDI clear must abort when WM_QUIT is observable");
    expect(renderer.hasPresentedFrame() && renderer.presentedFrameClearCount() == kExpectedClearCount,
           "Aborted GDI clear must preserve the frame and clear count");
    expectLayeredAlpha(hwnd, kOpaqueAlpha, "Aborted GDI clear must keep LWA_ALPHA == 255");
    expect(!renderer.render(darkVm, layout), "GDI render must stop after observing WM_QUIT");
    expect(PeekMessageW(&quitMsg, hwnd, kGdiQuitTestPostedMessage, kGdiQuitTestPostedMessage,
                        PM_REMOVE) != FALSE
               && quitMsg.hwnd == hwnd && quitMsg.message == kGdiQuitTestPostedMessage,
           "Aborted GDI clear must leave the posted window message queued");
    expect(PeekMessageW(&quitMsg, nullptr, WM_QUIT, WM_QUIT, PM_REMOVE) != FALSE
               && quitMsg.message == WM_QUIT && static_cast<int>(quitMsg.wParam) == kTestQuitExitCode,
           "Aborted GDI clear must preserve WM_QUIT and its exit code");

    // Shutdown must strip the WS_EX_LAYERED style added for GDI retirement.
    renderer.shutdown();
    expect((GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_LAYERED) == 0,
           "shutdown must remove WS_EX_LAYERED added by GDI retirement");

    // Post-shutdown render/clear (null hwnd_) must fail closed safely without drawing to screen.
    expect(!renderer.render(darkVm, layout),
           "render after shutdown must return false safely");
    expect(!renderer.hasPresentedFrame(),
           "hasPresentedFrame must remain false after post-shutdown render");
    expect(!renderer.clearPresentedFrame(),
           "clearPresentedFrame after shutdown must return false safely");
}

void testWinRtClearPreservesWmQuit() {
    std::exception_ptr threadError;
    std::thread worker([&]() {
        try {
            ScopedRuntimeInit runtimeInit;

            HINSTANCE instance = GetModuleHandleW(nullptr);
            ScopedWindowClass registeredWindowClass(instance, testWindowProc, kWinRtTestWindowClassName);
            // Keep asynchronous taskbar button notifications out of this thread's quit test.
            constexpr DWORD kWinRtQuitTestExStyle = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
            ScopedHwnd window(CreateWindowExW(
                kWinRtQuitTestExStyle,
                kWinRtTestWindowClassName,
                kWinRtTestWindowTitle,
                WS_POPUP,
                kWindowOriginX,
                kWindowOriginY,
                kWindowWidthPx,
                kWindowHeightPx,
                nullptr,
                nullptr,
                instance,
                nullptr));
            HWND hwnd = window.get();

            GlassRenderer renderer;
            expect(renderer.initialize(hwnd, kWindowWidthPx, kWindowHeightPx, kWindowDpi),
                   "GlassRenderer::initialize failed for WinRT WM_QUIT test");

            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            pumpMessages();

            if (GlassRenderer::isWin11HostBackdropSupported()) {
                expect(!renderer.isUsingGdiFallback(),
                       "WinRT WM_QUIT test expected GPU pipeline (not GDI fallback) on Windows 11");
                expect(renderer.isUsingWinRtComp(),
                       "WinRT WM_QUIT test expected active WinRT composition on Windows 11");
            }

            if (!renderer.isUsingWinRtComp()) {
                std::cout << "WinRT WM_QUIT preservation test skipped: WinRT composition unavailable on this host.\n";
                renderer.shutdown();
                return;
            }

            const GlassLayout layout = makeLayout();
            const GlassViewModel lightVm = makeViewModel(false);

            expect(renderer.render(lightVm, layout), "Initial WinRT render failed");
            expect(renderer.hasPresentedFrame(), "hasPresentedFrame must be true after WinRT render");

            // Drain startup and render messages before requesting a synthesized WM_QUIT.
            pumpMessages();
            PostQuitMessage(kTestQuitExitCode);
            MSG quitMsg{};
            expect(PeekMessageW(&quitMsg, nullptr, WM_QUIT, WM_QUIT, PM_NOREMOVE) != FALSE
                       && quitMsg.message == WM_QUIT && static_cast<int>(quitMsg.wParam) == kTestQuitExitCode,
                   "WinRT quit test requires an observable WM_QUIT before clearing");
            const bool cleared = renderer.clearPresentedFrame();
            expect(!cleared, "clearPresentedFrame must return false when WM_QUIT is pending");
            expect(renderer.hasPresentedFrame(),
                   "hasPresentedFrame must remain true when WinRT clear aborts due to pending WM_QUIT");
            expect(renderer.presentedFrameClearCount() == 0,
                   "presentedFrameClearCount must remain 0 when WinRT clear aborts due to pending WM_QUIT");
            expect(!renderer.render(lightVm, layout),
                   "render must fail closed once WM_QUIT has been observed");

            quitMsg = {};
            expect(PeekMessageW(&quitMsg, nullptr, WM_QUIT, WM_QUIT, PM_REMOVE) != FALSE,
                   "Pending WM_QUIT must be preserved in the thread message queue");
            expect(quitMsg.message == WM_QUIT,
                   "Dequeued quit message must have message == WM_QUIT");
            expect(static_cast<int>(quitMsg.wParam) == kTestQuitExitCode,
                   "Preserved WM_QUIT wParam must match kTestQuitExitCode");

            renderer.shutdown();
            std::cout << "WinRT clear WM_QUIT preservation test passed on active WinRT composition path.\n";
        } catch (...) {
            threadError = std::current_exception();
        }
    });
    worker.join();
    if (threadError) {
        std::rethrow_exception(threadError);
    }
}

enum class SimulatedRenderFault {
    present,
    flush,
    commit
};

void verifySimulatedRenderFault(SimulatedRenderFault fault, const char* faultLabel) {
    std::exception_ptr threadError;
    std::thread worker([&]() {
        try {
            ScopedRuntimeInit runtimeInit;

            HINSTANCE instance = GetModuleHandleW(nullptr);
            ScopedWindowClass registeredWindowClass(instance, testWindowProc, kWinRtFaultTestWindowClassName);
            ScopedHwnd window(createTestPopupHwnd(
                instance, kWinRtFaultTestWindowClassName, kWinRtFaultTestWindowTitle));
            HWND hwnd = window.get();

            GlassRenderer faultRenderer;
            const auto faultMsg = [&](const char* detail) {
                return std::string("Test 7 (") + faultLabel + "): " + detail;
            };

            expect(faultRenderer.initialize(hwnd, kWindowWidthPx, kWindowHeightPx, kWindowDpi),
                   faultMsg("GlassRenderer::initialize failed").c_str());
            expect(SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, kShowWindowFlags) != FALSE,
                   faultMsg("SetWindowPos(SWP_SHOWWINDOW) failed").c_str());
            pumpMessages();

            expect(faultRenderer.isUsingWinRtComp(),
                   faultMsg("expected active WinRT composition on isolated fault renderer").c_str());
            faultRenderer.setBackdropCaptureDisabledForTest(true);

            const GlassLayout layout = makeLayout();
            const GlassViewModel darkVm = makeTransparentViewModel(true);
            const GlassViewModel opaqueDarkVm = makeTransparentViewModel(true, false, false);

            renderUntilHostBackdropSettled(
                faultRenderer, darkVm, layout,
                faultMsg("initial live transparent dark render failed").c_str());
            expect(faultRenderer.hasPresentedFrame(),
                   faultMsg("hasPresentedFrame must be true before fault injection").c_str());
            expect(faultRenderer.isUsingFrostedHostBackdropEffect(),
                   faultMsg("frosted host backdrop effect must be active before fault injection").c_str());
            expect(faultRenderer.appliedHostBackdropDwmEnabled(),
                   faultMsg("appliedHostBackdropDwmEnabled must be true before fault injection").c_str());

            const int recoveryBefore = faultRenderer.gpuRecoveryCount();

            switch (fault) {
                case SimulatedRenderFault::present:
                    faultRenderer.setSimulatePresentFailureForTest(true);
                    break;
                case SimulatedRenderFault::flush:
                    faultRenderer.setSimulateFlushFailureForTest(true);
                    break;
                case SimulatedRenderFault::commit:
                    faultRenderer.setSimulateCommitFailureForTest(true);
                    break;
            }

            // Live transparent -> opaque DWM opt-out synchronously exercises Present, DwmFlush,
            // and commitWinRtComposition without waiting on async effect factory compilation.
            expect(faultRenderer.render(opaqueDarkVm, layout),
                   faultMsg("render must catch injected failure safely without crashing").c_str());
            expect(faultRenderer.hasPresentedFrame(),
                   faultMsg("hasPresentedFrame must remain true via GPU recovery or GDI fallback").c_str());
            expect(faultRenderer.gpuRecoveryCount() > recoveryBefore || faultRenderer.isUsingGdiFallback(),
                   faultMsg("injected fault must trip GPU recovery or GDI fallback").c_str());
            expect(!faultRenderer.appliedHostBackdropDwmEnabled(),
                   faultMsg("opaque transition/fallback must not leave DWM host backdrop enabled").c_str());

            {
                const auto& faultOps = faultRenderer.lastRenderOpsForTest();
                const auto firstOptOut = findOpIndex(faultOps, HostBackdropOp::dwmOptOut);
                expect(firstOptOut.has_value(),
                       faultMsg("lastRenderOps must record dwmOptOut on opaque recovery/fallback").c_str());
                if (faultRenderer.isUsingGdiFallback()) {
                    const auto idxTeardown = findOpIndex(faultOps, HostBackdropOp::teardownToGdi);
                    const auto idxPaint = findOpIndex(faultOps, HostBackdropOp::paintGdiFallback);
                    expect(idxTeardown.has_value() && idxPaint.has_value()
                           && *idxTeardown < *idxPaint && *idxPaint < *firstOptOut,
                           faultMsg("GDI fallback must satisfy teardownToGdi < paintGdiFallback < dwmOptOut "
                                    "with zero dwmOptOut before paintGdiFallback").c_str());
                } else {
                    const auto idxPresent = findLastOpIndex(faultOps, HostBackdropOp::present);
                    const auto idxFlush = findLastOpIndex(faultOps, HostBackdropOp::dwmFlush);
                    const auto idxCommit = findLastOpIndex(faultOps, HostBackdropOp::commitPostPresent);
                    expect(idxPresent.has_value() && idxFlush.has_value() && idxCommit.has_value()
                           && *idxPresent < *idxFlush && *idxFlush < *idxCommit && *idxCommit < *firstOptOut,
                           faultMsg("GPU recovery opt-out must satisfy present < dwmFlush < commitPostPresent < dwmOptOut").c_str());
                }
            }

            switch (fault) {
                case SimulatedRenderFault::present:
                    faultRenderer.setSimulatePresentFailureForTest(false);
                    break;
                case SimulatedRenderFault::flush:
                    faultRenderer.setSimulateFlushFailureForTest(false);
                    break;
                case SimulatedRenderFault::commit:
                    faultRenderer.setSimulateCommitFailureForTest(false);
                    break;
            }

            if (faultRenderer.isUsingGdiFallback()) {
                expect(faultRenderer.render(darkVm, layout),
                       faultMsg("GDI fallback render after clearing fault failed").c_str());
                expect(faultRenderer.hasPresentedFrame(),
                       faultMsg("GDI fallback must still present frames after clearing fault").c_str());
                expect(faultRenderer.initialize(hwnd, kWindowWidthPx, kWindowHeightPx, kWindowDpi),
                       faultMsg("re-initialize to WinRT after clearing fault failed").c_str());
                faultRenderer.setBackdropCaptureDisabledForTest(true);
                expect(faultRenderer.isUsingWinRtComp(),
                       faultMsg("re-initialized renderer must restore WinRT composition").c_str());
            }

            renderUntilHostBackdropSettled(
                faultRenderer, darkVm, layout,
                faultMsg("recovery dark transparent render failed after clearing fault").c_str());
            expect(faultRenderer.hasPresentedFrame(),
                   faultMsg("hasPresentedFrame must be true after recovery").c_str());
            expect(faultRenderer.isUsingWinRtComp(),
                   faultMsg("WinRT composition must be active after recovery").c_str());
            expect(faultRenderer.isUsingFrostedHostBackdropEffect(),
                   faultMsg("frosted host backdrop effect must recover after clearing fault").c_str());
            expect(faultRenderer.isUsingLuminosityGuardedHostBackdrop(),
                   faultMsg("luminosity-guarded host backdrop effect must recover after clearing fault").c_str());
            expect(faultRenderer.appliedHostBackdropDwmEnabled(),
                   faultMsg("appliedHostBackdropDwmEnabled must be true after recovery").c_str());

            faultRenderer.shutdown();
        } catch (...) {
            threadError = std::current_exception();
        }
    });
    worker.join();
    if (threadError) {
        std::rethrow_exception(threadError);
    }
}

void testWinRtFrostedHostBackdropLifecycle() {
    std::exception_ptr threadError;
    std::thread worker([&]() {
        try {
            ScopedRuntimeInit runtimeInit;

            HINSTANCE instance = GetModuleHandleW(nullptr);
            ScopedWindowClass registeredWindowClass(instance, testWindowProc, kWinRtBackdropTestWindowClassName);
            ScopedHwnd window(createTestPopupHwnd(
                instance, kWinRtBackdropTestWindowClassName, kWinRtBackdropTestWindowTitle));
            HWND hwnd = window.get();

            GlassRenderer renderer;
            expect(renderer.initialize(hwnd, kWindowWidthPx, kWindowHeightPx, kWindowDpi),
                   "GlassRenderer::initialize failed for WinRT frosted host backdrop lifecycle test");

            expect(SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, kShowWindowFlags) != FALSE,
                   "Initial SetWindowPos(SWP_SHOWWINDOW) failed for WinRT backdrop lifecycle test");
            pumpMessages();

            if (GlassRenderer::isWin11HostBackdropSupported()) {
                expect(!renderer.isUsingGdiFallback(),
                       "WinRT frosted host backdrop test expected GPU pipeline (not GDI fallback) on Windows 11");
                expect(renderer.isUsingWinRtComp(),
                       "WinRT frosted host backdrop test expected active WinRT composition on Windows 11");
            }

            if (!renderer.isUsingWinRtComp()) {
                std::cout << "WinRT frosted host backdrop lifecycle test skipped: "
                             "WinRT composition unavailable on this host.\n";
                renderer.shutdown();
                return;
            }

            // Disable desktop capture deterministically so WinRT HostBackdropBrush runs on every frame.
            renderer.setBackdropCaptureDisabledForTest(true);

            const GlassLayout layout = makeLayout();
            const GlassViewModel darkVm = makeTransparentViewModel(true);
            const GlassViewModel lightVm = makeTransparentViewModel(false);
            const GlassViewModel opaqueDarkVm = makeTransparentViewModel(true, false, false);
            const GlassViewModel highContrastDarkVm = makeTransparentViewModel(true, true, true);

            // Test 1 — First-Frame Atomic Hidden Reveal & Initial Win11 Frosted Effect Binding
            expect(renderer.render(darkVm, layout),
                   "Test 1: first dark transparent WinRT render failed");
            expect(renderer.hasPresentedFrame(),
                   "Test 1: hasPresentedFrame must be true after initial transparent render");
            expect(renderer.lastHostBackdropTransitionOrder() == HostBackdropTransitionOrder::atomicHiddenReveal,
                   "Test 1: first render of fresh WinRT tree must record atomicHiddenReveal");
            {
                const auto& ops = renderer.lastRenderOpsForTest();
                const auto idxPresent = findOpIndex(ops, HostBackdropOp::present);
                const auto idxAtomicReveal = findOpIndex(ops, HostBackdropOp::commitAtomicHiddenReveal);
                const auto idxPreCommit = findOpIndex(ops, HostBackdropOp::commitPrePresent);
                expect(idxPresent.has_value() && idxAtomicReveal.has_value() && *idxPresent < *idxAtomicReveal,
                       "Test 1: first-frame atomicHiddenReveal must execute present strictly before commitAtomicHiddenReveal");
                expect(!idxPreCommit.has_value(),
                       "Test 1: first-frame atomicHiddenReveal must not record commitPrePresent");

                if (renderer.hasPendingHostBackdropEffect()) {
                    expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                           "Test 1: pending first-frame render must NOT request a follow-up repaint");
                    expect(!renderer.lastRenderedFrameLuminosityGuarded(),
                           "Test 1: pending first-frame render must stay fail-closed (not luminosity-guarded)");

                    const ULONGLONG settleDeadline = GetTickCount64() + kHostBackdropSettleTimeoutMs;
                    while (renderer.hasPendingHostBackdropEffect() && GetTickCount64() < settleDeadline) {
                        pumpThreadAndMessageOnlyWindows();
                        Sleep(kHostBackdropSettlePollMs);
                        pumpThreadAndMessageOnlyWindows();
                        expect(renderer.render(darkVm, layout),
                               "Test 1: settling dark transparent WinRT render failed");
                    }
                    expect(!renderer.hasPendingHostBackdropEffect(),
                           "Test 1: initial pending host backdrop effect remained pending past deadline");
                    expect(renderer.lastHostBackdropTransitionOrder() == HostBackdropTransitionOrder::prePresentBind,
                           "Test 1: settling frame after pending first-frame must record prePresentBind");
                    expectPrePresentBindOrder(
                        renderer.lastRenderOpsForTest(),
                        "Test 1: settling prePresentBind must execute bindBrush < updateGeometry < commitPrePresent < present");
                    expect(renderer.lastRenderedFrameLuminosityGuarded(),
                           "Test 1: settling prePresentBind frame must be luminosity-guarded");
                    expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                           "Test 1: settling prePresentBind frame must not request a follow-up repaint");
                } else {
                    const auto idxBind = findOpIndex(ops, HostBackdropOp::bindBrush);
                    expect(idxBind.has_value() && *idxBind < *idxPresent && *idxPresent < *idxAtomicReveal,
                           "Test 1: immediate-success first-frame atomicHiddenReveal must execute bindBrush < present < commitAtomicHiddenReveal");
                    expect(renderer.lastRenderedFrameLuminosityGuarded(),
                           "Test 1: immediate-success first-frame atomicHiddenReveal must be luminosity-guarded");
                    expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                           "Test 1: immediate-success first-frame atomicHiddenReveal must not request a follow-up repaint");
                }
            }
            expect(!renderer.hasPendingHostBackdropEffect(),
                   "Test 1: initial transparent render must not leave pending host backdrop effect");
            expect(renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 1: frosted HostBackdropBrush effect must be active after initial render");
            expect(renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 1: luminosity-guarded GammaTransfer host backdrop effect must be active after initial render");
            expect(renderer.appliedHostBackdropDpi() == kWindowDpi,
                   "Test 1: appliedHostBackdropDpi must equal initial 96 DPI");
            expect(renderer.appliedHostBackdropDark(),
                   "Test 1: appliedHostBackdropDark must be true for dark theme");
            expect(renderer.appliedHostBackdropDwmEnabled(),
                   "Test 1: appliedHostBackdropDwmEnabled must be true for transparent frame");
            expect(renderer.hostBackdropBindCount() >= kMinInitialHostBackdropBindCount,
                   "Test 1: hostBackdropBindCount must be >= 1 after initial bind");
            expect(renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 1: settled initial transparent frame must be luminosity-guarded");

            // Test 1B — Same-DPI Resize (320x240 -> 200x200 & 200x200 -> 320x240 at 96 DPI):
            // Slab clip shifts outward when crossing compact->micro (8 DIP -> 3 DIP), so the
            // transition frame must fail closed and update clip geometry strictly AFTER Present + DwmFlush,
            // then upgrade cleanly to 0.26 guarded wash on the single follow-up repaint.
            {
                const GlassLayout layout320 = GlassLayout::compute(
                    static_cast<float>(kWindowWidthPx),
                    static_cast<float>(kWindowHeightPx),
                    Phase::ready,
                    LockTargets::both(),
                    AppPage::main,
                    false,
                    false);
                const GlassLayout layout200 = GlassLayout::compute(
                    static_cast<float>(kResizeMicroWidthPx),
                    static_cast<float>(kResizeMicroHeightPx),
                    Phase::ready,
                    LockTargets::both(),
                    AppPage::main,
                    false,
                    false);
                expect(layout320.slabRect.left > layout200.slabRect.left,
                       "Test 1B: 320x240 -> 200x200 must shift slabRect.left outward (compact 8 DIP -> micro 3 DIP)");

                const std::uint32_t bindsBeforeSameDpiResize = renderer.hostBackdropBindCount();
                const std::uint32_t flushesBeforeShrink = renderer.hostBackdropTransitionFlushCount();
                expect(renderer.resize(kResizeMicroWidthPx, kResizeMicroHeightPx, kWindowDpi),
                       "Test 1B: same-DPI shrink resize (320x240 -> 200x200 at 96 DPI) failed");
                expect(renderer.render(darkVm, layout200),
                       "Test 1B: transition render after 320x240 -> 200x200 same-DPI shrink failed");
                expect(!renderer.lastRenderedFrameLuminosityGuarded(),
                       "Test 1B: same-DPI shrink transition frame must fail closed (never 0.26 over stale clip)");
                expect(renderer.lastHostBackdropTransitionOrder() == HostBackdropTransitionOrder::postPresentBind,
                       "Test 1B: same-DPI shrink transition must use postPresentBind ordering");
                expect(renderer.hostBackdropTransitionFlushCount() > flushesBeforeShrink,
                       "Test 1B: same-DPI shrink transition must flush after Present before moving clip");
                expectPostPresentGeometryUpdateOrder(
                    renderer.lastRenderOpsForTest(),
                    "Test 1B: same-DPI shrink must execute present < dwmFlush < updateGeometry < commitPostPresent");
                expect(renderer.hostBackdropBindCount() == bindsBeforeSameDpiResize,
                       "Test 1B: same-DPI shrink must reuse committed brush without redundant rebind");
                expect(renderer.consumeNeedsBackdropFollowupRepaint(),
                       "Test 1B: same-DPI shrink transition must schedule one follow-up repaint");

                expect(renderer.render(darkVm, layout200),
                       "Test 1B: follow-up render at 200x200 failed");
                expect(renderer.lastRenderedFrameLuminosityGuarded(),
                       "Test 1B: follow-up render over committed 200x200 clip must upgrade to luminosity-guarded wash");
                expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                       "Test 1B: follow-up render at 200x200 must clear follow-up repaint flag");

                // Reverse grow direction: 200x200 -> 320x240 at the same 96 DPI.
                const std::uint32_t flushesBeforeGrow = renderer.hostBackdropTransitionFlushCount();
                expect(renderer.resize(kWindowWidthPx, kWindowHeightPx, kWindowDpi),
                       "Test 1B: same-DPI grow resize (200x200 -> 320x240 at 96 DPI) failed");
                expect(renderer.render(darkVm, layout320),
                       "Test 1B: transition render after 200x200 -> 320x240 same-DPI grow failed");
                expect(!renderer.lastRenderedFrameLuminosityGuarded(),
                       "Test 1B: same-DPI grow transition frame must fail closed");
                expect(renderer.lastHostBackdropTransitionOrder() == HostBackdropTransitionOrder::postPresentBind,
                       "Test 1B: same-DPI grow transition must use postPresentBind ordering");
                expect(renderer.hostBackdropTransitionFlushCount() > flushesBeforeGrow,
                       "Test 1B: same-DPI grow transition must flush after Present before moving clip");
                expectPostPresentGeometryUpdateOrder(
                    renderer.lastRenderOpsForTest(),
                    "Test 1B: same-DPI grow must execute present < dwmFlush < updateGeometry < commitPostPresent");
                expect(renderer.consumeNeedsBackdropFollowupRepaint(),
                       "Test 1B: same-DPI grow transition must schedule one follow-up repaint");

                expect(renderer.render(darkVm, layout320),
                       "Test 1B: follow-up render back at 320x240 failed");
                expect(renderer.lastRenderedFrameLuminosityGuarded(),
                       "Test 1B: follow-up render over restored 320x240 clip must restore luminosity-guarded wash");
                expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                       "Test 1B: follow-up render back at 320x240 must clear follow-up repaint flag");
                expect(renderer.hostBackdropBindCount() == bindsBeforeSameDpiResize,
                       "Test 1B: same-DPI grow must preserve committed brush without redundant rebind");
            }

            // Test 2 — DPI Resize Rebuild (96 -> 144) & Theme Toggle (Dark -> Light)
            const std::uint32_t bindsBeforeDpiResize = renderer.hostBackdropBindCount();
            expect(renderer.resize(kWindowWidthPx, kWindowHeightPx, kHighDpi),
                   "Test 2: resize from 96 DPI to 144 DPI failed");
            renderUntilHostBackdropSettled(
                renderer, darkVm, layout, "Test 2: dark transparent render after 144 DPI resize failed");
            expect(renderer.appliedHostBackdropDpi() == kHighDpi,
                   "Test 2: appliedHostBackdropDpi must update to 144 after DPI resize");
            expect(renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 2: frosted host backdrop effect must remain active after 144 DPI resize");
            expect(renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 2: luminosity-guarded host backdrop effect must remain active after 144 DPI resize");
            expect(renderer.hostBackdropBindCount() > bindsBeforeDpiResize,
                   "Test 2: DPI resize must rebuild and rebind host backdrop brush");

            const std::uint32_t bindsBeforeLightToggle = renderer.hostBackdropBindCount();
            const std::uint32_t flushesBeforeLightToggle = renderer.hostBackdropTransitionFlushCount();
            renderUntilHostBackdropSettled(
                renderer, lightVm, layout, "Test 2: light transparent render failed");
            expect(!renderer.appliedHostBackdropDark(),
                   "Test 2: appliedHostBackdropDark must update to false for light theme");
            expect(renderer.appliedHostBackdropDpi() == kHighDpi,
                   "Test 2: appliedHostBackdropDpi must remain 144 across theme toggle");
            expect(renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 2: frosted host backdrop effect must remain active in light theme");
            expect(renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 2: luminosity-guarded host backdrop effect must be active in light theme");
            expect(renderer.hostBackdropBindCount() > bindsBeforeLightToggle,
                   "Test 2: dark-to-light theme toggle must rebind host backdrop brush");
            expect(renderer.lastHostBackdropTransitionOrder() == HostBackdropTransitionOrder::postPresentBind,
                   "Test 2: visible theme swap must use postPresentBind ordering");
            expectPostPresentBindOrder(
                renderer.lastRenderOpsForTest(),
                "Test 2: visible Dark->Light theme swap must execute present < dwmFlush < commitPostPresent");
            expect(renderer.hostBackdropTransitionFlushCount() > flushesBeforeLightToggle,
                   "Test 2: visible theme swap must perform a transition flush");
            expect(renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 2: visible Dark->Light theme swap must request a follow-up repaint for guarded translucent frame");
            expect(renderer.render(lightVm, layout),
                   "Test 2: follow-up light transparent render failed");
            expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 2: follow-up light render must clear needsBackdropFollowupRepaint");
            expect(renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 2: luminosity-guarded host backdrop effect must remain active after follow-up light render");
            expect(renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 2: follow-up light render must use luminosity-guarded palette");

            // Test 3 — Pending -> Success Bounded Recheck, Stale Pending Discard, & Idle Never-Resolving Factory
            renderer.setHostBackdropPendingPollsForTest(kPendingSuccessPolls);
            expect(renderer.render(darkVm, layout),
                   "Test 3: render 1 while dark frosted effect factory is pending failed");
            expect(renderer.hasPendingHostBackdropEffect(),
                   "Test 3: render 1 must keep host backdrop effect pending");
            expect(!renderer.appliedHostBackdropDark(),
                   "Test 3: appliedHostBackdropDark must remain false while pending on render 1");
            expect(!renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 3: pending dark render 1 must remain fail-closed");
            expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 3: pending effect on render 1 must NOT request a follow-up repaint");

            expect(renderer.render(darkVm, layout),
                   "Test 3: render 2 while dark frosted effect factory is pending failed");
            expect(renderer.hasPendingHostBackdropEffect(),
                   "Test 3: render 2 must still report pending host backdrop effect (1 poll left)");
            expect(!renderer.appliedHostBackdropDark(),
                   "Test 3: appliedHostBackdropDark must remain false while pending on render 2");
            expect(!renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 3: pending dark render 2 must remain fail-closed");
            expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 3: pending effect on render 2 must NOT request a follow-up repaint");

            renderUntilHostBackdropSettled(
                renderer, darkVm, layout,
                "Test 3: render 3+ resolving pending dark frosted effect factory failed");
            expect(!renderer.hasPendingHostBackdropEffect(),
                   "Test 3: settled render must resolve pending host backdrop effect to success");
            expect(renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 3: frosted host backdrop effect must be active once pending resolves");
            expect(renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 3: luminosity-guarded host backdrop effect must be active once pending resolves");
            expect(renderer.appliedHostBackdropDark(),
                   "Test 3: appliedHostBackdropDark must promote to true once pending resolves");
            expect(renderer.lastHostBackdropTransitionOrder() == HostBackdropTransitionOrder::postPresentBind,
                   "Test 3: pending Light->Dark resolution must use postPresentBind ordering");
            expect(renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 3: resolved Light->Dark theme swap must request one follow-up repaint");
            expect(renderer.render(darkVm, layout),
                   "Test 3: follow-up dark render after pending resolution failed");
            expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 3: follow-up dark render must clear needsBackdropFollowupRepaint");
            expect(renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 3: luminosity-guarded host backdrop effect must remain active after follow-up dark render");
            expect(renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 3: follow-up dark render must be luminosity-guarded");

            // Stale Pending discard on DPI change (144 -> 96)
            renderer.setHostBackdropPendingPollsForTest(kStalePendingPolls);
            expect(renderer.render(lightVm, layout),
                   "Test 3 (stale): render 1 entering pending state for 144-DPI light effect failed");
            expect(renderer.hasPendingHostBackdropEffect(),
                   "Test 3 (stale): render 1 must report pending host backdrop effect");
            expect(renderer.appliedHostBackdropDark(),
                   "Test 3 (stale): appliedHostBackdropDark must stay true while 144-DPI light is pending");
            expect(!renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 3 (stale): pending 144-DPI light render must stay fail-closed");
            expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 3 (stale): pending 144-DPI light effect must NOT request a follow-up repaint");

            expect(renderer.resize(kWindowWidthPx, kWindowHeightPx, kWindowDpi),
                   "Test 3 (stale): resize from 144 DPI back to 96 DPI failed");
            renderer.setHostBackdropPendingPollsForTest(kNoPendingPolls);
            renderUntilHostBackdropSettled(
                renderer, lightVm, layout,
                "Test 3 (stale): 96-DPI light render after clearing pending injection failed");
            expect(!renderer.hasPendingHostBackdropEffect(),
                   "Test 3 (stale): stale 144-DPI pending factory must be discarded on 96-DPI render");
            expect(renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 3 (stale): frosted host backdrop effect must be active at 96 DPI");
            expect(renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 3 (stale): luminosity-guarded host backdrop effect must be active at 96 DPI");
            expect(renderer.appliedHostBackdropDpi() == kWindowDpi,
                   "Test 3 (stale): appliedHostBackdropDpi must update to 96 after stale discard");
            expect(!renderer.appliedHostBackdropDark(),
                   "Test 3 (stale): appliedHostBackdropDark must update to false for 96-DPI light");
            expect(renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 3 (stale): resolved 96-DPI Dark->Light theme swap must request one follow-up repaint");
            expect(renderer.render(lightVm, layout),
                   "Test 3 (stale): follow-up 96-DPI light render failed");
            expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 3 (stale): follow-up 96-DPI light render must clear follow-up repaint flag");
            expect(renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 3 (stale): luminosity-guarded host backdrop effect must remain active after follow-up 96-DPI light render");
            expect(renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 3 (stale): follow-up 96-DPI light render must be luminosity-guarded");

            // Idle never-resolving pending factory: verify bounded timer polling, zero posted follow-up repaints,
            // clean expiry to fail-closed, zero idle renders after deadline, and full recovery.
            {
                // Move to committed Dark 96 DPI so switching to Light triggers a fresh pending Light factory.
                renderUntilHostBackdropSettled(
                    renderer, darkVm, layout,
                    "Test 3 (idle): setup Dark 96-DPI render failed");
                if (renderer.consumeNeedsBackdropFollowupRepaint()) {
                    expect(renderer.render(darkVm, layout),
                           "Test 3 (idle): setup Dark 96-DPI follow-up render failed");
                }
                expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                       "Test 3 (idle): setup Dark 96-DPI must not leave pending follow-up repaint");
                expect(renderer.appliedHostBackdropDark() && renderer.appliedHostBackdropDpi() == kWindowDpi,
                       "Test 3 (idle): setup must commit Dark 96-DPI brush before idle timeout test");
                expect(renderer.lastRenderedFrameLuminosityGuarded(),
                       "Test 3 (idle): setup Dark 96-DPI frame must be luminosity-guarded");

                renderer.setPendingHostBackdropTimeoutMsForTest(kIdlePendingTimeoutMs);
                renderer.setHostBackdropPendingPollsForTest(kNeverResolvePendingPolls);

                PendingBackdropPollBudget idleBudget{};
                bool idleTimerRunning = false;
                ScopedTimerGuard idleTimerGuard(hwnd, kIdleBackdropPollTimerId, idleTimerRunning);
                int idlePollTicks = 0;
                int idleFollowupRequests = 0;

                const auto syncIdleTimer = [&]() {
                    const bool hasPending = renderer.hasPendingHostBackdropEffect();
                    const bool needTimer = idleBudget.shouldPoll(
                        hasPending, GetTickCount64(), kIdlePendingTimeoutMs);
                    if (needTimer && !idleTimerRunning) {
                        expect(SetTimer(hwnd, kIdleBackdropPollTimerId, kIdleBackdropPollIntervalMs, nullptr) != 0,
                               "Test 3 (idle): SetTimer for pending backdrop recheck failed");
                        idleTimerRunning = true;
                    } else if (!needTimer && idleTimerRunning) {
                        expect(KillTimer(hwnd, kIdleBackdropPollTimerId) != FALSE,
                               "Test 3 (idle): KillTimer for pending backdrop recheck failed");
                        idleTimerRunning = false;
                    }
                };

                const auto syncPostRenderIdleFollowup = [&]() {
                    if (renderer.consumeNeedsBackdropFollowupRepaint()) {
                        ++idleFollowupRequests;
                    }
                    if (renderer.hasPendingHostBackdropEffect() || idleBudget.isArmed()) {
                        syncIdleTimer();
                    }
                };

                const auto runIdlePumpUntil = [&](ULONGLONG untilTick, bool stopWhenTimerStops) {
                    while (GetTickCount64() < untilTick) {
                        if (stopWhenTimerStops && !idleTimerRunning) {
                            break;
                        }
                        MSG msg{};
                        bool processedAny = false;
                        for (int i = 0; i < kMaxPumpMessages && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE); ++i) {
                            processedAny = true;
                            if (msg.message == WM_QUIT) {
                                PostQuitMessage(static_cast<int>(msg.wParam));
                                return;
                            }
                            if (msg.hwnd == hwnd && msg.message == WM_TIMER
                                && msg.wParam == kIdleBackdropPollTimerId) {
                                ++idlePollTicks;
                                expect(renderer.render(lightVm, layout),
                                       "Test 3 (idle): WM_TIMER poll render for Light theme failed");
                                expect(!renderer.lastRenderedFrameLuminosityGuarded(),
                                       "Test 3 (idle): pending/timed-out Light frame must stay fail-closed");
                                syncPostRenderIdleFollowup();
                                expect(idleFollowupRequests == 0,
                                       "Test 3 (idle): pending poll tick must NEVER request a follow-up repaint");
                                syncIdleTimer();
                                continue;
                            }
                            TranslateMessage(&msg);
                            DispatchMessageW(&msg);
                        }
                        if (stopWhenTimerStops && !idleTimerRunning) {
                            break;
                        }
                        if (!processedAny) {
                            Sleep(kHostBackdropSettlePollMs);
                        }
                    }
                };

                // Initial Light theme switch enters pending state and starts the 33ms bounded poll timer.
                expect(renderer.render(lightVm, layout),
                       "Test 3 (idle): initial Light switch entering never-resolving pending state failed");
                expect(renderer.hasPendingHostBackdropEffect(),
                       "Test 3 (idle): initial Light switch must report pending host backdrop effect");
                expect(!renderer.lastRenderedFrameLuminosityGuarded(),
                       "Test 3 (idle): initial pending Light switch must remain fail-closed");
                syncPostRenderIdleFollowup();
                expect(idleFollowupRequests == 0,
                       "Test 3 (idle): initial pending Light switch must NOT post a follow-up repaint");
                expect(idleTimerRunning,
                       "Test 3 (idle): bounded pending poll timer must start while effect is pending");

                runIdlePumpUntil(GetTickCount64() + kIdleLoopSafetyTimeoutMs, true);

                expect(!idleTimerRunning,
                       "Test 3 (idle): pending poll timer must stop once 150ms deadline elapses");
                expect(idlePollTicks > 0,
                       "Test 3 (idle): idle timer loop must execute at least one WM_TIMER poll tick before expiry");
                expect(idleFollowupRequests == 0,
                       "Test 3 (idle): zero follow-up repaints may be posted across the entire pending lifetime");
                expect(!renderer.hasPendingHostBackdropEffect(),
                       "Test 3 (idle): renderer pending host backdrop effect must expire to false at 150ms deadline");
                expect(!idleBudget.shouldPoll(
                           renderer.hasPendingHostBackdropEffect(), GetTickCount64(), kIdlePendingTimeoutMs),
                       "Test 3 (idle): PendingBackdropPollBudget must stop returning true after expiry");
                expect(!renderer.lastRenderedFrameLuminosityGuarded(),
                       "Test 3 (idle): timed-out Light frame must remain fail-closed");

                // Confirm zero idle renders occur for another 150ms after the deadline expires.
                const std::uint32_t framesAtExpiry = renderer.gpuFrameCount();
                runIdlePumpUntil(GetTickCount64() + kIdlePostExpiryQuietMs, false);
                expect(renderer.gpuFrameCount() == framesAtExpiry,
                       "Test 3 (idle): zero idle renders may occur after pending deadline expires");
                expect(!idleTimerRunning && idleFollowupRequests == 0,
                       "Test 3 (idle): timer and follow-up repaints must remain completely quiet after expiry");

                // Restore production timeout & poll config, invalidate backdrop, and verify full Light 96-DPI recovery.
                renderer.setPendingHostBackdropTimeoutMsForTest(kMaxPendingHostBackdropRecheckMs);
                renderer.setHostBackdropPendingPollsForTest(kNoPendingPolls);
                renderer.invalidateWindowBackdrop();
                renderUntilHostBackdropSettled(
                    renderer, lightVm, layout,
                    "Test 3 (idle): Light 96-DPI recovery after restoring timeout/poll config failed");
                expect(renderer.consumeNeedsBackdropFollowupRepaint(),
                       "Test 3 (idle): recovered Dark->Light theme swap must request one follow-up repaint");
                expect(renderer.render(lightVm, layout),
                       "Test 3 (idle): follow-up Light 96-DPI recovery render failed");
                expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                       "Test 3 (idle): follow-up Light 96-DPI recovery render must clear follow-up flag");
                expect(!renderer.appliedHostBackdropDark(),
                       "Test 3 (idle): recovered committed brush must be Light");
                expect(renderer.appliedHostBackdropDpi() == kWindowDpi,
                       "Test 3 (idle): recovered committed brush must remain 96 DPI");
                expect(renderer.isUsingFrostedHostBackdropEffect(),
                       "Test 3 (idle): frosted host backdrop effect must recover");
                expect(renderer.isUsingLuminosityGuardedHostBackdrop(),
                       "Test 3 (idle): luminosity-guarded host backdrop effect must recover");
                expect(renderer.lastRenderedFrameLuminosityGuarded(),
                       "Test 3 (idle): recovered Light 96-DPI frame must be luminosity-guarded");
            }

            // Test 4 — Bounded put_Brush Retry, Tier Step-Down, Actual-vs-Requested Cache, & Exhaustion Cap
            const int dpiBeforePutFail = renderer.appliedHostBackdropDpi();
            const bool darkBeforePutFail = renderer.appliedHostBackdropDark();
            const std::uint32_t bindsBeforePutFail = renderer.hostBackdropBindCount();
            expect(!darkBeforePutFail && dpiBeforePutFail == kWindowDpi
                   && renderer.appliedHostBackdropActualMode() == HostBackdropEffectDegradeMode::none
                   && renderer.isUsingFrostedHostBackdropEffect()
                   && renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 4: precondition requires committed Light 96-DPI Tier-1 guarded brush");

            // 4A: 1 rejected Dark put_Brush schedules bounded follow-up retry while preserving committed Light brush.
            renderer.setSimulateHostBackdropPutBrushFailureForTest(true);
            renderUntilHostBackdropSettled(
                renderer, darkVm, layout,
                "Test 4A: render with simulated put_Brush failure must still complete safely");
            expect(renderer.isUsingWinRtComp(),
                   "Test 4A: simulated put_Brush failure must keep WinRT composition active");
            expect(renderer.lastHostBackdropBindFailed(),
                   "Test 4A: lastHostBackdropBindFailed must be true when put_Brush rejects new brush");
            expect(!renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 4A: rejected Dark frame must fall back to fail-closed wash (not luminosity-guarded)");
            expect(renderer.appliedHostBackdropDark() == darkBeforePutFail,
                   "Test 4A: appliedHostBackdropDark must preserve committed Light theme when put_Brush fails");
            expect(renderer.appliedHostBackdropDpi() == dpiBeforePutFail,
                   "Test 4A: appliedHostBackdropDpi must preserve committed 96 DPI when put_Brush fails");
            expect(renderer.appliedHostBackdropActualMode() == HostBackdropEffectDegradeMode::none,
                   "Test 4A: appliedHostBackdropActualMode must preserve committed Tier-1 none mode");
            expect(renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 4A: committed frosted host backdrop metadata must be preserved when put_Brush fails");
            expect(renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 4A: committed luminosity-guarded host backdrop metadata must be preserved when put_Brush fails");
            expect(renderer.hostBackdropBindCount() == bindsBeforePutFail,
                   "Test 4A: hostBackdropBindCount must not increment when put_Brush fails");
            expect(renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 4A: first failed put_Brush must schedule a bounded follow-up retry");

            // Switching BACK to the previously committed Light theme while the fault is still active
            // must hit Fast Path 1 with zero redundant rebind and immediately clear the failure/retry state.
            expect(renderer.render(lightVm, layout),
                   "Test 4A: returning to previously committed Light theme while put_Brush fault is active failed");
            expect(renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 4A: frosted host backdrop effect must remain active on return to committed Light theme");
            expect(renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 4A: luminosity-guarded host backdrop must remain active on return to committed Light theme");
            expect(renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 4A: returning to previously committed Light theme must render luminosity-guarded");
            expect(!renderer.appliedHostBackdropDark(),
                   "Test 4A: appliedHostBackdropDark must remain false for committed Light theme");
            expect(renderer.appliedHostBackdropDpi() == dpiBeforePutFail,
                   "Test 4A: appliedHostBackdropDpi must remain 96 on return to committed Light theme");
            expect(renderer.appliedHostBackdropActualMode() == HostBackdropEffectDegradeMode::none,
                   "Test 4A: appliedHostBackdropActualMode must remain none on committed Light fast path");
            expect(renderer.hostBackdropBindCount() == bindsBeforePutFail,
                   "Test 4A: returning to previously committed Light theme must perform zero redundant rebinds");
            expect(!renderer.lastHostBackdropBindFailed(),
                   "Test 4A: lastHostBackdropBindFailed must clear on committed Light theme fast path");
            expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 4A: returning to previously committed Light theme must not request a follow-up repaint");

            // 4B: 2 Tier-1 failures -> step-down to blurOnly (zero steady-state churn) -> same-theme/same-DPI
            // invalidateWindowBackdrop() recovers Tier-1 luminosity guard!
            renderer.setSimulateHostBackdropPutBrushFailureForTest(false);
            renderer.setSimulateHostBackdropPutBrushFailureCountForTest(kBrushBindFailuresForBlurOnlyStepDown);

            renderUntilHostBackdropSettled(
                renderer, darkVm, layout,
                "Test 4B: attempt 1 dark render with 2-failure put_Brush fault failed");
            expect(renderer.lastHostBackdropBindFailed(),
                   "Test 4B: attempt 1 must report lastHostBackdropBindFailed");
            expect(!renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 4B: attempt 1 rejected Dark frame must remain fail-closed");
            expect(renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 4B: attempt 1 failure must schedule bounded retry 2");

            renderUntilHostBackdropSettled(
                renderer, darkVm, layout,
                "Test 4B: attempt 2 dark render with 2-failure put_Brush fault failed");
            expect(renderer.lastHostBackdropBindFailed(),
                   "Test 4B: attempt 2 must report lastHostBackdropBindFailed");
            expect(!renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 4B: attempt 2 rejected Dark frame must remain fail-closed");
            expect(renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 4B: attempt 2 failure must schedule step-down attempt 3 (blurOnly)");

            renderUntilHostBackdropSettled(
                renderer, darkVm, layout,
                "Test 4B: attempt 3 blurOnly step-down render failed");
            expect(renderer.appliedHostBackdropDark(),
                   "Test 4B: attempt 3 blurOnly step-down must commit Dark theme");
            expect(renderer.appliedHostBackdropDpi() == kWindowDpi,
                   "Test 4B: attempt 3 blurOnly step-down must keep 96 DPI");
            expect(renderer.appliedHostBackdropActualMode() == HostBackdropEffectDegradeMode::blurOnly,
                   "Test 4B: attempt 3 must record actualMode == blurOnly");
            expect(renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 4B: attempt 3 blurOnly must report frosted host backdrop active");
            expect(!renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 4B: attempt 3 blurOnly must NOT report luminosity-guarded host backdrop");
            expect(!renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 4B: attempt 3 blurOnly frame must remain fail-closed");
            expect(!renderer.lastHostBackdropBindFailed(),
                   "Test 4B: attempt 3 successful blurOnly bind must clear lastHostBackdropBindFailed");
            expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 4B: settled blurOnly step-down must not request further follow-up repaints");

            const std::uint32_t bindsOnBlurOnly = renderer.hostBackdropBindCount();
            expect(renderer.render(darkVm, layout),
                   "Test 4B: steady-state dark render on settled blurOnly failed");
            expect(renderer.hostBackdropBindCount() == bindsOnBlurOnly,
                   "Test 4B: steady-state dark render on settled blurOnly must have zero rebind churn");
            expect(renderer.appliedHostBackdropActualMode() == HostBackdropEffectDegradeMode::blurOnly,
                   "Test 4B: steady-state dark render must stay on settled blurOnly until invalidated");
            expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 4B: steady-state dark render on settled blurOnly must not schedule follow-up repaint");

            renderer.invalidateWindowBackdrop();
            renderUntilHostBackdropSettled(
                renderer, darkVm, layout,
                "Test 4B: Tier-1 recovery after same-theme/same-DPI invalidateWindowBackdrop failed");
            expect(renderer.appliedHostBackdropDark() && renderer.appliedHostBackdropDpi() == kWindowDpi,
                   "Test 4B: Tier-1 recovery must stay at Dark 96 DPI");
            expect(renderer.appliedHostBackdropActualMode() == HostBackdropEffectDegradeMode::none,
                   "Test 4B: same-theme/same-DPI invalidateWindowBackdrop must recover Tier-1 none mode");
            expect(renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 4B: frosted host backdrop must remain active after Tier-1 recovery");
            expect(renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 4B: luminosity-guarded host backdrop must recover after invalidateWindowBackdrop");
            expect(renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 4B: recovered Tier-1 Dark frame must be luminosity-guarded");
            expect(renderer.hostBackdropBindCount() > bindsOnBlurOnly,
                   "Test 4B: Tier-1 recovery must rebind the upgraded brush");
            expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 4B: Tier-1 prePresent upgrade must not leave pending follow-up repaint");

            // 4B-2 (R3 Blocker 1): Pending degraded blurOnly candidate must be discarded on same-theme/same-DPI
            // invalidateWindowBackdrop() so Tier-1 luminosity guard restores immediately without binding blurOnly first.
            {
                renderer.setHostBackdropEffectDegradeModeForTest(HostBackdropEffectDegradeMode::rawHostBackdrop);
                renderUntilHostBackdropSettled(
                    renderer, darkVm, layout,
                    "Test 4B-2: precondition downgrade to rawHostBackdrop failed");
                expect(!renderer.isUsingLuminosityGuardedHostBackdrop(),
                       "Test 4B-2: precondition requires unguarded rawHostBackdrop brush");
                expect(renderer.appliedHostBackdropActualMode() == HostBackdropEffectDegradeMode::rawHostBackdrop,
                       "Test 4B-2: precondition must record actualMode == rawHostBackdrop");

                renderer.setHostBackdropEffectDegradeModeForTest(HostBackdropEffectDegradeMode::none);
                renderer.setSimulateHostBackdropPutBrushFailureCountForTest(kBrushBindFailuresForBlurOnlyStepDown);
                renderer.setHostBackdropPendingPollsForTest(kPendingSuccessPolls);

                renderUntilHostBackdropSettled(
                    renderer, darkVm, layout,
                    "Test 4B-2: attempt 1 Tier-1 put_Brush failure render failed");
                expect(renderer.lastHostBackdropBindFailed(),
                       "Test 4B-2: attempt 1 must report lastHostBackdropBindFailed");
                expect(renderer.consumeNeedsBackdropFollowupRepaint(),
                       "Test 4B-2: attempt 1 must schedule bounded retry 2");

                renderUntilHostBackdropSettled(
                    renderer, darkVm, layout,
                    "Test 4B-2: attempt 2 Tier-1 put_Brush failure render failed");
                expect(renderer.lastHostBackdropBindFailed(),
                       "Test 4B-2: attempt 2 must report lastHostBackdropBindFailed");
                expect(renderer.consumeNeedsBackdropFollowupRepaint(),
                       "Test 4B-2: attempt 2 must schedule step-down attempt 3 (blurOnly)");

                // Attempt 3 steps down to blurOnly and enters Pending (2 polls remaining).
                expect(renderer.render(darkVm, layout),
                       "Test 4B-2: attempt 3 entering Pending blurOnly state failed");
                expect(renderer.hasPendingHostBackdropEffect(),
                       "Test 4B-2: attempt 3 degraded blurOnly candidate must enter Pending");
                expect(!renderer.isUsingLuminosityGuardedHostBackdrop(),
                       "Test 4B-2: committed brush must remain unguarded while blurOnly is Pending");
                expect(!renderer.lastRenderedFrameLuminosityGuarded(),
                       "Test 4B-2: frame while blurOnly is Pending must remain fail-closed");
                expect(renderer.appliedHostBackdropActualMode() == HostBackdropEffectDegradeMode::rawHostBackdrop,
                       "Test 4B-2: committed actualMode must stay rawHostBackdrop while blurOnly is Pending");

                const std::uint32_t bindsWhileBlurOnlyPending = renderer.hostBackdropBindCount();

                // Same-theme / same-DPI invalidation (mimicking WM_THEMECHANGED) must discard the pending blurOnly candidate.
                renderer.invalidateWindowBackdrop();
                expect(!renderer.hasPendingHostBackdropEffect(),
                       "Test 4B-2: invalidateWindowBackdrop must immediately discard pending degraded blurOnly candidate");
                renderer.setHostBackdropPendingPollsForTest(kNoPendingPolls);

                renderUntilHostBackdropSettled(
                    renderer, darkVm, layout,
                    "Test 4B-2: Tier-1 recovery after discarding pending blurOnly failed");
                expect(!renderer.hasPendingHostBackdropEffect(),
                       "Test 4B-2: settled Tier-1 recovery must not leave pending effect");
                expect(renderer.appliedHostBackdropDark() && renderer.appliedHostBackdropDpi() == kWindowDpi,
                       "Test 4B-2: Tier-1 recovery must keep Dark 96 DPI");
                expect(renderer.appliedHostBackdropActualMode() == HostBackdropEffectDegradeMode::none,
                       "Test 4B-2: invalidateWindowBackdrop must restore Tier-1 none mode directly without binding blurOnly");
                expect(renderer.isUsingFrostedHostBackdropEffect(),
                       "Test 4B-2: frosted host backdrop must be active after Tier-1 recovery");
                expect(renderer.isUsingLuminosityGuardedHostBackdrop(),
                       "Test 4B-2: luminosity-guarded host backdrop must be active immediately on first invalidation");
                expect(renderer.lastRenderedFrameLuminosityGuarded(),
                       "Test 4B-2: recovered Tier-1 frame must be luminosity-guarded");
                expect(renderer.hostBackdropBindCount() == bindsWhileBlurOnlyPending + 1,
                       "Test 4B-2: must perform exactly 1 Tier-1 bind directly (never binding blurOnly first)");
                expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                       "Test 4B-2: recovered Tier-1 prePresent upgrade must not request follow-up repaint");
            }

            // 4C: Exhaust all 6 bounded retries across all 3 tiers -> zero spin & preserved Dark Tier-1 metadata.
            const std::uint32_t bindsBeforeExhaust = renderer.hostBackdropBindCount();
            renderer.setSimulateHostBackdropPutBrushFailureForTest(true);
            for (int attempt = 1; attempt <= kTotalBrushBindRetryBudget; ++attempt) {
                renderUntilHostBackdropSettled(
                    renderer, lightVm, layout,
                    "Test 4C: persistent put_Brush failure render across 3 tiers failed");
                expect(renderer.lastHostBackdropBindFailed(),
                       "Test 4C: lastHostBackdropBindFailed must be true on rejected Light bind");
                expect(!renderer.lastRenderedFrameLuminosityGuarded(),
                       "Test 4C: rejected Light frame must stay fail-closed");
                expect(renderer.appliedHostBackdropDark(),
                       "Test 4C: appliedHostBackdropDark must preserve committed Dark Tier-1 metadata");
                expect(renderer.appliedHostBackdropActualMode() == HostBackdropEffectDegradeMode::none,
                       "Test 4C: appliedHostBackdropActualMode must preserve committed Tier-1 none mode");
                expect(renderer.isUsingFrostedHostBackdropEffect()
                       && renderer.isUsingLuminosityGuardedHostBackdrop(),
                       "Test 4C: committed Dark Tier-1 metadata must stay intact across retry exhaustion");
                expect(renderer.hostBackdropBindCount() == bindsBeforeExhaust,
                       "Test 4C: hostBackdropBindCount must not increment on rejected put_Brush");

                const bool wantsRetry = renderer.consumeNeedsBackdropFollowupRepaint();
                if (attempt < kTotalBrushBindRetryBudget) {
                    expect(wantsRetry,
                           "Test 4C: put_Brush failure below 6-attempt retry cap must schedule follow-up retry");
                } else {
                    expect(!wantsRetry,
                           "Test 4C: exhausting all 6 bounded retries across 3 tiers must stop follow-up repaints (zero spin)");
                }
            }

            // Extra Light render after exhaustion must stay completely quiet (zero spin).
            expect(renderer.render(lightVm, layout),
                   "Test 4C: post-exhaustion steady Light render failed");
            expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 4C: post-exhaustion steady Light render must not schedule follow-up repaint");
            expect(renderer.hostBackdropBindCount() == bindsBeforeExhaust,
                   "Test 4C: post-exhaustion steady Light render must perform zero binds");

            // Returning to committed Dark Tier-1 while fault is STILL active must immediately recover guarded wash with zero rebind.
            expect(renderer.render(darkVm, layout),
                   "Test 4C: returning to committed Dark Tier-1 after Light exhaustion failed");
            expect(renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 4C: returning to committed Dark Tier-1 must immediately restore luminosity-guarded wash");
            expect(!renderer.lastHostBackdropBindFailed(),
                   "Test 4C: returning to committed Dark Tier-1 must clear lastHostBackdropBindFailed");
            expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 4C: returning to committed Dark Tier-1 must not schedule follow-up repaint");
            expect(renderer.hostBackdropBindCount() == bindsBeforeExhaust,
                   "Test 4C: returning to committed Dark Tier-1 must perform zero redundant rebinds");

            renderer.setSimulateHostBackdropPutBrushFailureForTest(false);

            // Test 5 — Degrade (none -> blurOnly -> rawHostBackdrop -> none) & Two-Phase Transition Order
            renderer.setHostBackdropEffectDegradeModeForTest(HostBackdropEffectDegradeMode::blurOnly);
            renderUntilHostBackdropSettled(
                renderer, darkVm, layout, "Test 5: render failed in blurOnly degrade mode");
            expect(renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 5: blurOnly degrade mode must keep frosted host backdrop effect active");
            expect(!renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 5: blurOnly degrade mode must disable luminosity-guarded clamp");
            expect(!renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 5: blurOnly degrade mode frame must be fail-closed");

            const std::uint32_t flushesBeforeRawDegrade = renderer.hostBackdropTransitionFlushCount();
            renderer.setHostBackdropEffectDegradeModeForTest(HostBackdropEffectDegradeMode::rawHostBackdrop);
            renderUntilHostBackdropSettled(
                renderer, darkVm, layout, "Test 5: render failed in rawHostBackdrop degrade mode");
            expect(!renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 5: rawHostBackdrop degrade mode must disable frosted host backdrop effect");
            expect(!renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 5: rawHostBackdrop degrade mode must disable luminosity-guarded host backdrop");
            expect(!renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 5: rawHostBackdrop degrade mode frame must be fail-closed");
            expect(renderer.lastHostBackdropTransitionOrder() == HostBackdropTransitionOrder::postPresentBind,
                   "Test 5: downgrade to rawHostBackdrop must use postPresentBind ordering");
            expectPostPresentBindOrder(
                renderer.lastRenderOpsForTest(),
                "Test 5: downgrade to rawHostBackdrop must execute present < dwmFlush < commitPostPresent");
            expect(renderer.hostBackdropTransitionFlushCount() > flushesBeforeRawDegrade,
                   "Test 5: downgrade to rawHostBackdrop must perform a transition flush");

            renderer.setHostBackdropEffectDegradeModeForTest(HostBackdropEffectDegradeMode::none);
            renderUntilHostBackdropSettled(
                renderer, darkVm, layout, "Test 5: render failed restoring default host backdrop degrade mode");
            expect(renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 5: restoring degrade mode none must re-enable frosted host backdrop effect");
            expect(renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 5: restoring degrade mode none must re-enable luminosity-guarded GammaTransfer host backdrop");
            expect(renderer.lastHostBackdropTransitionOrder() == HostBackdropTransitionOrder::prePresentBind,
                   "Test 5: upgrade from rawHostBackdrop to frosted must use prePresentBind ordering");
            expectPrePresentBindOrder(
                renderer.lastRenderOpsForTest(),
                "Test 5: upgrade from rawHostBackdrop to frosted must execute bindBrush < updateGeometry < commitPrePresent < present");
            expect(renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 5: upgraded frosted frame must be luminosity-guarded");

            // Test 6 — Transparency Off, High Contrast, DWM Opt-In/Opt-Out Failures, & Captured-Backdrop Map Failure
            const std::uint32_t flushesBeforeOpaqueOptOut = renderer.hostBackdropTransitionFlushCount();
            expect(renderer.render(opaqueDarkVm, layout),
                   "Test 6: opaque dark render (transparency off) failed");
            expect(!renderer.appliedHostBackdropDwmEnabled(),
                   "Test 6: appliedHostBackdropDwmEnabled must be false when transparency is off");
            expect(renderer.lastHostBackdropTransitionOrder() == HostBackdropTransitionOrder::postPresentBind,
                   "Test 6: transparency-off DWM opt-out must use postPresentBind ordering");
            expectPostPresentDwmOptOutOrder(
                renderer.lastRenderOpsForTest(),
                "Test 6: transparency-off DWM opt-out must execute present < dwmFlush < commitPostPresent < dwmOptOut");
            expect(renderer.hostBackdropTransitionFlushCount() > flushesBeforeOpaqueOptOut,
                   "Test 6: transparency-off DWM opt-out must flush after opaque Present");

            // Test 6B — DWM Opt-In Failure after Transparency Re-enable (must fail closed, never 0.26 wash)
            renderer.setSimulateHostBackdropDwmOptInFailureForTest(true);
            expect(renderer.render(darkVm, layout),
                   "Test 6B: render with simulated DWM opt-in failure must succeed via fail-closed fallback");
            expect(!renderer.appliedHostBackdropDwmEnabled(),
                   "Test 6B: appliedHostBackdropDwmEnabled must remain false when DWM opt-in fails");
            expect(!renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 6B: frame must NOT use guarded 0.26 wash when DWM opt-in fails");

            renderer.setSimulateHostBackdropDwmOptInFailureForTest(false);
            renderUntilHostBackdropSettled(
                renderer, darkVm, layout, "Test 6B: re-enabling transparency dark render failed after clearing opt-in fault");
            expect(renderer.appliedHostBackdropDwmEnabled(),
                   "Test 6B: appliedHostBackdropDwmEnabled must be true after clearing DWM opt-in fault");
            expect(renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 6B: frosted host backdrop effect must be active after clearing DWM opt-in fault");
            expect(renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 6B: luminosity-guarded host backdrop must be active after clearing DWM opt-in fault");
            expect(renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 6B: frame must return to luminosity-guarded palette once DWM opt-in succeeds");

            const std::uint32_t flushesBeforeHighContrastOptOut = renderer.hostBackdropTransitionFlushCount();
            expect(renderer.render(highContrastDarkVm, layout),
                   "Test 6: high-contrast dark render failed");
            expect(!renderer.appliedHostBackdropDwmEnabled(),
                   "Test 6: appliedHostBackdropDwmEnabled must be false in High Contrast mode");
            expect(renderer.lastHostBackdropTransitionOrder() == HostBackdropTransitionOrder::postPresentBind,
                   "Test 6: High Contrast DWM opt-out must use postPresentBind ordering");
            expectPostPresentDwmOptOutOrder(
                renderer.lastRenderOpsForTest(),
                "Test 6: High Contrast DWM opt-out must execute present < dwmFlush < commitPostPresent < dwmOptOut");
            expect(renderer.hostBackdropTransitionFlushCount() > flushesBeforeHighContrastOptOut,
                   "Test 6: High Contrast DWM opt-out must flush after opaque Present");

            renderUntilHostBackdropSettled(
                renderer, darkVm, layout, "Test 6: restoring transparent dark render after High Contrast failed");
            expect(renderer.appliedHostBackdropDwmEnabled(),
                   "Test 6: appliedHostBackdropDwmEnabled must be true after restoring transparent dark mode");
            expect(renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 6: frosted host backdrop effect must be active after restoring transparent dark mode");
            expect(renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 6: restored transparent dark frame must be luminosity-guarded");

            // Test 6C — Captured-Backdrop HLSL Map Failure:
            // (1) Fail-closed safety when WinRT is unguarded (rawHostBackdrop) — never leaks 0.26 wash;
            // (2) Guarded WinRT recovery & zero persistent-fault sync churn when Tier-1 guard is available.
            {
                // Part 1 (R1 Blocker 2): unguarded WinRT + solid white external backdrop + Map failure -> fail-closed.
                renderer.setHostBackdropEffectDegradeModeForTest(HostBackdropEffectDegradeMode::rawHostBackdrop);
                renderUntilHostBackdropSettled(
                    renderer, darkVm, layout,
                    "Test 6C (fail-closed): switching to rawHostBackdrop before Capture test failed");
                expect(!renderer.isUsingLuminosityGuardedHostBackdrop(),
                       "Test 6C (fail-closed): precondition requires unguarded rawHostBackdrop brush");

                expect(renderer.setSolidExternalBackdropForTest(
                           kWhiteChannelByte, kWhiteChannelByte, kWhiteChannelByte),
                       "Test 6C: attaching solid white external backdrop texture failed");
                expect(renderer.render(darkVm, layout),
                       "Test 6C (fail-closed): captured-backdrop dark render failed");
                expect(renderer.lastRenderedFrameLuminosityGuarded(),
                       "Test 6C (fail-closed): confirmed captured-backdrop HLSL pass must report luminosity-guarded");

                renderer.setSimulateLiquidCbMapFailureForTest(true);
                expect(renderer.render(darkVm, layout),
                       "Test 6C (fail-closed): dark render with simulated HLSL Map failure must succeed via D2D fallback");
                expect(!renderer.lastRenderedFrameLuminosityGuarded(),
                       "Test 6C (fail-closed): failed captured-backdrop HLSL pass over unguarded WinRT must NOT use guarded 0.26 wash");
                expect(!renderer.isUsingLuminosityGuardedHostBackdrop(),
                       "Test 6C (fail-closed): rawHostBackdrop must remain unguarded during Map failure");

                renderer.setSimulateLiquidCbMapFailureForTest(false);
                expect(renderer.render(darkVm, layout),
                       "Test 6C (fail-closed): captured-backdrop dark recovery render failed after clearing Map fault");
                expect(renderer.lastRenderedFrameLuminosityGuarded(),
                       "Test 6C (fail-closed): recovered captured-backdrop HLSL pass must restore luminosity-guarded state");

                // Part 2 (R3 Blocker 2): Tier-1 none mode + Capture active (WinRT hidden) + persistent Map failure ->
                // cleanly binds & reuses WinRT luminosity guard with ZERO extra DwmFlush() / commitPostPresent churn.
                renderer.setHostBackdropEffectDegradeModeForTest(HostBackdropEffectDegradeMode::none);
                renderer.setSimulateLiquidCbMapFailureForTest(true);

                renderUntilHostBackdropSettled(
                    renderer, darkVm, layout,
                    "Test 6C (guarded recovery): initial Map failure fallback to Tier-1 WinRT guard failed");
                if (!renderer.lastRenderedFrameLuminosityGuarded()) {
                    expect(renderer.consumeNeedsBackdropFollowupRepaint(),
                           "Test 6C (guarded recovery): fail-closed WinRT fallback frame must schedule one follow-up repaint");
                    expect(renderer.render(darkVm, layout),
                           "Test 6C (guarded recovery): follow-up repaint after WinRT guard commit failed");
                }
                expect(renderer.isUsingFrostedHostBackdropEffect(),
                       "Test 6C (guarded recovery): frosted host backdrop must be active after Map failure fallback");
                expect(renderer.isUsingLuminosityGuardedHostBackdrop(),
                       "Test 6C (guarded recovery): Tier-1 luminosity guard must be committed after Map failure fallback");
                expect(renderer.lastRenderedFrameLuminosityGuarded(),
                       "Test 6C (guarded recovery): frame must render luminosity-guarded 0.26 wash over committed WinRT guard");
                expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                       "Test 6C (guarded recovery): settled WinRT guard fallback must clear follow-up repaint flag");

                const std::uint32_t flushesAfterFault1 = renderer.hostBackdropTransitionFlushCount();
                const std::uint32_t bindsAfterFault1 = renderer.hostBackdropBindCount();

                for (int frameIdx = 0; frameIdx < kPersistentMapFaultFrames; ++frameIdx) {
                    expect(renderer.render(darkVm, layout),
                           "Test 6C (persistent fault): consecutive Map-failure render failed");
                    expect(renderer.hostBackdropTransitionFlushCount() == flushesAfterFault1,
                           "Test 6C (persistent fault): persistent Map failures must execute ZERO extra DwmFlush() calls");
                    expect(renderer.hostBackdropBindCount() == bindsAfterFault1,
                           "Test 6C (persistent fault): persistent Map failures must perform ZERO redundant brush rebinds");
                    expect(renderer.lastRenderedFrameLuminosityGuarded(),
                           "Test 6C (persistent fault): every persistent Map-failure frame must reuse committed WinRT guard");
                    expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                           "Test 6C (persistent fault): persistent Map-failure frames must not request follow-up repaints");
                    const auto& persistentOps = renderer.lastRenderOpsForTest();
                    expect(!findOpIndex(persistentOps, HostBackdropOp::dwmFlush).has_value(),
                           "Test 6C (persistent fault): lastRenderOps must not record HostBackdropOp::dwmFlush");
                    expect(!findOpIndex(persistentOps, HostBackdropOp::commitPostPresent).has_value(),
                           "Test 6C (persistent fault): lastRenderOps must not record HostBackdropOp::commitPostPresent");
                    expect(!findOpIndex(persistentOps, HostBackdropOp::commitPrePresent).has_value(),
                           "Test 6C (persistent fault): lastRenderOps must not record HostBackdropOp::commitPrePresent");
                }

                renderer.setSimulateLiquidCbMapFailureForTest(false);
                expect(renderer.render(darkVm, layout),
                       "Test 6C: captured-backdrop dark recovery render failed after clearing persistent Map fault");
                expect(renderer.lastRenderedFrameLuminosityGuarded(),
                       "Test 6C: recovered captured-backdrop HLSL pass must restore luminosity-guarded state");

                renderer.clearExternalBackdropTexture();
                renderUntilHostBackdropSettled(
                    renderer, darkVm, layout,
                    "Test 6C: restoring WinRT host backdrop dark render after clearing external backdrop failed");
                expect(renderer.appliedHostBackdropDwmEnabled(),
                       "Test 6C: appliedHostBackdropDwmEnabled must remain true after clearing external backdrop");
                expect(renderer.isUsingFrostedHostBackdropEffect(),
                       "Test 6C: frosted host backdrop effect must remain active after clearing external backdrop");
                expect(renderer.isUsingLuminosityGuardedHostBackdrop(),
                       "Test 6C: luminosity-guarded host backdrop must remain active after clearing external backdrop");
                expect(renderer.lastRenderedFrameLuminosityGuarded(),
                       "Test 6C: WinRT host backdrop frame must be luminosity-guarded after clearing external backdrop");
            }

            // Test 6D — DWM Opt-Out Failure & Bounded Retry (3 total failures then zero-flush cap on frames 4..6)
            const std::uint32_t flushesBeforeOptOutFault = renderer.hostBackdropTransitionFlushCount();
            renderer.setSimulateHostBackdropDwmOptOutFailureForTest(true);
            for (int attempt = 1; attempt <= kMaxDwmOptOutRetryFailures; ++attempt) {
                expect(renderer.render(opaqueDarkVm, layout),
                       "Test 6D: opaque dark render with simulated DWM opt-out failure failed");
                expect(renderer.appliedHostBackdropDwmEnabled(),
                       "Test 6D: appliedHostBackdropDwmEnabled must stay truthfully true when DWM opt-out fails");
                expect(renderer.hostBackdropTransitionFlushCount()
                       == flushesBeforeOptOutFault + static_cast<std::uint32_t>(attempt),
                       "Test 6D: DWM opt-out attempts 1..3 must each perform exactly one transition flush");
                const bool wantsRetry = renderer.consumeNeedsBackdropFollowupRepaint();
                if (attempt < kMaxDwmOptOutRetryFailures) {
                    expect(wantsRetry,
                           "Test 6D: DWM opt-out failure below retry budget must schedule a follow-up retry");
                } else {
                    expect(!wantsRetry,
                           "Test 6D: DWM opt-out failure at retry limit must stop scheduling retries (no spin)");
                }
            }

            // Frames 4, 5, 6 under persistent DWM opt-out failure must execute ZERO DwmFlush(),
            // ZERO commitPostPresent, ZERO dwmOptOut, and ZERO follow-up repaints.
            for (int postCapFrame = 1; postCapFrame <= kDwmOptOutPostCapFrames; ++postCapFrame) {
                expect(renderer.render(opaqueDarkVm, layout),
                       "Test 6D: post-cap opaque dark render (frames 4..6) failed");
                expect(renderer.appliedHostBackdropDwmEnabled(),
                       "Test 6D: appliedHostBackdropDwmEnabled must remain truthfully true on post-cap frames");
                expect(renderer.hostBackdropTransitionFlushCount()
                       == flushesBeforeOptOutFault + static_cast<std::uint32_t>(kMaxDwmOptOutRetryFailures),
                       "Test 6D: post-cap opaque frames 4..6 must execute ZERO additional DwmFlush() calls");
                expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                       "Test 6D: post-cap opaque frames 4..6 must not schedule follow-up repaints");
                const auto& postCapOps = renderer.lastRenderOpsForTest();
                expect(!findOpIndex(postCapOps, HostBackdropOp::dwmFlush).has_value(),
                       "Test 6D: post-cap opaque frames 4..6 must not record HostBackdropOp::dwmFlush");
                expect(!findOpIndex(postCapOps, HostBackdropOp::commitPostPresent).has_value(),
                       "Test 6D: post-cap opaque frames 4..6 must not record HostBackdropOp::commitPostPresent");
                expect(!findOpIndex(postCapOps, HostBackdropOp::dwmOptOut).has_value(),
                       "Test 6D: post-cap opaque frames 4..6 must not record HostBackdropOp::dwmOptOut");
            }

            renderer.setSimulateHostBackdropDwmOptOutFailureForTest(false);
            renderer.invalidateWindowBackdrop();
            expect(renderer.render(opaqueDarkVm, layout),
                   "Test 6D: opaque dark render after clearing DWM opt-out fault failed");
            expect(!renderer.appliedHostBackdropDwmEnabled(),
                   "Test 6D: appliedHostBackdropDwmEnabled must become false after clearing DWM opt-out fault");
            expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 6D: successful DWM opt-out must clear follow-up repaint flag");
            expectPostPresentDwmOptOutOrder(
                renderer.lastRenderOpsForTest(),
                "Test 6D: recovered DWM opt-out must execute present < dwmFlush < commitPostPresent < dwmOptOut");

            renderUntilHostBackdropSettled(
                renderer, darkVm, layout,
                "Test 6D: restoring transparent dark render after DWM opt-out recovery failed");
            expect(renderer.appliedHostBackdropDwmEnabled(),
                   "Test 6D: appliedHostBackdropDwmEnabled must restore to true for dark transparent frame");
            expect(renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 6D: frosted host backdrop effect must remain active after Test 6D");
            expect(renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 6D: luminosity-guarded host backdrop must remain active after Test 6D");
            expect(renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 6D: restored dark transparent frame must be luminosity-guarded");

            // Test 7 — Simulated Present / Flush / Commit Failure Safety (isolated per-fault renderers)
            verifySimulatedRenderFault(SimulatedRenderFault::present, "Present");
            verifySimulatedRenderFault(SimulatedRenderFault::flush, "Flush");
            verifySimulatedRenderFault(SimulatedRenderFault::commit, "Commit");

            // Test 8 — clearPresentedFrame() -> Immediate-Success Atomic Hidden Reveal Recovery
            expect(renderer.isUsingWinRtComp(),
                   "Test 8: main lifecycle renderer must stay in WinRT before clearPresentedFrame");
            expect(SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, kHideWindowFlags) != FALSE,
                   "Test 8: SetWindowPos(SWP_HIDEWINDOW) failed");
            pumpMessages();

            expect(renderer.clearPresentedFrame(),
                   "Test 8: clearPresentedFrame failed on hidden WinRT window");
            expect(!renderer.hasPresentedFrame(),
                   "Test 8: hasPresentedFrame must be false after clearPresentedFrame");
            expect(!renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 8: lastRenderedFrameLuminosityGuarded must be false after clearPresentedFrame");
            expect(renderer.presentedFrameClearCount() == kExpectedClearCount,
                   "Test 8: presentedFrameClearCount must increment to 1");

            expect(SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, kShowWindowFlags) != FALSE,
                   "Test 8: SetWindowPos(SWP_SHOWWINDOW) failed");
            pumpMessages();

            // Warmed-up cached Dark 96-DPI brush must complete atomicHiddenReveal immediately on the first frame.
            expect(renderer.render(darkVm, layout),
                   "Test 8: immediate dark transparent atomicHiddenReveal after clearPresentedFrame failed");
            expect(!renderer.hasPendingHostBackdropEffect(),
                   "Test 8: warmed-up cached brush must not re-enter pending after clearPresentedFrame");
            expect(renderer.hasPresentedFrame(),
                   "Test 8: hasPresentedFrame must be true after clearPresentedFrame recovery");
            expect(renderer.lastHostBackdropTransitionOrder() == HostBackdropTransitionOrder::atomicHiddenReveal,
                   "Test 8: post-clearPresentedFrame reveal must record atomicHiddenReveal");
            {
                const auto& ops = renderer.lastRenderOpsForTest();
                const auto idxPresent = findOpIndex(ops, HostBackdropOp::present);
                const auto idxAtomicReveal = findOpIndex(ops, HostBackdropOp::commitAtomicHiddenReveal);
                const auto idxPreCommit = findOpIndex(ops, HostBackdropOp::commitPrePresent);
                expect(idxPresent.has_value() && idxAtomicReveal.has_value() && *idxPresent < *idxAtomicReveal,
                       "Test 8: post-clearPresentedFrame atomicHiddenReveal must execute present < commitAtomicHiddenReveal");
                expect(!idxPreCommit.has_value(),
                       "Test 8: post-clearPresentedFrame atomicHiddenReveal must not record commitPrePresent");
            }
            expect(renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 8: warmed-up post-clearPresentedFrame atomicHiddenReveal must be luminosity-guarded");
            expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 8: post-clearPresentedFrame atomicHiddenReveal must not request a follow-up repaint");
            expect(renderer.isUsingWinRtComp(),
                   "Test 8: WinRT composition must remain active after clearPresentedFrame recovery");
            expect(renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 8: frosted host backdrop effect must be active after clearPresentedFrame recovery");
            expect(renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 8: luminosity-guarded host backdrop effect must be active after clearPresentedFrame recovery");
            expect(renderer.appliedHostBackdropDwmEnabled(),
                   "Test 8: appliedHostBackdropDwmEnabled must be true after clearPresentedFrame recovery");

            renderer.shutdown();
            std::cout << "WinRT frosted host backdrop lifecycle test passed on active WinRT composition path.\n";
        } catch (...) {
            threadError = std::current_exception();
        }
    });
    worker.join();
    if (threadError) {
        std::rethrow_exception(threadError);
    }
}

[[nodiscard]] bool isSystemTransparencyReadyForAppTest() noexcept {
    DWORD val = 1;
    DWORD len = sizeof(val);
    bool transparent = true;
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"EnableTransparency",
                     RRF_RT_REG_DWORD,
                     nullptr,
                     &val,
                     &len) == ERROR_SUCCESS) {
        transparent = (val != 0);
    }
    HIGHCONTRASTW hc{};
    hc.cbSize = sizeof(hc);
    const bool highContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0) != FALSE
        && ((hc.dwFlags & HCF_HIGHCONTRASTON) != 0);
    return transparent && !highContrast;
}

[[nodiscard]] std::wstring resolveSiblingAppExePath() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD copied = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        expect(copied > 0, "GetModuleFileNameW failed while locating KeyboardClean.exe");
        if (copied < path.size()) {
            path.resize(copied);
            break;
        }
        path.resize(path.size() * 2);
    }
    const std::size_t slashPos = path.find_last_of(L"\\/");
    expect(slashPos != std::wstring::npos, "Module path lacked directory separator");
    path.resize(slashPos + 1);
    path += kAppExeFileName;
    const DWORD attrs = GetFileAttributesW(path.c_str());
    expect(attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0,
           "Sibling KeyboardClean.exe not found next to test executable");
    return path;
}

[[nodiscard]] HWND findWindowForPid(DWORD targetPid) noexcept {
    struct SearchCtx {
        DWORD pid = 0;
        HWND hwnd = nullptr;
    } ctx{targetPid, nullptr};

    EnumWindows(
        [](HWND hwnd, LPARAM lParam) -> BOOL {
            auto* c = reinterpret_cast<SearchCtx*>(lParam);
            DWORD winPid = 0;
            GetWindowThreadProcessId(hwnd, &winPid);
            if (winPid != c->pid || IsWindowVisible(hwnd) == FALSE) {
                return TRUE;
            }
            wchar_t cls[128]{};
            if (GetClassNameW(hwnd, cls, ARRAYSIZE(cls)) <= 0) {
                return TRUE;
            }
            if (std::wstring_view(cls) == clean::windowClass) {
                c->hwnd = hwnd;
                return FALSE;
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    return ctx.hwnd;
}

class ScopedChildAppProcess {
public:
    ScopedChildAppProcess(const std::wstring& exePath, const std::wstring& args) {
        std::wstring cmdLine = L"\"" + exePath + L"\" " + args;
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        expect(CreateProcessW(
                   exePath.c_str(),
                   cmdLine.data(),
                   nullptr,
                   nullptr,
                   FALSE,
                   0,
                   nullptr,
                   nullptr,
                   &si,
                   &pi) != FALSE,
               "CreateProcessW failed for KeyboardClean.exe child process");
        CloseHandle(pi.hThread);
        process_ = pi.hProcess;
        pid_ = pi.dwProcessId;
    }

    ~ScopedChildAppProcess() {
        if (process_ == nullptr) {
            return;
        }
        if (WaitForSingleObject(process_, 0) == WAIT_TIMEOUT) {
            HWND target = hwnd_ ? hwnd_ : findWindowForPid(pid_);
            if (target != nullptr) {
                PostMessageW(target, WM_COMMAND, static_cast<WPARAM>(clean::trayExit), 0);
                (void)WaitForSingleObject(process_, kAppCloseTimeoutMs);
            }
            if (WaitForSingleObject(process_, 0) == WAIT_TIMEOUT) {
                TerminateProcess(process_, 1u);
                (void)WaitForSingleObject(process_, kAppTerminateWaitMs);
            }
        }
        CloseHandle(process_);
        process_ = nullptr;
    }

    ScopedChildAppProcess(const ScopedChildAppProcess&) = delete;
    ScopedChildAppProcess& operator=(const ScopedChildAppProcess&) = delete;

    [[nodiscard]] DWORD pid() const noexcept { return pid_; }

    void trackWindow(HWND hwnd) noexcept { hwnd_ = hwnd; }

    [[nodiscard]] bool hasExited(DWORD& exitCodeOut) const noexcept {
        if (process_ == nullptr) {
            return true;
        }
        if (WaitForSingleObject(process_, 0) != WAIT_OBJECT_0) {
            return false;
        }
        exitCodeOut = 0;
        (void)GetExitCodeProcess(process_, &exitCodeOut);
        return true;
    }

    [[nodiscard]] DWORD closeGracefullyAndWait(HWND hwnd, const char* context) {
        hwnd_ = hwnd;
        expect(PostMessageW(hwnd, WM_COMMAND, static_cast<WPARAM>(clean::trayExit), 0) != FALSE,
               context);
        const DWORD waitRes = WaitForSingleObject(process_, kAppCloseTimeoutMs);
        expect(waitRes == WAIT_OBJECT_0, context);
        DWORD exitCode = 1;
        expect(GetExitCodeProcess(process_, &exitCode) != FALSE, context);
        CloseHandle(process_);
        process_ = nullptr;
        hwnd_ = nullptr;
        return exitCode;
    }

private:
    HANDLE process_ = nullptr;
    DWORD pid_ = 0;
    HWND hwnd_ = nullptr;
};

[[nodiscard]] LRESULT queryChildState(HWND hwnd, TestStateQuery query) noexcept {
    DWORD_PTR result = 0;
    if (SendMessageTimeoutW(hwnd, clean::queryTestStateMessage, static_cast<WPARAM>(query), 0,
                            SMTO_ABORTIFHUNG | SMTO_BLOCK, kAppQueryTimeoutMs, &result) == 0) {
        return static_cast<LRESULT>(-1);
    }
    return static_cast<LRESULT>(result);
}

void testAppMessageLoopPutBrushRecovery() {
    DWORD sessionId = 0;
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &sessionId) || sessionId == 0) {
        std::cout << "App message-loop put_Brush recovery test skipped: running in non-interactive session 0.\n";
        return;
    }
    if (!isSystemTransparencyReadyForAppTest()) {
        std::cout << "App message-loop put_Brush recovery test skipped: system transparency off or high contrast on.\n";
        return;
    }

    const std::wstring exePath = resolveSiblingAppExePath();
    const std::wstring selfPidStr = std::to_wstring(GetCurrentProcessId());

    const auto waitForVisibleAppWindow = [](ScopedChildAppProcess& child, const char* context) -> HWND {
        const ULONGLONG deadline = GetTickCount64() + kAppLaunchTimeoutMs;
        while (GetTickCount64() < deadline) {
            DWORD earlyExit = 0;
            if (child.hasExited(earlyExit)) {
                throw std::runtime_error(
                    std::string(context) + " (child exited early with code " + std::to_string(earlyExit) + ")");
            }
            HWND hwnd = findWindowForPid(child.pid());
            if (hwnd != nullptr && queryChildState(hwnd, queryRendererInitialized) == 1) {
                child.trackWindow(hwnd);
                return hwnd;
            }
            Sleep(kAppStatePollMs);
        }
        throw std::runtime_error(context);
    };

    const auto waitForCondition = [](ScopedChildAppProcess& child, auto predicate, const char* context) {
        const ULONGLONG deadline = GetTickCount64() + kAppLaunchTimeoutMs;
        while (GetTickCount64() < deadline) {
            DWORD earlyExit = 0;
            if (child.hasExited(earlyExit)) {
                throw std::runtime_error(
                    std::string(context) + " (child exited early with code " + std::to_string(earlyExit) + ")");
            }
            if (predicate()) {
                return;
            }
            Sleep(kAppStatePollMs);
        }
        expect(predicate(), context);
    };

    // Sub-case 1: 1 transient put_Brush failure -> completely idle App recovers Tier-1 luminosity guard automatically.
    {
        const std::wstring args = L"--no-autostart --test-hooks --test-instance-suffix "
            + std::wstring(kAppSuffixTransientPrefix) + selfPidStr
            + L" --test-disable-backdrop-capture --test-fail-put-brush-count "
            + std::to_wstring(kAppChildFailCountTransient);
        ScopedChildAppProcess child(exePath, args);
        HWND appHwnd = waitForVisibleAppWindow(
            child, "App message-loop test (sub-case 1): timed out waiting for visible KeyboardClean window");

        const bool usingWinRt = (queryChildState(appHwnd, queryUsingWinRtComp) == 1);
        if (GlassRenderer::isWin11HostBackdropSupported()) {
            expect(usingWinRt,
                   "App message-loop test (sub-case 1): expected active WinRT composition on Windows 11");
        }
        if (!usingWinRt) {
            const DWORD exitCode = child.closeGracefullyAndWait(
                appHwnd, "App message-loop test (sub-case 1): failed to close child when skipping non-WinRT host");
            expect(exitCode == kAppExpectedExitCode,
                   "App message-loop test (sub-case 1): child exit code must be 0 when skipping");
            std::cout << "App message-loop put_Brush recovery test skipped: WinRT composition unavailable.\n";
            return;
        }

        // Send ZERO paint/click/window messages; verify App's own posted follow-up repaint recovers Tier-1 guard.
        waitForCondition(
            child,
            [appHwnd]() {
                return queryChildState(appHwnd, queryUsingLuminosityGuardedHostBackdrop) == 1
                    && queryChildState(appHwnd, queryLastRenderedFrameLuminosityGuarded) == 1
                    && queryChildState(appHwnd, queryUsingFrostedHostBackdropEffect) == 1
                    && queryChildState(appHwnd, queryHostBackdropBindCount) >= 1
                    && queryChildState(appHwnd, queryHasPendingHostBackdropEffect) == 0;
            },
            "App message-loop test (sub-case 1): idle App failed to recover Tier-1 luminosity guard after 1 put_Brush failure");

        const DWORD exitCode = child.closeGracefullyAndWait(
            appHwnd, "App message-loop test (sub-case 1): child did not exit cleanly on trayExit");
        expect(exitCode == kAppExpectedExitCode,
               "App message-loop test (sub-case 1): child exited with non-zero exit code");
    }

    // Sub-case 2: 2 Tier-1 failures -> idle App settles cleanly on blurOnly with zero spin ->
    // WM_THEMECHANGED at the exact same theme & DPI recovers Tier-1 luminosity guard!
    {
        const std::wstring args = L"--no-autostart --test-hooks --test-instance-suffix "
            + std::wstring(kAppSuffixStepDownPrefix) + selfPidStr
            + L" --test-disable-backdrop-capture --test-fail-put-brush-count "
            + std::to_wstring(kAppChildFailCountStepDown);
        ScopedChildAppProcess child(exePath, args);
        HWND appHwnd = waitForVisibleAppWindow(
            child, "App message-loop test (sub-case 2): timed out waiting for visible KeyboardClean window");

        expect(queryChildState(appHwnd, queryUsingWinRtComp) == 1,
               "App message-loop test (sub-case 2): expected active WinRT composition");

        waitForCondition(
            child,
            [appHwnd]() {
                return queryChildState(appHwnd, queryUsingFrostedHostBackdropEffect) == 1
                    && queryChildState(appHwnd, queryUsingLuminosityGuardedHostBackdrop) == 0
                    && queryChildState(appHwnd, queryLastRenderedFrameLuminosityGuarded) == 0
                    && queryChildState(appHwnd, queryHasPendingHostBackdropEffect) == 0
                    && queryChildState(appHwnd, queryHostBackdropBindCount) >= 1;
            },
            "App message-loop test (sub-case 2): idle App failed to settle on blurOnly after 2 Tier-1 put_Brush failures");

        // Allow any immediate window-creation paint to finish, then confirm zero idle frame spin over 200ms.
        Sleep(kAppIdleSettleMs);
        const LRESULT framesBefore = queryChildState(appHwnd, queryGpuFrameCount);
        Sleep(kAppIdleSpinCheckMs);
        const LRESULT framesAfter = queryChildState(appHwnd, queryGpuFrameCount);
        expect(framesBefore >= 0 && framesAfter == framesBefore,
               "App message-loop test (sub-case 2): settled blurOnly App spun extra GPU frames while idle");

        const LRESULT bindsBeforeTheme = queryChildState(appHwnd, queryHostBackdropBindCount);
        expect(bindsBeforeTheme >= 1,
               "App message-loop test (sub-case 2): queryHostBackdropBindCount failed before WM_THEMECHANGED");
        DWORD_PTR themeChangeRes = 0;
        expect(SendMessageTimeoutW(appHwnd, WM_THEMECHANGED, 0, 0,
                                   SMTO_ABORTIFHUNG | SMTO_BLOCK, kAppQueryTimeoutMs, &themeChangeRes) != 0,
               "App message-loop test (sub-case 2): SendMessageTimeoutW(WM_THEMECHANGED) timed out");

        waitForCondition(
            child,
            [appHwnd, bindsBeforeTheme]() {
                return queryChildState(appHwnd, queryUsingLuminosityGuardedHostBackdrop) == 1
                    && queryChildState(appHwnd, queryLastRenderedFrameLuminosityGuarded) == 1
                    && queryChildState(appHwnd, queryUsingFrostedHostBackdropEffect) == 1
                    && queryChildState(appHwnd, queryHasPendingHostBackdropEffect) == 0
                    && queryChildState(appHwnd, queryHostBackdropBindCount) > bindsBeforeTheme;
            },
            "App message-loop test (sub-case 2): WM_THEMECHANGED at same theme & DPI failed to recover Tier-1 luminosity guard");

        const DWORD exitCode = child.closeGracefullyAndWait(
            appHwnd, "App message-loop test (sub-case 2): child did not exit cleanly on trayExit");
        expect(exitCode == kAppExpectedExitCode,
               "App message-loop test (sub-case 2): child exited with non-zero exit code");
    }

    std::cout << "App message-loop put_Brush recovery test passed (sub-cases 1 & 2).\n";
}

void testProductionWinRtEffectGraphParityWithWarp() {
    ScopedRuntimeInit runtimeInit;

    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0};
    expect(SUCCEEDED(D3D11CreateDevice(
               nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
               levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
               dev.put(), nullptr, ctx.put())) && dev && ctx,
           "WARP D3D11 device creation failed for production WinRT effect graph parity test");

    ComPtr<ID3D11VertexShader> vs;
    ComPtr<ID3D11PixelShader> ps;
    expect(SUCCEEDED(dev->CreateVertexShader(
               kLiquidGlassVSBytecode, sizeof(kLiquidGlassVSBytecode), nullptr, vs.put()))
           && SUCCEEDED(dev->CreatePixelShader(
               kLiquidGlassPSBytecode, sizeof(kLiquidGlassPSBytecode), nullptr, ps.put())),
           "Precompiled LiquidGlass HLSL shader creation failed");

    D3D11_SAMPLER_DESC sampDesc{};
    sampDesc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.MaxLOD = D3D11_FLOAT32_MAX;
    ComPtr<ID3D11SamplerState> sampler;
    expect(SUCCEEDED(dev->CreateSamplerState(&sampDesc, sampler.put())) && sampler,
           "WARP sampler creation failed");

    D3D11_BLEND_DESC blendDesc{};
    blendDesc.RenderTarget[0].BlendEnable = FALSE;
    blendDesc.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ComPtr<ID3D11BlendState> blend;
    expect(SUCCEEDED(dev->CreateBlendState(&blendDesc, blend.put())) && blend,
           "WARP blend state creation failed");

    D3D11_TEXTURE2D_DESC rtDesc{};
    rtDesc.Width = static_cast<UINT>(kParityFrameWidthPx);
    rtDesc.Height = static_cast<UINT>(kParityFrameHeightPx);
    rtDesc.MipLevels = 1;
    rtDesc.ArraySize = 1;
    rtDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    rtDesc.SampleDesc.Count = 1;
    rtDesc.Usage = D3D11_USAGE_DEFAULT;
    rtDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> rtTex;
    ComPtr<ID3D11RenderTargetView> rtv;
    expect(SUCCEEDED(dev->CreateTexture2D(&rtDesc, nullptr, rtTex.put()))
           && SUCCEEDED(dev->CreateRenderTargetView(rtTex.get(), nullptr, rtv.put())),
           "WARP render target creation failed");

    D3D11_TEXTURE2D_DESC stagingDesc = rtDesc;
    stagingDesc.Usage = D3D11_USAGE_STAGING;
    stagingDesc.BindFlags = 0;
    stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> stagingTex;
    expect(SUCCEEDED(dev->CreateTexture2D(&stagingDesc, nullptr, stagingTex.put())) && stagingTex,
           "WARP staging texture creation failed");

    D3D11_BUFFER_DESC cbDesc{};
    cbDesc.ByteWidth = static_cast<UINT>((sizeof(LiquidGlassCB) + kConstantBufferAlignMask) & ~kConstantBufferAlignMask);
    cbDesc.Usage = D3D11_USAGE_DYNAMIC;
    cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ComPtr<ID3D11Buffer> dynCb;
    expect(SUCCEEDED(dev->CreateBuffer(&cbDesc, nullptr, dynCb.put())) && dynCb,
           "WARP constant buffer creation failed");

    D3D11_TEXTURE2D_DESC bgDesc{};
    bgDesc.Width = 1;
    bgDesc.Height = 1;
    bgDesc.MipLevels = 1;
    bgDesc.ArraySize = 1;
    bgDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    bgDesc.SampleDesc.Count = 1;
    bgDesc.Usage = D3D11_USAGE_DYNAMIC;
    bgDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    bgDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ComPtr<ID3D11Texture2D> bgTex;
    ComPtr<ID3D11ShaderResourceView> bgSrv;
    expect(SUCCEEDED(dev->CreateTexture2D(&bgDesc, nullptr, bgTex.put()))
           && SUCCEEDED(dev->CreateShaderResourceView(bgTex.get(), nullptr, bgSrv.put())),
           "WARP uniform backdrop texture creation failed");

    constexpr float kClearZero[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    const D3D11_VIEWPORT fullVp{
        0.0f, 0.0f,
        static_cast<float>(kParityFrameWidthPx),
        static_cast<float>(kParityFrameHeightPx),
        0.0f, 1.0f
    };

    const auto uploadUniformBackdrop = [&](std::uint8_t r, std::uint8_t g, std::uint8_t b) {
        D3D11_MAPPED_SUBRESOURCE bgMap{};
        expect(SUCCEEDED(ctx->Map(bgTex.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &bgMap)),
               "WARP uniform backdrop Map failed");
        const std::uint8_t bgra[kBgraBytesPerPixel] = {b, g, r, kOpaqueAlpha};
        std::memcpy(bgMap.pData, bgra, sizeof(bgra));
        ctx->Unmap(bgTex.get(), 0);
    };

    const auto renderWarpFrame = [&](const LiquidGlassCB& cbData, bool bindBg,
                                     std::vector<std::uint8_t>& outBgra) {
        D3D11_MAPPED_SUBRESOURCE cbMap{};
        expect(SUCCEEDED(ctx->Map(dynCb.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &cbMap)),
               "WARP constant buffer Map failed");
        std::memcpy(cbMap.pData, &cbData, sizeof(cbData));
        ctx->Unmap(dynCb.get(), 0);

        ID3D11RenderTargetView* rtvPtr = rtv.get();
        ID3D11Buffer* cbPtr = dynCb.get();
        ID3D11SamplerState* sampPtr = sampler.get();
        ID3D11ShaderResourceView* srvPtr = bindBg ? bgSrv.get() : nullptr;

        ctx->ClearRenderTargetView(rtvPtr, kClearZero);
        ctx->OMSetRenderTargets(1, &rtvPtr, nullptr);
        ctx->OMSetBlendState(blend.get(), kClearZero, kFullSampleMask);
        ctx->RSSetViewports(1, &fullVp);
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(vs.get(), nullptr, 0);
        ctx->PSSetShader(ps.get(), nullptr, 0);
        ctx->PSSetConstantBuffers(0, 1, &cbPtr);
        ctx->PSSetSamplers(0, 1, &sampPtr);
        ctx->PSSetShaderResources(0, 1, &srvPtr);
        ctx->Draw(kFullscreenTriangleVertices, 0);

        ID3D11ShaderResourceView* nullSrv = nullptr;
        ctx->PSSetShaderResources(0, 1, &nullSrv);
        ctx->CopyResource(stagingTex.get(), rtTex.get());

        D3D11_MAPPED_SUBRESOURCE map{};
        expect(SUCCEEDED(ctx->Map(stagingTex.get(), 0, D3D11_MAP_READ, 0, &map)),
               "WARP staging texture Map failed");
        const std::size_t rowBytes = static_cast<std::size_t>(kParityFrameWidthPx) * kBgraBytesPerPixel;
        outBgra.resize(static_cast<std::size_t>(kParityFrameHeightPx) * rowBytes);
        const auto* srcBase = static_cast<const std::uint8_t*>(map.pData);
        for (int y = 0; y < kParityFrameHeightPx; ++y) {
            std::memcpy(&outBgra[static_cast<std::size_t>(y) * rowBytes],
                        srcBase + static_cast<std::size_t>(y) * map.RowPitch,
                        rowBytes);
        }
        ctx->Unmap(stagingTex.get(), 0);
    };

    const GlassLayout layout = GlassLayout::compute(
        static_cast<float>(kParityFrameWidthPx),
        static_cast<float>(kParityFrameHeightPx),
        Phase::ready,
        LockTargets::both(),
        AppPage::main,
        false,
        true);

    const auto makeParityCb = [&](bool isDark, bool hasBg, bool winRtGuard) {
        LiquidGlassCB cb{};
        cb.windowMetrics[0] = static_cast<float>(kParityFrameWidthPx);
        cb.windowMetrics[1] = static_cast<float>(kParityFrameHeightPx);
        cb.windowMetrics[2] = kDefaultDpiScale;
        cb.backdropUV[2] = kFullUvScale;
        cb.backdropUV[3] = kFullUvScale;
        cb.slabRect[0] = layout.slabRect.left;
        cb.slabRect[1] = layout.slabRect.top;
        cb.slabRect[2] = layout.slabRect.right;
        cb.slabRect[3] = layout.slabRect.bottom;
        cb.slabParams[0] = layout.slabRadius;
        cb.slabParams[1] = isDark ? 1.0f : 0.0f;
        cb.slabParams[2] = hasBg ? 1.0f : 0.0f;
        cb.slabParams[3] = winRtGuard ? 1.0f : 0.0f;
        return cb;
    };

    const std::size_t patchByteCount =
        static_cast<std::size_t>(kGraphPatchSizePx)
        * static_cast<std::size_t>(kGraphPatchSizePx)
        * kBgraBytesPerPixel;
    const std::size_t centerPixelOffset =
        (static_cast<std::size_t>(kGraphPatchCenterPx) * static_cast<std::size_t>(kGraphPatchSizePx)
         + static_cast<std::size_t>(kGraphPatchCenterPx)) * kBgraBytesPerPixel;

    std::vector<std::uint8_t> solidPatch(patchByteCount, 0u);
    std::vector<std::uint8_t> graphOut;
    std::vector<std::uint8_t> guardedFrame;
    std::vector<std::uint8_t> captureFrame;

    // Build 128x128 vertical half-black (x < 64) / half-white (x >= 64) split patch for GaussianBlur verification.
    std::vector<std::uint8_t> splitPatch(patchByteCount, kOpaqueAlpha);
    for (int y = 0; y < kGraphPatchSizePx; ++y) {
        for (int x = 0; x < kGraphPatchSizePx; ++x) {
            const std::uint8_t tone = (x < kGraphPatchCenterPx) ? kBlackChannelByte : kWhiteChannelByte;
            const std::size_t off =
                (static_cast<std::size_t>(y) * static_cast<std::size_t>(kGraphPatchSizePx)
                 + static_cast<std::size_t>(x)) * kBgraBytesPerPixel;
            splitPatch[off + kBgraBlueOffset] = tone;
            splitPatch[off + kBgraGreenOffset] = tone;
            splitPatch[off + kBgraRedOffset] = tone;
            splitPatch[off + kBgraAlphaOffset] = kOpaqueAlpha;
        }
    }

    for (bool isDark : {true, false}) {
        const LiquidGlassCB cbGuarded = makeParityCb(isDark, false, true);
        const LiquidGlassCB cbCapture = makeParityCb(isDark, true, false);
        renderWarpFrame(cbGuarded, false, guardedFrame);

        for (std::uint32_t hex : kProductionGraphParityHexes) {
            const std::uint8_t r = static_cast<std::uint8_t>((hex >> 16) & 0xFFu);
            const std::uint8_t g = static_cast<std::uint8_t>((hex >> 8) & 0xFFu);
            const std::uint8_t b = static_cast<std::uint8_t>(hex & 0xFFu);

            for (std::size_t i = 0; i < patchByteCount; i += kBgraBytesPerPixel) {
                solidPatch[i + kBgraBlueOffset] = b;
                solidPatch[i + kBgraGreenOffset] = g;
                solidPatch[i + kBgraRedOffset] = r;
                solidPatch[i + kBgraAlphaOffset] = kOpaqueAlpha;
            }

            expect(GlassRenderer::evaluateProductionHostBackdropGraphForTest(
                       isDark, kWindowDpi, solidPatch.data(),
                       kGraphPatchSizePx, kGraphPatchSizePx, graphOut),
                   isDark ? "Production WinRT OpticsFxNode graph evaluation failed for Dark solid patch"
                          : "Production WinRT OpticsFxNode graph evaluation failed for Light solid patch");
            expect(graphOut.size() == patchByteCount,
                   "Production WinRT OpticsFxNode graph returned unexpected BGRA buffer size");
            expect(graphOut[centerPixelOffset + kBgraAlphaOffset] == kOpaqueAlpha,
                   "Production WinRT OpticsFxNode graph center pixel must remain opaque");

            const float graphB = static_cast<float>(graphOut[centerPixelOffset + kBgraBlueOffset]) / kChannelMaxFloat;
            const float graphG = static_cast<float>(graphOut[centerPixelOffset + kBgraGreenOffset]) / kChannelMaxFloat;
            const float graphR = static_cast<float>(graphOut[centerPixelOffset + kBgraRedOffset]) / kChannelMaxFloat;

            uploadUniformBackdrop(r, g, b);
            renderWarpFrame(cbCapture, true, captureFrame);

            std::size_t interiorPixelCount = 0;
            float maxChannelDelta = 0.0f;
            for (int y = 0; y < kParityFrameHeightPx; ++y) {
                const float py = static_cast<float>(y) + kPixelCenterOffset;
                for (int x = 0; x < kParityFrameWidthPx; ++x) {
                    const float px = static_cast<float>(x) + kPixelCenterOffset;
                    if (sdRoundedBoxDip(px, py, layout.slabRect, layout.slabRadius) > -kParitySlabInteriorInsetDip) {
                        continue;
                    }
                    ++interiorPixelCount;
                    const std::size_t off =
                        (static_cast<std::size_t>(y) * static_cast<std::size_t>(kParityFrameWidthPx)
                         + static_cast<std::size_t>(x)) * kBgraBytesPerPixel;
                    const float aG = static_cast<float>(guardedFrame[off + kBgraAlphaOffset]) / kChannelMaxFloat;
                    const float invAG = 1.0f - aG;
                    const float compR = std::clamp(
                        static_cast<float>(guardedFrame[off + kBgraRedOffset]) / kChannelMaxFloat + invAG * graphR, 0.0f, 1.0f);
                    const float compG = std::clamp(
                        static_cast<float>(guardedFrame[off + kBgraGreenOffset]) / kChannelMaxFloat + invAG * graphG, 0.0f, 1.0f);
                    const float compB = std::clamp(
                        static_cast<float>(guardedFrame[off + kBgraBlueOffset]) / kChannelMaxFloat + invAG * graphB, 0.0f, 1.0f);

                    const float capR = static_cast<float>(captureFrame[off + kBgraRedOffset]) / kChannelMaxFloat;
                    const float capG = static_cast<float>(captureFrame[off + kBgraGreenOffset]) / kChannelMaxFloat;
                    const float capB = static_cast<float>(captureFrame[off + kBgraBlueOffset]) / kChannelMaxFloat;

                    maxChannelDelta = std::max(maxChannelDelta, std::fabs(capR - compR));
                    maxChannelDelta = std::max(maxChannelDelta, std::fabs(capG - compG));
                    maxChannelDelta = std::max(maxChannelDelta, std::fabs(capB - compB));
                }
            }
            expect(interiorPixelCount > 0u,
                   "Production WinRT effect graph parity scan found zero slab interior pixels");
            expect(maxChannelDelta <= kMaxParityChannelDelta,
                   isDark ? "Dark production WinRT OpticsFxNode graph vs WARP HLSL slab parity exceeded 2/255"
                          : "Light production WinRT OpticsFxNode graph vs WARP HLSL slab parity exceeded 2/255");
        }

        // Verify CLSID_D2D1GaussianBlur produces a smooth monotonic transition across x = 56..72 on split patch.
        std::vector<std::uint8_t> splitOut;
        expect(GlassRenderer::evaluateProductionHostBackdropGraphForTest(
                   isDark, kWindowDpi, splitPatch.data(),
                   kGraphPatchSizePx, kGraphPatchSizePx, splitOut),
               isDark ? "Production WinRT OpticsFxNode graph evaluation failed for Dark split patch"
                      : "Production WinRT OpticsFxNode graph evaluation failed for Light split patch");
        expect(splitOut.size() == patchByteCount,
               "Production WinRT OpticsFxNode split patch returned unexpected BGRA buffer size");

        const auto sampleCenterRowChannel = [&](int x, std::size_t channelOffset) -> int {
            const std::size_t off =
                (static_cast<std::size_t>(kGraphPatchCenterPx) * static_cast<std::size_t>(kGraphPatchSizePx)
                 + static_cast<std::size_t>(x)) * kBgraBytesPerPixel;
            return static_cast<int>(splitOut[off + channelOffset]);
        };

        const int farLeftG = sampleCenterRowChannel(kBlurFarLeftX, kBgraGreenOffset);
        const int farRightG = sampleCenterRowChannel(kBlurFarRightX, kBgraGreenOffset);
        const int scanStartG = sampleCenterRowChannel(kBlurScanStartX, kBgraGreenOffset);
        const int scanEndG = sampleCenterRowChannel(kBlurScanEndX, kBgraGreenOffset);
        expect(scanStartG > farLeftG && scanEndG < farRightG,
               "GaussianBlur split transition across x=56..72 must sit strictly inside far-field plateaus");
        expect((scanEndG - scanStartG) >= kMinBlurRampSpan,
               "GaussianBlur split transition span across x=56..72 was unexpectedly flat");

        int distinctLevels = 1;
        for (int x = kBlurScanStartX + 1; x <= kBlurScanEndX; ++x) {
            for (std::size_t ch = 0; ch < kBgraRgbChannelCount; ++ch) {
                const int prev = sampleCenterRowChannel(x - 1, ch);
                const int cur = sampleCenterRowChannel(x, ch);
                expect(cur >= prev,
                       "GaussianBlur split transition across x=56..72 must be monotonically non-decreasing");
                expect((cur - prev) <= kMaxBlurAdjacentStepDelta,
                       "GaussianBlur split transition across x=56..72 showed an unblurred step jump");
            }
            if (sampleCenterRowChannel(x, kBgraGreenOffset) > sampleCenterRowChannel(x - 1, kBgraGreenOffset)) {
                ++distinctLevels;
            }
        }
        expect(distinctLevels >= kMinBlurDistinctLevels,
               "GaussianBlur split transition across x=56..72 lacked smooth intermediate blur levels");
    }

    // 100% (96 DPI) & 150% (144 DPI) Split-Edge Spread Checks:
    // Compare Production WinRT OpticsFxNode (256x128) against Precompiled WARP HLSL Capture shader
    // (680x588 at 96 DPI and 1020x882 at 144 DPI with full mipmaps) for both Dark and Light themes.
    const auto renderWarpSplitCaptureFrame = [&](bool isDark, int dpi, int widthPx, int heightPx,
                                                 std::vector<std::uint8_t>& outBgra) {
        D3D11_TEXTURE2D_DESC splitRtDesc{};
        splitRtDesc.Width = static_cast<UINT>(widthPx);
        splitRtDesc.Height = static_cast<UINT>(heightPx);
        splitRtDesc.MipLevels = 1;
        splitRtDesc.ArraySize = 1;
        splitRtDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        splitRtDesc.SampleDesc.Count = 1;
        splitRtDesc.Usage = D3D11_USAGE_DEFAULT;
        splitRtDesc.BindFlags = D3D11_BIND_RENDER_TARGET;
        ComPtr<ID3D11Texture2D> splitRtTex;
        ComPtr<ID3D11RenderTargetView> splitRtv;
        expect(SUCCEEDED(dev->CreateTexture2D(&splitRtDesc, nullptr, splitRtTex.put()))
               && SUCCEEDED(dev->CreateRenderTargetView(splitRtTex.get(), nullptr, splitRtv.put())),
               "WARP split capture RT creation failed");

        D3D11_TEXTURE2D_DESC splitStgDesc = splitRtDesc;
        splitStgDesc.Usage = D3D11_USAGE_STAGING;
        splitStgDesc.BindFlags = 0;
        splitStgDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> splitStgTex;
        expect(SUCCEEDED(dev->CreateTexture2D(&splitStgDesc, nullptr, splitStgTex.put())) && splitStgTex,
               "WARP split capture staging texture creation failed");

        D3D11_TEXTURE2D_DESC splitBgDesc{};
        splitBgDesc.Width = static_cast<UINT>(widthPx);
        splitBgDesc.Height = static_cast<UINT>(heightPx);
        splitBgDesc.MipLevels = 0;
        splitBgDesc.ArraySize = 1;
        splitBgDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        splitBgDesc.SampleDesc.Count = 1;
        splitBgDesc.Usage = D3D11_USAGE_DEFAULT;
        splitBgDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        splitBgDesc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        ComPtr<ID3D11Texture2D> splitBgTex;
        ComPtr<ID3D11ShaderResourceView> splitBgSrv;
        expect(SUCCEEDED(dev->CreateTexture2D(&splitBgDesc, nullptr, splitBgTex.put()))
               && SUCCEEDED(dev->CreateShaderResourceView(splitBgTex.get(), nullptr, splitBgSrv.put())),
               "WARP mipmapped split backdrop texture creation failed");

        const int seamPx = widthPx / 2;
        const std::size_t rowBytes = static_cast<std::size_t>(widthPx) * kBgraBytesPerPixel;
        std::vector<std::uint8_t> splitBgPixels(static_cast<std::size_t>(heightPx) * rowBytes, kOpaqueAlpha);
        for (int y = 0; y < heightPx; ++y) {
            const std::size_t rowOff = static_cast<std::size_t>(y) * rowBytes;
            for (int x = 0; x < widthPx; ++x) {
                const std::uint8_t tone = (x < seamPx) ? kBlackChannelByte : kWhiteChannelByte;
                const std::size_t pxOff = rowOff + static_cast<std::size_t>(x) * kBgraBytesPerPixel;
                splitBgPixels[pxOff + kBgraBlueOffset] = tone;
                splitBgPixels[pxOff + kBgraGreenOffset] = tone;
                splitBgPixels[pxOff + kBgraRedOffset] = tone;
                splitBgPixels[pxOff + kBgraAlphaOffset] = kOpaqueAlpha;
            }
        }
        ctx->UpdateSubresource(splitBgTex.get(), 0, nullptr, splitBgPixels.data(), static_cast<UINT>(rowBytes), 0);
        ctx->GenerateMips(splitBgSrv.get());

        LiquidGlassCB cb = makeParityCb(isDark, true, false);
        cb.windowMetrics[2] = static_cast<float>(dpi) / kDpiBaseFloat;
        D3D11_MAPPED_SUBRESOURCE cbMap{};
        expect(SUCCEEDED(ctx->Map(dynCb.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &cbMap)),
               "WARP split capture CB Map failed");
        std::memcpy(cbMap.pData, &cb, sizeof(cb));
        ctx->Unmap(dynCb.get(), 0);

        const D3D11_VIEWPORT vp{
            0.0f, 0.0f, static_cast<float>(widthPx), static_cast<float>(heightPx), 0.0f, 1.0f
        };
        ID3D11RenderTargetView* rtvPtr = splitRtv.get();
        ID3D11Buffer* cbPtr = dynCb.get();
        ID3D11SamplerState* sampPtr = sampler.get();
        ID3D11ShaderResourceView* srvPtr = splitBgSrv.get();

        ctx->ClearRenderTargetView(rtvPtr, kClearZero);
        ctx->OMSetRenderTargets(1, &rtvPtr, nullptr);
        ctx->OMSetBlendState(blend.get(), kClearZero, kFullSampleMask);
        ctx->RSSetViewports(1, &vp);
        ctx->IASetInputLayout(nullptr);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        ctx->VSSetShader(vs.get(), nullptr, 0);
        ctx->PSSetShader(ps.get(), nullptr, 0);
        ctx->PSSetConstantBuffers(0, 1, &cbPtr);
        ctx->PSSetSamplers(0, 1, &sampPtr);
        ctx->PSSetShaderResources(0, 1, &srvPtr);
        ctx->Draw(kFullscreenTriangleVertices, 0);

        ID3D11ShaderResourceView* nullSrv = nullptr;
        ctx->PSSetShaderResources(0, 1, &nullSrv);
        ID3D11RenderTargetView* nullRtv = nullptr;
        ctx->OMSetRenderTargets(1, &nullRtv, nullptr);
        ctx->CopyResource(splitStgTex.get(), splitRtTex.get());

        D3D11_MAPPED_SUBRESOURCE map{};
        expect(SUCCEEDED(ctx->Map(splitStgTex.get(), 0, D3D11_MAP_READ, 0, &map)),
               "WARP split capture staging Map failed");
        outBgra.resize(static_cast<std::size_t>(heightPx) * rowBytes);
        const auto* srcBase = static_cast<const std::uint8_t*>(map.pData);
        for (int y = 0; y < heightPx; ++y) {
            std::memcpy(&outBgra[static_cast<std::size_t>(y) * rowBytes],
                        srcBase + static_cast<std::size_t>(y) * map.RowPitch,
                        rowBytes);
        }
        ctx->Unmap(splitStgTex.get(), 0);
    };

    const std::size_t split256Bytes =
        static_cast<std::size_t>(kSplitEdgePatchWidthPx)
        * static_cast<std::size_t>(kSplitEdgePatchHeightPx)
        * kBgraBytesPerPixel;
    std::vector<std::uint8_t> splitPatch256(split256Bytes, kOpaqueAlpha);
    for (int y = 0; y < kSplitEdgePatchHeightPx; ++y) {
        const std::size_t rowOff =
            static_cast<std::size_t>(y) * static_cast<std::size_t>(kSplitEdgePatchWidthPx) * kBgraBytesPerPixel;
        for (int x = 0; x < kSplitEdgePatchWidthPx; ++x) {
            const std::uint8_t tone = (x < kSplitEdgeSeamX) ? kBlackChannelByte : kWhiteChannelByte;
            const std::size_t pxOff = rowOff + static_cast<std::size_t>(x) * kBgraBytesPerPixel;
            splitPatch256[pxOff + kBgraBlueOffset] = tone;
            splitPatch256[pxOff + kBgraGreenOffset] = tone;
            splitPatch256[pxOff + kBgraRedOffset] = tone;
            splitPatch256[pxOff + kBgraAlphaOffset] = kOpaqueAlpha;
        }
    }

    for (bool isDark : {true, false}) {
        const char* themeLabel = isDark ? "Dark" : "Light";
        double winRtSpreadDip96 = 0.0;
        double winRtSpreadDip144 = 0.0;
        double captureSpreadDip96 = 0.0;
        double captureSpreadDip144 = 0.0;

        for (int dpi : {kWindowDpi, kHighDpi}) {
            const double scale = static_cast<double>(dpi) / static_cast<double>(kDpiBaseFloat);
            const int frameW = (dpi == kWindowDpi) ? kParityFrameWidthPx : kParityFrameWidth144Px;
            const int frameH = (dpi == kWindowDpi) ? kParityFrameHeightPx : kParityFrameHeight144Px;

            std::vector<std::uint8_t> winRtSplitOut;
            expect(GlassRenderer::evaluateProductionHostBackdropGraphForTest(
                       isDark, dpi, splitPatch256.data(),
                       kSplitEdgePatchWidthPx, kSplitEdgePatchHeightPx, winRtSplitOut),
                   "Production WinRT OpticsFxNode 256x128 split evaluation failed");
            const std::vector<double> winRtProfile = extractHorizontalLumaProfile(
                winRtSplitOut, kSplitEdgePatchWidthPx, kSplitEdgePatchHeightPx,
                kSplitEdgeBandTopY, kSplitEdgeBandBottomY);
            const EdgeSpreadMetrics winRtEdge = measureEdgeSpread10To90(
                winRtProfile,
                kSplitEdgeLeftPlateauBegin, kSplitEdgeLeftPlateauEnd,
                kSplitEdgeRightPlateauBegin, kSplitEdgeRightPlateauEnd,
                "Production WinRT OpticsFxNode split-edge 10%-90% spread measurement failed");
            const double winRtSpreadDip = winRtEdge.spreadPx / scale;
            expect(winRtSpreadDip >= kWinRtMinSpreadDip && winRtSpreadDip <= kWinRtMaxSpreadDip,
                   "Production WinRT OpticsFxNode split-edge spreadDip fell outside [16.0, 34.0] DIP");

            std::vector<std::uint8_t> warpSplitOut;
            renderWarpSplitCaptureFrame(isDark, dpi, frameW, frameH, warpSplitOut);
            const int centerY = frameH / 2;
            const int halfBandPx = static_cast<int>(std::lround(static_cast<double>(kWarpSplitBandHalfHeightDip) * scale));
            const std::vector<double> warpProfile = extractHorizontalLumaProfile(
                warpSplitOut, frameW, frameH, centerY - halfBandPx, centerY + halfBandPx);
            const int leftBeginPx = static_cast<int>(std::lround(static_cast<double>(kWarpSplitLeftPlateauBeginDip) * scale));
            const int leftEndPx = static_cast<int>(std::lround(static_cast<double>(kWarpSplitLeftPlateauEndDip) * scale));
            const int rightBeginPx = static_cast<int>(std::lround(static_cast<double>(kWarpSplitRightPlateauBeginDip) * scale));
            const int rightEndPx = static_cast<int>(std::lround(static_cast<double>(kWarpSplitRightPlateauEndDip) * scale));
            const EdgeSpreadMetrics warpEdge = measureEdgeSpread10To90(
                warpProfile, leftBeginPx, leftEndPx, rightBeginPx, rightEndPx,
                "WARP HLSL Capture split-edge 10%-90% spread measurement failed");
            const double captureSpreadDip = warpEdge.spreadPx / scale;

            expect(std::fabs(winRtSpreadDip - captureSpreadDip) <= kMaxWinRtVsCaptureSpreadDeltaDip,
                   "WinRT OpticsFxNode vs WARP HLSL Capture split-edge spreadDip delta exceeded 3.5 DIP");

            if (dpi == kWindowDpi) {
                winRtSpreadDip96 = winRtSpreadDip;
                captureSpreadDip96 = captureSpreadDip;
            } else {
                winRtSpreadDip144 = winRtSpreadDip;
                captureSpreadDip144 = captureSpreadDip;
            }

            std::cout << std::fixed << std::setprecision(2)
                      << "Split-edge blur spread [" << themeLabel << ", " << dpi << " DPI]: "
                      << "WinRT=" << winRtEdge.spreadPx << " px (" << winRtSpreadDip << " DIP), "
                      << "WARP Capture=" << warpEdge.spreadPx << " px (" << captureSpreadDip << " DIP), "
                      << "delta=" << std::fabs(winRtSpreadDip - captureSpreadDip) << " DIP\n";
        }

        expect(std::fabs(winRtSpreadDip144 - winRtSpreadDip96) <= kMaxWinRtDpiSpreadDeltaDip,
               "Production WinRT OpticsFxNode 144-DPI vs 96-DPI spreadDip scaling delta exceeded 1.5 DIP");
        expect(std::fabs(captureSpreadDip144 - captureSpreadDip96) <= kMaxWarpDpiSpreadDeltaDip,
               "WARP HLSL Capture 144-DPI vs 96-DPI spreadDip scaling delta exceeded 2.5 DIP");
    }

    std::cout << "Production WinRT OpticsFxNode graph vs WARP HLSL parity and GaussianBlur test passed.\n";
}

struct CalibBgPaintState {
    bool solidFill = false;
    COLORREF solidColor = RGB(kBlackChannelByte, kBlackChannelByte, kBlackChannelByte);
};

LRESULT CALLBACK calibSplitBgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_ERASEBKGND) {
        return 1;
    }
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        if (dc != nullptr) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const auto* bgState = reinterpret_cast<const CalibBgPaintState*>(
                GetWindowLongPtrW(hwnd, GWLP_USERDATA));
            if (bgState != nullptr && bgState->solidFill) {
                HBRUSH solidBrush = CreateSolidBrush(bgState->solidColor);
                if (solidBrush) {
                    FillRect(dc, &rc, solidBrush);
                    DeleteObject(solidBrush);
                }
            } else {
                const int midX = rc.right / 2;
                const RECT leftRc{0, 0, midX, rc.bottom};
                const RECT rightRc{midX, 0, rc.right, rc.bottom};
                HBRUSH blackBrush = CreateSolidBrush(RGB(kBlackChannelByte, kBlackChannelByte, kBlackChannelByte));
                HBRUSH whiteBrush = CreateSolidBrush(RGB(kWhiteChannelByte, kWhiteChannelByte, kWhiteChannelByte));
                if (blackBrush) {
                    FillRect(dc, &leftRc, blackBrush);
                    DeleteObject(blackBrush);
                }
                if (whiteBrush) {
                    FillRect(dc, &rightRc, whiteBrush);
                    DeleteObject(whiteBrush);
                }
            }
            EndPaint(hwnd, &ps);
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK calibTargetProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_ERASEBKGND) {
        return 1;
    }
    if (msg == kCalibBackdropReadyMsg) {
        auto* notified = reinterpret_cast<bool*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (notified != nullptr) {
            *notified = true;
        }
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

struct RgbMean {
    double r = 0.0;
    double g = 0.0;
    double b = 0.0;
};

[[nodiscard]] double maxRgbChannelDelta(const RgbMean& a, const RgbMean& b) noexcept {
    return std::max(std::fabs(a.r - b.r), std::max(std::fabs(a.g - b.g), std::fabs(a.b - b.b)));
}

struct CalibModeSample {
    RgbMean leftRgb{};
    RgbMean rightRgb{};
    double leftLuma = 0.0;
    double rightLuma = 0.0;
    double relX10 = 0.0;
    double relX90 = 0.0;
    double spreadPx = 0.0;
    double spreadDip = 0.0;
    bool guarded = false;
    bool captureUploaded = false;
};

struct CalibTriple {
    CalibModeSample bareHostBackdrop{};
    CalibModeSample winRtFrosted{};
    CalibModeSample liveCaptureHlsl{};
};

struct CalibDpiPair {
    CalibTriple dpi96{};
    CalibTriple dpi144{};
};

struct CalibSolidColorSpec {
    const char* label = nullptr;
    std::uint32_t hex = 0;
};

struct CalibSolidPatchResult {
    const char* colorLabel = nullptr;
    const char* themeLabel = nullptr;
    RgbMean winRtRgb{};
    RgbMean captureRgb{};
    double maxDeltaRgb = 0.0;
    bool winRtGuarded = false;
    bool captureUploaded = false;
    bool captureGuarded = false;
};

[[nodiscard]] double computeCalibMaxWinRtSpreadPx(double bareSpreadPx, int dpi, bool isDark) noexcept {
    const double scale = static_cast<double>(dpi) / static_cast<double>(kDpiBaseFloat);
    const double baseQuadraturePx = std::hypot(bareSpreadPx, kCalibOwnGaussianSpreadDip * scale);
    return isDark
        ? (baseQuadraturePx * kCalibWinRtDarkGammaStretch + kCalibWinRtDarkUpperMarginPx)
        : (baseQuadraturePx + kCalibWinRtLightUpperMarginPx);
}

[[nodiscard]] RgbMean computeRgbBandMean(
    const std::vector<std::uint8_t>& bgra,
    int width,
    int height,
    int xBegin,
    int xEnd) {
    expect(width > 0 && height > 0 && xBegin >= 0 && xEnd > xBegin && xEnd <= width,
           "Invalid horizontal range in computeRgbBandMean");
    double rSum = 0.0;
    double gSum = 0.0;
    double bSum = 0.0;
    const double count = static_cast<double>(height) * static_cast<double>(xEnd - xBegin);
    for (int y = 0; y < height; ++y) {
        const std::size_t rowOff =
            static_cast<std::size_t>(y) * static_cast<std::size_t>(width) * kBgraBytesPerPixel;
        for (int x = xBegin; x < xEnd; ++x) {
            const std::size_t pxOff = rowOff + static_cast<std::size_t>(x) * kBgraBytesPerPixel;
            bSum += static_cast<double>(bgra[pxOff + kBgraBlueOffset]);
            gSum += static_cast<double>(bgra[pxOff + kBgraGreenOffset]);
            rSum += static_cast<double>(bgra[pxOff + kBgraRedOffset]);
        }
    }
    return {rSum / count, gSum / count, bSum / count};
}

void captureScreenStripBgra(int screenX, int screenY, int width, int height, std::vector<std::uint8_t>& outBgra) {
    expect(width > 0 && height > 0, "Invalid dimensions in captureScreenStripBgra");

    struct ScopedScreenDc {
        HDC dc = nullptr;
        ~ScopedScreenDc() { if (dc) ReleaseDC(nullptr, dc); }
    } screenDc{GetDC(nullptr)};
    expect(screenDc.dc != nullptr, "GetDC(nullptr) failed in captureScreenStripBgra");

    struct ScopedMemDc {
        HDC dc = nullptr;
        ~ScopedMemDc() { if (dc) DeleteDC(dc); }
    } memDc{CreateCompatibleDC(screenDc.dc)};
    expect(memDc.dc != nullptr, "CreateCompatibleDC failed in captureScreenStripBgra");

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    struct ScopedDib {
        HBITMAP bmp = nullptr;
        ~ScopedDib() { if (bmp) DeleteObject(bmp); }
    } dib{CreateDIBSection(screenDc.dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0)};
    expect(dib.bmp != nullptr && bits != nullptr, "CreateDIBSection failed in captureScreenStripBgra");

    struct ScopedSelect {
        HDC dc = nullptr;
        HGDIOBJ old = nullptr;
        ~ScopedSelect() { if (dc && old) SelectObject(dc, old); }
    } oldObj{memDc.dc, SelectObject(memDc.dc, dib.bmp)};
    expect(oldObj.old != nullptr, "SelectObject failed in captureScreenStripBgra");

    if (BitBlt(memDc.dc, 0, 0, width, height, screenDc.dc, screenX, screenY, SRCCOPY) == FALSE) {
        const DWORD err = GetLastError();
        throw std::runtime_error(
            "BitBlt screen capture failed in captureScreenStripBgra (GetLastError=" + std::to_string(err) + ")");
    }
    expect(GdiFlush() != FALSE, "GdiFlush failed after screen capture BitBlt");

    const std::size_t byteCount =
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * kBgraBytesPerPixel;
    outBgra.resize(byteCount);
    std::memcpy(outBgra.data(), bits, byteCount);
}

void runLiveDwmBlurCalibration(const char* outPath) {
    expect(outPath != nullptr && outPath[0] != '\0', "Missing output path for --calibrate-blur");
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    ScopedRuntimeInit runtimeInit;

    const HMONITOR primaryMon = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO monInfo{};
    monInfo.cbSize = sizeof(monInfo);
    expect(GetMonitorInfoW(primaryMon, &monInfo) != FALSE,
           "GetMonitorInfoW failed during live DWM blur calibration");

    const int monW = monInfo.rcMonitor.right - monInfo.rcMonitor.left;
    const int monH = monInfo.rcMonitor.bottom - monInfo.rcMonitor.top;
    const int seamX = monInfo.rcMonitor.left + monW / 2;
    const int seamY = monInfo.rcMonitor.top + monH / 2;
    const int bgW = std::min(kCalibBgWidthPx, monW) & ~1;
    const int bgH = std::min(kCalibBgHeightPx, monH) & ~1;
    const int bgLeft = seamX - bgW / 2;
    const int bgTop = seamY - bgH / 2;

    HINSTANCE instance = GetModuleHandleW(nullptr);
    ScopedWindowClass bgClass(instance, calibSplitBgProc, kCalibBgWindowClassName);
    ScopedWindowClass targetClass(instance, calibTargetProc, kCalibTargetWindowClassName);

    constexpr DWORD kCalibExStyle = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    constexpr DWORD kCalibStyle = WS_POPUP | WS_VISIBLE;

    CalibBgPaintState bgPaintState{};
    ScopedHwnd bgWindow(CreateWindowExW(
        kCalibExStyle,
        kCalibBgWindowClassName,
        kCalibBgWindowTitle,
        kCalibStyle,
        bgLeft,
        bgTop,
        bgW,
        bgH,
        nullptr,
        nullptr,
        instance,
        nullptr));
    HWND bgHwnd = bgWindow.get();
    SetWindowLongPtrW(bgHwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&bgPaintState));
    expect(SetWindowPos(bgHwnd, HWND_TOPMOST, bgLeft, bgTop, bgW, bgH, SWP_NOACTIVATE | SWP_SHOWWINDOW) != FALSE,
           "SetWindowPos failed for split-backdrop calibration window");
    InvalidateRect(bgHwnd, nullptr, FALSE);
    UpdateWindow(bgHwnd);
    pumpMessages();
    (void)DwmFlush();
    Sleep(kCalibBgSettleSleepMs);

    const int initW = kParityFrameWidthPx;
    const int initH = kParityFrameHeightPx;
    bool backdropNotified = false;
    ScopedHwnd targetWindow(CreateWindowExW(
        kCalibExStyle,
        kCalibTargetWindowClassName,
        kCalibTargetWindowTitle,
        kCalibStyle,
        seamX - initW / 2,
        seamY - initH / 2,
        initW,
        initH,
        nullptr,
        nullptr,
        instance,
        nullptr));
    HWND targetHwnd = targetWindow.get();
    SetWindowLongPtrW(targetHwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&backdropNotified));
    const UINT hostHwndDpi = GetDpiForWindow(targetHwnd);
    expect(SetWindowPos(targetHwnd, HWND_TOPMOST,
                        seamX - initW / 2, seamY - initH / 2, initW, initH,
                        SWP_NOACTIVATE | SWP_SHOWWINDOW) != FALSE,
           "SetWindowPos failed for target calibration window");
    expect(SetWindowPos(bgHwnd, targetHwnd, bgLeft, bgTop, bgW, bgH,
                        SWP_NOACTIVATE | SWP_SHOWWINDOW) != FALSE,
           "SetWindowPos failed placing split-backdrop directly behind target calibration window");
    pumpMessages();

    GlassRenderer renderer;
    expect(renderer.initialize(targetHwnd, initW, initH, kWindowDpi),
           "GlassRenderer::initialize failed during live DWM blur calibration");
    expect(renderer.isUsingWinRtComp(),
           "Live DWM blur calibration requires active WinRT composition on Windows 11");
    renderer.setBackdropFrameNotificationMessage(kCalibBackdropReadyMsg);

    const GlassLayout layout = GlassLayout::compute(
        static_cast<float>(kParityFrameWidthPx),
        static_cast<float>(kParityFrameHeightPx),
        Phase::ready,
        LockTargets::both(),
        AppPage::main,
        false,
        false);
    const float bandTopDip = layout.primaryActionRect.bottom + kCalibBandCtaPadDip;
    const float bandBottomDip = layout.footerRect.top - kCalibBandFooterPadDip;
    expect(bandBottomDip - bandTopDip >= kCalibMinBandHeightDip
           && bandTopDip > layout.slabRect.top
           && bandBottomDip < layout.slabRect.bottom,
           "Unobstructed slab calibration band validation failed");

    std::ostringstream report;
    report << std::fixed << std::setprecision(kCalibReportDecimalPrecision);
    report << "=== KeyboardClean Live Win11 DWM Blur Calibration Report ===\n";
    report << "MonitorPx=" << monW << "x" << monH
           << " HostHwndDpi=" << hostHwndDpi
           << " SeamScreen=(" << seamX << "," << seamY << ")"
           << " SplitBgPx=" << bgW << "x" << bgH << "\n";
    report << "UnobstructedSlabBandDip=[" << bandTopDip << ", " << bandBottomDip
           << "] SlabRectDip=[" << layout.slabRect.left << ", " << layout.slabRect.top
           << ", " << layout.slabRect.right << ", " << layout.slabRect.bottom << "]\n";
    report << "kHostBackdropBlurDip=" << kHostBackdropBlurDip << "\n\n";

    CalibDpiPair darkResults{};
    CalibDpiPair lightResults{};

    std::vector<std::uint8_t> stripBgra;
    for (int dpi : {kWindowDpi, kHighDpi}) {
        const double scale = static_cast<double>(dpi) / static_cast<double>(kDpiBaseFloat);
        const int winW = (dpi == kWindowDpi) ? kParityFrameWidthPx : kParityFrameWidth144Px;
        const int winH = (dpi == kWindowDpi) ? kParityFrameHeightPx : kParityFrameHeight144Px;
        const int targetLeft = seamX - winW / 2;
        const int targetTop = seamY - winH / 2;

        renderer.setBackdropCaptureActive(false);
        renderer.setBackdropCaptureDisabledForTest(true);
        expect(SetWindowPos(targetHwnd, HWND_TOPMOST, targetLeft, targetTop, winW, winH,
                            SWP_NOACTIVATE | SWP_SHOWWINDOW) != FALSE,
               "SetWindowPos failed when resizing calibration target window");
        expect(renderer.resize(winW, winH, dpi),
               "GlassRenderer::resize failed during live DWM blur calibration");
        pumpMessages();

        const int bandY0 = static_cast<int>(std::lround(static_cast<double>(bandTopDip) * scale));
        const int bandY1 = static_cast<int>(std::lround(static_cast<double>(bandBottomDip) * scale));
        const int stripH = bandY1 - bandY0;
        const int captureScreenY = targetTop + bandY0;
        const int localSeamX = winW / 2;
        const int plateauNearPx = static_cast<int>(std::lround(static_cast<double>(kCalibPlateauNearDip) * scale));
        const int plateauFarPx = static_cast<int>(std::lround(static_cast<double>(kCalibPlateauFarDip) * scale));
        const int leftBegin = localSeamX - plateauFarPx;
        const int leftEnd = localSeamX - plateauNearPx;
        const int rightBegin = localSeamX + plateauNearPx;
        const int rightEnd = localSeamX + plateauFarPx;

        const auto captureAndLog = [&](const char* themeLabel,
                                       const char* modeLabel,
                                       const char* extraTag,
                                       bool guarded,
                                       bool captureUploaded) -> CalibModeSample {
            pumpMessages();
            (void)DwmFlush();
            Sleep(kCalibModeSettleSleepMs);
            captureScreenStripBgra(targetLeft, captureScreenY, winW, stripH, stripBgra);
            const RgbMean leftRgb = computeRgbBandMean(stripBgra, winW, stripH, leftBegin, leftEnd);
            const RgbMean rightRgb = computeRgbBandMean(stripBgra, winW, stripH, rightBegin, rightEnd);
            const std::vector<double> profile = extractHorizontalLumaProfile(stripBgra, winW, stripH, 0, stripH);
            const EdgeSpreadMetrics edge = measureEdgeSpread10To90(
                profile, leftBegin, leftEnd, rightBegin, rightEnd,
                "Live DWM blur calibration split-edge 10%-90% measurement failed");
            const double spreadDip = edge.spreadPx / scale;
            const double relX10 = edge.x10 - static_cast<double>(localSeamX);
            const double relX90 = edge.x90 - static_cast<double>(localSeamX);

            report << "DPI=" << dpi
                   << " Win=" << winW << "x" << winH
                   << " Theme=" << themeLabel
                   << " Mode=" << modeLabel
                   << " LeftRGB=(" << leftRgb.r << "," << leftRgb.g << "," << leftRgb.b << ")"
                   << " RightRGB=(" << rightRgb.r << "," << rightRgb.g << "," << rightRgb.b << ")"
                   << " LeftLuma=" << edge.leftVal
                   << " RightLuma=" << edge.rightVal
                   << " RelX10=" << relX10
                   << " RelX90=" << relX90
                   << " SpreadPx=" << edge.spreadPx
                   << " SpreadDip=" << spreadDip;
            if (extraTag != nullptr && extraTag[0] != '\0') {
                report << " " << extraTag;
            }
            report << "\n";

            CalibModeSample sample{};
            sample.leftRgb = leftRgb;
            sample.rightRgb = rightRgb;
            sample.leftLuma = edge.leftVal;
            sample.rightLuma = edge.rightVal;
            sample.relX10 = relX10;
            sample.relX90 = relX90;
            sample.spreadPx = edge.spreadPx;
            sample.spreadDip = spreadDip;
            sample.guarded = guarded;
            sample.captureUploaded = captureUploaded;
            return sample;
        };

        for (bool isDark : {true, false}) {
            const char* themeLabel = isDark ? "Dark" : "Light";
            CalibDpiPair& themePair = isDark ? darkResults : lightResults;
            CalibTriple& triple = (dpi == kWindowDpi) ? themePair.dpi96 : themePair.dpi144;
            GlassViewModel vm = makeTransparentViewModel(isDark);
            vm.dpi = dpi;

            // Mode 1: Bare HostBackdropBrush (rawHostBackdrop)
            renderer.setBackdropCaptureActive(false);
            renderer.setBackdropCaptureDisabledForTest(true);
            renderer.setHostBackdropEffectDegradeModeForTest(HostBackdropEffectDegradeMode::rawHostBackdrop);
            renderUntilHostBackdropSettled(renderer, vm, layout, "Calibration BareHostBackdrop render failed");
            if (renderer.consumeNeedsBackdropFollowupRepaint()) {
                expect(renderer.render(vm, layout), "Calibration BareHostBackdrop follow-up render failed");
            }
            triple.bareHostBackdrop = captureAndLog(themeLabel, "BareHostBackdrop", "", false, false);

            // Mode 2: Full Live WinRT Composition (kHostBackdropBlurDip + ColorMatrix + GammaTransfer)
            renderer.setBackdropCaptureActive(false);
            renderer.setBackdropCaptureDisabledForTest(true);
            renderer.setHostBackdropEffectDegradeModeForTest(HostBackdropEffectDegradeMode::none);
            renderUntilHostBackdropSettled(renderer, vm, layout, "Calibration WinRtFrosted render failed");
            if (renderer.consumeNeedsBackdropFollowupRepaint()) {
                expect(renderer.render(vm, layout), "Calibration WinRtFrosted follow-up render failed");
            }
            const bool winRtGuarded = renderer.lastRenderedFrameLuminosityGuarded();
            triple.winRtFrosted = captureAndLog(
                themeLabel,
                "WinRtFrosted",
                winRtGuarded ? "Guarded=1" : "Guarded=0",
                winRtGuarded,
                false);

            // Mode 3: Live Capture HLSL
            backdropNotified = false;
            renderer.setHostBackdropEffectDegradeModeForTest(HostBackdropEffectDegradeMode::none);
            renderer.setBackdropCaptureDisabledForTest(false);
            renderer.setBackdropCaptureActive(true);
            renderer.invalidateBackdropCapture(true);
            expect(renderer.render(vm, layout), "Calibration LiveCaptureHlsl kick render failed");
            const ULONGLONG captureDeadline = GetTickCount64() + kCalibCaptureWaitTimeoutMs;
            while (!backdropNotified && GetTickCount64() < captureDeadline) {
                pumpMessages();
                if (backdropNotified) {
                    break;
                }
                Sleep(kCalibCapturePollMs);
                expect(renderer.render(vm, layout), "Calibration LiveCaptureHlsl poll render failed");
            }
            expect(renderer.render(vm, layout), "Calibration LiveCaptureHlsl final render failed");
            if (renderer.consumeNeedsBackdropFollowupRepaint()) {
                expect(renderer.render(vm, layout), "Calibration LiveCaptureHlsl follow-up render failed");
            }
            const bool captureGuarded = renderer.lastRenderedFrameLuminosityGuarded();
            const std::string captureTag = std::string(backdropNotified ? "CaptureUploaded=1" : "CaptureUploaded=0")
                + (captureGuarded ? " Guarded=1" : " Guarded=0");
            triple.liveCaptureHlsl = captureAndLog(
                themeLabel,
                "LiveCaptureHlsl",
                captureTag.c_str(),
                captureGuarded,
                backdropNotified);

            renderer.setBackdropCaptureActive(false);
            renderer.setBackdropCaptureDisabledForTest(true);
        }
    }

    // Solid color patch parity verification at 96 DPI (#404040 & #0000FF, Dark & Light)
    constexpr std::array<CalibSolidColorSpec, 2> kCalibSolidColors = {{
        {"#404040", kCalibHexDarkGray},
        {"#0000FF", kCalibHexPureBlue}
    }};
    std::vector<CalibSolidPatchResult> solidResults;
    {
        const int winW = kParityFrameWidthPx;
        const int winH = kParityFrameHeightPx;
        const int targetLeft = seamX - winW / 2;
        const int targetTop = seamY - winH / 2;
        const int bandY0 = static_cast<int>(std::lround(static_cast<double>(bandTopDip)));
        const int bandY1 = static_cast<int>(std::lround(static_cast<double>(bandBottomDip)));
        const int stripH = bandY1 - bandY0;
        const int captureScreenY = targetTop + bandY0;
        const int localSeamX = winW / 2;
        const int solidBegin = localSeamX - kCalibPlateauFarDip;
        const int solidEnd = localSeamX + kCalibPlateauFarDip;

        renderer.setBackdropCaptureActive(false);
        renderer.setBackdropCaptureDisabledForTest(true);
        expect(SetWindowPos(targetHwnd, HWND_TOPMOST, targetLeft, targetTop, winW, winH,
                            SWP_NOACTIVATE | SWP_SHOWWINDOW) != FALSE,
               "SetWindowPos failed resizing calibration target window for solid color patches");
        expect(SetWindowPos(bgHwnd, targetHwnd, bgLeft, bgTop, bgW, bgH,
                            SWP_NOACTIVATE | SWP_SHOWWINDOW) != FALSE,
               "SetWindowPos failed keeping calibration backdrop behind target for solid color patches");
        expect(renderer.resize(winW, winH, kWindowDpi),
               "GlassRenderer::resize failed for 96 DPI solid color patches");
        pumpMessages();

        report << "\n";
        for (const CalibSolidColorSpec& colorSpec : kCalibSolidColors) {
            const BYTE r = static_cast<BYTE>((colorSpec.hex >> 16) & 0xFFu);
            const BYTE g = static_cast<BYTE>((colorSpec.hex >> 8) & 0xFFu);
            const BYTE b = static_cast<BYTE>(colorSpec.hex & 0xFFu);
            bgPaintState.solidFill = true;
            bgPaintState.solidColor = RGB(r, g, b);
            InvalidateRect(bgHwnd, nullptr, FALSE);
            UpdateWindow(bgHwnd);
            pumpMessages();
            (void)DwmFlush();
            Sleep(kCalibBgSettleSleepMs);

            for (bool isDark : {true, false}) {
                const char* themeLabel = isDark ? "Dark" : "Light";
                GlassViewModel vm = makeTransparentViewModel(isDark);
                vm.dpi = kWindowDpi;

                // Mode A: Live WinRT Frosted
                renderer.setBackdropCaptureActive(false);
                renderer.setBackdropCaptureDisabledForTest(true);
                renderer.setHostBackdropEffectDegradeModeForTest(HostBackdropEffectDegradeMode::none);
                renderUntilHostBackdropSettled(renderer, vm, layout, "Calibration Solid WinRtFrosted render failed");
                if (renderer.consumeNeedsBackdropFollowupRepaint()) {
                    expect(renderer.render(vm, layout), "Calibration Solid WinRtFrosted follow-up render failed");
                }
                const bool winRtGuarded = renderer.lastRenderedFrameLuminosityGuarded();
                pumpMessages();
                (void)DwmFlush();
                Sleep(kCalibModeSettleSleepMs);
                captureScreenStripBgra(targetLeft, captureScreenY, winW, stripH, stripBgra);
                const RgbMean winRtRgb = computeRgbBandMean(stripBgra, winW, stripH, solidBegin, solidEnd);

                // Mode B: Live Capture HLSL
                backdropNotified = false;
                renderer.setHostBackdropEffectDegradeModeForTest(HostBackdropEffectDegradeMode::none);
                renderer.setBackdropCaptureDisabledForTest(false);
                renderer.setBackdropCaptureActive(true);
                renderer.invalidateBackdropCapture(true);
                expect(renderer.render(vm, layout), "Calibration Solid LiveCaptureHlsl kick render failed");
                const ULONGLONG captureDeadline = GetTickCount64() + kCalibCaptureWaitTimeoutMs;
                while (!backdropNotified && GetTickCount64() < captureDeadline) {
                    pumpMessages();
                    if (backdropNotified) {
                        break;
                    }
                    Sleep(kCalibCapturePollMs);
                    expect(renderer.render(vm, layout), "Calibration Solid LiveCaptureHlsl poll render failed");
                }
                expect(renderer.render(vm, layout), "Calibration Solid LiveCaptureHlsl final render failed");
                if (renderer.consumeNeedsBackdropFollowupRepaint()) {
                    expect(renderer.render(vm, layout), "Calibration Solid LiveCaptureHlsl follow-up render failed");
                }
                const bool captureGuarded = renderer.lastRenderedFrameLuminosityGuarded();
                pumpMessages();
                (void)DwmFlush();
                Sleep(kCalibModeSettleSleepMs);
                captureScreenStripBgra(targetLeft, captureScreenY, winW, stripH, stripBgra);
                const RgbMean captureRgb = computeRgbBandMean(stripBgra, winW, stripH, solidBegin, solidEnd);

                renderer.setBackdropCaptureActive(false);
                renderer.setBackdropCaptureDisabledForTest(true);

                const double deltaRgb = maxRgbChannelDelta(winRtRgb, captureRgb);
                report << "SolidPatch DPI=" << kWindowDpi
                       << " Color=" << colorSpec.label
                       << " Theme=" << themeLabel
                       << " WinRtRGB=(" << winRtRgb.r << "," << winRtRgb.g << "," << winRtRgb.b << ")"
                       << " CaptureRGB=(" << captureRgb.r << "," << captureRgb.g << "," << captureRgb.b << ")"
                       << " MaxDeltaRGB=" << deltaRgb
                       << " WinRtGuarded=" << (winRtGuarded ? 1 : 0)
                       << " CaptureUploaded=" << (backdropNotified ? 1 : 0)
                       << " CaptureGuarded=" << (captureGuarded ? 1 : 0)
                       << "\n";

                CalibSolidPatchResult patchRes{};
                patchRes.colorLabel = colorSpec.label;
                patchRes.themeLabel = themeLabel;
                patchRes.winRtRgb = winRtRgb;
                patchRes.captureRgb = captureRgb;
                patchRes.maxDeltaRgb = deltaRgb;
                patchRes.winRtGuarded = winRtGuarded;
                patchRes.captureUploaded = backdropNotified;
                patchRes.captureGuarded = captureGuarded;
                solidResults.push_back(patchRes);
            }
        }
    }

    renderer.shutdown();

    const auto flushReportToDisk = [&]() -> std::string {
        const std::string reportStr = report.str();
        std::ofstream outFile(outPath, std::ios::binary | std::ios::trunc);
        expect(outFile.is_open(), "Failed to open --calibrate-blur output file");
        outFile.write(reportStr.data(), static_cast<std::streamsize>(reportStr.size()));
        outFile.close();
        expect(outFile.good(), "Failed to write --calibrate-blur output file");
        return reportStr;
    };

    const auto expectCalib = [&](bool condition, const std::string& message) {
        if (!condition) {
            report << "FAIL: " << message << "\n";
            try {
                const std::string failedReport = flushReportToDisk();
                std::cout << failedReport;
            } catch (const std::exception& writeEx) {
                std::cerr << "Warning: failed to flush calibration failure report: " << writeEx.what() << "\n";
            }
            expect(false, message.c_str());
        }
    };

    struct CalibThemeEntry {
        const char* label = nullptr;
        bool isDark = false;
        const CalibDpiPair* pair = nullptr;
    };
    struct CalibDpiEntry {
        int dpi = 0;
        const CalibTriple* triple = nullptr;
    };

    const CalibThemeEntry themeEntries[] = {
        {"Dark", true, &darkResults},
        {"Light", false, &lightResults}
    };

    double maxPlateauDeltaRgb = 0.0;
    double maxSolidPatchDeltaRgb = 0.0;
    double minCaptureSpreadDip = 0.0;
    double maxCaptureSpreadDip = 0.0;
    double maxCaptureDpiDeltaDip = 0.0;
    double minFrostedMinusBareSpreadPx = 0.0;
    bool summarySeeded = false;

    report << "\n";
    for (const CalibThemeEntry& themeEntry : themeEntries) {
        const CalibDpiEntry dpiEntries[] = {
            {kWindowDpi, &themeEntry.pair->dpi96},
            {kHighDpi, &themeEntry.pair->dpi144}
        };
        for (const CalibDpiEntry& dpiEntry : dpiEntries) {
            const CalibTriple& t = *dpiEntry.triple;
            const double leftDelta = maxRgbChannelDelta(t.winRtFrosted.leftRgb, t.liveCaptureHlsl.leftRgb);
            const double rightDelta = maxRgbChannelDelta(t.winRtFrosted.rightRgb, t.liveCaptureHlsl.rightRgb);
            const double plateauDelta = std::max(leftDelta, rightDelta);
            const double frostedMinusBarePx = t.winRtFrosted.spreadPx - t.bareHostBackdrop.spreadPx;
            const double maxWinRtSpreadPx = computeCalibMaxWinRtSpreadPx(
                t.bareHostBackdrop.spreadPx, dpiEntry.dpi, themeEntry.isDark);

            if (!summarySeeded) {
                maxPlateauDeltaRgb = plateauDelta;
                minCaptureSpreadDip = t.liveCaptureHlsl.spreadDip;
                maxCaptureSpreadDip = t.liveCaptureHlsl.spreadDip;
                minFrostedMinusBareSpreadPx = frostedMinusBarePx;
                summarySeeded = true;
            } else {
                maxPlateauDeltaRgb = std::max(maxPlateauDeltaRgb, plateauDelta);
                minCaptureSpreadDip = std::min(minCaptureSpreadDip, t.liveCaptureHlsl.spreadDip);
                maxCaptureSpreadDip = std::max(maxCaptureSpreadDip, t.liveCaptureHlsl.spreadDip);
                minFrostedMinusBareSpreadPx = std::min(minFrostedMinusBareSpreadPx, frostedMinusBarePx);
            }

            report << "Check DPI=" << dpiEntry.dpi
                   << " Theme=" << themeEntry.label
                   << " BareSpreadPx=" << t.bareHostBackdrop.spreadPx
                   << " WinRtSpreadPx=" << t.winRtFrosted.spreadPx
                   << " MaxWinRtSpreadPx=" << maxWinRtSpreadPx
                   << " FrostedMinusBarePx=" << frostedMinusBarePx
                   << " CaptureSpreadDip=" << t.liveCaptureHlsl.spreadDip
                   << " PlateauDeltaRGB=(" << leftDelta << "," << rightDelta << ")"
                   << " MaxPlateauDeltaRGB=" << plateauDelta
                   << " WinRtGuarded=" << (t.winRtFrosted.guarded ? 1 : 0)
                   << " CaptureUploaded=" << (t.liveCaptureHlsl.captureUploaded ? 1 : 0)
                   << " CaptureGuarded=" << (t.liveCaptureHlsl.guarded ? 1 : 0)
                   << "\n";
        }

        const double captureDpiDeltaDip = std::fabs(
            themeEntry.pair->dpi144.liveCaptureHlsl.spreadDip - themeEntry.pair->dpi96.liveCaptureHlsl.spreadDip);
        maxCaptureDpiDeltaDip = std::max(maxCaptureDpiDeltaDip, captureDpiDeltaDip);
        report << "Check Theme=" << themeEntry.label
               << " CaptureDpiSpreadDeltaDip=" << captureDpiDeltaDip
               << " (96DPI=" << themeEntry.pair->dpi96.liveCaptureHlsl.spreadDip
               << ", 144DPI=" << themeEntry.pair->dpi144.liveCaptureHlsl.spreadDip << ")\n";
    }

    for (const CalibSolidPatchResult& s : solidResults) {
        maxSolidPatchDeltaRgb = std::max(maxSolidPatchDeltaRgb, s.maxDeltaRgb);
        report << "Check SolidPatch DPI=" << kWindowDpi
               << " Color=" << s.colorLabel
               << " Theme=" << s.themeLabel
               << " MaxDeltaRGB=" << s.maxDeltaRgb
               << " WinRtGuarded=" << (s.winRtGuarded ? 1 : 0)
               << " CaptureUploaded=" << (s.captureUploaded ? 1 : 0)
               << " CaptureGuarded=" << (s.captureGuarded ? 1 : 0)
               << "\n";
    }

    for (const CalibThemeEntry& themeEntry : themeEntries) {
        const CalibDpiEntry dpiEntries[] = {
            {kWindowDpi, &themeEntry.pair->dpi96},
            {kHighDpi, &themeEntry.pair->dpi144}
        };
        for (const CalibDpiEntry& dpiEntry : dpiEntries) {
            const CalibTriple& t = *dpiEntry.triple;
            const double leftDelta = maxRgbChannelDelta(t.winRtFrosted.leftRgb, t.liveCaptureHlsl.leftRgb);
            const double rightDelta = maxRgbChannelDelta(t.winRtFrosted.rightRgb, t.liveCaptureHlsl.rightRgb);
            const double maxWinRtSpreadPx = computeCalibMaxWinRtSpreadPx(
                t.bareHostBackdrop.spreadPx, dpiEntry.dpi, themeEntry.isDark);

            expectCalib(
                t.winRtFrosted.guarded,
                "Live DWM calibration [" + std::string(themeEntry.label) + ", " + std::to_string(dpiEntry.dpi)
                    + " DPI]: WinRtFrosted Guarded must be 1");
            expectCalib(
                t.liveCaptureHlsl.captureUploaded,
                "Live DWM calibration [" + std::string(themeEntry.label) + ", " + std::to_string(dpiEntry.dpi)
                    + " DPI]: LiveCaptureHlsl CaptureUploaded must be 1");
            expectCalib(
                t.liveCaptureHlsl.guarded,
                "Live DWM calibration [" + std::string(themeEntry.label) + ", " + std::to_string(dpiEntry.dpi)
                    + " DPI]: LiveCaptureHlsl Guarded must be 1");

            if (leftDelta > kCalibMaxLivePlateauDeltaRgb || rightDelta > kCalibMaxLivePlateauDeltaRgb) {
                std::ostringstream msg;
                msg << std::fixed << std::setprecision(kCalibReportDecimalPrecision)
                    << "Live DWM calibration [" << themeEntry.label << ", " << dpiEntry.dpi
                    << " DPI]: WinRtFrosted vs LiveCaptureHlsl plateau RGB max channel delta exceeded "
                    << kCalibMaxLivePlateauDeltaRgb << " (left=" << leftDelta << ", right=" << rightDelta << ")";
                expectCalib(false, msg.str());
            }

            if (t.liveCaptureHlsl.spreadDip < kCalibCaptureMinSpreadDip
                || t.liveCaptureHlsl.spreadDip > kCalibCaptureMaxSpreadDip) {
                std::ostringstream msg;
                msg << std::fixed << std::setprecision(kCalibReportDecimalPrecision)
                    << "Live DWM calibration [" << themeEntry.label << ", " << dpiEntry.dpi
                    << " DPI]: LiveCaptureHlsl spreadDip=" << t.liveCaptureHlsl.spreadDip
                    << " fell outside [" << kCalibCaptureMinSpreadDip << ", " << kCalibCaptureMaxSpreadDip << "] DIP";
                expectCalib(false, msg.str());
            }

            if (t.winRtFrosted.spreadPx < t.bareHostBackdrop.spreadPx
                || t.winRtFrosted.spreadPx > maxWinRtSpreadPx) {
                std::ostringstream msg;
                msg << std::fixed << std::setprecision(kCalibReportDecimalPrecision)
                    << "Live DWM calibration [" << themeEntry.label << ", " << dpiEntry.dpi
                    << " DPI]: WinRtFrosted spreadPx=" << t.winRtFrosted.spreadPx
                    << " fell outside [" << t.bareHostBackdrop.spreadPx
                    << ", " << maxWinRtSpreadPx << "] px";
                expectCalib(false, msg.str());
            }
        }

        const double captureDpiDeltaDip = std::fabs(
            themeEntry.pair->dpi144.liveCaptureHlsl.spreadDip - themeEntry.pair->dpi96.liveCaptureHlsl.spreadDip);
        if (captureDpiDeltaDip > kCalibMaxCaptureDpiDeltaDip) {
            std::ostringstream msg;
            msg << std::fixed << std::setprecision(kCalibReportDecimalPrecision)
                << "Live DWM calibration [" << themeEntry.label
                << "]: |captureSpreadDip144 - captureSpreadDip96|=" << captureDpiDeltaDip
                << " exceeded " << kCalibMaxCaptureDpiDeltaDip << " DIP";
            expectCalib(false, msg.str());
        }
    }

    for (const CalibSolidPatchResult& s : solidResults) {
        expectCalib(
            s.winRtGuarded,
            "Live DWM calibration solid patch [" + std::string(s.colorLabel) + ", " + std::string(s.themeLabel)
                + ", 96 DPI]: WinRtFrosted Guarded must be 1");
        expectCalib(
            s.captureUploaded,
            "Live DWM calibration solid patch [" + std::string(s.colorLabel) + ", " + std::string(s.themeLabel)
                + ", 96 DPI]: LiveCaptureHlsl CaptureUploaded must be 1");
        expectCalib(
            s.captureGuarded,
            "Live DWM calibration solid patch [" + std::string(s.colorLabel) + ", " + std::string(s.themeLabel)
                + ", 96 DPI]: LiveCaptureHlsl Guarded must be 1");
        if (s.maxDeltaRgb > kCalibMaxLivePlateauDeltaRgb) {
            std::ostringstream msg;
            msg << std::fixed << std::setprecision(kCalibReportDecimalPrecision)
                << "Live DWM calibration solid patch [" << s.colorLabel << ", " << s.themeLabel
                << ", 96 DPI]: WinRtFrosted vs LiveCaptureHlsl max RGB channel delta=" << s.maxDeltaRgb
                << " exceeded " << kCalibMaxLivePlateauDeltaRgb;
            expectCalib(false, msg.str());
        }
    }

    report << "PASS: Live DWM calibration acceptance checks passed"
           << " (maxPlateauDeltaRGB=" << maxPlateauDeltaRgb << "<=" << kCalibMaxLivePlateauDeltaRgb
           << ", maxSolidPatchDeltaRGB=" << maxSolidPatchDeltaRgb << "<=" << kCalibMaxLivePlateauDeltaRgb
           << ", captureSpreadDip=[" << minCaptureSpreadDip << "," << maxCaptureSpreadDip
           << "] in [" << kCalibCaptureMinSpreadDip << "," << kCalibCaptureMaxSpreadDip << "]"
           << ", maxCaptureDpiDeltaDip=" << maxCaptureDpiDeltaDip << "<=" << kCalibMaxCaptureDpiDeltaDip
           << ", minFrostedMinusBareSpreadPx=" << minFrostedMinusBareSpreadPx
           << ", bareSpreadPx=[96Dark=" << darkResults.dpi96.bareHostBackdrop.spreadPx
           << ", 96Light=" << lightResults.dpi96.bareHostBackdrop.spreadPx
           << ", 144Dark=" << darkResults.dpi144.bareHostBackdrop.spreadPx
           << ", 144Light=" << lightResults.dpi144.bareHostBackdrop.spreadPx << "])\n";

    const std::string reportStr = flushReportToDisk();
    std::cout << reportStr;
}

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc >= 3 && std::string_view(argv[1]) == kCalibFlagArg) {
            runLiveDwmBlurCalibration(argv[2]);
            return 0;
        }
        testGdiFallbackRetirementLifecycle();
        testWinRtClearPreservesWmQuit();
        testWinRtFrostedHostBackdropLifecycle();
        testAppMessageLoopPutBrushRecovery();
        testProductionWinRtEffectGraphParityWithWarp();
        std::cout << "All GDI retirement tests passed.\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "Test failed: " << ex.what() << "\n";
        return 1;
    }
}
