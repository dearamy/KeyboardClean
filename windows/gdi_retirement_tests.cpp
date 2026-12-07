#include "glass_renderer.hpp"
#include "liquid_glass_shader.hpp"
#include "liquid_glass_bytecode.hpp"
#include <windows.h>
#include <objbase.h>
#include <roapi.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <exception>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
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
constexpr int kWindowOriginX = 80;
constexpr int kWindowOriginY = 80;
constexpr int kWindowWidthPx = 320;
constexpr int kWindowHeightPx = 240;
constexpr int kWindowDpi = 96;
constexpr int kHighDpi = 144;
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
constexpr std::uint8_t kBlackChannelByte = 0u;
constexpr std::uint8_t kWhiteChannelByte = 255u;
constexpr std::uint32_t kMinInitialHostBackdropBindCount = 1;
constexpr DWORD kHostBackdropSettlePollMs = 10;
constexpr ULONGLONG kHostBackdropSettleTimeoutMs = 2000;
constexpr int kParityFrameWidthPx = 680;
constexpr int kParityFrameHeightPx = 588;
constexpr int kGraphPatchSizePx = 128;
constexpr int kGraphPatchCenterPx = kGraphPatchSizePx / 2;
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
    ScopedWindowClass windowClass(instance, testWindowProc);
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

