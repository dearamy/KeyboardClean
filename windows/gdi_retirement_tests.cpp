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
constexpr int kWindowOriginX = 80;
constexpr int kWindowOriginY = 80;
constexpr int kWindowWidthPx = 320;
constexpr int kWindowHeightPx = 240;
constexpr int kWindowDpi = 96;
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

} // namespace

int main() {
    try {
        testGdiFallbackRetirementLifecycle();
        testWinRtCommitPreservesWmQuit();
        std::cout << "All GDI retirement tests passed.\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "Test failed: " << ex.what() << "\n";
        return 1;
    }
}
