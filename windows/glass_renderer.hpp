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
#include <string_view>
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

enum class HostBackdropEffectDegradeMode {
    none = 0,
    blurOnly = 1,
    rawHostBackdrop = 2
};

enum class HostBackdropTransitionOrder {
    none = 0,
    prePresentBind = 1,
    postPresentBind = 2,
    atomicHiddenReveal = 3
};

enum class HostBackdropOp {
    bindBrush = 0,
    updateGeometry = 1,
    commitPrePresent = 2,
    commitAtomicHiddenReveal = 3,
    present = 4,
    dwmFlush = 5,
    commitPostPresent = 6,
    dwmOptIn = 7,
    dwmOptOut = 8,
    teardownToGdi = 9,
    paintGdiFallback = 10
};

class GlassRenderer {
public:
    GlassRenderer() = default;
    ~GlassRenderer() { shutdown(); }

    bool initialize(HWND hwnd, int widthPx, int heightPx, int dpi);
    void shutdown();
    bool resize(int widthPx, int heightPx, int dpi);

    bool render(const GlassViewModel& vm, const GlassLayout& layout);
    bool paintFallbackGdi(HDC dc, const GlassViewModel& vm, const GlassLayout& layout, bool fullSurfacePaint = true);
    void paintGpuBackingZeroAlpha(HDC dc) const;

    void invalidateBackdropCapture(bool dropExisting = false);
    void invalidateWindowBackdrop();
    [[nodiscard]] bool clearPresentedFrame();
    void setBackdropFrameNotificationMessage(UINT msg) { backdropFrameMsg_ = msg; }
    void setBackdropCaptureActive(bool active);
    bool setExternalBackdropTexture(ID3D11Texture2D* tex, int originX, int originY, int texW, int texH);
    void clearExternalBackdropTexture();

    bool simulateDeviceLoss(bool forceFallbackToGdi);

    [[nodiscard]] bool isUsingGdiFallback() const { return useGdiFallback_; }
    [[nodiscard]] bool isUsingHostBackdropBlur() const { return useWinRtComp_; }
    [[nodiscard]] bool isUsingWinRtComp() const { return !useGdiFallback_ && useWinRtComp_; }
    [[nodiscard]] int gpuRecoveryCount() const { return gpuRecoveryCount_; }
    [[nodiscard]] std::uint32_t gpuFrameCount() const { return gpuFrameCount_; }
    [[nodiscard]] std::uint32_t gpuDeviceGeneration() const { return gpuDeviceGeneration_; }
    [[nodiscard]] std::uint32_t lastPresentedGpuGeneration() const { return lastPresentedGpuGeneration_; }
    [[nodiscard]] std::uint32_t backdropPixelDiscardCount() const { return backdropPixelDiscardCount_; }
    [[nodiscard]] std::uint32_t presentedFrameClearCount() const { return presentedFrameClearCount_; }
    [[nodiscard]] bool hasPresentedFrame() const { return hasPresentedFrame_; }
    [[nodiscard]] bool isGdiSurfaceHidden() const { return gdiSurfaceHidden_; }
    [[nodiscard]] bool isUsingFrostedHostBackdropEffect() const noexcept { return frostedHostBackdropEffect_; }
    [[nodiscard]] bool isUsingLuminosityGuardedHostBackdrop() const noexcept { return frostedBackdropLuminosityGuarded_; }
    [[nodiscard]] bool hasPendingHostBackdropEffect() const noexcept { return pendingBackdropFactory_.get() != nullptr; }
    [[nodiscard]] bool consumeNeedsBackdropFollowupRepaint() noexcept {
        const bool v = needsBackdropFollowupRepaint_;
        needsBackdropFollowupRepaint_ = false;
        return v;
    }
    [[nodiscard]] int appliedHostBackdropDpi() const noexcept { return cachedOpticsDpi_; }
    [[nodiscard]] bool appliedHostBackdropDark() const noexcept { return cachedOpticsDark_; }
    [[nodiscard]] HostBackdropEffectDegradeMode appliedHostBackdropActualMode() const noexcept {
        return cachedOpticsActualMode_;
    }
    [[nodiscard]] bool appliedHostBackdropDwmEnabled() const noexcept { return appliedHostBackdropDwmEnabled_; }
    [[nodiscard]] HostBackdropTransitionOrder lastHostBackdropTransitionOrder() const noexcept {
        return lastHostBackdropTransitionOrder_;
    }
    [[nodiscard]] bool lastRenderedFrameLuminosityGuarded() const noexcept {
        return lastRenderedFrameLuminosityGuarded_;
    }
    [[nodiscard]] bool lastHostBackdropBindFailed() const noexcept {
        return lastHostBackdropBindFailed_;
    }
    [[nodiscard]] const std::vector<HostBackdropOp>& lastRenderOpsForTest() const noexcept {
        return lastRenderOps_;
    }
    [[nodiscard]] std::uint32_t hostBackdropBindCount() const noexcept { return hostBackdropBindCount_; }
    [[nodiscard]] std::uint32_t hostBackdropTransitionFlushCount() const noexcept {
        return hostBackdropTransitionFlushCount_;
    }
    [[nodiscard]] static bool isWin11HostBackdropSupported();
    [[nodiscard]] static bool isWin11AcrylicSupported();