void testWinRtCommitPreservesWmQuit() {
    std::exception_ptr threadError;
    std::thread worker([&]() {
        try {
            ScopedRuntimeInit runtimeInit;

            HINSTANCE instance = GetModuleHandleW(nullptr);
            ScopedWindowClass windowClass(instance, testWindowProc, kWinRtTestWindowClassName);
            ScopedHwnd window(CreateWindowExW(
                0,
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

            PostQuitMessage(kTestQuitExitCode);
            const bool cleared = renderer.clearPresentedFrame();
            expect(!cleared, "clearPresentedFrame must return false when WM_QUIT is pending");
            expect(renderer.hasPresentedFrame(),
                   "hasPresentedFrame must remain true when WinRT commit aborts due to pending WM_QUIT");
            expect(renderer.presentedFrameClearCount() == 0,
                   "presentedFrameClearCount must remain 0 when WinRT commit aborts due to pending WM_QUIT");
            expect(!renderer.render(lightVm, layout),
                   "render must fail closed once WM_QUIT has been observed");

            MSG quitMsg{};
            expect(PeekMessageW(&quitMsg, nullptr, WM_QUIT, WM_QUIT, PM_REMOVE) != FALSE,
                   "Pending WM_QUIT must be preserved in the thread message queue");
            expect(quitMsg.message == WM_QUIT,
                   "Dequeued quit message must have message == WM_QUIT");
            expect(static_cast<int>(quitMsg.wParam) == kTestQuitExitCode,
                   "Preserved WM_QUIT wParam must match kTestQuitExitCode");

            renderer.shutdown();
            std::cout << "WinRT commit WM_QUIT preservation test passed on active WinRT composition path.\n";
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
            ScopedWindowClass windowClass(instance, testWindowProc, kWinRtFaultTestWindowClassName);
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
            ScopedWindowClass windowClass(instance, testWindowProc, kWinRtBackdropTestWindowClassName);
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

            // Test 4 — Rejected put_Brush Preserves Committed Brush & Returning to Committed Theme Needs Zero Rebind
            const int dpiBeforePutFail = renderer.appliedHostBackdropDpi();
            const bool darkBeforePutFail = renderer.appliedHostBackdropDark();
            const std::uint32_t bindsBeforePutFail = renderer.hostBackdropBindCount();
            expect(!darkBeforePutFail && dpiBeforePutFail == kWindowDpi
                   && renderer.isUsingFrostedHostBackdropEffect()
                   && renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 4: precondition requires committed Light 96-DPI guarded brush");

            renderer.setSimulateHostBackdropPutBrushFailureForTest(true);
            renderUntilHostBackdropSettled(
                renderer, darkVm, layout,
                "Test 4: render with simulated put_Brush failure must still complete safely");
            expect(renderer.isUsingWinRtComp(),
                   "Test 4: simulated put_Brush failure must keep WinRT composition active");
            expect(renderer.lastHostBackdropBindFailed(),
                   "Test 4: lastHostBackdropBindFailed must be true when put_Brush rejects new brush");
            expect(!renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 4: rejected Dark frame must fall back to fail-closed wash (not luminosity-guarded)");
            expect(renderer.appliedHostBackdropDark() == darkBeforePutFail,
                   "Test 4: appliedHostBackdropDark must preserve committed Light theme when put_Brush fails");
            expect(renderer.appliedHostBackdropDpi() == dpiBeforePutFail,
                   "Test 4: appliedHostBackdropDpi must preserve committed 96 DPI when put_Brush fails");
            expect(renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 4: committed frosted host backdrop metadata must be preserved when put_Brush fails");
            expect(renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 4: committed luminosity-guarded host backdrop metadata must be preserved when put_Brush fails");
            expect(renderer.hostBackdropBindCount() == bindsBeforePutFail,
                   "Test 4: hostBackdropBindCount must not increment when put_Brush fails");
            expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 4: failed put_Brush must not request a follow-up repaint");

            // Switching BACK to the previously committed Light theme while the fault is still active
            // must succeed via the committed-brush fast path with zero redundant rebind.
            expect(renderer.render(lightVm, layout),
                   "Test 4: returning to previously committed Light theme while put_Brush fault is active failed");
            expect(renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 4: frosted host backdrop effect must remain active on return to committed Light theme");
            expect(renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 4: luminosity-guarded host backdrop must remain active on return to committed Light theme");
            expect(renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 4: returning to previously committed Light theme must render luminosity-guarded");
            expect(!renderer.appliedHostBackdropDark(),
                   "Test 4: appliedHostBackdropDark must remain false for committed Light theme");
            expect(renderer.appliedHostBackdropDpi() == dpiBeforePutFail,
                   "Test 4: appliedHostBackdropDpi must remain 96 on return to committed Light theme");
            expect(renderer.hostBackdropBindCount() == bindsBeforePutFail,
                   "Test 4: returning to previously committed Light theme must perform zero redundant rebinds");
            expect(!renderer.lastHostBackdropBindFailed(),
                   "Test 4: lastHostBackdropBindFailed must clear on committed Light theme fast path");
            expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 4: returning to previously committed Light theme must not request a follow-up repaint");

            renderer.setSimulateHostBackdropPutBrushFailureForTest(false);
            renderUntilHostBackdropSettled(
                renderer, darkVm, layout,
                "Test 4: dark transparent recovery render failed after clearing put_Brush fault");
            expect(renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 4: Light->Dark recovery swap must request one follow-up repaint");
            expect(renderer.render(darkVm, layout),
                   "Test 4: follow-up dark transparent recovery render failed");
            expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 4: follow-up dark recovery render must clear follow-up repaint flag");
            expect(renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 4: frosted host backdrop effect must recover after clearing put_Brush fault");
            expect(renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 4: luminosity-guarded GammaTransfer host backdrop effect must recover after clearing put_Brush fault");
            expect(renderer.appliedHostBackdropDark(),
                   "Test 4: appliedHostBackdropDark must advance to true after put_Brush recovery");
            expect(renderer.appliedHostBackdropDpi() == kWindowDpi,
                   "Test 4: appliedHostBackdropDpi must remain 96 after put_Brush recovery");
            expect(renderer.hostBackdropBindCount() > bindsBeforePutFail,
                   "Test 4: hostBackdropBindCount must increment after put_Brush recovery");
            expect(!renderer.lastHostBackdropBindFailed(),
                   "Test 4: lastHostBackdropBindFailed must be false after put_Brush recovery");
            expect(renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 4: recovered Dark frame must be luminosity-guarded");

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

            // Test 6C — Captured-Backdrop HLSL Map Failure (must fail closed on D2D fallback, never 0.26 wash)
            expect(renderer.setSolidExternalBackdropForTest(
                       kWhiteChannelByte, kWhiteChannelByte, kWhiteChannelByte),
                   "Test 6C: attaching solid white external backdrop texture failed");
            expect(renderer.render(darkVm, layout),
                   "Test 6C: captured-backdrop dark render failed");
            expect(renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 6C: confirmed captured-backdrop HLSL pass must report luminosity-guarded");

            renderer.setSimulateLiquidCbMapFailureForTest(true);
            expect(renderer.render(darkVm, layout),
                   "Test 6C: dark render with simulated HLSL Map failure must succeed via D2D fallback");
            expect(!renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 6C: failed captured-backdrop HLSL pass must NOT use guarded 0.26 wash");

            renderer.setSimulateLiquidCbMapFailureForTest(false);
            expect(renderer.render(darkVm, layout),
                   "Test 6C: captured-backdrop dark recovery render failed after clearing Map fault");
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
            expect(renderer.lastRenderedFrameLuminosityGuarded(),
                   "Test 6C: WinRT host backdrop frame must be luminosity-guarded after clearing external backdrop");

            // Test 6D — DWM Opt-Out Failure & Bounded Retry (3 total failures then stop)
            renderer.setSimulateHostBackdropDwmOptOutFailureForTest(true);
            for (int attempt = 1; attempt <= kMaxDwmOptOutRetryFailures; ++attempt) {
                expect(renderer.render(opaqueDarkVm, layout),
                       "Test 6D: opaque dark render with simulated DWM opt-out failure failed");
                expect(renderer.appliedHostBackdropDwmEnabled(),
                       "Test 6D: appliedHostBackdropDwmEnabled must stay truthfully true when DWM opt-out fails");
                const bool wantsRetry = renderer.consumeNeedsBackdropFollowupRepaint();
                if (attempt < kMaxDwmOptOutRetryFailures) {
                    expect(wantsRetry,
                           "Test 6D: DWM opt-out failure below retry budget must schedule a follow-up retry");
                } else {
                    expect(!wantsRetry,
                           "Test 6D: DWM opt-out failure at retry limit must stop scheduling retries (no spin)");
                }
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

    std::cout << "Production WinRT OpticsFxNode graph vs WARP HLSL parity and GaussianBlur test passed.\n";
}

} // namespace

int main() {
    try {
        testGdiFallbackRetirementLifecycle();
        testWinRtCommitPreservesWmQuit();
        testWinRtFrostedHostBackdropLifecycle();
        testProductionWinRtEffectGraphParityWithWarp();
        std::cout << "All GDI retirement tests passed.\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "Test failed: " << ex.what() << "\n";
        return 1;
    }
}
