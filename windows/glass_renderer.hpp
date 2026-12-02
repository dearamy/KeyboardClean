#pragma once
#include "autostart.hpp"
#include "glass_theme.hpp"
#include <windows.h>
#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <dispatcherqueue.h>
#include <windows.ui.composition.h>
#include <windows.ui.composition.desktop.h>
#include <windows.ui.composition.interop.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace clean {

template<class T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() { reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ComPtr(ComPtr&& other) noexcept : ptr_(other.ptr_) { other.ptr_ = nullptr; }
    ComPtr& operator=(ComPtr&& other) noexcept {
        if (this != &other) {
            reset();
            ptr_ = other.ptr_;
            other.ptr_ = nullptr;
        }
        return *this;
    }
    void reset(T* p = nullptr) {
        if (ptr_) ptr_->Release();
        ptr_ = p;
    }
    T** put() {
        reset();
        return &ptr_;
    }
    T* get() const { return ptr_; }
    T* operator->() const { return ptr_; }
    explicit operator bool() const { return ptr_ != nullptr; }
private:
    T* ptr_ = nullptr;
};

struct GlassViewModel {
    Phase phase = Phase::ready;
    AppPage page = AppPage::main;
    LockTargets targets = LockTargets::both();
    Issue issue = Issue::none;
    int seconds = 0;
    float remainingRatio = 1.0f;
    int holdPercent = 0;

    std::wstring statusText;
    std::wstring bluetoothNoticeTitle;
    std::wstring bluetoothNoticeHint;
    std::wstring primaryActionText;
    std::wstring shortcutLabel;
    std::vector<std::wstring> shortcutParts;

    // Settings state
    bool recordingShortcut = false;
    std::vector<std::wstring> recordingPreviewParts;
    std::wstring shortcutFeedback;
    bool shortcutFeedbackError = false;
    bool canResetShortcut = false;
    std::wstring lockNoteText;
    bool lockNoteError = false;

    std::wstring autoStartSubtext;
    AutoStartVisualState autoStartState = AutoStartVisualState::off;
    bool showStartupLink = false;
    bool hasLog = false;
    bool diagnosticsIncomplete = false;

    HitTarget hovered = HitTarget::none;
    HitTarget pressed = HitTarget::none;
    HitTarget focused = HitTarget::none;
    bool showFocusRing = false;

    bool isActive = true;
    bool isDark = false;
    bool transparencyEnabled = true;
    bool highContrast = false;
    bool reducedMotion = false;
    bool win11BackdropSupported = false;
    float pulsePhase = 0.0f;
    float urgencyMix = 0.0f;
    float togglePos = 0.0f;
    int dpi = 96;
};

class GlassRenderer {
public:
    GlassRenderer() = default;
    ~GlassRenderer() { shutdown(); }

    bool initialize(HWND hwnd, int widthPx, int heightPx, int dpi);
    void shutdown();
    bool resize(int widthPx, int heightPx, int dpi);

    bool render(const GlassViewModel& vm, const GlassLayout& layout);
    bool paintFallbackGdi(HDC dc, const GlassViewModel& vm, const GlassLayout& layout);
    void paintGpuBackingZeroAlpha(HDC dc) const;

    void invalidateBackdropCapture(bool dropExisting = false);
    void setBackdropFrameNotificationMessage(UINT msg) { backdropFrameMsg_ = msg; }
    void setBackdropCaptureActive(bool active);
    bool setExternalBackdropTexture(ID3D11Texture2D* tex, int originX, int originY, int texW, int texH);
    void clearExternalBackdropTexture();

    bool simulateDeviceLoss(bool forceFallbackToGdi);

    [[nodiscard]] bool isUsingGdiFallback() const { return useGdiFallback_; }
    [[nodiscard]] bool isUsingHostBackdropBlur() const { return useWinRtComp_; }
    [[nodiscard]] int gpuRecoveryCount() const { return gpuRecoveryCount_; }
    [[nodiscard]] static bool isWin11HostBackdropSupported();
    [[nodiscard]] static bool isWin11AcrylicSupported();