    void setBackdropCaptureDisabledForTest(bool disabled);
    void setHostBackdropEffectDegradeModeForTest(HostBackdropEffectDegradeMode mode);
    void setHostBackdropPendingPollsForTest(int pendingPolls);
    void setPendingHostBackdropTimeoutMsForTest(ULONGLONG timeoutMs);
    void setSimulateHostBackdropPutBrushFailureForTest(bool fail);
    void setSimulateHostBackdropPutBrushFailureCountForTest(int count);
    void setSimulatePresentFailureForTest(bool fail);
    void setSimulateFlushFailureForTest(bool fail);
    void setSimulateCommitFailureForTest(bool fail);
    void setSimulateLiquidCbMapFailureForTest(bool fail);
    void setSimulateHostBackdropDwmOptInFailureForTest(bool fail);
    void setSimulateHostBackdropDwmOptOutFailureForTest(bool fail);
    bool setSolidExternalBackdropForTest(std::uint8_t r, std::uint8_t g, std::uint8_t b);
    static bool evaluateProductionHostBackdropGraphForTest(bool isDark, int dpi,
                                                           const std::uint8_t* inputBgra,
                                                           int width, int height,
                                                           std::vector<std::uint8_t>& outBgra);

private:
    struct StagedWinRtBackdropBrush {
        ComPtr<ABI::Windows::UI::Composition::ICompositionBrush> brush;
        int dpi = 0;
        bool dark = false;
        HostBackdropEffectDegradeMode requestedMode = HostBackdropEffectDegradeMode::none;
        HostBackdropEffectDegradeMode actualMode = HostBackdropEffectDegradeMode::none;
        bool hasBlur = false;
        bool hasGuard = false;
        bool needsBind = false;
        bool isPending = false;
    };

    struct CommittedBackdropGeometry {
        bool valid = false;
        int widthPx = 0;
        int heightPx = 0;
        int dpi = 0;
        float slabLeft = 0.0f;
        float slabTop = 0.0f;
        float slabRight = 0.0f;
        float slabBottom = 0.0f;
        float slabRadius = 0.0f;
    };

