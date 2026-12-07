#include "glass_renderer.hpp"
#include <windows.h>
#include <objbase.h>
#include <roapi.h>
#include <cstdint>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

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
constexpr std::uint32_t kMinInitialHostBackdropBindCount = 1;
constexpr DWORD kHostBackdropSettlePollMs = 10;
constexpr ULONGLONG kHostBackdropSettleTimeoutMs = 2000;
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

            // Test 1 — Initial Win11 Frosted Effect Load & Binding
            renderUntilHostBackdropSettled(
                renderer, darkVm, layout, "Test 1: initial dark transparent WinRT render failed");
            expect(renderer.hasPresentedFrame(),
                   "Test 1: hasPresentedFrame must be true after initial transparent render");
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
            expect(renderer.lastHostBackdropTransitionOrder() == HostBackdropTransitionOrder::prePresentBind,
                   "Test 1: initial frosted host backdrop transition must use prePresentBind");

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

            // Test 3 — Pending -> Success Bounded Recheck & Stale Pending Discard
            renderer.setHostBackdropPendingPollsForTest(kPendingSuccessPolls);
            expect(renderer.render(darkVm, layout),
                   "Test 3: render 1 while dark frosted effect factory is pending failed");
            expect(renderer.hasPendingHostBackdropEffect(),
                   "Test 3: render 1 must keep host backdrop effect pending");
            expect(!renderer.appliedHostBackdropDark(),
                   "Test 3: appliedHostBackdropDark must remain false while pending on render 1");
            expect(renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 3: pending effect on render 1 must request a follow-up repaint");
            expect(!renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 3: consumeNeedsBackdropFollowupRepaint must clear once consumed");

            expect(renderer.render(darkVm, layout),
                   "Test 3: render 2 while dark frosted effect factory is pending failed");
            expect(renderer.hasPendingHostBackdropEffect(),
                   "Test 3: render 2 must still report pending host backdrop effect (1 poll left)");
            expect(!renderer.appliedHostBackdropDark(),
                   "Test 3: appliedHostBackdropDark must remain false while pending on render 2");
            expect(renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 3: pending effect on render 2 must request another follow-up repaint");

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

            // Stale Pending discard on DPI change (144 -> 96)
            renderer.setHostBackdropPendingPollsForTest(kStalePendingPolls);
            expect(renderer.render(lightVm, layout),
                   "Test 3 (stale): render 1 entering pending state for 144-DPI light effect failed");
            expect(renderer.hasPendingHostBackdropEffect(),
                   "Test 3 (stale): render 1 must report pending host backdrop effect");
            expect(renderer.appliedHostBackdropDark(),
                   "Test 3 (stale): appliedHostBackdropDark must stay true while 144-DPI light is pending");
            expect(renderer.consumeNeedsBackdropFollowupRepaint(),
                   "Test 3 (stale): pending 144-DPI light effect must request a follow-up repaint");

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

            // Test 4 — put_Brush Binding Failure
            const int dpiBeforePutFail = renderer.appliedHostBackdropDpi();
            const bool darkBeforePutFail = renderer.appliedHostBackdropDark();
            const std::uint32_t bindsBeforePutFail = renderer.hostBackdropBindCount();

            renderer.setSimulateHostBackdropPutBrushFailureForTest(true);
            renderUntilHostBackdropSettled(
                renderer, darkVm, layout,
                "Test 4: render with simulated put_Brush failure must still complete safely");
            expect(renderer.isUsingWinRtComp(),
                   "Test 4: simulated put_Brush failure must keep WinRT composition active");
            expect(!renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 4: isUsingFrostedHostBackdropEffect must be false when put_Brush fails");
            expect(!renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 4: isUsingLuminosityGuardedHostBackdrop must be false when put_Brush fails");
            expect(renderer.hostBackdropBindCount() == bindsBeforePutFail,
                   "Test 4: hostBackdropBindCount must not increment when put_Brush fails");
            expect(renderer.appliedHostBackdropDpi() == dpiBeforePutFail,
                   "Test 4: appliedHostBackdropDpi must not change when put_Brush fails");
            expect(renderer.appliedHostBackdropDark() == darkBeforePutFail,
                   "Test 4: appliedHostBackdropDark must not falsely advance to dark when put_Brush fails");

            renderer.setSimulateHostBackdropPutBrushFailureForTest(false);
            renderUntilHostBackdropSettled(
                renderer, darkVm, layout,
                "Test 4: dark transparent recovery render failed after clearing put_Brush fault");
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

            // Test 5 — Degrade (none -> blurOnly -> rawHostBackdrop -> none) & Two-Phase Transition Order
            renderer.setHostBackdropEffectDegradeModeForTest(HostBackdropEffectDegradeMode::blurOnly);
            renderUntilHostBackdropSettled(
                renderer, darkVm, layout, "Test 5: render failed in blurOnly degrade mode");
            expect(renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 5: blurOnly degrade mode must keep frosted host backdrop effect active");
            expect(!renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 5: blurOnly degrade mode must disable luminosity-guarded clamp");

            const std::uint32_t flushesBeforeRawDegrade = renderer.hostBackdropTransitionFlushCount();
            renderer.setHostBackdropEffectDegradeModeForTest(HostBackdropEffectDegradeMode::rawHostBackdrop);
            renderUntilHostBackdropSettled(
                renderer, darkVm, layout, "Test 5: render failed in rawHostBackdrop degrade mode");
            expect(!renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 5: rawHostBackdrop degrade mode must disable frosted host backdrop effect");
            expect(!renderer.isUsingLuminosityGuardedHostBackdrop(),
                   "Test 5: rawHostBackdrop degrade mode must disable luminosity-guarded host backdrop");
            expect(renderer.lastHostBackdropTransitionOrder() == HostBackdropTransitionOrder::postPresentBind,
                   "Test 5: downgrade to rawHostBackdrop must use postPresentBind ordering");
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

            // Test 6 — Transparency Off & High Contrast DWM Opt-Out Transition Ordering
            const std::uint32_t flushesBeforeOpaqueOptOut = renderer.hostBackdropTransitionFlushCount();
            expect(renderer.render(opaqueDarkVm, layout),
                   "Test 6: opaque dark render (transparency off) failed");
            expect(!renderer.appliedHostBackdropDwmEnabled(),
                   "Test 6: appliedHostBackdropDwmEnabled must be false when transparency is off");
            expect(renderer.lastHostBackdropTransitionOrder() == HostBackdropTransitionOrder::postPresentBind,
                   "Test 6: transparency-off DWM opt-out must use postPresentBind ordering");
            expect(renderer.hostBackdropTransitionFlushCount() > flushesBeforeOpaqueOptOut,
                   "Test 6: transparency-off DWM opt-out must flush after opaque Present");

            renderUntilHostBackdropSettled(
                renderer, darkVm, layout, "Test 6: re-enabling transparency dark render failed");
            expect(renderer.appliedHostBackdropDwmEnabled(),
                   "Test 6: appliedHostBackdropDwmEnabled must be true after re-enabling transparency");
            expect(renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 6: frosted host backdrop effect must be active after re-enabling transparency");

            const std::uint32_t flushesBeforeHighContrastOptOut = renderer.hostBackdropTransitionFlushCount();
            expect(renderer.render(highContrastDarkVm, layout),
                   "Test 6: high-contrast dark render failed");
            expect(!renderer.appliedHostBackdropDwmEnabled(),
                   "Test 6: appliedHostBackdropDwmEnabled must be false in High Contrast mode");
            expect(renderer.lastHostBackdropTransitionOrder() == HostBackdropTransitionOrder::postPresentBind,
                   "Test 6: High Contrast DWM opt-out must use postPresentBind ordering");
            expect(renderer.hostBackdropTransitionFlushCount() > flushesBeforeHighContrastOptOut,
                   "Test 6: High Contrast DWM opt-out must flush after opaque Present");

            renderUntilHostBackdropSettled(
                renderer, darkVm, layout, "Test 6: restoring transparent dark render after High Contrast failed");
            expect(renderer.appliedHostBackdropDwmEnabled(),
                   "Test 6: appliedHostBackdropDwmEnabled must be true after restoring transparent dark mode");
            expect(renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 6: frosted host backdrop effect must be active after restoring transparent dark mode");

            // Test 7 — Simulated Present / Flush / Commit Failure Safety (isolated per-fault renderers)
            verifySimulatedRenderFault(SimulatedRenderFault::present, "Present");
            verifySimulatedRenderFault(SimulatedRenderFault::flush, "Flush");
            verifySimulatedRenderFault(SimulatedRenderFault::commit, "Commit");

            // Test 8 — clearPresentedFrame() -> render() Recovery
            expect(renderer.isUsingWinRtComp(),
                   "Test 8: main lifecycle renderer must stay in WinRT before clearPresentedFrame");
            expect(SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, kHideWindowFlags) != FALSE,
                   "Test 8: SetWindowPos(SWP_HIDEWINDOW) failed");
            pumpMessages();

            expect(renderer.clearPresentedFrame(),
                   "Test 8: clearPresentedFrame failed on hidden WinRT window");
            expect(!renderer.hasPresentedFrame(),
                   "Test 8: hasPresentedFrame must be false after clearPresentedFrame");
            expect(renderer.presentedFrameClearCount() == kExpectedClearCount,
                   "Test 8: presentedFrameClearCount must increment to 1");

            expect(SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, kShowWindowFlags) != FALSE,
                   "Test 8: SetWindowPos(SWP_SHOWWINDOW) failed");
            pumpMessages();

            renderUntilHostBackdropSettled(
                renderer, darkVm, layout,
                "Test 8: dark transparent recovery render failed after clearPresentedFrame");
            expect(renderer.hasPresentedFrame(),
                   "Test 8: hasPresentedFrame must be true after clearPresentedFrame recovery");
            expect(renderer.isUsingWinRtComp(),
                   "Test 8: WinRT composition must remain active after clearPresentedFrame recovery");
            expect(renderer.isUsingFrostedHostBackdropEffect(),
                   "Test 8: frosted host backdrop effect must be active after clearPresentedFrame recovery");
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

} // namespace

int main() {
    try {
        testGdiFallbackRetirementLifecycle();
        testWinRtCommitPreservesWmQuit();
        testWinRtFrostedHostBackdropLifecycle();
        std::cout << "All GDI retirement tests passed.\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "Test failed: " << ex.what() << "\n";
        return 1;
    }
}