    void applyWindowBackdrop(bool active, bool dark, bool transparencyEnabled, bool highContrast);

private:
    void ensureWin32Icons();
    bool createFactories();
    bool createGpuPipeline();
    bool createWinRtBackdropTree(IDXGIDevice* dxgiDevice);
    void resetWinRtCompTree();
    bool createLegacyDCompTree(IDXGIDevice* dxgiDevice);
    void rebuildWinRtOpticsBrushes(const GlassLayout& layout);
    void updateWinRtBackdropGeometry(const GlassViewModel& vm, const GlassLayout& layout, bool showBlur);
    bool createSwapChainTarget();
    bool createLiquidShaderPipeline();
    [[nodiscard]] bool isLiquidShaderReady() const;
    void dropMonitorBackdrop();
    void startCaptureWorkerIfNeeded();
    void stopCaptureWorker();
    void captureWorkerLoop();
    bool consumeLatestCapturedBackdrop();
    bool renderLiquidGlassPass(const GlassViewModel& vm, const GlassLayout& layout,
                               ID3D11ShaderResourceView* bgSrv, int bgOriginX, int bgOriginY, int bgW, int bgH);
    void loadIconBitmaps();
    void teardownGpuResources();
    void enterGdiFallback();
    bool ensureCountdownFormat(float safeChordWidthDip, float safeHeightDip, float targetFontSizeDip);
    bool ensureCarvedCountdownBitmap(const std::wstring& text, float boxWidthDip, float boxHeightDip,
                                     float fontSizeDip, bool isDark);
    bool renderGpuFrame(const GlassViewModel& vm, const GlassLayout& layout);

    void drawCrystalSlab(const GlassLayout& layout, const GlassPalette& p);
    void drawThickGlassPanel(const DipRect& baseRect, float radius, float bevelWidth,
                             bool hovered, bool pressed, bool accentGlow, const GlassPalette& p);
    void drawMiniAppKeycapEmblem(const DipRect& r, bool locked, const GlassPalette& p);
    void drawOpticalText(const wchar_t* str, IDWriteTextFormat* fmt, const DipRect& rect,
                         ID2D1Brush* fg, const GlassPalette& p);
    void drawLockSummaryCard(const GlassViewModel& vm, const GlassLayout& layout, const GlassPalette& p,
                             ID2D1Brush* textPrimaryB, ID2D1Brush* textSecondaryB, ID2D1Brush* textOnAccentB);
    void drawSettingsView(const GlassViewModel& vm, const GlassLayout& layout, const GlassPalette& p,
                          ID2D1Brush* textPrimaryB, ID2D1Brush* textSecondaryB, ID2D1Brush* textMutedB,
                          ID2D1Brush* warnB);
    void drawCrystalSwitch(const DipRect& swR, bool on, bool indeterminate, float pos, bool hovered,
                           bool focused, const GlassPalette& p);
    void drawTranslucentButton(const DipRect& baseRect, float radius, bool enabled, bool hovered, bool pressed,
                               const std::wstring& label, const GlassPalette& p);
    void drawGlassPill(const DipRect& baseRect, float radius, bool hovered, bool pressed, const GlassPalette& p);
    void drawRoundGlassButton(const DipRect& baseRect, bool hovered, bool pressed, const GlassPalette& p);
    void drawCrystalWaterDrop(float cx, float cy, float radius, bool onDark, bool luminous);
    void drawLiquidSphereForeground(const GlassViewModel& vm, const GlassLayout& layout, const GlassPalette& p,
                                    bool hasCarvedDigits, ID2D1Brush* textPrimaryB);
    void drawLiquidCrystalSphere(const GlassViewModel& vm, const GlassLayout& layout, const GlassPalette& p,
                                 bool hasCarvedDigits, ID2D1Brush* textPrimaryB);
    void drawFocusOutline(const DipRect& r, float radius, const GlassPalette& p);
    void drawKeyboardIcon(float cx, float cy, float size, const ColorRgba& color);
    void drawMouseIcon(float cx, float cy, float size, const ColorRgba& color);
    void drawGearIcon(float cx, float cy, float radius, const ColorRgba& color);
    void drawBackArrowIcon(float cx, float cy, float size, const ColorRgba& color);
    void drawMiniKeycapRow(float x, float y, float h, const std::vector<std::wstring>& keys,
                           const GlassPalette& p, bool rightAlign, bool glowing);