    void ensureWin32Icons();
    bool createFactories();
    bool createGpuPipeline();
    bool createWinRtBackdropTree(IDXGIDevice* dxgiDevice);
    void resetWinRtCompTree();
    void clearPendingHostBackdropEffect();
    [[nodiscard]] bool shouldAbortPresentation();
    [[nodiscard]] bool commitWinRtComposition();
    bool createLegacyDCompTree(IDXGIDevice* dxgiDevice);
    [[nodiscard]] bool backdropGeometryChanged(const GlassLayout& layout) const noexcept;
    void recordCommittedBackdropGeometry(const GlassLayout& layout) noexcept;
    [[nodiscard]] bool hasRemainingBrushBindRetries(HostBackdropEffectDegradeMode requestedMode) const noexcept;
    [[nodiscard]] StagedWinRtBackdropBrush prepareWinRtBackdropBrush(bool isDark);
    [[nodiscard]] bool applyStagedWinRtBackdropBrush(const StagedWinRtBackdropBrush& staged);
    void finalizeStagedWinRtBackdropBrush(StagedWinRtBackdropBrush& staged, bool putSucceeded);
    [[nodiscard]] bool updateWinRtBackdropGeometry(const GlassViewModel& vm, const GlassLayout& layout, bool showBlur);
    void applyWindowBackdropInternal(bool active, bool dark, bool transparencyEnabled, bool highContrast,
                                     bool deferHostBackdropDisable);
    [[nodiscard]] bool applyHostBackdropDwmAttribute(bool enabled);
    bool createSwapChainTarget();
    bool createLiquidShaderPipeline();
    [[nodiscard]] bool isLiquidShaderReady() const;
    void dropMonitorBackdrop();
    void startCaptureWorkerIfNeeded();
    void stopCaptureWorker();
    void captureWorkerLoop();
    bool consumeLatestCapturedBackdrop();
    bool renderLiquidGlassPass(const GlassViewModel& vm, const GlassLayout& layout,
                               ID3D11ShaderResourceView* bgSrv, int bgOriginX, int bgOriginY, int bgW, int bgH,
                               bool winRtLuminosityGuarded);
    void loadIconBitmaps();
    void teardownGpuResources();
    void enterGdiFallback(bool deferHostBackdropDisable = false);
    void restoreGdiLayeredStyleIfNeeded();
    bool ensureCountdownFormat(const GlassLayout& layout);
    ID2D1BitmapBrush* ensureFrostedGrainBrush(bool isDark);
    bool renderGpuFrame(const GlassViewModel& vm, const GlassLayout& layout);

    void drawCrystalSlab(const GlassLayout& layout, const GlassPalette& p);
    void drawThickGlassPanel(const DipRect& baseRect, float radius,
                             bool hovered, bool pressed, bool accentGlow, const GlassPalette& p);
    void drawMiniAppKeycapEmblem(const DipRect& r, bool locked, const GlassPalette& p);
    void drawOpticalText(const wchar_t* str, IDWriteTextFormat* fmt, const DipRect& rect,
                         ID2D1Brush* fg, const GlassPalette& p);
    void drawFittedSingleLineText(std::wstring_view text, const DipRect& rect, float startFontDip,
                                  DWRITE_FONT_WEIGHT weight, ID2D1Brush* fg, const GlassPalette& p);
    void drawLockSummaryCard(const GlassViewModel& vm, const GlassLayout& layout, const GlassPalette& p,
                             ID2D1Brush* cardPrimaryB, ID2D1Brush* cardSecondaryB, ID2D1Brush* controlTextB);
    void drawSettingsView(const GlassViewModel& vm, const GlassLayout& layout, const GlassPalette& p,
                          ID2D1Brush* controlPrimaryB, ID2D1Brush* controlSecondaryB, ID2D1Brush* textMutedB,
                          ID2D1Brush* selectedPrimaryB, ID2D1Brush* warnB);
    void drawCrystalSwitch(const DipRect& swR, bool on, bool indeterminate, float pos, bool hovered,
                           bool focused, const GlassPalette& p);
    void drawTranslucentButton(const DipRect& baseRect, float radius, bool enabled, bool hovered, bool pressed,
                               const std::wstring& label, const GlassPalette& p);
    void drawGlassPill(const DipRect& baseRect, float radius, bool hovered, bool pressed, const GlassPalette& p);
    void drawRoundGlassButton(const DipRect& baseRect, bool hovered, bool pressed, const GlassPalette& p);
    void drawLiquidSphereForeground(const GlassViewModel& vm, const GlassLayout& layout, const GlassPalette& p,
                                    ID2D1Brush* textPrimaryB, ID2D1Brush* textSecondaryB);
    void drawLiquidCrystalSphere(const GlassViewModel& vm, const GlassLayout& layout, const GlassPalette& p,
                                 ID2D1Brush* textPrimaryB, ID2D1Brush* textSecondaryB);
    void drawFocusOutline(const DipRect& r, float radius, const GlassPalette& p);
    void drawKeyboardIcon(float cx, float cy, float size, const ColorRgba& color);
    void drawMouseIcon(float cx, float cy, float size, const ColorRgba& color);
    void drawGearIcon(float cx, float cy, float radius, const ColorRgba& color);
    void drawBackArrowIcon(float cx, float cy, float size, const ColorRgba& color);
    [[nodiscard]] float measureMiniKeycapRow(const std::vector<std::wstring>& keys) const;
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
    bool backdropApplied_ = false;
    bool appliedGdiFallback_ = false;
    bool appliedWinRtComp_ = false;
    bool appliedDark_ = false;
    bool appliedTransparency_ = true;
    bool appliedHighContrast_ = false;
    bool surfaceVisualHidden_ = false;
    bool dcompContentAttached_ = false;
    bool hasPresentedFrame_ = false;
    bool gdiSurfaceHidden_ = false;
    bool gdiAddedLayeredStyle_ = false;
    bool pendingFirstFrameCommit_ = false;
    bool clearingPresentedFrame_ = false;
    bool committingComposition_ = false;
    bool quitObserved_ = false;
    bool pendingResize_ = false;
    int pendingWidthPx_ = 0;
    int pendingHeightPx_ = 0;
    int pendingDpi_ = 0;
    std::uint32_t gpuFrameCount_ = 0;
    std::uint32_t gpuDeviceGeneration_ = 0;
    std::uint32_t lastPresentedGpuGeneration_ = 0;
    std::uint32_t backdropPixelDiscardCount_ = 0;
    std::uint32_t presentedFrameClearCount_ = 0;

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
    float cachedCountdownCenterY_ = 0.0f;
    float cachedCountdownTop_ = 0.0f;
    float cachedCountdownClearR_ = 0.0f;
    float resolvedCountdownFontSize_ = 98.0f;
    float countdownInkOffsetX_ = 0.0f;
    float countdownInkOffsetY_ = 0.0f;

    HICON hIconReady_ = nullptr;
    HICON hIconLocked_ = nullptr;
    ComPtr<ID2D1Bitmap> iconReadyBmp_;
    ComPtr<ID2D1Bitmap> iconLockedBmp_;
    ComPtr<ID2D1BitmapBrush> frostedGrainBrushDark_;
    ComPtr<ID2D1BitmapBrush> frostedGrainBrushLight_;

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
    int monitorTexW_ = 0;
    int monitorTexH_ = 0;
    bool monitorBackdropHasMips_ = false;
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
    ComPtr<ABI::Windows::UI::Composition::ISpriteVisual> backdropVisual_;
    ComPtr<ABI::Windows::UI::Composition::ICompositionBrush> blurBackdropBrush_;
    ComPtr<ABI::Windows::UI::Composition::ICompositionRoundedRectangleGeometry> backdropGeom_;
    int cachedOpticsDpi_ = 0;
    bool cachedOpticsDark_ = false;
    HostBackdropEffectDegradeMode cachedOpticsActualMode_ = HostBackdropEffectDegradeMode::none;
    bool frostedHostBackdropEffect_ = false;
    bool frostedBackdropLuminosityGuarded_ = false;
    bool winRtBackdropVisible_ = false;
    CommittedBackdropGeometry committedBackdropGeom_{};
    bool appliedHostBackdropDwmEnabled_ = false;
    bool needsBackdropFollowupRepaint_ = false;
    HostBackdropTransitionOrder lastHostBackdropTransitionOrder_ = HostBackdropTransitionOrder::none;
    bool lastRenderedFrameLuminosityGuarded_ = false;
    bool lastHostBackdropBindFailed_ = false;
    std::vector<HostBackdropOp> lastRenderOps_;
    int dwmOptOutFailureCount_ = 0;
    bool deferredGdiHostBackdropDisable_ = false;
    std::uint32_t hostBackdropBindCount_ = 0;
    std::uint32_t hostBackdropTransitionFlushCount_ = 0;