    HWND hwnd_ = nullptr;
    int widthPx_ = 680;
    int heightPx_ = 588;
    int dpi_ = 96;
    bool useGdiFallback_ = false;
    bool useWinRtComp_ = false;
    bool forceGdiAfterLoss_ = false;
    int gpuRecoveryCount_ = 0;

    ComPtr<ID2D1Factory1> d2dFactory_;
    ComPtr<IDWriteFactory> dwriteFactory_;
    ComPtr<IDWriteTextFormat> fmtTitle_;
    ComPtr<IDWriteTextFormat> fmtCardTitle_;
    ComPtr<IDWriteTextFormat> fmtBody_;
    ComPtr<IDWriteTextFormat> fmtBodyWrap_;
    ComPtr<IDWriteTextFormat> fmtCaption_;
    ComPtr<IDWriteTextFormat> fmtKeycap_;
    ComPtr<IDWriteTextFormat> fmtCta_;
    ComPtr<IDWriteTextFormat> fmtCountdown_;
    ComPtr<IDWriteTypography> tabularTypography_;
    float cachedCountdownChord_ = 0.0f;
    float cachedCountdownHeight_ = 0.0f;
    float cachedCountdownTarget_ = 0.0f;
    float resolvedCountdownFontSize_ = 116.0f;
    float countdownInkOffsetX_ = 0.0f;
    float countdownInkOffsetY_ = 0.0f;

    HICON hIconReady_ = nullptr;
    HICON hIconLocked_ = nullptr;
    ComPtr<ID2D1Bitmap> iconReadyBmp_;
    ComPtr<ID2D1Bitmap> iconLockedBmp_;

    ComPtr<ID2D1Bitmap1> carvedDigitBmp_;
    std::wstring carvedDigitText_;
    float carvedDigitBoxW_ = 0.0f;
    float carvedDigitBoxH_ = 0.0f;
    float carvedDigitFont_ = 0.0f;
    float carvedDigitMargin_ = 18.0f;
    bool carvedDigitDark_ = false;
    int carvedDigitDpi_ = 0;

    ComPtr<ID3D11Device> d3dDevice_;
    ComPtr<ID3D11DeviceContext> d3dContext_;
    ComPtr<ID2D1Device> d2dDevice_;
    ComPtr<ID2D1DeviceContext> d2dContext_;
    ComPtr<IDXGISwapChain1> swapChain_;
    ComPtr<ID2D1Bitmap1> d2dTarget_;
    ComPtr<ID3D11RenderTargetView> backBufferRTV_;

    // v6 Real-Time D3D11 HLSL Liquid Glass Refractive & Perturbation Shader Pipeline
    ComPtr<ID3D11VertexShader> liquidVS_;
    ComPtr<ID3D11PixelShader> liquidPS_;
    ComPtr<ID3D11Buffer> liquidCB_;
    ComPtr<ID3D11SamplerState> liquidSampler_;
    ComPtr<ID3D11BlendState> liquidBlend_;
    struct PendingBackdropFrame {
        HMONITOR monitor = nullptr;
        int originX = 0;
        int originY = 0;
        int width = 0;
        int height = 0;
        std::vector<BYTE> bgra;
        std::uint64_t seq = 0;
        bool valid = false;
    };

    ComPtr<ID3D11Texture2D> monitorBackdropTex_;
    ComPtr<ID3D11ShaderResourceView> monitorBackdropSrv_;
    HMONITOR monitorHandle_ = nullptr;
    int monitorOriginX_ = 0;
    int monitorOriginY_ = 0;
    int monitorW_ = 0;
    int monitorH_ = 0;
    std::uint64_t uploadedBackdropSeq_ = 0;
    UINT backdropFrameMsg_ = 0;

    std::mutex captureMutex_;
    std::condition_variable captureCv_;
    std::condition_variable captureIdleCv_;
    std::thread captureThread_;
    bool captureStop_ = false;
    bool captureStopWhenRestored_ = false;
    bool captureWorkerRunning_ = false;
    bool captureActive_ = false;
    bool captureInFlight_ = false;
    HMONITOR captureTargetMon_ = nullptr;
    std::uint64_t captureRequestSeq_ = 0;
    std::uint64_t captureInvalidationEpoch_ = 0;
    PendingBackdropFrame pendingFrame_{};
    // Protected by captureMutex_ for handoff; Win32 SetWindowDisplayAffinity calls are serialized on captureWorkerLoop()
    // while running, and only touched by stopCaptureWorker() after captureThread_.join().
    bool captureAffinityExcluded_ = false;

    ComPtr<ID3D11ShaderResourceView> externalBackdropSrv_;
    int externalOriginX_ = 0;
    int externalOriginY_ = 0;
    int externalW_ = 0;
    int externalH_ = 0;
    bool shaderBacked_ = false;

    ComPtr<ABI::Windows::System::IDispatcherQueueController> dispatcherQueue_;
    ComPtr<ABI::Windows::UI::Composition::ICompositor> compositor_;
    ComPtr<ABI::Windows::UI::Composition::Desktop::IDesktopWindowTarget> desktopTarget_;
    ComPtr<ABI::Windows::UI::Composition::IContainerVisual> rootContainer_;
    ComPtr<ABI::Windows::UI::Composition::IContainerVisual> backdropGroup_;
    ComPtr<ABI::Windows::UI::Composition::ICompositionBrush> hostBackdropBase_;
    static constexpr int kSlabRefractRings = 8;
    static constexpr int kOrbRefractRings = 8;
    ComPtr<ABI::Windows::UI::Composition::ISpriteVisual> slabBevelVis_[kSlabRefractRings];
    ComPtr<ABI::Windows::UI::Composition::ICompositionRoundedRectangleGeometry> slabBevelGeom_[kSlabRefractRings];
    ComPtr<ABI::Windows::UI::Composition::ISpriteVisual> backdropVisual_;
    ComPtr<ABI::Windows::UI::Composition::ICompositionBrush> blurBackdropBrush_;
    ComPtr<ABI::Windows::UI::Composition::ICompositionRoundedRectangleGeometry> backdropGeom_;
    ComPtr<ABI::Windows::UI::Composition::IContainerVisual> orbLensGroup_;
    ComPtr<ABI::Windows::UI::Composition::ICompositionEllipseGeometry> orbOuterClipGeom_;
    ComPtr<ABI::Windows::UI::Composition::ISpriteVisual> orbRingVis_[kOrbRefractRings];
    ComPtr<ABI::Windows::UI::Composition::ICompositionEllipseGeometry> orbRingGeom_[kOrbRefractRings];
    ComPtr<ABI::Windows::UI::Composition::IContainerVisual> orbLiquidGroup_;
    ComPtr<ABI::Windows::UI::Composition::ICompositionEllipseGeometry> orbInnerClipGeom_;
    ComPtr<ABI::Windows::UI::Composition::ISpriteVisual> orbLiquidVis_;
    ComPtr<ABI::Windows::UI::Composition::ICompositionRectangleGeometry> orbLiquidClipRect_;
    int cachedOpticsW_ = 0;
    int cachedOpticsH_ = 0;
    int cachedOpticsDpi_ = 0;
    float cachedSlabCx_ = -1.0f;
    float cachedSlabCy_ = -1.0f;
    float cachedOrbCx_ = -1.0f;
    float cachedOrbCy_ = -1.0f;
    ComPtr<ABI::Windows::UI::Composition::ISpriteVisual> surfaceVisual_;
    ComPtr<ABI::Windows::UI::Composition::ICompositionSurfaceBrush> surfaceBrush_;
    ComPtr<ABI::Windows::UI::Composition::ICompositionSurface> swapChainSurface_;

    ComPtr<IDCompositionDevice> dcompDevice_;
    ComPtr<IDCompositionTarget> dcompTarget_;
    ComPtr<IDCompositionVisual> dcompVisual_;
};

}