    ComPtr<ABI::Windows::UI::Composition::ICompositionEffectFactory> pendingBackdropFactory_;
    ComPtr<ABI::Windows::UI::Composition::ICompositionBrush> pendingBackdropBrush_;
    int pendingBackdropDpi_ = 0;
    bool pendingBackdropDark_ = false;
    HostBackdropEffectDegradeMode pendingBackdropDegradeMode_ = HostBackdropEffectDegradeMode::none;
    HostBackdropEffectDegradeMode pendingBackdropActualMode_ = HostBackdropEffectDegradeMode::none;
    bool pendingBackdropHasBlur_ = false;
    bool pendingBackdropHasGuard_ = false;
    bool pendingBackdropIncludedSatMatrix_ = false;
    int pendingBackdropTestPollsRemaining_ = 0;
    ULONGLONG pendingHostBackdropTimeoutMs_ = kMaxPendingHostBackdropRecheckMs;
    ULONGLONG pendingBackdropStartTick_ = 0;
    bool pendingBackdropHasStartTick_ = false;

    bool timedOutPendingValid_ = false;
    int timedOutPendingDpi_ = 0;
    bool timedOutPendingDark_ = false;
    HostBackdropEffectDegradeMode timedOutPendingDegradeMode_ = HostBackdropEffectDegradeMode::none;

    bool degradedBrushSettledValid_ = false;
    int degradedBrushSettledDpi_ = 0;
    bool degradedBrushSettledDark_ = false;
    HostBackdropEffectDegradeMode degradedBrushSettledRequestedMode_ = HostBackdropEffectDegradeMode::none;

    bool failedBrushBindValid_ = false;
    int failedBrushBindDpi_ = 0;
    bool failedBrushBindDark_ = false;
    HostBackdropEffectDegradeMode failedBrushBindRequestedMode_ = HostBackdropEffectDegradeMode::none;
    int failedBrushBindAttempts_ = 0;

    bool backdropCaptureDisabledForTest_ = false;
    HostBackdropEffectDegradeMode hostBackdropDegradeMode_ = HostBackdropEffectDegradeMode::none;
    int hostBackdropPendingPollsForTest_ = 0;
    bool simulateHostBackdropPutBrushFailureForTest_ = false;
    int simulateHostBackdropPutBrushFailureCountForTest_ = 0;
    bool simulatePresentFailureForTest_ = false;
    bool simulateFlushFailureForTest_ = false;
    bool simulateCommitFailureForTest_ = false;
    bool simulateLiquidCbMapFailureForTest_ = false;
    bool simulateHostBackdropDwmOptInFailureForTest_ = false;
    bool simulateHostBackdropDwmOptOutFailureForTest_ = false;

    ComPtr<ABI::Windows::UI::Composition::ISpriteVisual> surfaceVisual_;
    ComPtr<ABI::Windows::UI::Composition::ICompositionSurfaceBrush> surfaceBrush_;
    ComPtr<ABI::Windows::UI::Composition::ICompositionSurface> swapChainSurface_;

    ComPtr<IDCompositionDevice> dcompDevice_;
    ComPtr<IDCompositionTarget> dcompTarget_;
    ComPtr<IDCompositionVisual> dcompVisual_;
};

}
