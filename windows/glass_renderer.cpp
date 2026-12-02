#include "glass_renderer.hpp"
#include "backdrop_capture_utils.hpp"
#include "liquid_glass_shader.hpp"
#if __has_include("liquid_glass_bytecode.hpp")
#include "liquid_glass_bytecode.hpp"
#define KEYBOARDCLEAN_PRECOMPILED_SHADERS 1
#else
#define KEYBOARDCLEAN_PRECOMPILED_SHADERS 0
#endif
#include "resource.h"
#include <d2d1effects.h>
#include <d3dcompiler.h>
#include <dwmapi.h>
#include <roapi.h>
#include <wincodec.h>
#include <winstring.h>
#include <windows.graphics.effects.h>
#include <windows.graphics.effects.interop.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <type_traits>
#include <vector>

#ifndef DWMWA_USE_HOSTBACKDROPBRUSH
#define DWMWA_USE_HOSTBACKDROPBRUSH 17
#endif
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif
#ifndef DWMWA_COLOR_NONE
#define DWMWA_COLOR_NONE 0xFFFFFFFE
#endif

namespace WUC = ABI::Windows::UI::Composition;
namespace WGE = ABI::Windows::Graphics::Effects;
using ABI::Windows::Foundation::IPropertyValue;
using ABI::Windows::Foundation::IPropertyValueStatics;

namespace clean {
namespace {

constexpr float kPi = 3.14159265358979323846f;

D2D1_COLOR_F toD2D(const ColorRgba& c) {
    return D2D1::ColorF(c.r, c.g, c.b, c.a);
}

D2D1_RECT_F toD2D(const DipRect& r) {
    return D2D1::RectF(r.left, r.top, r.right, r.bottom);
}

D2D1_ROUNDED_RECT toRounded(const DipRect& r, float radius) {
    const float maxR = std::min(r.width(), r.height()) * 0.5f;
    const float rr = std::max(0.0f, std::min(radius, maxR));
    return D2D1::RoundedRect(toD2D(r), rr, rr);
}

using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOEXW*);

DWORD windowsBuildNumber() {
    static const DWORD build = []() -> DWORD {
        if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
            auto fn = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion"));
            if (fn) {
                OSVERSIONINFOEXW info{};
                info.dwOSVersionInfoSize = sizeof(info);
                if (fn(&info) == 0) return info.dwBuildNumber;
            }
        }
        return 0;
    }();
    return build;
}

const wchar_t* preferredUiFontFamily(IDWriteFactory* factory) {
    if (!factory) return L"Segoe UI";
    ComPtr<IDWriteFontCollection> collection;
    if (SUCCEEDED(factory->GetSystemFontCollection(collection.put())) && collection) {
        static constexpr const wchar_t* kCandidates[] = {
            L"Segoe UI Variable Text",
            L"Segoe UI Variable",
            L"Segoe UI"
        };
        for (const wchar_t* name : kCandidates) {
            UINT32 index = 0;
            BOOL exists = FALSE;
            if (SUCCEEDED(collection->FindFamilyName(name, &index, &exists)) && exists) {
                return name;
            }
        }
    }
    return L"Segoe UI";
}

const wchar_t* preferredDisplayFontFamily(IDWriteFactory* factory) {
    if (!factory) return L"Segoe UI";
    ComPtr<IDWriteFontCollection> collection;
    if (SUCCEEDED(factory->GetSystemFontCollection(collection.put())) && collection) {
        static constexpr const wchar_t* kCandidates[] = {
            L"Segoe UI Variable Display",
            L"Segoe UI Variable",
            L"Segoe UI"
        };
        for (const wchar_t* name : kCandidates) {
            UINT32 index = 0;
            BOOL exists = FALSE;
            if (SUCCEEDED(collection->FindFamilyName(name, &index, &exists)) && exists) {
                return name;
            }
        }
    }
    return L"Segoe UI";
}

class HStringRef {
public:
    explicit HStringRef(const wchar_t* text) {
        WindowsCreateStringReference(text, static_cast<UINT32>(wcslen(text)), &hdr_, &str_);
    }
    [[nodiscard]] HSTRING get() const { return str_; }
private:
    HSTRING_HEADER hdr_{};
    HSTRING str_ = nullptr;
};

struct OpticsProp {
    enum Kind { F32, U32, ARR6 } kind = F32;
    float f = 0.0f;
    UINT32 u = 0;
    float m[6]{};
};

// Reusable zero-dependency Direct2D effect descriptor for live Win11 HostBackdropBrush refraction graphs
class OpticsFxNode final : public WGE::IGraphicsEffect,
                           public WGE::IGraphicsEffectSource,
                           public WGE::IGraphicsEffectD2D1Interop {
public:
    OpticsFxNode(GUID clsid, const wchar_t* name,
                 std::vector<WGE::IGraphicsEffectSource*> sources,
                 std::vector<OpticsProp> props)
        : clsid_(clsid), name_(name), sources_(std::move(sources)), props_(std::move(props)) {
        for (auto* s : sources_) if (s) s->AddRef();
    }
    ~OpticsFxNode() {
        for (auto* s : sources_) if (s) s->Release();
    }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (riid == IID_IUnknown || riid == IID_IInspectable || riid == __uuidof(WGE::IGraphicsEffect)) {
            *ppv = static_cast<WGE::IGraphicsEffect*>(this);
            AddRef();
            return S_OK;
        }
        if (riid == __uuidof(WGE::IGraphicsEffectSource)) {
            *ppv = static_cast<WGE::IGraphicsEffectSource*>(this);
            AddRef();
            return S_OK;
        }
        if (riid == __uuidof(WGE::IGraphicsEffectD2D1Interop)) {
            *ppv = static_cast<WGE::IGraphicsEffectD2D1Interop*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    IFACEMETHODIMP_(ULONG) Release() override {
        const ULONG n = --refs_;
        if (n == 0) delete this;
        return n;
    }
    IFACEMETHODIMP GetIids(ULONG* c, IID** iids) override { *c = 0; *iids = nullptr; return S_OK; }
    IFACEMETHODIMP GetRuntimeClassName(HSTRING* s) override {
        return WindowsCreateString(L"KeyboardClean.OpticsFxNode", 26, s);
    }
    IFACEMETHODIMP GetTrustLevel(TrustLevel* t) override { *t = BaseTrust; return S_OK; }
    IFACEMETHODIMP get_Name(HSTRING* name) override {
        return WindowsCreateString(name_.c_str(), static_cast<UINT32>(name_.size()), name);
    }
    IFACEMETHODIMP put_Name(HSTRING) override { return S_OK; }
    IFACEMETHODIMP GetEffectId(GUID* id) override { *id = clsid_; return S_OK; }
    IFACEMETHODIMP GetNamedPropertyMapping(LPCWSTR, UINT*, WGE::GRAPHICS_EFFECT_PROPERTY_MAPPING*) override {
        return E_INVALIDARG;
    }
    IFACEMETHODIMP GetPropertyCount(UINT* count) override {
        *count = static_cast<UINT>(props_.size());
        return S_OK;
    }
    IFACEMETHODIMP GetProperty(UINT index, IPropertyValue** value) override {
        if (index >= props_.size()) return E_INVALIDARG;
        ComPtr<IPropertyValueStatics> pvs;
        HStringRef pvCls(RuntimeClass_Windows_Foundation_PropertyValue);
        if (FAILED(RoGetActivationFactory(pvCls.get(), IID_PPV_ARGS(pvs.put()))) || !pvs) return E_FAIL;
        ComPtr<IInspectable> insp;
        HRESULT hr = E_INVALIDARG;
        const auto& pr = props_[index];
        if (pr.kind == OpticsProp::F32) hr = pvs->CreateSingle(pr.f, insp.put());
        else if (pr.kind == OpticsProp::U32) hr = pvs->CreateUInt32(pr.u, insp.put());
        else if (pr.kind == OpticsProp::ARR6) hr = pvs->CreateSingleArray(6, const_cast<float*>(pr.m), insp.put());
        if (FAILED(hr) || !insp) return hr;
        return insp->QueryInterface(IID_PPV_ARGS(value));
    }
    IFACEMETHODIMP GetSource(UINT index, WGE::IGraphicsEffectSource** src) override {
        if (index >= sources_.size()) return E_INVALIDARG;
        *src = sources_[index];
        if (*src) (*src)->AddRef();
        return S_OK;
    }
    IFACEMETHODIMP GetSourceCount(UINT* count) override {
        *count = static_cast<UINT>(sources_.size());
        return S_OK;
    }

private:
    std::atomic<ULONG> refs_{1};
    GUID clsid_;
    std::wstring name_;
    std::vector<WGE::IGraphicsEffectSource*> sources_;
    std::vector<OpticsProp> props_;
};

// Creates a live WinRT Composition refractive optical brush over HostBackdropBrush:
// HostBackdrop -> 2DAffineTransform(scale + shift around pivot) -> GaussianBlur(sigma) -> Saturation(sat)
ComPtr<WUC::ICompositionBrush> createRefractiveHostBrush(
    WUC::ICompositor* comp, WUC::ICompositionBrush* hostBase,
    float scale, float pivotX, float pivotY, float shiftX, float shiftY,
    float blurSigma, float saturation) {
    ComPtr<WUC::ICompositionBrush> out;
    if (!comp || !hostBase) return out;

    ComPtr<WUC::ICompositionEffectSourceParameterFactory> spFac;
    HStringRef spCls(RuntimeClass_Windows_UI_Composition_CompositionEffectSourceParameter);
    if (FAILED(RoGetActivationFactory(spCls.get(), IID_PPV_ARGS(spFac.put()))) || !spFac) return out;
    ComPtr<WUC::ICompositionEffectSourceParameter> sp;
    HStringRef srcName(L"Source");
    if (FAILED(spFac->Create(srcName.get(), sp.put())) || !sp) return out;
    ComPtr<WGE::IGraphicsEffectSource> srcNode;
    if (FAILED(sp->QueryInterface(IID_PPV_ARGS(srcNode.put()))) || !srcNode) return out;

    WGE::IGraphicsEffectSource* chain = srcNode.get();
    ComPtr<OpticsFxNode> affNode, blurNode, satNode;

    if (std::fabs(scale - 1.0f) > 0.0005f || std::fabs(shiftX) > 0.05f || std::fabs(shiftY) > 0.05f) {
        OpticsProp mat{};
        mat.kind = OpticsProp::ARR6;
        mat.m[0] = scale; mat.m[1] = 0.0f;
        mat.m[2] = 0.0f;  mat.m[3] = scale;
        mat.m[4] = pivotX * (1.0f - scale) + shiftX;
        mat.m[5] = pivotY * (1.0f - scale) + shiftY;
        affNode.reset(new OpticsFxNode(CLSID_D2D12DAffineTransform, L"Refract", {chain}, {
            {OpticsProp::U32, 0.0f, D2D1_2DAFFINETRANSFORM_INTERPOLATION_MODE_LINEAR},
            {OpticsProp::U32, 0.0f, D2D1_BORDER_MODE_HARD},
            mat,
            {OpticsProp::F32, 0.0f, 0}
        }));
        chain = static_cast<WGE::IGraphicsEffectSource*>(affNode.get());
    }

    if (blurSigma > 0.05f) {
        blurNode.reset(new OpticsFxNode(CLSID_D2D1GaussianBlur, L"Blur", {chain}, {
            {OpticsProp::F32, blurSigma, 0},
            {OpticsProp::U32, 0.0f, D2D1_GAUSSIANBLUR_OPTIMIZATION_BALANCED},
            {OpticsProp::U32, 0.0f, D2D1_BORDER_MODE_HARD}
        }));
        chain = static_cast<WGE::IGraphicsEffectSource*>(blurNode.get());
    }

    satNode.reset(new OpticsFxNode(CLSID_D2D1Saturation, L"Sat", {chain}, {
        {OpticsProp::F32, saturation, 0}
    }));

    ComPtr<WUC::ICompositionEffectFactory> fac;
    ComPtr<WUC::ICompositionEffectBrush> effBrush;
    if (SUCCEEDED(comp->CreateEffectFactory(static_cast<WGE::IGraphicsEffect*>(satNode.get()), fac.put())) && fac
        && SUCCEEDED(fac->CreateBrush(effBrush.put())) && effBrush
        && SUCCEEDED(effBrush->SetSourceParameter(srcName.get(), hostBase))) {
        effBrush->QueryInterface(IID_PPV_ARGS(out.put()));
    }
    return out;
}

// Physically exact spherical-cap volume fraction q in [0,1] -> height fraction z = h / (2r) in [0,1]
// Solves q = z^2 * (3 - 2z) analytically: z = 0.5 - sin(asin(1 - 2q) / 3)
float sphericalCapHeightFraction(float q) {
    const float qc = std::clamp(q, 0.0f, 1.0f);
    if (qc <= 0.0f) return 0.0f;
    if (qc >= 1.0f) return 1.0f;
    const float arg = std::clamp(1.0f - 2.0f * qc, -1.0f, 1.0f);
    return std::clamp(0.5f - std::sin(std::asin(arg) / 3.0f), 0.0f, 1.0f);
}

} // namespace

bool GlassRenderer::isWin11HostBackdropSupported() {
    return windowsBuildNumber() >= 22000;
}

bool GlassRenderer::isWin11AcrylicSupported() {
    return windowsBuildNumber() >= 22621;
}

void GlassRenderer::ensureWin32Icons() {
    HINSTANCE mod = GetModuleHandleW(nullptr);
    if (!hIconReady_) {
        hIconReady_ = static_cast<HICON>(LoadImageW(mod, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON, 256, 256, LR_DEFAULTCOLOR));
    }
    if (!hIconLocked_) {
        hIconLocked_ = static_cast<HICON>(LoadImageW(mod, MAKEINTRESOURCEW(IDI_TRAY_LOCKED), IMAGE_ICON, 256, 256, LR_DEFAULTCOLOR));
    }
}

bool GlassRenderer::initialize(HWND hwnd, int widthPx, int heightPx, int dpi) {
    stopCaptureWorker();
    hwnd_ = hwnd;
    widthPx_ = std::max(1, widthPx);
    heightPx_ = std::max(1, heightPx);
    dpi_ = std::max(96, dpi);
    useGdiFallback_ = false;
    useWinRtComp_ = false;
    forceGdiAfterLoss_ = false;

    // Preload official 256x256 Win32 icons BEFORE GPU init so even first-boot GDI fallback draws real icons!
    ensureWin32Icons();

    if (!dispatcherQueue_) {
        DispatcherQueueOptions dqOpts{sizeof(dqOpts), DQTYPE_THREAD_CURRENT, DQTAT_COM_STA};
        CreateDispatcherQueueController(dqOpts, dispatcherQueue_.put());
    }

    if (!createFactories() || !createGpuPipeline()) {
        enterGdiFallback();
        return true;
    }
    return true;
}

void GlassRenderer::shutdown() {
    stopCaptureWorker();
    teardownGpuResources();
    if (hIconReady_) { DestroyIcon(hIconReady_); hIconReady_ = nullptr; }
    if (hIconLocked_) { DestroyIcon(hIconLocked_); hIconLocked_ = nullptr; }
    dispatcherQueue_.reset();
    fmtTitle_.reset();
    fmtCardTitle_.reset();
    fmtBody_.reset();
    fmtBodyWrap_.reset();
    fmtCaption_.reset();
    fmtKeycap_.reset();
    fmtCta_.reset();
    fmtCountdown_.reset();
    tabularTypography_.reset();
    dwriteFactory_.reset();
    d2dFactory_.reset();
    hwnd_ = nullptr;
}

bool GlassRenderer::createFactories() {
    if (!d2dFactory_) {
        D2D1_FACTORY_OPTIONS opts{};
        if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1),
                                     &opts, reinterpret_cast<void**>(d2dFactory_.put())))) {
            return false;
        }
    }
    if (!dwriteFactory_) {
        if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                       reinterpret_cast<IUnknown**>(dwriteFactory_.put())))) {
            return false;
        }
    }
    if (!tabularTypography_) {
        if (SUCCEEDED(dwriteFactory_->CreateTypography(tabularTypography_.put())) && tabularTypography_) {
            DWRITE_FONT_FEATURE feat{DWRITE_FONT_FEATURE_TAG_TABULAR_FIGURES, 1};
            tabularTypography_->AddFontFeature(feat);
        }
    }

    const wchar_t* family = preferredUiFontFamily(dwriteFactory_.get());
    const auto makeFormat = [&](ComPtr<IDWriteTextFormat>& out, float size, DWRITE_FONT_WEIGHT weight,
                                DWRITE_TEXT_ALIGNMENT align, DWRITE_PARAGRAPH_ALIGNMENT valign, bool wrap) {
        out.reset();
        if (FAILED(dwriteFactory_->CreateTextFormat(family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                                    DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", out.put()))) {
            return false;
        }
        out->SetTextAlignment(align);
        out->SetParagraphAlignment(valign);
        out->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        if (!wrap) {
            DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            ComPtr<IDWriteInlineObject> ellipsis;
            dwriteFactory_->CreateEllipsisTrimmingSign(out.get(), ellipsis.put());
            out->SetTrimming(&trim, ellipsis.get());
        }
        return true;
    };

    if (!makeFormat(fmtTitle_, 20.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false)) return false;
    if (!makeFormat(fmtCardTitle_, 16.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false)) return false;
    if (!makeFormat(fmtBody_, 12.5f, DWRITE_FONT_WEIGHT_MEDIUM,
                    DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false)) return false;
    if (!makeFormat(fmtBodyWrap_, 12.5f, DWRITE_FONT_WEIGHT_MEDIUM,
                    DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true)) return false;
    if (!makeFormat(fmtCaption_, 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false)) return false;
    if (!makeFormat(fmtKeycap_, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false)) return false;
    if (!makeFormat(fmtCta_, 15.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false)) return false;

    cachedCountdownChord_ = 0.0f;
    cachedCountdownHeight_ = 0.0f;
    cachedCountdownTarget_ = 0.0f;
    return true;
}

void GlassRenderer::resetWinRtCompTree() {
    if (desktopTarget_) {
        ComPtr<WUC::ICompositionTarget> baseTarget;
        if (SUCCEEDED(desktopTarget_->QueryInterface(IID_PPV_ARGS(baseTarget.put()))) && baseTarget) {
            baseTarget->put_Root(nullptr);
        }
    }
    swapChainSurface_.reset();
    surfaceBrush_.reset();
    surfaceVisual_.reset();
    orbLiquidClipRect_.reset();
    orbLiquidVis_.reset();
    orbInnerClipGeom_.reset();
    orbLiquidGroup_.reset();
    for (int i = 0; i < kOrbRefractRings; ++i) {
        orbRingGeom_[i].reset();
        orbRingVis_[i].reset();
    }
    orbOuterClipGeom_.reset();
    orbLensGroup_.reset();
    backdropGeom_.reset();
    blurBackdropBrush_.reset();
    backdropVisual_.reset();
    for (int i = 0; i < kSlabRefractRings; ++i) {
        slabBevelGeom_[i].reset();
        slabBevelVis_[i].reset();
    }
    hostBackdropBase_.reset();
    backdropGroup_.reset();
    rootContainer_.reset();
    desktopTarget_.reset();
    compositor_.reset();
    cachedOpticsW_ = cachedOpticsH_ = cachedOpticsDpi_ = 0;
    cachedSlabCx_ = cachedSlabCy_ = cachedOrbCx_ = cachedOrbCy_ = -1.0f;
    useWinRtComp_ = false;
}

void GlassRenderer::dropMonitorBackdrop() {
    monitorBackdropSrv_.reset();
    monitorBackdropTex_.reset();
    monitorHandle_ = nullptr;
    monitorOriginX_ = monitorOriginY_ = monitorW_ = monitorH_ = 0;
}

void GlassRenderer::teardownGpuResources() {
    setBackdropCaptureActive(false);
    carvedDigitBmp_.reset();
    carvedDigitText_.clear();
    iconReadyBmp_.reset();
    iconLockedBmp_.reset();

    resetWinRtCompTree();

    if (dcompDevice_ && dcompTarget_) {
        BOOL valid = FALSE;
        if (SUCCEEDED(dcompDevice_->CheckDeviceState(&valid)) && valid) {
            dcompTarget_->SetRoot(nullptr);
            dcompDevice_->Commit();
            dcompDevice_->WaitForCommitCompletion();
        }
    }
    dcompVisual_.reset();
    dcompTarget_.reset();
    dcompDevice_.reset();

    externalBackdropSrv_.reset();
    dropMonitorBackdrop();
    liquidBlend_.reset();
    liquidSampler_.reset();
    liquidCB_.reset();
    liquidPS_.reset();
    liquidVS_.reset();
    backBufferRTV_.reset();
    d2dTarget_.reset();
    swapChain_.reset();
    d2dContext_.reset();
    d2dDevice_.reset();
    d3dContext_.reset();
    d3dDevice_.reset();
    uploadedBackdropSeq_ = 0;
}

bool GlassRenderer::createWinRtBackdropTree(IDXGIDevice* /*dxgiDevice*/) {
    if (!hwnd_ || !swapChain_ || !dispatcherQueue_ || !isWin11HostBackdropSupported()) return false;

    // CRITICAL Windows 11 22000+ requirement: opt top-level Win32 HWND into live HostBackdropBrush!
    const BOOL enableHost = TRUE;
    if (FAILED(DwmSetWindowAttribute(hwnd_, DWMWA_USE_HOSTBACKDROPBRUSH, &enableHost, sizeof(enableHost)))) {
        return false;
    }

    ComPtr<IInspectable> compInsp;
    HStringRef compCls(RuntimeClass_Windows_UI_Composition_Compositor);
    if (FAILED(RoActivateInstance(compCls.get(), compInsp.put())) || !compInsp) return false;

    ComPtr<WUC::ICompositor> comp;
    ComPtr<WUC::ICompositor3> comp3;
    ComPtr<WUC::ICompositor5> comp5;
    ComPtr<WUC::ICompositor6> comp6;
    ComPtr<WUC::Desktop::ICompositorDesktopInterop> desktopInterop;
    ComPtr<WUC::ICompositorInterop> interop;
    if (FAILED(compInsp->QueryInterface(IID_PPV_ARGS(comp.put())))
        || FAILED(compInsp->QueryInterface(IID_PPV_ARGS(comp3.put())))
        || FAILED(compInsp->QueryInterface(IID_PPV_ARGS(comp5.put())))
        || FAILED(compInsp->QueryInterface(IID_PPV_ARGS(comp6.put())))
        || FAILED(compInsp->QueryInterface(IID_PPV_ARGS(desktopInterop.put())))
        || FAILED(compInsp->QueryInterface(IID_PPV_ARGS(interop.put())))) {
        return false;
    }

    if (FAILED(desktopInterop->CreateDesktopWindowTarget(hwnd_, TRUE, desktopTarget_.put())) || !desktopTarget_) {
        return false;
    }
    if (FAILED(comp->CreateContainerVisual(rootContainer_.put())) || !rootContainer_) return false;
    if (FAILED(comp->CreateContainerVisual(backdropGroup_.put())) || !backdropGroup_) return false;

    // 1. Live HostBackdropBrush base + ultra-clear optical crystal fallback (sigma = 1.5 DIP, sat = 1.14)
    ComPtr<WUC::ICompositionBackdropBrush> hostBrush;
    if (FAILED(comp3->CreateHostBackdropBrush(hostBrush.put())) || !hostBrush) return false;
    if (FAILED(hostBrush->QueryInterface(IID_PPV_ARGS(hostBackdropBase_.put()))) || !hostBackdropBase_) return false;

    blurBackdropBrush_ = createRefractiveHostBrush(comp.get(), hostBackdropBase_.get(),
                                                   1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.5f, 1.14f);
    if (!blurBackdropBrush_) {
        hostBackdropBase_->QueryInterface(IID_PPV_ARGS(blurBackdropBrush_.put()));
    }

    ComPtr<WUC::IVisualCollection> bgKids;
    if (FAILED(backdropGroup_->get_Children(bgKids.put())) || !bgKids) return false;

    const auto attachRoundedSprite = [&](ComPtr<WUC::ISpriteVisual>& vis,
                                         ComPtr<WUC::ICompositionRoundedRectangleGeometry>& geom,
                                         WUC::IVisualCollection* parentKids) -> bool {
        if (FAILED(comp->CreateSpriteVisual(vis.put())) || !vis) return false;
        if (FAILED(comp5->CreateRoundedRectangleGeometry(geom.put())) || !geom) return false;
        ComPtr<WUC::ICompositionGeometry> baseG;
        ComPtr<WUC::ICompositionGeometricClip> gc;
        ComPtr<WUC::ICompositionClip> clip;
        ComPtr<WUC::IVisual> baseV;
        if (FAILED(geom->QueryInterface(IID_PPV_ARGS(baseG.put())))
            || FAILED(comp6->CreateGeometricClipWithGeometry(baseG.get(), gc.put()))
            || FAILED(gc->QueryInterface(IID_PPV_ARGS(clip.put())))
            || FAILED(vis->QueryInterface(IID_PPV_ARGS(baseV.put())))) {
            return false;
        }
        vis->put_Brush(blurBackdropBrush_.get());
        baseV->put_Clip(clip.get());
        parentKids->InsertAtTop(baseV.get());
        return true;
    };

    // 8 smooth concentric thick-bevel slab refraction micro-rings + ultra-clear flat crystal interior!
    for (int i = 0; i < kSlabRefractRings; ++i) {
        if (!attachRoundedSprite(slabBevelVis_[i], slabBevelGeom_[i], bgKids.get())) return false;
    }
    if (!attachRoundedSprite(backdropVisual_, backdropGeom_, bgKids.get())) return false;

    // 2. Convex 336-DIP Crystal Sphere 8-Ring Smooth Optical Lens + Waterline Snell-Break Group
    if (FAILED(comp->CreateContainerVisual(orbLensGroup_.put())) || !orbLensGroup_
        || FAILED(comp5->CreateEllipseGeometry(orbOuterClipGeom_.put())) || !orbOuterClipGeom_) {
        return false;
    }
    {
        ComPtr<WUC::ICompositionGeometry> baseG;
        ComPtr<WUC::ICompositionGeometricClip> gc;
        ComPtr<WUC::ICompositionClip> clip;
        ComPtr<WUC::IVisual> orbGroupVis;
        if (FAILED(orbOuterClipGeom_->QueryInterface(IID_PPV_ARGS(baseG.put())))
            || FAILED(comp6->CreateGeometricClipWithGeometry(baseG.get(), gc.put()))
            || FAILED(gc->QueryInterface(IID_PPV_ARGS(clip.put())))
            || FAILED(orbLensGroup_->QueryInterface(IID_PPV_ARGS(orbGroupVis.put())))) {
            return false;
        }
        orbGroupVis->put_Clip(clip.get());
        orbGroupVis->put_Opacity(0.0f);
        bgKids->InsertAtTop(orbGroupVis.get());
    }

    ComPtr<WUC::IVisualCollection> orbKids;
    if (FAILED(orbLensGroup_->get_Children(orbKids.put())) || !orbKids) return false;
    for (int i = 0; i < kOrbRefractRings; ++i) {
        if (FAILED(comp->CreateSpriteVisual(orbRingVis_[i].put())) || !orbRingVis_[i]
            || FAILED(comp5->CreateEllipseGeometry(orbRingGeom_[i].put())) || !orbRingGeom_[i]) {
            return false;
        }
        ComPtr<WUC::ICompositionGeometry> baseG;
        ComPtr<WUC::ICompositionGeometricClip> gc;
        ComPtr<WUC::ICompositionClip> clip;
        ComPtr<WUC::IVisual> baseV;
        if (FAILED(orbRingGeom_[i]->QueryInterface(IID_PPV_ARGS(baseG.put())))
            || FAILED(comp6->CreateGeometricClipWithGeometry(baseG.get(), gc.put()))
            || FAILED(gc->QueryInterface(IID_PPV_ARGS(clip.put())))
            || FAILED(orbRingVis_[i]->QueryInterface(IID_PPV_ARGS(baseV.put())))) {
            return false;
        }
        orbRingVis_[i]->put_Brush(blurBackdropBrush_.get());
        baseV->put_Clip(clip.get());
        orbKids->InsertAtTop(baseV.get());
    }

    // Dynamic liquid refraction layer (inner-circle container -> dynamic waterline rectangle clip!)
    if (FAILED(comp->CreateContainerVisual(orbLiquidGroup_.put())) || !orbLiquidGroup_
        || FAILED(comp5->CreateEllipseGeometry(orbInnerClipGeom_.put())) || !orbInnerClipGeom_
        || FAILED(comp->CreateSpriteVisual(orbLiquidVis_.put())) || !orbLiquidVis_
        || FAILED(comp5->CreateRectangleGeometry(orbLiquidClipRect_.put())) || !orbLiquidClipRect_) {
        return false;
    }
    {
        ComPtr<WUC::ICompositionGeometry> innerG, rectG;
        ComPtr<WUC::ICompositionGeometricClip> innerGc, rectGc;
        ComPtr<WUC::ICompositionClip> innerClip, rectClip;
        ComPtr<WUC::IVisual> liqGroupVis, liqVis;
        ComPtr<WUC::IVisualCollection> liqKids;
        if (FAILED(orbInnerClipGeom_->QueryInterface(IID_PPV_ARGS(innerG.put())))
            || FAILED(comp6->CreateGeometricClipWithGeometry(innerG.get(), innerGc.put()))
            || FAILED(innerGc->QueryInterface(IID_PPV_ARGS(innerClip.put())))
            || FAILED(orbLiquidGroup_->QueryInterface(IID_PPV_ARGS(liqGroupVis.put())))
            || FAILED(orbLiquidGroup_->get_Children(liqKids.put()))
            || FAILED(orbLiquidClipRect_->QueryInterface(IID_PPV_ARGS(rectG.put())))
            || FAILED(comp6->CreateGeometricClipWithGeometry(rectG.get(), rectGc.put()))
            || FAILED(rectGc->QueryInterface(IID_PPV_ARGS(rectClip.put())))
            || FAILED(orbLiquidVis_->QueryInterface(IID_PPV_ARGS(liqVis.put())))) {
            return false;
        }
        liqGroupVis->put_Clip(innerClip.get());
        orbLiquidVis_->put_Brush(blurBackdropBrush_.get());
        liqVis->put_Clip(rectClip.get());
        liqKids->InsertAtTop(liqVis.get());
        orbKids->InsertAtTop(liqGroupVis.get());
    }

    // 3. Top visual: Premultiplied BGRA8 DXGI SwapChain carrying our thick optical glass & neumorphic HUD
    if (FAILED(interop->CreateCompositionSurfaceForSwapChain(swapChain_.get(), swapChainSurface_.put()))
        || !swapChainSurface_) {
        return false;
    }
    if (FAILED(comp->CreateSurfaceBrushWithSurface(swapChainSurface_.get(), surfaceBrush_.put()))
        || !surfaceBrush_) {
        return false;
    }
    surfaceBrush_->put_Stretch(WUC::CompositionStretch_Fill);
    if (FAILED(comp->CreateSpriteVisual(surfaceVisual_.put())) || !surfaceVisual_) return false;

    ComPtr<WUC::ICompositionBrush> baseSurfBrush;
    ComPtr<WUC::IVisual> bgGroupBaseVis, surfaceBaseVis;
    if (FAILED(surfaceBrush_->QueryInterface(IID_PPV_ARGS(baseSurfBrush.put())))
        || FAILED(backdropGroup_->QueryInterface(IID_PPV_ARGS(bgGroupBaseVis.put())))
        || FAILED(surfaceVisual_->QueryInterface(IID_PPV_ARGS(surfaceBaseVis.put())))) {
        return false;
    }
    surfaceVisual_->put_Brush(baseSurfBrush.get());
    surfaceBaseVis->put_Size({static_cast<float>(widthPx_), static_cast<float>(heightPx_)});
    bgGroupBaseVis->put_Size({static_cast<float>(widthPx_), static_cast<float>(heightPx_)});

    ComPtr<WUC::IVisualCollection> children;
    if (FAILED(rootContainer_->get_Children(children.put())) || !children) return false;
    if (FAILED(children->InsertAtTop(bgGroupBaseVis.get()))
        || FAILED(children->InsertAtTop(surfaceBaseVis.get()))) {
        return false;
    }

    ComPtr<WUC::ICompositionTarget> baseTarget;
    ComPtr<WUC::IVisual> rootBaseVis;
    if (FAILED(desktopTarget_->QueryInterface(IID_PPV_ARGS(baseTarget.put())))
        || FAILED(rootContainer_->QueryInterface(IID_PPV_ARGS(rootBaseVis.put())))) {
        return false;
    }
    rootBaseVis->put_Size({static_cast<float>(widthPx_), static_cast<float>(heightPx_)});
    if (FAILED(baseTarget->put_Root(rootBaseVis.get()))) return false;

    compositor_ = std::move(comp);
    cachedOpticsW_ = cachedOpticsH_ = cachedOpticsDpi_ = 0;
    useWinRtComp_ = true;
    return true;
}

void GlassRenderer::rebuildWinRtOpticsBrushes(const GlassLayout& layout) {
    if (!useWinRtComp_ || !compositor_ || !hostBackdropBase_) return;
    const float sc = static_cast<float>(dpi_) / 96.0f;
    const float slabCx = layout.slabRect.centerX() * sc;
    const float slabCy = layout.slabRect.centerY() * sc;
    const float orbCx = layout.dialCenterX * sc;
    const float orbCy = layout.dialCenterY * sc;

    if (cachedOpticsW_ == widthPx_ && cachedOpticsH_ == heightPx_ && cachedOpticsDpi_ == dpi_
        && std::fabs(cachedSlabCx_ - slabCx) < 0.5f && std::fabs(cachedSlabCy_ - slabCy) < 0.5f
        && std::fabs(cachedOrbCx_ - orbCx) < 0.5f && std::fabs(cachedOrbCy_ - orbCy) < 0.5f) {
        return;
    }

    // Smooth 8-ring thick-bevel slab optical refraction (<= 1.4px per micro-step -> silky continuous glass bend!)
    for (int i = 0; i < kSlabRefractRings; ++i) {
        const float u = 1.0f - (static_cast<float>(i) / static_cast<float>(kSlabRefractRings)); // 1.0 outer -> 0.125 inner
        const float sCurve = u * u;
        const float ringScale = 1.0f + 0.034f * sCurve;
        const float ringBlur = (1.15f + 0.35f * (1.0f - u)) * sc;
        const float ringSat = 1.14f + 0.24f * u;
        auto br = createRefractiveHostBrush(compositor_.get(), hostBackdropBase_.get(),
                                            ringScale, slabCx, slabCy, 0.0f, 0.0f,
                                            ringBlur, ringSat);
        slabBevelVis_[i]->put_Brush(br ? br.get() : blurBackdropBrush_.get());
    }
    auto centerBr = createRefractiveHostBrush(compositor_.get(), hostBackdropBase_.get(),
                                              1.0f, slabCx, slabCy, 0.0f, 0.0f, 1.5f * sc, 1.14f);
    if (centerBr) blurBackdropBrush_ = std::move(centerBr);
    backdropVisual_->put_Brush(blurBackdropBrush_.get());

    // Smooth 8-ring convex crystal sphere lens (continuous spherical curvature, zero sawtooth zigzags!)
    for (int i = 0; i < kOrbRefractRings; ++i) {
        const float u = 1.0f - (static_cast<float>(i) / static_cast<float>(kOrbRefractRings - 1)); // 1.0 rim -> 0.0 core
        const float ringScale = 1.028f + 0.088f * (u * u);
        const float ringBlur = (0.75f + 0.25f * (1.0f - u)) * sc;
        const float ringSat = 1.16f + 0.22f * u;
        auto br = createRefractiveHostBrush(compositor_.get(), hostBackdropBase_.get(),
                                            ringScale, orbCx, orbCy, 0.0f, 0.0f,
                                            ringBlur, ringSat);
        orbRingVis_[i]->put_Brush(br ? br.get() : blurBackdropBrush_.get());
    }

    // Waterline Snell's-law refraction break (aquatic index n=1.333 cleanly offsets vertical lines across waterline!)
    auto liqBr = createRefractiveHostBrush(compositor_.get(), hostBackdropBase_.get(),
                                           1.072f, orbCx, orbCy, 5.5f * sc, 2.0f * sc,
                                           0.85f * sc, 1.38f);
    orbLiquidVis_->put_Brush(liqBr ? liqBr.get() : blurBackdropBrush_.get());

    cachedOpticsW_ = widthPx_;
    cachedOpticsH_ = heightPx_;
    cachedOpticsDpi_ = dpi_;
    cachedSlabCx_ = slabCx;
    cachedSlabCy_ = slabCy;
    cachedOrbCx_ = orbCx;
    cachedOrbCy_ = orbCy;
}

bool GlassRenderer::createLegacyDCompTree(IDXGIDevice* dxgiDevice) {
    if (FAILED(DCompositionCreateDevice(dxgiDevice, __uuidof(IDCompositionDevice),
                                        reinterpret_cast<void**>(dcompDevice_.put())))
        || FAILED(dcompDevice_->CreateTargetForHwnd(hwnd_, TRUE, dcompTarget_.put()))
        || FAILED(dcompDevice_->CreateVisual(dcompVisual_.put()))
        || FAILED(dcompVisual_->SetContent(swapChain_.get()))
        || FAILED(dcompTarget_->SetRoot(dcompVisual_.get()))) {
        return false;
    }
    return SUCCEEDED(dcompDevice_->Commit());
}

void GlassRenderer::updateWinRtBackdropGeometry(const GlassViewModel& vm, const GlassLayout& layout, bool showBlur) {
    if (!useWinRtComp_ || !backdropGroup_ || !backdropVisual_ || !backdropGeom_ || !surfaceVisual_ || !rootContainer_) return;

    const float scale = static_cast<float>(dpi_) / 96.0f;
    const float wPx = static_cast<float>(widthPx_);
    const float hPx = static_cast<float>(heightPx_);

    if (showBlur) {
        rebuildWinRtOpticsBrushes(layout);
    }

    const auto setVisSize = [&](IUnknown* unk) {
        if (!unk) return;
        ComPtr<WUC::IVisual> v;
        if (SUCCEEDED(unk->QueryInterface(IID_PPV_ARGS(v.put()))) && v) v->put_Size({wPx, hPx});
    };
    setVisSize(rootContainer_.get());
    setVisSize(backdropGroup_.get());
    setVisSize(surfaceVisual_.get());
    setVisSize(backdropVisual_.get());
    setVisSize(orbLensGroup_.get());
    setVisSize(orbLiquidGroup_.get());
    setVisSize(orbLiquidVis_.get());
    for (int i = 0; i < kSlabRefractRings; ++i) setVisSize(slabBevelVis_[i].get());
    for (int i = 0; i < kOrbRefractRings; ++i) setVisSize(orbRingVis_[i].get());

    ComPtr<WUC::IVisual> bgGroupVis;
    if (SUCCEEDED(backdropGroup_->QueryInterface(IID_PPV_ARGS(bgGroupVis.put()))) && bgGroupVis) {
        bgGroupVis->put_Opacity(showBlur ? 1.0f : 0.0f);
    }

    const float maxInset = std::min(layout.slabRect.width(), layout.slabRect.height()) * 0.25f;
    const float totalBevel = layout.micro ? 6.0f : (layout.compact ? 11.0f : 16.0f);
    const float step = totalBevel / static_cast<float>(kSlabRefractRings);
    const auto setSlabGeom = [&](WUC::ICompositionRoundedRectangleGeometry* g, float insetDip) {
        if (!g) return;
        const float ins = std::min(insetDip, maxInset);
        const float rr = std::max(2.0f, layout.slabRadius - ins * 0.72f);
        g->put_Offset({(layout.slabRect.left + ins) * scale, (layout.slabRect.top + ins) * scale});
        g->put_Size({std::max(1.0f, (layout.slabRect.width() - ins * 2.0f)) * scale,
                     std::max(1.0f, (layout.slabRect.height() - ins * 2.0f)) * scale});
        g->put_CornerRadius({rr * scale, rr * scale});
    };
    for (int i = 0; i < kSlabRefractRings; ++i) {
        setSlabGeom(slabBevelGeom_[i].get(), step * static_cast<float>(i));
    }
    setSlabGeom(backdropGeom_.get(), totalBevel);

    const bool showOrb = showBlur && (vm.phase == Phase::locked || vm.phase == Phase::preparing)
                      && layout.dialOuterRadius >= 16.0f;
    ComPtr<WUC::IVisual> orbVis, liqGroupVis;
    if (SUCCEEDED(orbLensGroup_->QueryInterface(IID_PPV_ARGS(orbVis.put()))) && orbVis) {
        orbVis->put_Opacity(showOrb ? 1.0f : 0.0f);
    }
    if (showOrb) {
        const float cxPx = layout.dialCenterX * scale;
        const float cyPx = layout.dialCenterY * scale;
        const float R = layout.dialOuterRadius;
        const float r = layout.dialInnerRadius;
        orbOuterClipGeom_->put_Center({cxPx, cyPx});
        orbOuterClipGeom_->put_Radius({R * scale, R * scale});

        for (int i = 0; i < kOrbRefractRings; ++i) {
            const float frac = 1.0f - (static_cast<float>(i) / static_cast<float>(kOrbRefractRings)) * 0.42f;
            const float rrPx = std::max(1.0f, R * frac * scale);
            orbRingGeom_[i]->put_Center({cxPx, cyPx});
            orbRingGeom_[i]->put_Radius({rrPx, rrPx});
        }

        const float q = (vm.phase == Phase::locked) ? std::clamp(vm.remainingRatio, 0.0f, 1.0f) : 1.0f;
        const bool showLiq = (q > 0.002f);
        if (SUCCEEDED(orbLiquidGroup_->QueryInterface(IID_PPV_ARGS(liqGroupVis.put()))) && liqGroupVis) {
            liqGroupVis->put_Opacity(showLiq ? 1.0f : 0.0f);
        }
        if (showLiq) {
            orbInnerClipGeom_->put_Center({cxPx, cyPx});
            orbInnerClipGeom_->put_Radius({r * scale, r * scale});
            const float z = sphericalCapHeightFraction(q);
            const float yWater = (layout.dialCenterY + r - 2.0f * r * z) * scale;
            const float bottomPx = (layout.dialCenterY + r + 2.0f) * scale;
            orbLiquidClipRect_->put_Offset({(layout.dialCenterX - r - 2.0f) * scale, yWater});
            orbLiquidClipRect_->put_Size({(r * 2.0f + 4.0f) * scale, std::max(1.0f, bottomPx - yWater)});
        }
    }
}

bool GlassRenderer::createGpuPipeline() {
    if (!hwnd_ || !d2dFactory_) return false;
    teardownGpuResources();

    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1};
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                                   levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
                                   d3dDevice_.put(), nullptr, d3dContext_.put());
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags,
                               levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
                               d3dDevice_.put(), nullptr, d3dContext_.put());
        if (FAILED(hr)) return false;
    }

    ComPtr<IDXGIDevice> dxgiDevice;
    if (FAILED(d3dDevice_->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(dxgiDevice.put())))) {
        teardownGpuResources();
        return false;
    }

    if (FAILED(d2dFactory_->CreateDevice(dxgiDevice.get(), d2dDevice_.put()))
        || FAILED(d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, d2dContext_.put()))) {
        teardownGpuResources();
        return false;
    }

    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIFactory2> factory;
    if (FAILED(dxgiDevice->GetAdapter(adapter.put()))
        || FAILED(adapter->GetParent(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(factory.put())))) {
        teardownGpuResources();
        return false;
    }

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = static_cast<UINT>(std::max(1, widthPx_));
    desc.Height = static_cast<UINT>(std::max(1, heightPx_));
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    desc.Scaling = DXGI_SCALING_STRETCH;

    if (FAILED(factory->CreateSwapChainForComposition(dxgiDevice.get(), &desc, nullptr, swapChain_.put()))) {
        teardownGpuResources();
        return false;
    }

    if (!createWinRtBackdropTree(dxgiDevice.get())) {
        resetWinRtCompTree();

        if (!createLegacyDCompTree(dxgiDevice.get())) {
            teardownGpuResources();
            return false;
        }
    }

    if (!createSwapChainTarget()) {
        teardownGpuResources();
        return false;
    }

    createLiquidShaderPipeline();
    loadIconBitmaps();
    return true;
}

void GlassRenderer::invalidateBackdropCapture(bool dropExisting) {
    {
        std::lock_guard<std::mutex> lk(captureMutex_);
        ++captureRequestSeq_;
        ++captureInvalidationEpoch_;
        if (dropExisting) {
            pendingFrame_.valid = false;
            pendingFrame_.bgra.clear();
            pendingFrame_.monitor = nullptr;
        }
    }
    if (dropExisting) {
        dropMonitorBackdrop();
        uploadedBackdropSeq_ = 0;
    }
    captureCv_.notify_one();
}

void GlassRenderer::setBackdropCaptureActive(bool active) {
    {
        std::unique_lock<std::mutex> lk(captureMutex_);
        captureActive_ = active && !externalBackdropSrv_;
        if (!captureActive_) {
            ++captureInvalidationEpoch_;
            pendingFrame_.valid = false;
            pendingFrame_.bgra.clear();
            pendingFrame_.monitor = nullptr;
            captureCv_.notify_all();
            // Synchronize pause completion with any in-flight capture so ZERO exclusion/read calls occur after return!
            captureIdleCv_.wait(lk, [&]() { return !captureInFlight_; });
        } else if (hwnd_) {
            captureStopWhenRestored_ = false;
            captureTargetMon_ = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
            ++captureRequestSeq_;
        }
    }
    if (active && !externalBackdropSrv_) {
        startCaptureWorkerIfNeeded();
    } else {
        dropMonitorBackdrop();
        uploadedBackdropSeq_ = 0;
    }
    captureCv_.notify_one();
}

void GlassRenderer::startCaptureWorkerIfNeeded() {
    if (!hwnd_) return;
    if (captureThread_.joinable()) {
        bool running = false;
        {
            std::lock_guard<std::mutex> lk(captureMutex_);
            running = captureWorkerRunning_;
        }
        if (running) return;
        captureThread_.join();
    }
    {
        std::lock_guard<std::mutex> lk(captureMutex_);
        captureStop_ = false;
        captureStopWhenRestored_ = false;
        captureWorkerRunning_ = true;
    }
    captureThread_ = std::thread([this]() { captureWorkerLoop(); });
}

void GlassRenderer::stopCaptureWorker() {
    {
        std::lock_guard<std::mutex> lk(captureMutex_);
        captureStop_ = true;
        captureStopWhenRestored_ = true;
        captureActive_ = false;
        ++captureInvalidationEpoch_;
        pendingFrame_.valid = false;
        pendingFrame_.bgra.clear();
    }
    captureCv_.notify_all();
    if (captureThread_.joinable()) {
        captureThread_.join();
    }
    // Worker thread has exited: safe to perform final serialized restore if needed.
    if (captureAffinityExcluded_ && hwnd_) {
        if (SetWindowDisplayAffinity(hwnd_, WDA_NONE)) {
            captureAffinityExcluded_ = false;
        }
    }
}

bool GlassRenderer::isLiquidShaderReady() const {
    return static_cast<bool>(d3dContext_) && static_cast<bool>(backBufferRTV_)
        && static_cast<bool>(liquidVS_) && static_cast<bool>(liquidPS_)
        && static_cast<bool>(liquidCB_) && static_cast<bool>(liquidSampler_)
        && static_cast<bool>(liquidBlend_);
}

bool GlassRenderer::setExternalBackdropTexture(ID3D11Texture2D* tex, int originX, int originY, int texW, int texH) {
    externalBackdropSrv_.reset();
    if (!tex || !d3dDevice_ || texW <= 0 || texH <= 0) return false;
    if (FAILED(d3dDevice_->CreateShaderResourceView(tex, nullptr, externalBackdropSrv_.put()))) {
        return false;
    }
    externalOriginX_ = originX;
    externalOriginY_ = originY;
    externalW_ = texW;
    externalH_ = texH;
    {
        std::unique_lock<std::mutex> lk(captureMutex_);
        captureActive_ = false;
        ++captureInvalidationEpoch_;
        captureCv_.notify_all();
        captureIdleCv_.wait(lk, [&]() { return !captureInFlight_; });
    }
    return true;
}

void GlassRenderer::clearExternalBackdropTexture() {
    externalBackdropSrv_.reset();
    externalW_ = externalH_ = 0;
}

bool GlassRenderer::createLiquidShaderPipeline() {
    liquidVS_.reset();
    liquidPS_.reset();
    liquidCB_.reset();
    liquidSampler_.reset();
    liquidBlend_.reset();
    if (!d3dDevice_) return false;

#if KEYBOARDCLEAN_PRECOMPILED_SHADERS
    // Build-time precompiled DXBC bytecode (eliminates 15s runtime D3DCompile stall!)
    if (FAILED(d3dDevice_->CreateVertexShader(kLiquidGlassVSBytecode, sizeof(kLiquidGlassVSBytecode), nullptr, liquidVS_.put()))
        || FAILED(d3dDevice_->CreatePixelShader(kLiquidGlassPSBytecode, sizeof(kLiquidGlassPSBytecode), nullptr, liquidPS_.put()))) {
        return false;
    }
#else
    ComPtr<ID3DBlob> vsBlob, psBlob, errBlob;
    if (FAILED(D3DCompile(kLiquidGlassVertexShader, std::strlen(kLiquidGlassVertexShader),
                          "LiquidGlassVS", nullptr, nullptr, "VSMain", "vs_5_0",
                          D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, vsBlob.put(), errBlob.put())) || !vsBlob) {
        return false;
    }
    errBlob.reset();
    if (FAILED(D3DCompile(kLiquidGlassPixelShader, std::strlen(kLiquidGlassPixelShader),
                          "LiquidGlassPS", nullptr, nullptr, "PSMain", "ps_5_0",
                          D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, psBlob.put(), errBlob.put())) || !psBlob) {
        return false;
    }
    if (FAILED(d3dDevice_->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, liquidVS_.put()))
        || FAILED(d3dDevice_->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, liquidPS_.put()))) {
        return false;
    }
#endif

    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth = static_cast<UINT>((sizeof(LiquidGlassCB) + 15u) & ~15u);
    cbd.Usage = D3D11_USAGE_DYNAMIC;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(d3dDevice_->CreateBuffer(&cbd, nullptr, liquidCB_.put()))) return false;

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(d3dDevice_->CreateSamplerState(&sd, liquidSampler_.put()))) return false;

    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0].BlendEnable = FALSE;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(d3dDevice_->CreateBlendState(&bd, liquidBlend_.put()))) return false;

    return true;
}

void GlassRenderer::captureWorkerLoop() {
    static_assert(std::is_same_v<BYTE, std::uint8_t>, "BYTE must match std::uint8_t for BGRA buffer handoff");
    // Worker owns its own isolated D3D11 device + persistent reused IDXGIOutputDuplication:
    // ZERO UI-thread DwmFlush / DuplicateOutput / AcquireNextFrame / BitBlt stalls!
    ComPtr<ID3D11Device> dupDev;
    ComPtr<ID3D11DeviceContext> dupCtx;
    ComPtr<IDXGIOutputDuplication> dup;
    ComPtr<ID3D11Texture2D> dupStaging;
    HMONITOR dupMon = nullptr;
    UINT stagingW = 0, stagingH = 0;
    DXGI_FORMAT stagingFormat = DXGI_FORMAT_UNKNOWN;

    const auto resetDup = [&]() {
        dup.reset();
        dupMon = nullptr;
    };
    const auto resetDupDevice = [&]() {
        resetDup();
        dupStaging.reset();
        stagingW = 0;
        stagingH = 0;
        stagingFormat = DXGI_FORMAT_UNKNOWN;
        dupCtx.reset();
        dupDev.reset();
    };
    const auto ensureDupDevice = [&]() -> bool {
        if (dupDev && dupCtx) return true;
        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1};
        return SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                           levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
                                           dupDev.put(), nullptr, dupCtx.put())) && dupDev && dupCtx;
    };
    const auto ensureDupForMonitor = [&](HMONITOR mon, bool& isRotatedOut) -> bool {
        isRotatedOut = false;
        if (dup && dupMon == mon) return true;
        resetDup();
        if (!ensureDupDevice()) return false;
        ComPtr<IDXGIDevice> dxgiDev;
        ComPtr<IDXGIAdapter> adapter;
        if (FAILED(dupDev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(dxgiDev.put())))
            || FAILED(dxgiDev->GetAdapter(adapter.put()))) {
            return false;
        }
        for (UINT idx = 0; ; ++idx) {
            ComPtr<IDXGIOutput> out;
            if (FAILED(adapter->EnumOutputs(idx, out.put()))) break;
            DXGI_OUTPUT_DESC od{};
            if (FAILED(out->GetDesc(&od)) || od.Monitor != mon) continue;
            if (od.Rotation != DXGI_MODE_ROTATION_IDENTITY) {
                isRotatedOut = true;
                return false;
            }
            ComPtr<IDXGIOutput1> out1;
            if (SUCCEEDED(out->QueryInterface(__uuidof(IDXGIOutput1), reinterpret_cast<void**>(out1.put())))
                && SUCCEEDED(out1->DuplicateOutput(dupDev.get(), dup.put())) && dup) {
                dupMon = mon;
                return true;
            }
            break;
        }
        return false;
    };

    std::uint64_t handledReqSeq = 0;
    std::uint64_t publishSeq = 0;
    std::uint64_t lastPublishedHash = 0;
    HMONITOR lastPublishedMon = nullptr;
    ULONGLONG lastFailTick = 0;
    ULONGLONG nextAffinityRetryTick = 0;
    constexpr DWORD kExcludeFromCapture = 0x00000011; // WDA_EXCLUDEFROMCAPTURE

    for (;;) {
        HMONITOR targetMon = nullptr;
        std::uint64_t reqSeq = 0;
        std::uint64_t snapEpoch = 0;
        bool activeNow = false;
        bool needRestore = false;
        {
            std::unique_lock<std::mutex> lk(captureMutex_);
            if (captureStop_ || (captureStopWhenRestored_ && !captureAffinityExcluded_)) break;
            if (captureAffinityExcluded_) {
                // Dedicated restore-only retry deadline: never tight-spin on invalidations and never wait 2500ms!
                const ULONGLONG nowTick = GetTickCount64();
                const ULONGLONG remainMs = (nextAffinityRetryTick > nowTick) ? (nextAffinityRetryTick - nowTick) : 0;
                if (remainMs > 0) {
                    captureCv_.wait_for(lk, std::chrono::milliseconds(remainMs), [&]() { return captureStop_; });
                }
                if (captureStop_) break;
            } else if (!captureActive_) {
                resetDup();
                lastPublishedMon = nullptr;
                captureCv_.wait(lk, [&]() {
                    return captureStop_ || captureStopWhenRestored_ || captureActive_;
                });
                if (captureStop_ || (captureStopWhenRestored_ && !captureAffinityExcluded_)) break;
            } else {
                const auto waitMs = (lastFailTick > 0) ? std::chrono::milliseconds(2500)
                                                       : std::chrono::milliseconds(450);
                captureCv_.wait_for(lk, waitMs, [&]() {
                    return captureStop_ || captureStopWhenRestored_ || !captureActive_
                        || captureRequestSeq_ != handledReqSeq;
                });
                if (captureStop_ || (captureStopWhenRestored_ && !captureAffinityExcluded_)) break;
                if (!captureActive_) {
                    resetDup();
                    lastPublishedMon = nullptr;
                }
            }
            needRestore = captureAffinityExcluded_;
            activeNow = captureActive_ && !captureStopWhenRestored_;
            targetMon = captureTargetMon_;
            reqSeq = captureRequestSeq_;
            snapEpoch = captureInvalidationEpoch_;
        }

        // Serialized single-thread affinity restore retry (runs restore-only even in GDI fallback until Windows confirms WDA_NONE!).
        if (needRestore) {
            if (hwnd_ && SetWindowDisplayAffinity(hwnd_, WDA_NONE)) {
                bool exitAfterRestore = false;
                {
                    std::lock_guard<std::mutex> lk(captureMutex_);
                    captureAffinityExcluded_ = false;
                    exitAfterRestore = captureStop_ || captureStopWhenRestored_;
                }
                nextAffinityRetryTick = 0;
                if (exitAfterRestore) break;
            } else {
                nextAffinityRetryTick = GetTickCount64() + 250;
                continue;
            }
        }
        if (!activeNow) continue;

        if (!hwnd_ || !IsWindowVisible(hwnd_)) {
            lastPublishedMon = nullptr;
            continue;
        }
        if (!targetMon) targetMon = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);

        const ULONGLONG now = GetTickCount64();
        const bool forced = (reqSeq != handledReqSeq) || (lastPublishedMon != targetMon);
        if (!forced && lastFailTick > 0 && (now - lastFailTick) < 2500) {
            continue;
        }
        handledReqSeq = reqSeq;

        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        if (!GetMonitorInfoW(targetMon, &mi)) {
            lastFailTick = now;
            continue;
        }
        const int monX = mi.rcMonitor.left;
        const int monY = mi.rcMonitor.top;
        const int monW = mi.rcMonitor.right - mi.rcMonitor.left;
        const int monH = mi.rcMonitor.bottom - mi.rcMonitor.top;
        if (monW <= 0 || monH <= 0) {
            lastFailTick = now;
            continue;
        }

        // Atomically mark captureInFlight_ under captureMutex_ ONLY if capture is still active & un-invalidated.
        // setBackdropCaptureActive(false) waits for !captureInFlight_, guaranteeing ZERO post-pause exclusion/read calls!
        bool hasValidPendingOnTarget = false;
        {
            std::lock_guard<std::mutex> lk(captureMutex_);
            if (captureStop_ || captureStopWhenRestored_ || !captureActive_
                || captureInvalidationEpoch_ != snapEpoch || captureTargetMon_ != targetMon) {
                continue;
            }
            hasValidPendingOnTarget = pendingFrame_.valid && (pendingFrame_.monitor == targetMon);
            captureInFlight_ = true;
        }
        const bool hasPublishedSameMon = lastPublishedMon == targetMon && hasValidPendingOnTarget;

        // Strict serialized self-exclusion: NEVER capture if WDA_EXCLUDEFROMCAPTURE fails!
        if (!SetWindowDisplayAffinity(hwnd_, kExcludeFromCapture)) {
            bool notifyUi = false;
            {
                std::lock_guard<std::mutex> lk(captureMutex_);
                captureAffinityExcluded_ = false;
                captureInFlight_ = false;
                if (captureInvalidationEpoch_ == snapEpoch) {
                    notifyUi = pendingFrame_.valid;
                    pendingFrame_.valid = false;
                    pendingFrame_.bgra.clear();
                }
            }
            captureIdleCv_.notify_all();
            lastPublishedMon = nullptr;
            lastFailTick = now;
            if (notifyUi && backdropFrameMsg_) PostMessageW(hwnd_, backdropFrameMsg_, 0, 0);
            continue;
        }
        DwmFlush();

        std::vector<BYTE> capturedBytes;
        std::uint64_t capturedHash = 0;
        bool gotFrame = false;
        bool desktopUnchanged = false;
        const auto readPixels = [&](const BYTE* pixels, std::size_t pitch) {
            const auto frame = evaluateAndCopyCapturedBgraFrame(
                pixels, monW, monH, pitch, hasPublishedSameMon, forced, lastPublishedHash, capturedBytes);
            gotFrame = frame.disposition == CaptureFrameDisposition::copyAndPublish;
            desktopUnchanged = frame.disposition == CaptureFrameDisposition::unchangedReuse;
            capturedHash = frame.rgbHash;
        };

        // Primary: Persistent reused DXGI Desktop Duplication (identity rotation only)
        bool isRotated = false;
        bool dupDeviceLost = false;
        if (ensureDupForMonitor(targetMon, isRotated) && dup) {
            DXGI_OUTDUPL_FRAME_INFO fi{};
            ComPtr<IDXGIResource> res;
            const HRESULT acq = dup->AcquireNextFrame(16, &fi, res.put());
            if (acq == DXGI_ERROR_WAIT_TIMEOUT) {
                if (hasPublishedSameMon && !forced) {
                    desktopUnchanged = true;
                }
            } else if (acq == DXGI_ERROR_ACCESS_LOST) {
                resetDup();
            } else if (acq == DXGI_ERROR_DEVICE_REMOVED || acq == DXGI_ERROR_DEVICE_RESET) {
                resetDupDevice();
            } else if (SUCCEEDED(acq)) {
                // Guarantee ReleaseFrame() on EVERY SUCCEEDED(AcquireNextFrame), including null res,
                // mouse-only skip, format/size mismatch, staging/Map failure, black frame, or early exit.
                struct FrameReleaseGuard {
                    IDXGIOutputDuplication* dupPtr = nullptr;
                    ~FrameReleaseGuard() {
                        if (dupPtr) dupPtr->ReleaseFrame();
                    }
                } frameGuard{dup.get()};

                // Transfer ownership inside frameGuard's scope so acquiredRes and deskTex ALWAYS
                // release BEFORE frameGuard calls ReleaseFrame().
                ComPtr<IDXGIResource> acquiredRes = std::move(res);
                const DxgiFrameMetadata meta{
                    static_cast<std::int64_t>(fi.LastPresentTime.QuadPart),
                    static_cast<std::uint32_t>(fi.AccumulatedFrames),
                    static_cast<std::uint32_t>(fi.TotalMetadataBufferSize)
                };

                if (shouldSkipDxgiMouseOnlyFrame(hasPublishedSameMon, forced, meta)) {
                    desktopUnchanged = true;
                } else if (acquiredRes) {
                    ComPtr<ID3D11Texture2D> deskTex;
                    if (SUCCEEDED(acquiredRes->QueryInterface(__uuidof(ID3D11Texture2D),
                                                              reinterpret_cast<void**>(deskTex.put())))
                        && deskTex) {
                        D3D11_TEXTURE2D_DESC td{};
                        deskTex->GetDesc(&td);
                        if (static_cast<int>(td.Width) == monW && static_cast<int>(td.Height) == monH
                            && (td.Format == DXGI_FORMAT_B8G8R8A8_UNORM || td.Format == DXGI_FORMAT_B8G8R8X8_UNORM)) {
                            if (!dupStaging || stagingW != td.Width || stagingH != td.Height
                                || stagingFormat != td.Format) {
                                dupStaging.reset();
                                stagingW = 0;
                                stagingH = 0;
                                stagingFormat = DXGI_FORMAT_UNKNOWN;
                                D3D11_TEXTURE2D_DESC sd{};
                                sd.Width = td.Width;
                                sd.Height = td.Height;
                                sd.MipLevels = 1;
                                sd.ArraySize = 1;
                                sd.Format = td.Format;
                                sd.SampleDesc.Count = 1;
                                sd.Usage = D3D11_USAGE_STAGING;
                                sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                                if (SUCCEEDED(dupDev->CreateTexture2D(&sd, nullptr, dupStaging.put())) && dupStaging) {
                                    stagingW = td.Width;
                                    stagingH = td.Height;
                                    stagingFormat = td.Format;
                                }
                            }
                            if (dupStaging) {
                                dupCtx->CopyResource(dupStaging.get(), deskTex.get());
                                D3D11_MAPPED_SUBRESOURCE map{};
                                const HRESULT mapHr = dupCtx->Map(dupStaging.get(), 0, D3D11_MAP_READ, 0, &map);
                                if (SUCCEEDED(mapHr)) {
                                    struct MappedResourceGuard {
                                        ID3D11DeviceContext* ctx = nullptr;
                                        ID3D11Resource* res = nullptr;
                                        ~MappedResourceGuard() {
                                            if (ctx && res) ctx->Unmap(res, 0);
                                        }
                                    } mapGuard{dupCtx.get(), dupStaging.get()};

                                    readPixels(static_cast<const BYTE*>(map.pData), map.RowPitch);
                                } else if (mapHr == DXGI_ERROR_DEVICE_REMOVED || mapHr == DXGI_ERROR_DEVICE_RESET) {
                                    dupDeviceLost = true;
                                }
                            }
                        }
                    }
                }
            }
            if (dupDeviceLost) {
                resetDupDevice();
            }
        }

        // Secondary: Screen-oriented desktop BitBlt + GdiFlush() (handles rotated displays & DXGI fallback!)
        if (!gotFrame && !desktopUnchanged) {
            struct ScreenDcGuard {
                HDC dc = nullptr;
                ~ScreenDcGuard() { if (dc) ReleaseDC(nullptr, dc); }
            } sdc{GetDC(nullptr)};
            struct MemDcGuard {
                HDC dc = nullptr;
                ~MemDcGuard() { if (dc) DeleteDC(dc); }
            } mdc{sdc.dc ? CreateCompatibleDC(sdc.dc) : nullptr};

            if (sdc.dc && mdc.dc) {
                BITMAPINFO bi{};
                bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                bi.bmiHeader.biWidth = monW;
                bi.bmiHeader.biHeight = -monH;
                bi.bmiHeader.biPlanes = 1;
                bi.bmiHeader.biBitCount = 32;
                bi.bmiHeader.biCompression = BI_RGB;
                void* bits = nullptr;
                struct DibGuard {
                    HBITMAP bmp = nullptr;
                    ~DibGuard() { if (bmp) DeleteObject(bmp); }
                } dib{CreateDIBSection(sdc.dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0)};

                if (dib.bmp && bits) {
                    struct GdiObjSelectGuard {
                        HDC dc = nullptr;
                        HGDIOBJ old = nullptr;
                        ~GdiObjSelectGuard() { if (dc && old) SelectObject(dc, old); }
                    } oldObj{mdc.dc, SelectObject(mdc.dc, dib.bmp)};

                    if (oldObj.old && BitBlt(mdc.dc, 0, 0, monW, monH, sdc.dc, monX, monY, SRCCOPY)) {
                        GdiFlush();
                        readPixels(static_cast<const BYTE*>(bits), static_cast<std::size_t>(monW) * 4u);
                    }
                }
            }
        }

        // Serialized WDA_NONE restore! Never publish a frame if HUD stayed excluded!
        bool restored = SetWindowDisplayAffinity(hwnd_, WDA_NONE) != FALSE;
        if (!restored) {
            restored = SetWindowDisplayAffinity(hwnd_, WDA_NONE) != FALSE;
        }
        if (!restored) {
            bool notifyUi = false;
            {
                std::lock_guard<std::mutex> lk(captureMutex_);
                captureAffinityExcluded_ = true;
                captureInFlight_ = false;
                if (captureInvalidationEpoch_ == snapEpoch) {
                    notifyUi = pendingFrame_.valid;
                    pendingFrame_.valid = false;
                    pendingFrame_.bgra.clear();
                }
            }
            captureIdleCv_.notify_all();
            lastPublishedMon = nullptr;
            lastFailTick = now;
            nextAffinityRetryTick = GetTickCount64() + 250;
            if (notifyUi && backdropFrameMsg_) PostMessageW(hwnd_, backdropFrameMsg_, 0, 0);
            continue;
        }
        {
            std::lock_guard<std::mutex> lk(captureMutex_);
            captureAffinityExcluded_ = false;
            captureInFlight_ = false;
        }
        captureIdleCv_.notify_all();
        nextAffinityRetryTick = 0;

        if (gotFrame) {
            bool notifyUi = false;
            {
                std::lock_guard<std::mutex> lk(captureMutex_);
                // Verify invalidation epoch under mutex so pre-invalidation frames can NEVER overwrite!
                if (captureActive_ && !captureStop_ && !captureStopWhenRestored_
                    && captureTargetMon_ == targetMon && captureInvalidationEpoch_ == snapEpoch) {
                    pendingFrame_.monitor = targetMon;
                    pendingFrame_.originX = monX;
                    pendingFrame_.originY = monY;
                    pendingFrame_.width = monW;
                    pendingFrame_.height = monH;
                    pendingFrame_.bgra = std::move(capturedBytes);
                    pendingFrame_.seq = ++publishSeq;
                    pendingFrame_.valid = true;
                    lastPublishedMon = targetMon;
                    lastPublishedHash = capturedHash;
                    notifyUi = true;
                }
            }
            lastFailTick = 0;
            if (notifyUi && backdropFrameMsg_) {
                PostMessageW(hwnd_, backdropFrameMsg_, 0, 0);
            }
        } else if (desktopUnchanged) {
            lastFailTick = 0;
        } else {
            bool hadValid = false;
            {
                std::lock_guard<std::mutex> lk(captureMutex_);
                if (captureInvalidationEpoch_ == snapEpoch) {
                    hadValid = pendingFrame_.valid;
                    pendingFrame_.valid = false;
                    pendingFrame_.bgra.clear();
                }
            }
            lastPublishedMon = nullptr;
            lastFailTick = now;
            if (hadValid && backdropFrameMsg_) {
                PostMessageW(hwnd_, backdropFrameMsg_, 0, 0);
            }
        }
    }
    resetDupDevice();
    bool needFinalRestore = false;
    {
        std::lock_guard<std::mutex> lk(captureMutex_);
        needFinalRestore = captureAffinityExcluded_;
    }
    if (needFinalRestore && hwnd_ && SetWindowDisplayAffinity(hwnd_, WDA_NONE)) {
        needFinalRestore = false;
    }
    {
        std::lock_guard<std::mutex> lk(captureMutex_);
        captureAffinityExcluded_ = needFinalRestore;
        captureInFlight_ = false;
        captureWorkerRunning_ = false;
    }
    captureIdleCv_.notify_all();
}

bool GlassRenderer::consumeLatestCapturedBackdrop() {
    if (externalBackdropSrv_) return true;
    if (!hwnd_ || !d3dDevice_ || !d3dContext_ || !IsWindowVisible(hwnd_)) {
        setBackdropCaptureActive(false);
        return false;
    }

    HMONITOR curMon = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
    if (monitorBackdropSrv_ && monitorHandle_ != curMon) {
        // Moved onto a different monitor -> drop stale GPU texture immediately (zero cross-monitor artifact!)
        dropMonitorBackdrop();
        uploadedBackdropSeq_ = 0;
    }

    // Ensure background capture worker is running for curMon (0ms UI block!)
    startCaptureWorkerIfNeeded();
    PendingBackdropFrame ready{};
    bool hasFreshData = false;
    bool workerInvalidated = false;
    {
        std::lock_guard<std::mutex> lk(captureMutex_);
        const bool wasActive = captureActive_;
        const HMONITOR prevTarget = captureTargetMon_;
        captureActive_ = true;
        captureTargetMon_ = curMon;
        if (!wasActive || prevTarget != curMon) {
            ++captureRequestSeq_;
            captureCv_.notify_one();
        }
        if (pendingFrame_.valid && pendingFrame_.monitor == curMon) {
            if (pendingFrame_.seq != uploadedBackdropSeq_ && !pendingFrame_.bgra.empty()) {
                ready = std::move(pendingFrame_);
                pendingFrame_.valid = true; // Keep metadata; bytes moved to GPU below
                pendingFrame_.monitor = ready.monitor;
                pendingFrame_.seq = ready.seq;
                hasFreshData = true;
            }
        } else if (!pendingFrame_.valid) {
            workerInvalidated = true;
        }
    }

    if (workerInvalidated && monitorBackdropSrv_) {
        dropMonitorBackdrop();
        uploadedBackdropSeq_ = 0;
    }

    if (hasFreshData && ready.width > 0 && ready.height > 0
        && ready.bgra.size() == static_cast<std::size_t>(ready.width) * static_cast<std::size_t>(ready.height) * 4) {
        if (monitorBackdropTex_ && monitorBackdropSrv_ && monitorW_ == ready.width && monitorH_ == ready.height) {
            d3dContext_->UpdateSubresource(monitorBackdropTex_.get(), 0, nullptr,
                                           ready.bgra.data(), static_cast<UINT>(ready.width * 4), 0);
            monitorHandle_ = ready.monitor;
            monitorOriginX_ = ready.originX;
            monitorOriginY_ = ready.originY;
            uploadedBackdropSeq_ = ready.seq;
        } else {
            D3D11_TEXTURE2D_DESC td{};
            td.Width = static_cast<UINT>(ready.width);
            td.Height = static_cast<UINT>(ready.height);
            td.MipLevels = 1;
            td.ArraySize = 1;
            td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_DEFAULT;
            td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA init{ready.bgra.data(), static_cast<UINT>(ready.width * 4), 0};
            ComPtr<ID3D11Texture2D> newTex;
            ComPtr<ID3D11ShaderResourceView> newSrv;
            if (SUCCEEDED(d3dDevice_->CreateTexture2D(&td, &init, newTex.put()))
                && SUCCEEDED(d3dDevice_->CreateShaderResourceView(newTex.get(), nullptr, newSrv.put()))) {
                monitorBackdropTex_ = std::move(newTex);
                monitorBackdropSrv_ = std::move(newSrv);
                monitorHandle_ = ready.monitor;
                monitorOriginX_ = ready.originX;
                monitorOriginY_ = ready.originY;
                monitorW_ = ready.width;
                monitorH_ = ready.height;
                uploadedBackdropSeq_ = ready.seq;
            }
        }
    }

    return static_cast<bool>(monitorBackdropSrv_) && (monitorHandle_ == curMon);
}

bool GlassRenderer::renderLiquidGlassPass(const GlassViewModel& vm, const GlassLayout& layout,
                                          ID3D11ShaderResourceView* bgSrv,
                                          int bgOriginX, int bgOriginY, int bgW, int bgH) {
    if (!d3dContext_ || !backBufferRTV_ || !liquidVS_ || !liquidPS_ || !liquidCB_
        || !liquidSampler_ || !liquidBlend_) {
        return false;
    }

    LiquidGlassCB cb{};
    const float sc = static_cast<float>(dpi_) / 96.0f;
    cb.windowMetrics[0] = layout.width;
    cb.windowMetrics[1] = layout.height;
    cb.windowMetrics[2] = sc;
    cb.windowMetrics[3] = vm.pulsePhase;

    if (bgSrv && bgW > 0 && bgH > 0) {
        if (externalBackdropSrv_) {
            cb.backdropUV[0] = static_cast<float>(bgOriginX) / static_cast<float>(bgW);
            cb.backdropUV[1] = static_cast<float>(bgOriginY) / static_cast<float>(bgH);
        } else {
            RECT wr{};
            GetWindowRect(hwnd_, &wr);
            cb.backdropUV[0] = static_cast<float>(wr.left - bgOriginX) / static_cast<float>(bgW);
            cb.backdropUV[1] = static_cast<float>(wr.top - bgOriginY) / static_cast<float>(bgH);
        }
        cb.backdropUV[2] = static_cast<float>(widthPx_) / static_cast<float>(bgW);
        cb.backdropUV[3] = static_cast<float>(heightPx_) / static_cast<float>(bgH);
    } else {
        cb.backdropUV[2] = 1.0f;
        cb.backdropUV[3] = 1.0f;
    }

    cb.slabRect[0] = layout.slabRect.left;
    cb.slabRect[1] = layout.slabRect.top;
    cb.slabRect[2] = layout.slabRect.right;
    cb.slabRect[3] = layout.slabRect.bottom;
    cb.slabParams[0] = layout.slabRadius;
    cb.slabParams[1] = layout.slabThickness;
    cb.slabParams[2] = vm.isDark ? 1.0f : 0.0f;
    cb.slabParams[3] = (bgSrv && bgW > 0 && bgH > 0) ? 1.0f : 0.0f;

    const bool isLocked = (vm.phase == Phase::locked);
    const bool isPreparing = (vm.phase == Phase::preparing);
    const bool isReady = !isLocked && !isPreparing;
    const bool isSettings = isReady && (vm.page == AppPage::settings);

    if (isLocked || isPreparing) {
        const float q = isLocked ? std::clamp(vm.remainingRatio, 0.0f, 1.0f) : 1.0f;
        const float z = sphericalCapHeightFraction(q);
        const float y0 = layout.dialCenterY + layout.dialInnerRadius - 2.0f * layout.dialInnerRadius * z;
        cb.orbGeom[0] = layout.dialCenterX;
        cb.orbGeom[1] = layout.dialCenterY;
        cb.orbGeom[2] = layout.dialOuterRadius;
        cb.orbGeom[3] = layout.dialInnerRadius;
        cb.orbState[0] = y0;
        cb.orbState[1] = q;
        cb.orbState[2] = vm.urgencyMix;
        cb.orbState[3] = isLocked ? std::clamp(static_cast<float>(vm.holdPercent) / 100.0f, 0.0f, 1.0f) : 0.0f;
        if (isLocked && !layout.holdBarRect.empty()) {
            cb.holdRect[0] = layout.holdBarRect.left;
            cb.holdRect[1] = layout.holdBarRect.top;
            cb.holdRect[2] = layout.holdBarRect.right;
            cb.holdRect[3] = layout.holdBarRect.bottom;
        }
    }

    if (!layout.primaryActionRect.empty()) {
        cb.ctaRect[0] = layout.primaryActionRect.left;
        cb.ctaRect[1] = layout.primaryActionRect.top;
        cb.ctaRect[2] = layout.primaryActionRect.right;
        cb.ctaRect[3] = layout.primaryActionRect.bottom;
        cb.ctaState[0] = (vm.phase != Phase::draining) ? 1.0f : 0.0f;
        cb.ctaState[1] = (vm.hovered == HitTarget::primaryAction) ? 1.0f : 0.0f;
        cb.ctaState[2] = (vm.pressed == HitTarget::primaryAction) ? 1.0f : 0.0f;
    }
    cb.ctaState[3] = vm.reducedMotion ? 1.0f : 0.0f;

    const auto setRoundBtn = [&](int idx, const DipRect& r, HitTarget target) {
        if (r.empty()) return;
        cb.roundBtns[idx][0] = r.centerX();
        cb.roundBtns[idx][1] = r.centerY();
        cb.roundBtns[idx][2] = std::min(r.width(), r.height()) * 0.5f;
        const int bits = ((vm.hovered == target) ? 1 : 0) | ((vm.pressed == target) ? 2 : 0);
        cb.roundBtns[idx][3] = static_cast<float>(bits);
    };
    setRoundBtn(0, layout.backButtonRect, HitTarget::backButton);
    setRoundBtn(1, layout.settingsButtonRect, HitTarget::settingsButton);
    setRoundBtn(2, layout.closeButtonRect, HitTarget::closeButton);

    const auto setCard = [&](int idx, const DipRect& r, float rad, bool hov, bool prs, bool acc) {
        if (r.empty()) return;
        cb.glassCards[idx][0] = r.left; cb.glassCards[idx][1] = r.top;
        cb.glassCards[idx][2] = r.right; cb.glassCards[idx][3] = r.bottom;
        cb.glassCardMeta[idx][0] = rad;
        cb.glassCardMeta[idx][1] = hov ? 1.0f : 0.0f;
        cb.glassCardMeta[idx][2] = prs ? 1.0f : 0.0f;
        cb.glassCardMeta[idx][3] = acc ? 1.0f : 0.0f;
    };
    const auto setPill = [&](int idx, const DipRect& r, float rad, bool hov, bool prs, bool acc) {
        if (r.empty()) return;
        cb.extraPills[idx][0] = r.left; cb.extraPills[idx][1] = r.top;
        cb.extraPills[idx][2] = r.right; cb.extraPills[idx][3] = r.bottom;
        cb.extraPillMeta[idx][0] = rad;
        cb.extraPillMeta[idx][1] = hov ? 1.0f : 0.0f;
        cb.extraPillMeta[idx][2] = prs ? 1.0f : 0.0f;
        cb.extraPillMeta[idx][3] = acc ? 1.0f : 0.0f;
    };
    const auto clipToViewport = [&](const DipRect& r) -> DipRect {
        if (r.empty() || layout.settingsViewportRect.empty()) return r;
        DipRect out{
            std::max(r.left, layout.settingsViewportRect.left),
            std::max(r.top, layout.settingsViewportRect.top),
            std::min(r.right, layout.settingsViewportRect.right),
            std::min(r.bottom, layout.settingsViewportRect.bottom)
        };
        return (out.right > out.left + 2.0f && out.bottom > out.top + 2.0f) ? out : DipRect{};
    };

    if (isReady && !isSettings) {
        const float sumRad = layout.micro ? 8.0f : (layout.compact ? 16.0f : 26.0f);
        setCard(0, layout.lockSummaryRect, sumRad,
                vm.hovered == HitTarget::lockSummaryCard, vm.pressed == HitTarget::lockSummaryCard, true);
        if (!layout.micro && !layout.lockSummaryRect.empty()) {
            const float padX = layout.compact ? 16.0f : 26.0f;
            const float padTop = layout.compact ? 12.0f : 22.0f;
            const float travel = (vm.pressed == HitTarget::lockSummaryCard) ? 1.2f : 0.0f;
            DipRect durR{layout.lockSummaryRect.right - padX - 134.0f, layout.lockSummaryRect.top + travel + padTop + 1.0f,
                         layout.lockSummaryRect.right - padX, layout.lockSummaryRect.top + travel + padTop + 23.0f};
            setPill(0, durR, 11.0f, false, false, false);
        }
        if (!layout.viewLogRect.empty()) {
            const bool en = vm.hasLog && vm.phase == Phase::ready;
            setPill(1, layout.viewLogRect, 10.0f, en && vm.hovered == HitTarget::viewLog,
                    en && vm.pressed == HitTarget::viewLog, false);
        }
    } else if (isReady && isSettings) {
        const float rad = layout.micro ? 8.0f : (layout.compact ? 12.0f : 16.0f);
        setCard(0, clipToViewport(layout.lockCardRect), rad, false, false, false);
        setCard(1, clipToViewport(layout.shortcutCardRect), rad, false, false, false);
        setCard(2, clipToViewport(layout.autoStartCardRect), rad, false, false, false);

        const bool recHov = (vm.hovered == HitTarget::shortcutRecordButton) || vm.recordingShortcut;
        const bool recPrs = (vm.pressed == HitTarget::shortcutRecordButton);
        setPill(0, clipToViewport(layout.shortcutWellRect), 10.0f, recHov, recPrs, vm.recordingShortcut);
        setPill(1, clipToViewport(layout.shortcutRecordRect), 10.0f, recHov, recPrs, vm.recordingShortcut);
        const bool resEn = vm.canResetShortcut && !vm.recordingShortcut;
        setPill(2, clipToViewport(layout.shortcutResetRect), 10.0f,
                resEn && vm.hovered == HitTarget::shortcutResetButton,
                resEn && vm.pressed == HitTarget::shortcutResetButton, false);
        if (vm.showStartupLink) {
            setPill(3, clipToViewport(layout.startupSettingsRect), 8.0f,
                    vm.hovered == HitTarget::startupSettings, false, false);
        }

        const auto setSw = [&](int idx, const DipRect& r, bool on, float pos, HitTarget t, bool indet) {
            const DipRect cr = clipToViewport(r);
            if (cr.empty()) return;
            cb.switches[idx][0] = cr.left; cb.switches[idx][1] = cr.top;
            cb.switches[idx][2] = cr.right; cb.switches[idx][3] = cr.bottom;
            cb.switchMeta[idx][0] = pos;
            cb.switchMeta[idx][1] = on ? 1.0f : 0.0f;
            cb.switchMeta[idx][2] = (vm.hovered == t) ? 1.0f : 0.0f;
            cb.switchMeta[idx][3] = indet ? 1.0f : 0.0f;
        };
        setSw(0, layout.lockKeyboardSwitchRect, vm.targets.keyboard, vm.targets.keyboard ? 1.0f : 0.0f,
              HitTarget::lockKeyboardSwitch, false);
        setSw(1, layout.lockPointerSwitchRect, vm.targets.pointer, vm.targets.pointer ? 1.0f : 0.0f,
              HitTarget::lockPointerSwitch, false);
        const float autoTarget = (vm.autoStartState == AutoStartVisualState::on) ? 1.0f
                               : (vm.autoStartState == AutoStartVisualState::indeterminate ? 0.5f : 0.0f);
        setSw(2, layout.autoStartSwitchRect, vm.autoStartState == AutoStartVisualState::on,
              vm.reducedMotion ? autoTarget : vm.togglePos, HitTarget::autoStartSwitch,
              vm.autoStartState == AutoStartVisualState::indeterminate);
    }

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(d3dContext_->Map(liquidCB_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
    std::memcpy(mapped.pData, &cb, sizeof(cb));
    d3dContext_->Unmap(liquidCB_.get(), 0);

    ID3D11RenderTargetView* rtv = backBufferRTV_.get();
    d3dContext_->OMSetRenderTargets(1, &rtv, nullptr);
    const float blendFactor[4] = {0, 0, 0, 0};
    d3dContext_->OMSetBlendState(liquidBlend_.get(), blendFactor, 0xFFFFFFFFu);

    D3D11_VIEWPORT vp{};
    vp.Width = static_cast<float>(widthPx_);
    vp.Height = static_cast<float>(heightPx_);
    vp.MaxDepth = 1.0f;
    d3dContext_->RSSetViewports(1, &vp);
    d3dContext_->IASetInputLayout(nullptr);
    d3dContext_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    d3dContext_->VSSetShader(liquidVS_.get(), nullptr, 0);
    d3dContext_->PSSetShader(liquidPS_.get(), nullptr, 0);
    ID3D11Buffer* cbs[1] = {liquidCB_.get()};
    d3dContext_->PSSetConstantBuffers(0, 1, cbs);
    ID3D11SamplerState* samps[1] = {liquidSampler_.get()};
    d3dContext_->PSSetSamplers(0, 1, samps);
    ID3D11ShaderResourceView* srvs[1] = {bgSrv};
    d3dContext_->PSSetShaderResources(0, 1, srvs);

    d3dContext_->Draw(3, 0);

    ID3D11ShaderResourceView* nullSrv[1] = {nullptr};
    d3dContext_->PSSetShaderResources(0, 1, nullSrv);
    ID3D11RenderTargetView* nullRtv[1] = {nullptr};
    d3dContext_->OMSetRenderTargets(1, nullRtv, nullptr);
    return true;
}

void GlassRenderer::loadIconBitmaps() {
    ensureWin32Icons();
    if (!d2dContext_) return;

    ComPtr<IWICImagingFactory> wic;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(wic.put()))) || !wic) {
        return;
    }
    const auto iconToBitmap = [&](HICON icon, ComPtr<ID2D1Bitmap>& outBmp) {
        outBmp.reset();
        if (!icon) return;
        ComPtr<IWICBitmap> wicBmp;
        ComPtr<IWICFormatConverter> conv;
        if (FAILED(wic->CreateBitmapFromHICON(icon, wicBmp.put())) || !wicBmp) return;
        if (FAILED(wic->CreateFormatConverter(conv.put())) || !conv) return;
        if (FAILED(conv->Initialize(wicBmp.get(), GUID_WICPixelFormat32bppPBGRA,
                                    WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) {
            return;
        }
        D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
        d2dContext_->CreateBitmapFromWicBitmap(conv.get(), &props, outBmp.put());
    };
    iconToBitmap(hIconReady_, iconReadyBmp_);
    iconToBitmap(hIconLocked_, iconLockedBmp_);
}

bool GlassRenderer::createSwapChainTarget() {
    if (!swapChain_ || !d2dContext_ || !d3dDevice_) return false;
    d2dContext_->SetTarget(nullptr);
    d2dTarget_.reset();
    backBufferRTV_.reset();

    ComPtr<ID3D11Texture2D> backBuf;
    if (FAILED(swapChain_->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(backBuf.put())))) {
        return false;
    }
    if (FAILED(d3dDevice_->CreateRenderTargetView(backBuf.get(), nullptr, backBufferRTV_.put()))) {
        return false;
    }

    ComPtr<IDXGISurface> surface;
    if (FAILED(backBuf->QueryInterface(__uuidof(IDXGISurface), reinterpret_cast<void**>(surface.put())))) {
        return false;
    }
    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        static_cast<float>(dpi_), static_cast<float>(dpi_));
    if (FAILED(d2dContext_->CreateBitmapFromDxgiSurface(surface.get(), &props, d2dTarget_.put()))) {
        return false;
    }
    d2dContext_->SetTarget(d2dTarget_.get());
    d2dContext_->SetDpi(static_cast<float>(dpi_), static_cast<float>(dpi_));
    d2dContext_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    return true;
}

void GlassRenderer::enterGdiFallback() {
    // Synchronously pause capture (waits until any in-flight capture finishes) so ZERO post-fallback
    // exclusion or BitBlt calls can ever start. If WDA_NONE failed during the final capture, keep the
    // worker running strictly in restore-only retry mode (250ms cadence) until Windows confirms WDA_NONE!
    setBackdropCaptureActive(false);
    bool keepRestoreOnlyWorker = false;
    {
        std::lock_guard<std::mutex> lk(captureMutex_);
        captureStopWhenRestored_ = true;
        keepRestoreOnlyWorker = captureAffinityExcluded_ && captureWorkerRunning_;
    }
    if (!keepRestoreOnlyWorker) {
        stopCaptureWorker();
    } else {
        captureCv_.notify_all();
    }
    teardownGpuResources();
    useGdiFallback_ = true;
    if (hwnd_) {
        const MARGINS zero{0, 0, 0, 0};
        DwmExtendFrameIntoClientArea(hwnd_, &zero);
        if (isWin11HostBackdropSupported()) {
            const BOOL disableHost = FALSE;
            DwmSetWindowAttribute(hwnd_, DWMWA_USE_HOSTBACKDROPBRUSH, &disableHost, sizeof(disableHost));
        }
        if (isWin11AcrylicSupported()) {
            const DWORD none = 1; // DWMSBT_NONE
            DwmSetWindowAttribute(hwnd_, DWMWA_SYSTEMBACKDROP_TYPE, &none, sizeof(none));
        }
        RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW | RDW_FRAME);
    }
}

void GlassRenderer::applyWindowBackdrop(bool /*active*/, bool dark, bool transparencyEnabled, bool highContrast) {
    if (!hwnd_) return;
    if (useGdiFallback_) {
        const MARGINS zero{0, 0, 0, 0};
        DwmExtendFrameIntoClientArea(hwnd_, &zero);
        if (isWin11AcrylicSupported()) {
            const DWORD none = 1;
            DwmSetWindowAttribute(hwnd_, DWMWA_SYSTEMBACKDROP_TYPE, &none, sizeof(none));
        }
        return;
    }

    const MARGINS margins{-1, -1, -1, -1};
    DwmExtendFrameIntoClientArea(hwnd_, &margins);

    const BOOL darkAttr = dark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkAttr, sizeof(darkAttr));

    if (isWin11HostBackdropSupported()) {
        const BOOL useHost = (useWinRtComp_ && transparencyEnabled && !highContrast) ? TRUE : FALSE;
        DwmSetWindowAttribute(hwnd_, DWMWA_USE_HOSTBACKDROPBRUSH, &useHost, sizeof(useHost));
        const DWORD noRound = 1; // DWMWCP_DONOTROUND (GPU squircle + HostBackdropBlur clip cleanly!)
        DwmSetWindowAttribute(hwnd_, DWMWA_WINDOW_CORNER_PREFERENCE, &noRound, sizeof(noRound));
        const COLORREF noBorder = DWMWA_COLOR_NONE;
        DwmSetWindowAttribute(hwnd_, DWMWA_BORDER_COLOR, &noBorder, sizeof(noBorder));
    }
    if (isWin11AcrylicSupported()) {
        const DWORD none = 1; // DWMSBT_NONE
        DwmSetWindowAttribute(hwnd_, DWMWA_SYSTEMBACKDROP_TYPE, &none, sizeof(none));
    }
}

bool GlassRenderer::resize(int widthPx, int heightPx, int dpi) {
    widthPx_ = std::max(1, widthPx);
    heightPx_ = std::max(1, heightPx);
    dpi_ = std::max(96, dpi);

    if (useGdiFallback_) return true;
    if (!swapChain_ || !d2dContext_) {
        if (!createGpuPipeline()) {
            enterGdiFallback();
            return true;
        }
        return true;
    }

    d2dContext_->SetTarget(nullptr);
    d2dTarget_.reset();
    backBufferRTV_.reset();
    const HRESULT hr = swapChain_->ResizeBuffers(0, static_cast<UINT>(widthPx_), static_cast<UINT>(heightPx_),
                                                 DXGI_FORMAT_UNKNOWN, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || FAILED(hr)) {
        if (!forceGdiAfterLoss_ && createGpuPipeline()) {
            ++gpuRecoveryCount_;
            return true;
        }
        enterGdiFallback();
        return true;
    }
    if (!createSwapChainTarget()) {
        if (!forceGdiAfterLoss_ && createGpuPipeline()) {
            ++gpuRecoveryCount_;
            return true;
        }
        enterGdiFallback();
        return true;
    }
    return true;
}

bool GlassRenderer::simulateDeviceLoss(bool forceFallbackToGdi) {
    forceGdiAfterLoss_ = forceFallbackToGdi;
    if (useGdiFallback_) return true;
    teardownGpuResources();
    if (!forceGdiAfterLoss_ && createGpuPipeline()) {
        ++gpuRecoveryCount_;
        return true;
    }
    enterGdiFallback();
    return true;
}

bool GlassRenderer::ensureCountdownFormat(float safeChordWidthDip, float safeHeightDip, float targetFontSizeDip) {
    if (!dwriteFactory_) return false;
    if (fmtCountdown_ && std::fabs(cachedCountdownChord_ - safeChordWidthDip) < 0.5f
        && std::fabs(cachedCountdownHeight_ - safeHeightDip) < 0.5f
        && std::fabs(cachedCountdownTarget_ - targetFontSizeDip) < 0.5f) {
        return true;
    }

    const wchar_t* family = preferredDisplayFontFamily(dwriteFactory_.get());
    float size = std::max(14.0f, targetFontSizeDip);

    for (int attempt = 0; attempt < 4; ++attempt) {
        ComPtr<IDWriteTextFormat> candidate;
        if (FAILED(dwriteFactory_->CreateTextFormat(family, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                                    DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                                    size, L"en-us", candidate.put()))) {
            return false;
        }
        candidate->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        candidate->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

        ComPtr<IDWriteTextLayout> layout;
        if (SUCCEEDED(dwriteFactory_->CreateTextLayout(L"10:00", 5, candidate.get(),
                                                       safeChordWidthDip * 1.4f, safeHeightDip * 1.4f,
                                                       layout.put())) && layout) {
            if (tabularTypography_) {
                layout->SetTypography(tabularTypography_.get(), DWRITE_TEXT_RANGE{0, 5});
            }
            DWRITE_TEXT_METRICS metrics{};
            DWRITE_OVERHANG_METRICS overhang{};
            if (SUCCEEDED(layout->GetMetrics(&metrics)) && SUCCEEDED(layout->GetOverhangMetrics(&overhang))) {
                const float boxW = safeChordWidthDip * 1.4f;
                const float boxH = safeHeightDip * 1.4f;
                const float inkW = std::max(1.0f, boxW + overhang.left + overhang.right);
                const float inkH = std::max(1.0f, boxH + overhang.top + overhang.bottom);
                const float usedW = std::max(metrics.widthIncludingTrailingWhitespace, inkW);
                float scale = 1.0f;
                if (usedW > safeChordWidthDip) scale = std::min(scale, (safeChordWidthDip / usedW) * 0.97f);
                if (inkH > safeHeightDip) scale = std::min(scale, (safeHeightDip / inkH) * 0.95f);
                if (scale < 0.995f) {
                    size = std::max(12.0f, size * scale);
                    continue;
                }
                // Compute true optical ink-center offset from 10:00 anchor so baseline never jumps at 9:59!
                const float inkCenterX = (-overhang.left + (boxW + overhang.right)) * 0.5f;
                const float inkCenterY = (-overhang.top + (boxH + overhang.bottom)) * 0.5f;
                countdownInkOffsetX_ = (boxW * 0.5f) - inkCenterX;
                countdownInkOffsetY_ = (boxH * 0.5f) - inkCenterY;
            }
        }
        fmtCountdown_ = std::move(candidate);
        cachedCountdownChord_ = safeChordWidthDip;
        cachedCountdownHeight_ = safeHeightDip;
        cachedCountdownTarget_ = targetFontSizeDip;
        resolvedCountdownFontSize_ = size;
        return true;
    }
    return static_cast<bool>(fmtCountdown_);
}

bool GlassRenderer::ensureCarvedCountdownBitmap(const std::wstring& text, float boxWidthDip, float boxHeightDip,
                                                float fontSizeDip, bool isDark) {
    if (!d2dContext_ || !dwriteFactory_ || !fmtCountdown_ || text.empty()) return false;
    if (carvedDigitBmp_ && carvedDigitText_ == text
        && std::fabs(carvedDigitBoxW_ - boxWidthDip) < 0.5f
        && std::fabs(carvedDigitBoxH_ - boxHeightDip) < 0.5f
        && std::fabs(carvedDigitFont_ - fontSizeDip) < 0.5f
        && carvedDigitDark_ == isDark && carvedDigitDpi_ == dpi_) {
        return true;
    }

    const auto p = GlassPalette::make(isDark, true, false);
    const float margin = 18.0f;
    const float totalW = std::max(16.0f, boxWidthDip + margin * 2.0f);
    const float totalH = std::max(16.0f, boxHeightDip + margin * 2.0f);
    const UINT pxW = static_cast<UINT>(std::max(16, dipToPx(totalW, dpi_)));
    const UINT pxH = static_cast<UINT>(std::max(16, dipToPx(totalH, dpi_)));

    D2D1_BITMAP_PROPERTIES1 rtProps = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        static_cast<float>(dpi_), static_cast<float>(dpi_));

    ComPtr<ID2D1Bitmap1> maskBmp, floorBmp, outBmp;
    if (FAILED(d2dContext_->CreateBitmap(D2D1::SizeU(pxW, pxH), nullptr, 0, &rtProps, maskBmp.put()))
        || FAILED(d2dContext_->CreateBitmap(D2D1::SizeU(pxW, pxH), nullptr, 0, &rtProps, floorBmp.put()))
        || FAILED(d2dContext_->CreateBitmap(D2D1::SizeU(pxW, pxH), nullptr, 0, &rtProps, outBmp.put()))) {
        return false;
    }

    ComPtr<IDWriteTextLayout> numLayout;
    const UINT32 len = static_cast<UINT32>(text.size());
    if (FAILED(dwriteFactory_->CreateTextLayout(text.c_str(), len, fmtCountdown_.get(),
                                                boxWidthDip, boxHeightDip, numLayout.put())) || !numLayout) {
        return false;
    }
    if (tabularTypography_) {
        numLayout->SetTypography(tabularTypography_.get(), DWRITE_TEXT_RANGE{0, len});
    }

    const D2D1_POINT_2F drawPt{margin + countdownInkOffsetX_, margin + countdownInkOffsetY_};

    // 1. Render single crisp grayscale glyph mask M
    d2dContext_->SetTarget(maskBmp.get());
    d2dContext_->SetDpi(static_cast<float>(dpi_), static_cast<float>(dpi_));
    d2dContext_->BeginDraw();
    d2dContext_->SetTransform(D2D1::Matrix3x2F::Identity());
    d2dContext_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    ComPtr<ID2D1SolidColorBrush> whiteB;
    if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), whiteB.put()))) {
        d2dContext_->DrawTextLayout(drawPt, numLayout.get(), whiteB.get());
    }
    if (FAILED(d2dContext_->EndDraw())) {
        d2dContext_->SetTarget(d2dTarget_.get());
        return false;
    }

    // 2. Render sculpted opaque carved floor gradient inside M (Light #142D41 -> #1B3449, Dark #ECF5F6 -> #D8E7EE)
    d2dContext_->SetTarget(floorBmp.get());
    d2dContext_->BeginDraw();
    d2dContext_->SetTransform(D2D1::Matrix3x2F::Identity());
    d2dContext_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    D2D1_GRADIENT_STOP fStops[2] = {
        {0.0f, toD2D(p.digitCarveTop)},
        {1.0f, toD2D(p.digitCarveBottom)}
    };
    ComPtr<ID2D1GradientStopCollection> fCol;
    ComPtr<ID2D1LinearGradientBrush> fGrad;
    if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(fStops, 2, fCol.put()))
        && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(
                D2D1::Point2F(margin, margin + boxHeightDip * 0.15f),
                D2D1::Point2F(margin, margin + boxHeightDip * 0.85f)),
            fCol.get(), fGrad.put()))) {
        d2dContext_->DrawTextLayout(drawPt, numLayout.get(), fGrad.get());
    }
    if (FAILED(d2dContext_->EndDraw())) {
        d2dContext_->SetTarget(d2dTarget_.get());
        return false;
    }

    // 3. Composite precision optical carved-in-glass relief (ZERO cheap neon bloom!)
    const float s = std::clamp(fontSizeDip / 116.0f, 0.30f, 1.25f);
    const auto drawInnerWall = [&](const ColorRgba& col, float dx, float dy, float blur) {
        ComPtr<ID2D1Effect> flood, inv, shift, gblur, clipIn;
        if (FAILED(d2dContext_->CreateEffect(CLSID_D2D1Flood, flood.put()))
            || FAILED(d2dContext_->CreateEffect(CLSID_D2D1Composite, inv.put()))
            || FAILED(d2dContext_->CreateEffect(CLSID_D2D12DAffineTransform, shift.put()))
            || FAILED(d2dContext_->CreateEffect(CLSID_D2D1GaussianBlur, gblur.put()))
            || FAILED(d2dContext_->CreateEffect(CLSID_D2D1Composite, clipIn.put()))) {
            return;
        }
        D2D1_VECTOR_4F cv{col.r, col.g, col.b, col.a};
        flood->SetValue(D2D1_FLOOD_PROP_COLOR, cv);
        inv->SetValue(D2D1_COMPOSITE_PROP_MODE, D2D1_COMPOSITE_MODE_SOURCE_OUT);
        inv->SetInput(0, maskBmp.get());
        inv->SetInputEffect(1, flood.get());
        shift->SetInputEffect(0, inv.get());
        shift->SetValue(D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX, D2D1::Matrix3x2F::Translation(dx, dy));
        gblur->SetInputEffect(0, shift.get());
        gblur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, blur);
        clipIn->SetValue(D2D1_COMPOSITE_PROP_MODE, D2D1_COMPOSITE_MODE_SOURCE_IN);
        clipIn->SetInput(0, maskBmp.get());
        clipIn->SetInputEffect(1, gblur.get());
        d2dContext_->DrawImage(clipIn.get());
    };

    d2dContext_->SetTarget(outBmp.get());
    d2dContext_->BeginDraw();
    d2dContext_->SetTransform(D2D1::Matrix3x2F::Identity());
    d2dContext_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    // Layer A & B: Strictly OUTSIDE-only optical separation shadow + rim catchlight
    // (clipped via SOURCE_OUT against maskBmp so ZERO backing ever muddies the translucent glass interior!)
    const auto drawOuterRim = [&](const ColorRgba& col, float dx, float dy, float blur) {
        ComPtr<ID2D1Effect> shift, gblur, flood, tint, clipOut;
        if (FAILED(d2dContext_->CreateEffect(CLSID_D2D12DAffineTransform, shift.put()))
            || FAILED(d2dContext_->CreateEffect(CLSID_D2D1GaussianBlur, gblur.put()))
            || FAILED(d2dContext_->CreateEffect(CLSID_D2D1Flood, flood.put()))
            || FAILED(d2dContext_->CreateEffect(CLSID_D2D1Composite, tint.put()))
            || FAILED(d2dContext_->CreateEffect(CLSID_D2D1Composite, clipOut.put()))) {
            return;
        }
        shift->SetInput(0, maskBmp.get());
        shift->SetValue(D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX, D2D1::Matrix3x2F::Translation(dx, dy));
        gblur->SetInputEffect(0, shift.get());
        gblur->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, blur);
        D2D1_VECTOR_4F cv{col.r, col.g, col.b, col.a};
        flood->SetValue(D2D1_FLOOD_PROP_COLOR, cv);
        tint->SetValue(D2D1_COMPOSITE_PROP_MODE, D2D1_COMPOSITE_MODE_SOURCE_IN);
        tint->SetInputEffect(0, gblur.get());
        tint->SetInputEffect(1, flood.get());
        clipOut->SetValue(D2D1_COMPOSITE_PROP_MODE, D2D1_COMPOSITE_MODE_SOURCE_OUT);
        clipOut->SetInput(0, maskBmp.get());
        clipOut->SetInputEffect(1, tint.get());
        d2dContext_->DrawImage(clipOut.get());
    };
    if (!isDark) {
        // Light mode: whisper-soft bright crystal outer halo + gentle floating drop shadow + sunlit outer catchlight
        drawOuterRim(ColorRgba{p.textBackplate.r, p.textBackplate.g, p.textBackplate.b, 0.42f}, 0.0f, 0.0f, 2.8f * s);
        drawOuterRim(ColorRgba{0.02f, 0.10f, 0.20f, 0.30f}, 1.2f * s, 2.4f * s, 2.6f * s);
        drawOuterRim(ColorRgba{1.0f, 1.0f, 1.0f, 0.72f}, 1.35f * s, 1.75f * s, 0.65f * s);
    } else {
        // Dark mode: soft outer floating crystal shadow + top-left contact crease + subtle cyan lower-right rim
        drawOuterRim(ColorRgba{0.01f, 0.04f, 0.09f, 0.54f}, 1.0f * s, 2.3f * s, 3.4f * s);
        drawOuterRim(ColorRgba{0.01f, 0.04f, 0.09f, 0.52f}, -1.0f * s, -1.35f * s, 0.90f * s);
        drawOuterRim(ColorRgba{0.76f, 0.96f, 1.0f, 0.36f}, 1.15f * s, 1.45f * s, 0.65f * s);
    }

    // Layer C: Translucent molded-crystal vertical tint (lets wavy liquid & meniscus shine through!)
    d2dContext_->DrawBitmap(floorBmp.get(), D2D1::RectF(0.0f, 0.0f, totalW, totalH));

    // Layer D: All-around inner glass Fresnel rim (hollow-core clarity, bright grazing glass walls!)
    drawInnerWall(isDark ? ColorRgba{0.88f, 0.98f, 1.0f, 0.54f} : ColorRgba{0.96f, 0.99f, 1.0f, 0.64f},
                  0.0f, 0.0f, (isDark ? 1.55f : 1.45f) * s);

    // Layer E: 3D embossed glass bevel — bright top-left specular catchlight & deep bottom-right refracted rim
    drawInnerWall(p.digitInnerLip, 1.55f * s, 2.05f * s, 0.85f * s);
    drawInnerWall(p.digitInnerShadow, -1.75f * s, -2.25f * s, 1.15f * s);
    drawInnerWall(ColorRgba{0.52f, 0.95f, 1.0f, isDark ? 0.42f : 0.34f}, -0.95f * s, -1.25f * s, 0.70f * s);

    const HRESULT hr = d2dContext_->EndDraw();
    d2dContext_->SetTarget(d2dTarget_.get());
    if (FAILED(hr)) return false;

    carvedDigitBmp_ = std::move(outBmp);
    carvedDigitText_ = text;
    carvedDigitBoxW_ = boxWidthDip;
    carvedDigitBoxH_ = boxHeightDip;
    carvedDigitFont_ = fontSizeDip;
    carvedDigitMargin_ = margin;
    carvedDigitDark_ = isDark;
    carvedDigitDpi_ = dpi_;
    return true;
}

// --- v5 THICK OPTICAL REFRACTIVE LIQUID-GLASS & STRONG NEUMORPHISM PRIMITIVES ---

void GlassRenderer::drawCrystalSlab(const GlassLayout& layout, const GlassPalette& p) {
    if (shaderBacked_) return;
    const DipRect& r = layout.slabRect;
    const float rad = layout.slabRadius;
    const auto slabRR = toRounded(r, rad);

    ComPtr<ID2D1RoundedRectangleGeometry> slabGeo;
    d2dFactory_->CreateRoundedRectangleGeometry(slabRR, slabGeo.put());

    if (!p.highContrast && slabGeo) {
        const auto fillExcluded = [&](const D2D1_ROUNDED_RECT& outerRR, ID2D1Brush* brush) {
            ComPtr<ID2D1RoundedRectangleGeometry> outerGeo;
            ComPtr<ID2D1PathGeometry> bandGeo;
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(d2dFactory_->CreateRoundedRectangleGeometry(outerRR, outerGeo.put()))
                && SUCCEEDED(d2dFactory_->CreatePathGeometry(bandGeo.put()))
                && SUCCEEDED(bandGeo->Open(sink.put()))
                && SUCCEEDED(outerGeo->CombineWithGeometry(slabGeo.get(), D2D1_COMBINE_MODE_EXCLUDE,
                                                           nullptr, sink.get()))
                && SUCCEEDED(sink->Close())) {
                d2dContext_->FillGeometry(bandGeo.get(), brush);
            }
        };

        // 1. Deep grounded elevation shadow strictly OUTSIDE slabRect (lifts thick 12-DIP crystal block off desktop!)
        for (int s = 7; s >= 1; --s) {
            const float sp = static_cast<float>(s) * 2.1f;
            const float dx = 1.5f + static_cast<float>(s) * 1.1f;
            const float dy = 4.0f + static_cast<float>(s) * 2.1f;
            DipRect sh{r.left + dx - sp * 0.45f, r.top + dy - sp * 0.35f,
                       r.right + dx + sp * 0.50f, r.bottom + dy + sp * 0.55f};
            ColorRgba sc = p.slabShadow;
            sc.a *= (0.36f / static_cast<float>(s + 1));
            ComPtr<ID2D1SolidColorBrush> sb;
            if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(sc), sb.put()))) {
                fillExcluded(toRounded(sh, rad + sp * 0.35f), sb.get());
            }
        }

        // Subtle cyan-violet prismatic caustic light transmission spilling outside lower-right glass corner (Ref 1!)
        if (!layout.micro) {
            DipRect cRect{r.left + 3.0f, r.top + 3.0f, r.right + 10.0f, r.bottom + 11.0f};
            D2D1_GRADIENT_STOP caStops[3] = {
                {0.00f, D2D1::ColorF(0.32f, 0.92f, 1.00f, 0.00f)},
                {0.68f, D2D1::ColorF(0.42f, 0.88f, 1.00f, p.isDark ? 0.14f : 0.16f)},
                {1.00f, D2D1::ColorF(0.68f, 0.58f, 1.00f, p.isDark ? 0.22f : 0.24f)}
            };
            ComPtr<ID2D1GradientStopCollection> caCol;
            ComPtr<ID2D1LinearGradientBrush> caGrad;
            if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(caStops, 3, caCol.put()))
                && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.centerX(), r.centerY()),
                                                        D2D1::Point2F(r.right + 8.0f, r.bottom + 9.0f)),
                    caCol.get(), caGrad.put()))) {
                fillExcluded(toRounded(cRect, rad + 3.0f), caGrad.get());
            }
        }

        // 2. Extruded 5.5 DIP physical optical glass side-wall skirt strictly OUTSIDE lower-right (Refs 1 & 4!)
        const float th = layout.slabThickness;
        DipRect skirtR{r.left + th * 0.45f, r.top + th * 0.65f,
                       r.right + th * 0.85f, r.bottom + th};
        D2D1_GRADIENT_STOP skStops[4] = {
            {0.00f, toD2D(ColorRgba{0.78f, 0.96f, 1.00f, p.isDark ? 0.30f : 0.48f})},
            {0.42f, toD2D(ColorRgba{0.18f, 0.56f, 0.88f, p.isDark ? 0.42f : 0.44f})},
            {0.76f, toD2D(ColorRgba{0.42f, 0.86f, 1.00f, p.isDark ? 0.54f : 0.56f})},
            {1.00f, toD2D(ColorRgba{0.74f, 0.62f, 1.00f, p.isDark ? 0.46f : 0.48f})}
        };
        ComPtr<ID2D1GradientStopCollection> skCol;
        ComPtr<ID2D1LinearGradientBrush> skGrad;
        if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(skStops, 4, skCol.put()))
            && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.right, r.bottom)),
                skCol.get(), skGrad.put()))) {
            fillExcluded(toRounded(skirtR, rad), skGrad.get());
        }
    }

    // 3. Ultra-clear optical crystal interior wash (~95% transparent!)
    D2D1_GRADIENT_STOP wStops[3] = {
        {0.0f, toD2D(p.slabWashTopLeft)},
        {0.48f, toD2D(p.slabWashMid)},
        {1.0f, toD2D(p.slabWashBottomRight)}
    };
    ComPtr<ID2D1GradientStopCollection> wCol;
    ComPtr<ID2D1LinearGradientBrush> wGrad;
    if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(wStops, 3, wCol.put()))
        && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.right, r.bottom)),
            wCol.get(), wGrad.put()))) {
        d2dContext_->FillRoundedRectangle(slabRR, wGrad.get());
    }

    // 4. Broad Pillowed Thick-Glass Inner Chamfer + Prismatic Dispersion + Dark TIR Contour (Refs 1, 2, 3, 4!)
    if (!p.highContrast && slabGeo) {
        ComPtr<ID2D1Layer> innerLayer;
        if (SUCCEEDED(d2dContext_->CreateLayer(innerLayer.put()))) {
            d2dContext_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), slabGeo.get()), innerLayer.get());

            // 4a. Whisper-light upper-left studio specular reflection across front crystal face
            if (!layout.micro) {
                D2D1_GRADIENT_STOP faceStops[3] = {
                    {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, p.isDark ? 0.085f : 0.14f)},
                    {0.34f, D2D1::ColorF(0.88f, 0.98f, 1.0f, p.isDark ? 0.015f : 0.03f)},
                    {1.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.00f)}
                };
                ComPtr<ID2D1GradientStopCollection> fCol;
                ComPtr<ID2D1LinearGradientBrush> fGrad;
                if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(faceStops, 3, fCol.put()))
                    && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, r.top),
                                                            D2D1::Point2F(r.left + r.width() * 0.65f, r.top + r.height() * 0.55f)),
                        fCol.get(), fGrad.put()))) {
                    d2dContext_->FillRectangle(toD2D(r), fGrad.get());
                }
            }

            // 4b. Broad luminous pillowed inner chamfer bloom (Ref 3 thick beveled glass edge: 14 DIP soft inward glow!)
            const float bevelW = layout.micro ? 4.0f : (layout.compact ? 9.0f : 14.5f);
            for (int b = 4; b >= 1; --b) {
                const float t = static_cast<float>(b) / 4.0f;
                const float sw = bevelW * t;
                const float alpha = (p.isDark ? 0.068f : 0.115f) * (1.28f - t * 0.85f);
                D2D1_GRADIENT_STOP bStops[3] = {
                    {0.00f, D2D1::ColorF(1.00f, 1.00f, 1.00f, alpha * 1.45f)},
                    {0.48f, D2D1::ColorF(0.76f, 0.95f, 1.00f, alpha * 0.55f)},
                    {1.00f, D2D1::ColorF(0.68f, 0.94f, 1.00f, alpha * 1.25f)}
                };
                ComPtr<ID2D1GradientStopCollection> bCol;
                ComPtr<ID2D1LinearGradientBrush> bGrad;
                if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(bStops, 3, bCol.put()))
                    && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.right, r.bottom)),
                        bCol.get(), bGrad.put()))) {
                    d2dContext_->DrawRoundedRectangle(slabRR, bGrad.get(), sw);
                }
            }

            // 4c. Subtle prismatic dispersion iridescence riding inside thick curved glass corners (Ref 1!)
            if (!layout.micro) {
                D2D1_GRADIENT_STOP pStops[5] = {
                    {0.00f, D2D1::ColorF(0.45f, 0.96f, 1.00f, p.isDark ? 0.24f : 0.22f)},
                    {0.22f, D2D1::ColorF(0.72f, 0.58f, 1.00f, p.isDark ? 0.10f : 0.12f)},
                    {0.50f, D2D1::ColorF(1.00f, 1.00f, 1.00f, 0.00f)},
                    {0.78f, D2D1::ColorF(0.32f, 0.94f, 1.00f, p.isDark ? 0.24f : 0.22f)},
                    {1.00f, D2D1::ColorF(0.96f, 0.56f, 0.86f, p.isDark ? 0.22f : 0.20f)}
                };
                ComPtr<ID2D1GradientStopCollection> pCol;
                ComPtr<ID2D1LinearGradientBrush> pGrad;
                if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(pStops, 5, pCol.put()))
                    && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.right, r.bottom)),
                        pCol.get(), pGrad.put()))) {
                    DipRect prismR{r.left + 2.5f, r.top + 2.5f, r.right - 2.5f, r.bottom - 2.5f};
                    d2dContext_->DrawRoundedRectangle(toRounded(prismR, std::max(4.0f, rad - 2.5f)), pGrad.get(), 4.5f);
                }
            }

            // 4d. Machined inner facet catchlight inset 5.5 DIP (shows physical glass chamfer width!)
            if (!layout.micro) {
                const float ins = 5.5f;
                DipRect innerFacet{r.left + ins, r.top + ins, r.right - ins, r.bottom - ins};
                D2D1_GRADIENT_STOP ifStops[3] = {
                    {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, p.isDark ? 0.34f : 0.62f)},
                    {0.50f, D2D1::ColorF(0.70f, 0.92f, 1.0f, p.isDark ? 0.08f : 0.16f)},
                    {1.00f, D2D1::ColorF(0.60f, 0.94f, 1.0f, p.isDark ? 0.28f : 0.44f)}
                };
                ComPtr<ID2D1GradientStopCollection> ifCol;
                ComPtr<ID2D1LinearGradientBrush> ifGrad;
                if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(ifStops, 3, ifCol.put()))
                    && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.right, r.bottom)),
                        ifCol.get(), ifGrad.put()))) {
                    d2dContext_->DrawRoundedRectangle(toRounded(innerFacet, std::max(4.0f, rad - ins)), ifGrad.get(), 0.95f);
                }
            }

            d2dContext_->PopLayer();
        }

        // 5. Crisp Dark TIR (Total Internal Reflection) Outer Contour + Bright Specular Outer Lip (Refs 2 & 4!)
        ComPtr<ID2D1SolidColorBrush> tirB;
        const ColorRgba tirCol = p.isDark ? ColorRgba::fromHex(0x020814, 0.72f)
                                          : ColorRgba::fromHex(0x0B2B4C, 0.36f);
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(tirCol), tirB.put()))) {
            DipRect tirR{r.left + 0.6f, r.top + 0.6f, r.right - 0.6f, r.bottom - 0.6f};
            d2dContext_->DrawRoundedRectangle(toRounded(tirR, std::max(2.0f, rad - 0.6f)), tirB.get(), 2.1f);
        }

        D2D1_GRADIENT_STOP eStops[4] = {
            {0.00f, toD2D(p.litEdge)},
            {0.34f, D2D1::ColorF(p.litEdge.r, p.litEdge.g, p.litEdge.b, p.litEdge.a * 0.40f)},
            {0.68f, D2D1::ColorF(0.62f, 0.92f, 1.00f, p.isDark ? 0.26f : 0.36f)},
            {1.00f, D2D1::ColorF(0.86f, 0.98f, 1.00f, p.isDark ? 0.72f : 0.90f)}
        };
        ComPtr<ID2D1GradientStopCollection> eCol;
        ComPtr<ID2D1LinearGradientBrush> eGrad;
        if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(eStops, 4, eCol.put()))
            && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.right, r.bottom)),
                eCol.get(), eGrad.put()))) {
            d2dContext_->DrawRoundedRectangle(slabRR, eGrad.get(), 1.55f);
        }
    } else {
        ComPtr<ID2D1SolidColorBrush> hc;
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(p.litEdge), hc.put()))) {
            d2dContext_->DrawRoundedRectangle(slabRR, hc.get(), 2.0f);
        }
    }
}

void GlassRenderer::drawThickGlassPanel(const DipRect& baseRect, float radius, float bevelWidth,
                                        bool hovered, bool pressed, bool accentGlow, const GlassPalette& p) {
    if (baseRect.empty() || !d2dContext_) return;
    const float travel = pressed ? 1.2f : 0.0f;
    DipRect r{baseRect.left, baseRect.top + travel, baseRect.right, baseRect.bottom + travel};
    const auto rr = toRounded(r, radius);

    ComPtr<ID2D1RoundedRectangleGeometry> panelGeo;
    d2dFactory_->CreateRoundedRectangleGeometry(rr, panelGeo.put());

    if (!p.highContrast && panelGeo) {
        const auto fillExcluded = [&](const D2D1_ROUNDED_RECT& outerRR, ID2D1Brush* brush) {
            ComPtr<ID2D1RoundedRectangleGeometry> outerGeo;
            ComPtr<ID2D1PathGeometry> bandGeo;
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(d2dFactory_->CreateRoundedRectangleGeometry(outerRR, outerGeo.put()))
                && SUCCEEDED(d2dFactory_->CreatePathGeometry(bandGeo.put()))
                && SUCCEEDED(bandGeo->Open(sink.put()))
                && SUCCEEDED(outerGeo->CombineWithGeometry(panelGeo.get(), D2D1_COMBINE_MODE_EXCLUDE,
                                                           nullptr, sink.get()))
                && SUCCEEDED(sink->Close())) {
                d2dContext_->FillGeometry(bandGeo.get(), brush);
            }
        };

        // 1. Tactile neumorphic bottom-right elevation shadow + subtle top-left bright lift rim (Refs 1, 2, 3!)
        const int shadowSteps = pressed ? 2 : 5;
        for (int s = shadowSteps; s >= 1; --s) {
            const float sp = static_cast<float>(s) * 1.45f;
            const float dx = 1.0f + static_cast<float>(s) * 1.05f;
            const float dy = 2.0f + static_cast<float>(s) * 1.45f;
            DipRect sh{r.left + dx - sp * 0.35f, r.top + dy - sp * 0.30f,
                       r.right + dx + sp * 0.45f, r.bottom + dy + sp * 0.45f};
            ColorRgba sc = p.slabShadow;
            sc.a *= ((pressed ? 0.16f : 0.30f) / static_cast<float>(s + 1));
            ComPtr<ID2D1SolidColorBrush> sb;
            if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(sc), sb.put()))) {
                fillExcluded(toRounded(sh, radius + sp * 0.3f), sb.get());
            }
        }
        // Subtle top-left neumorphic light catch halo
        if (!pressed) {
            DipRect hi{r.left - 2.0f, r.top - 2.0f, r.right - 0.5f, r.bottom - 0.5f};
            ComPtr<ID2D1SolidColorBrush> hb;
            if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(
                    D2D1::ColorF(1.0f, 1.0f, 1.0f, p.isDark ? 0.08f : 0.24f), hb.put()))) {
                fillExcluded(toRounded(hi, radius + 1.0f), hb.get());
            }
        }
        // Optional subtle cyan caustic bounce below-right of featured card (Ref 1!)
        if (accentGlow && !pressed) {
            DipRect cg{r.left + 3.0f, r.top + 3.0f, r.right + 6.0f, r.bottom + 7.0f};
            D2D1_GRADIENT_STOP cStops[2] = {
                {0.0f, D2D1::ColorF(0.24f, 0.88f, 1.00f, 0.0f)},
                {1.0f, D2D1::ColorF(0.24f, 0.88f, 1.00f, p.isDark ? 0.16f : 0.18f)}
            };
            ComPtr<ID2D1GradientStopCollection> cCol;
            ComPtr<ID2D1LinearGradientBrush> cGrad;
            if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(cStops, 2, cCol.put()))
                && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.centerX(), r.centerY()),
                                                        D2D1::Point2F(r.right + 5.0f, r.bottom + 6.0f)),
                    cCol.get(), cGrad.put()))) {
                fillExcluded(toRounded(cg, radius + 2.0f), cGrad.get());
            }
        }
    }

    // 2. Ultra-clear translucent glass body
    ColorRgba fill = hovered ? (accentGlow ? p.modeHoverFill : p.controlHoverFill)
                             : (accentGlow ? p.modeSelectedFill : p.controlFill);
    if (pressed && !p.highContrast) fill.a = std::min(1.0f, fill.a + 0.05f);
    ComPtr<ID2D1SolidColorBrush> bgB;
    if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(fill), bgB.put()))) {
        d2dContext_->FillRoundedRectangle(rr, bgB.get());
    }

    // 3. Broad Ref 3 Pillowed Inner White Bevel + Diagonal Crystal Gloss + Ref 2 Dark-Bright-Dark Edge!
    if (!p.highContrast && panelGeo) {
        ComPtr<ID2D1Layer> innerLayer;
        if (SUCCEEDED(d2dContext_->CreateLayer(innerLayer.put()))) {
            d2dContext_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), panelGeo.get()), innerLayer.get());

            // Diagonal upper-left glossy glass face sheen
            D2D1_GRADIENT_STOP gStops[3] = {
                {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, p.isDark ? 0.11f : 0.22f)},
                {0.42f, D2D1::ColorF(0.84f, 0.97f, 1.0f, p.isDark ? 0.02f : 0.04f)},
                {1.00f, D2D1::ColorF(0.36f, 0.88f, 1.0f, accentGlow ? (p.isDark ? 0.07f : 0.08f) : 0.0f)}
            };
            ComPtr<ID2D1GradientStopCollection> gCol;
            ComPtr<ID2D1LinearGradientBrush> gGrad;
            if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(gStops, 3, gCol.put()))
                && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.right, r.bottom)),
                    gCol.get(), gGrad.put()))) {
                d2dContext_->FillRectangle(toD2D(r), gGrad.get());
            }

            // Ref 3 broad pillowed inner bevel bloom
            const float bw = std::min(bevelWidth, std::min(r.width(), r.height()) * 0.28f);
            for (int b = 3; b >= 1; --b) {
                const float t = static_cast<float>(b) / 3.0f;
                const float alpha = (p.isDark ? 0.075f : 0.145f) * (1.30f - t * 0.80f);
                D2D1_GRADIENT_STOP bStops[3] = {
                    {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha * 1.45f)},
                    {0.50f, D2D1::ColorF(0.75f, 0.95f, 1.0f, alpha * 0.55f)},
                    {1.00f, D2D1::ColorF(accentGlow ? 0.52f : 0.82f, 0.96f, 1.0f, alpha * 1.20f)}
                };
                ComPtr<ID2D1GradientStopCollection> bCol;
                ComPtr<ID2D1LinearGradientBrush> bGrad;
                if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(bStops, 3, bCol.put()))
                    && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.right, r.bottom)),
                        bCol.get(), bGrad.put()))) {
                    d2dContext_->DrawRoundedRectangle(rr, bGrad.get(), bw * t);
                }
            }
            d2dContext_->PopLayer();
        }

        // Ref 2 crisp dark TIR refraction contour + bright double-lit specular outer rim!
        ComPtr<ID2D1SolidColorBrush> tirB;
        const ColorRgba tirCol = p.isDark ? ColorRgba::fromHex(0x020A16, 0.62f)
                                          : ColorRgba::fromHex(0x0D3054, 0.28f);
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(tirCol), tirB.put()))) {
            DipRect tirR{r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f};
            d2dContext_->DrawRoundedRectangle(toRounded(tirR, std::max(1.0f, radius - 0.5f)), tirB.get(), 1.6f);
        }

        D2D1_GRADIENT_STOP rStops[3] = {
            {0.00f, toD2D(p.litEdge)},
            {0.50f, D2D1::ColorF(0.72f, 0.94f, 1.0f, hovered ? 0.55f : 0.28f)},
            {1.00f, accentGlow ? D2D1::ColorF(0.46f, 0.92f, 1.0f, p.isDark ? 0.72f : 0.80f)
                               : D2D1::ColorF(0.90f, 0.98f, 1.0f, p.isDark ? 0.56f : 0.80f)}
        };
        ComPtr<ID2D1GradientStopCollection> rCol;
        ComPtr<ID2D1LinearGradientBrush> rGrad;
        if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(rStops, 3, rCol.put()))
            && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.right, r.bottom)),
                rCol.get(), rGrad.put()))) {
            d2dContext_->DrawRoundedRectangle(rr, rGrad.get(), 1.35f);
        }
    } else {
        ComPtr<ID2D1SolidColorBrush> hc;
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(hovered ? p.litEdge : p.hairlineBorder), hc.put()))) {
            d2dContext_->DrawRoundedRectangle(rr, hc.get(), 1.8f);
        }
    }
}

void GlassRenderer::drawMiniAppKeycapEmblem(const DipRect& r, bool locked, const GlassPalette& p) {
    // Always draws our EXACT finalized official 256x256 AppIcon / AppIconLocked (even in High Contrast!)
    ID2D1Bitmap* officialBmp = locked ? iconLockedBmp_.get() : iconReadyBmp_.get();
    if (officialBmp) {
        const auto sz = officialBmp->GetSize();
        const float crop = sz.width * 0.042f;
        const D2D1_RECT_F src = D2D1::RectF(crop, crop, sz.width - crop, sz.height - crop);
        const DipRect dest{r.left - 1.0f, r.top - 1.0f, r.right + 1.0f, r.bottom + 1.0f};
        d2dContext_->DrawBitmap(officialBmp, toD2D(dest), 1.0f,
                                D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, &src);
        return;
    }

    // Faithful vector miniature fallback ONLY when running inside a test harness without .rc linked
    const float rad = r.width() * 0.28f;
    ComPtr<ID2D1RoundedRectangleGeometry> clipGeo;
    ComPtr<ID2D1Layer> layer;
    d2dFactory_->CreateRoundedRectangleGeometry(toRounded(r, rad), clipGeo.put());
    d2dContext_->CreateLayer(layer.put());
    if (clipGeo && layer) {
        d2dContext_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), clipGeo.get()), layer.get());
    }
    D2D1_GRADIENT_STOP bgStops[3] = {
        {0.0f, toD2D(ColorRgba::fromHex(0x6AFCE0, 1.0f))},
        {0.46f, toD2D(ColorRgba::fromHex(0x22D4EE, 1.0f))},
        {1.0f, toD2D(ColorRgba::fromHex(0x1547C8, 1.0f))}
    };
    ComPtr<ID2D1GradientStopCollection> bgCol;
    ComPtr<ID2D1LinearGradientBrush> bgGrad;
    if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(bgStops, 3, bgCol.put()))
        && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.right, r.bottom)),
            bgCol.get(), bgGrad.put()))) {
        d2dContext_->FillRectangle(toD2D(r), bgGrad.get());
    }
    const float inset = r.width() * 0.20f;
    DipRect cap{r.left + inset, r.top + inset, r.right - inset, r.bottom - inset};
    ComPtr<ID2D1SolidColorBrush> capB;
    if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(D2D1::ColorF(0.95f, 0.99f, 1.0f, 0.94f), capB.put()))) {
        d2dContext_->FillRoundedRectangle(toRounded(cap, rad * 0.52f), capB.get());
    }
    if (locked) {
        ComPtr<ID2D1PathGeometry> pitGeo;
        ComPtr<ID2D1GeometrySink> sink;
        if (SUCCEEDED(d2dFactory_->CreatePathGeometry(pitGeo.put())) && SUCCEEDED(pitGeo->Open(sink.put()))) {
            sink->BeginFigure(D2D1::Point2F(r.right, r.top + r.height() * 0.22f), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(r.right, r.bottom));
            sink->AddLine(D2D1::Point2F(r.left + r.width() * 0.18f, r.bottom));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            ComPtr<ID2D1SolidColorBrush> obsB, cutB;
            d2dContext_->CreateSolidColorBrush(toD2D(ColorRgba::fromHex(0x070C18, 0.96f)), obsB.put());
            d2dContext_->CreateSolidColorBrush(toD2D(ColorRgba::fromHex(0x38D4FF, 0.94f)), cutB.put());
            if (obsB) d2dContext_->FillGeometry(pitGeo.get(), obsB.get());
            if (cutB) d2dContext_->DrawLine(D2D1::Point2F(r.right, r.top + r.height() * 0.20f),
                                            D2D1::Point2F(r.left + r.width() * 0.16f, r.bottom), cutB.get(), 3.2f);
        }
    }
    if (clipGeo && layer) d2dContext_->PopLayer();
    (void)p;
}

void GlassRenderer::drawOpticalText(const wchar_t* str, IDWriteTextFormat* fmt, const DipRect& rect,
                                    ID2D1Brush* fg, const GlassPalette& p) {
    if (!str || !*str || !fmt || !fg || rect.empty()) return;
    const UINT32 len = static_cast<UINT32>(wcslen(str));
    if (!p.highContrast && p.transparent) {
        // Silky 8-tap micro-feathered optical backing (zero jagged double-vision halo, crisp over any desktop!)
        ColorRgba hc = p.textBackplate;
        hc.a *= p.isDark ? 0.18f : 0.27f;
        ComPtr<ID2D1SolidColorBrush> haloB;
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(hc), haloB.put()))) {
            static constexpr float kOff[8][2] = {
                {-0.75f,  0.00f}, { 0.75f,  0.00f}, { 0.00f, -0.75f}, { 0.00f,  0.75f},
                {-0.55f, -0.55f}, { 0.55f, -0.55f}, {-0.55f,  0.55f}, { 0.55f,  0.55f}
            };
            for (const auto& o : kOff) {
                DipRect hr{rect.left + o[0], rect.top + o[1], rect.right + o[0], rect.bottom + o[1]};
                d2dContext_->DrawTextW(str, len, fmt, toD2D(hr), haloB.get());
            }
        }
    }
    d2dContext_->DrawTextW(str, len, fmt, toD2D(rect), fg);
}

void GlassRenderer::drawCrystalSwitch(const DipRect& swR, bool on, bool indeterminate, float pos,
                                      bool hovered, bool focused, const GlassPalette& p) {
    if (swR.empty() || !d2dContext_) return;
    const float swRadius = swR.height() * 0.5f;
    const auto rr = toRounded(swR, swRadius);

    // 1. Raised pillowed thick-glass pill outer shell + recessed groove (drawn by HLSL when shaderBacked_!)
    if (!shaderBacked_) {
        drawThickGlassPanel(swR, swRadius, 5.5f, hovered, false, on, p);

        // 2. Deeply debossed concave inner groove (Ref 3 carved neumorphic track!)
        if (!p.highContrast) {
            ComPtr<ID2D1RoundedRectangleGeometry> trackGeo;
            ComPtr<ID2D1Layer> trackLayer;
            if (SUCCEEDED(d2dFactory_->CreateRoundedRectangleGeometry(rr, trackGeo.put()))
                && SUCCEEDED(d2dContext_->CreateLayer(trackLayer.put()))) {
                d2dContext_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), trackGeo.get()), trackLayer.get());
                if (on) {
                    D2D1_GRADIENT_STOP onStops[3] = {
                        {0.00f, D2D1::ColorF(0.18f, 0.88f, 0.96f, 0.56f)},
                        {0.55f, D2D1::ColorF(0.10f, 0.56f, 0.96f, 0.66f)},
                        {1.00f, D2D1::ColorF(0.26f, 0.90f, 1.00f, 0.52f)}
                    };
                    ComPtr<ID2D1GradientStopCollection> onCol;
                    ComPtr<ID2D1LinearGradientBrush> onGrad;
                    if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(onStops, 3, onCol.put()))
                        && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                            D2D1::LinearGradientBrushProperties(D2D1::Point2F(swR.left, swR.top),
                                                                D2D1::Point2F(swR.right, swR.bottom)),
                            onCol.get(), onGrad.put()))) {
                        d2dContext_->FillRoundedRectangle(rr, onGrad.get());
                    }
                }
                for (int i = 1; i <= 3; ++i) {
                    DipRect inSh{swR.left + static_cast<float>(i) * 1.0f, swR.top + static_cast<float>(i) * 1.4f,
                                 swR.right + static_cast<float>(i) * 0.6f, swR.bottom + static_cast<float>(i) * 1.0f};
                    ColorRgba sc = p.carvedShadow;
                    sc.a *= (0.42f / static_cast<float>(i));
                    ComPtr<ID2D1SolidColorBrush> sb;
                    if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(sc), sb.put()))) {
                        d2dContext_->DrawRoundedRectangle(toRounded(inSh, swRadius), sb.get(), 2.2f);
                    }
                }
                DipRect inHi{swR.left - 0.8f, swR.top - 1.0f, swR.right - 0.5f, swR.bottom - 0.8f};
                ComPtr<ID2D1SolidColorBrush> hb;
                if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(
                        D2D1::ColorF(1.0f, 1.0f, 1.0f, p.isDark ? 0.36f : 0.72f), hb.put()))) {
                    d2dContext_->DrawRoundedRectangle(toRounded(inHi, swRadius), hb.get(), 1.2f);
                }
                d2dContext_->PopLayer();
            }
        }
    }

    const float knobPad = 3.0f;
    const float knobR = std::max(3.5f, (swR.height() - 2.0f * knobPad) * 0.5f);
    const float travel = std::max(0.0f, swR.width() - 2.0f * knobPad - knobR * 2.0f);
    const float clampedPos = std::clamp(pos, 0.0f, 1.0f);
    const float knobCx = swR.left + knobPad + knobR + travel * clampedPos;
    const float knobCy = swR.centerY();
    if (p.highContrast || indeterminate) {
        ComPtr<ID2D1SolidColorBrush> kb;
        const ColorRgba kc = indeterminate ? p.warningAccent : p.textPrimary;
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(kc), kb.put()))) {
            d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobCx, knobCy), knobR, knobR), kb.get());
        }
    } else {
        // Distinct soft shadow cast by the bulging crystal bead inside the groove (Ref 3!)
        for (int s = 3; s >= 1; --s) {
            ComPtr<ID2D1SolidColorBrush> shB;
            ColorRgba sc = p.slabShadow;
            sc.a *= (0.45f / static_cast<float>(s + 1));
            if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(sc), shB.put()))) {
                d2dContext_->FillEllipse(D2D1::Ellipse(
                    D2D1::Point2F(knobCx + static_cast<float>(s) * 0.8f, knobCy + static_cast<float>(s) * 1.1f),
                    knobR + static_cast<float>(s) * 0.4f, knobR + static_cast<float>(s) * 0.4f), shB.get());
            }
        }
        drawCrystalWaterDrop(knobCx, knobCy, knobR, p.isDark, true);
    }
    if (focused) {
        drawFocusOutline(swR, swRadius, p);
    }
}

void GlassRenderer::drawLockSummaryCard(const GlassViewModel& vm, const GlassLayout& layout,
                                        const GlassPalette& p, ID2D1Brush* textPrimaryB,
                                        ID2D1Brush* textSecondaryB, ID2D1Brush* textOnAccentB) {
    const DipRect& r = layout.lockSummaryRect;
    if (r.empty() || !d2dContext_) return;
    const float rad = layout.micro ? 8.0f : (layout.compact ? 16.0f : 26.0f);
    const bool hov = (vm.hovered == HitTarget::lockSummaryCard);
    const bool prs = (vm.pressed == HitTarget::lockSummaryCard);
    const float travel = prs ? 1.2f : 0.0f;
    DipRect card{r.left, r.top + travel, r.right, r.bottom + travel};
    ID2D1Brush* const cardPrimaryB = (p.highContrast && textOnAccentB) ? textOnAccentB : textPrimaryB;
    ID2D1Brush* const cardSecondaryB = (p.highContrast && textOnAccentB) ? textOnAccentB : textSecondaryB;

    // Sculpted pillowed thick-glass summary card (drawn by HLSL when shaderBacked_!)
    if (!shaderBacked_) {
        drawThickGlassPanel(r, rad, layout.micro ? 4.0f : 11.5f, hov, prs, true, p);
    }

    if (layout.micro) {
        const wchar_t* microLbl = (vm.targets.keyboard && vm.targets.pointer) ? L"Keys + Mouse"
                                : (vm.targets.keyboard ? L"Keyboard" : L"Mouse");
        DipRect lr{card.left + 6.0f, card.top + 2.0f, card.right - 6.0f, card.bottom - 2.0f};
        drawOpticalText(microLbl, fmtCaption_.get(), lr, cardPrimaryB, p);
        if (vm.showFocusRing && vm.focused == HitTarget::lockSummaryCard) drawFocusOutline(r, rad, p);
        return;
    }

    const float padX = layout.compact ? 16.0f : 26.0f;
    const float padTop = layout.compact ? 12.0f : 22.0f;
    const float iconY = card.top + padTop + 12.0f;
    const ColorRgba iconCol = p.highContrast ? p.textOnAccent : p.accentIcon;

    float iconX = card.left + padX;
    if (vm.targets.keyboard) {
        drawKeyboardIcon(iconX + 12.0f, iconY, layout.compact ? 20.0f : 24.0f, iconCol);
        iconX += layout.compact ? 30.0f : 36.0f;
    }
    if (vm.targets.pointer) {
        drawMouseIcon(iconX + 8.0f, iconY, layout.compact ? 15.0f : 18.0f, iconCol);
    }

    // Top-right auto-unlock duration badge (uses controlFill -> textPrimaryB)
    const wchar_t* durText = vm.targets.pointer ? L"Auto-unlock 01:00" : L"Auto-unlock 10:00";
    DipRect durR{card.right - padX - 134.0f, card.top + padTop + 1.0f, card.right - padX, card.top + padTop + 23.0f};
    drawGlassPill(durR, 11.0f, false, false, p);
    drawOpticalText(durText, fmtCaption_.get(), durR, textPrimaryB, p);

    const float titleY = iconY + (layout.compact ? 16.0f : 26.0f);
    DipRect titleR{card.left + padX, titleY, card.right - padX, std::min(card.bottom - 10.0f, titleY + 26.0f)};
    const std::wstring heading(targetsSummary(vm.targets));
    drawOpticalText(heading.c_str(), fmtCardTitle_.get(), titleR, cardPrimaryB, p);

    const wchar_t* sub = (vm.targets.keyboard && vm.targets.pointer)
        ? L"Locks typing, cursor movement, clicks, and scrolling"
        : (vm.targets.keyboard
            ? L"Locks typing and shortcuts · Mouse stays active for clicking End Cleaning"
            : L"Freezes cursor, clicks, and scrolling · Keyboard stays active for typing");
    if (!layout.compact || card.height() >= 106.0f) {
        DipRect subR{card.left + padX, titleR.bottom + 4.0f, card.right - padX,
                     std::max(titleR.bottom + 4.0f, card.bottom - (layout.compact ? 26.0f : 44.0f))};
        if (!subR.empty()) {
            drawOpticalText(sub, fmtBodyWrap_.get(), subR, cardSecondaryB, p);
        }
    }

    if (card.height() >= 96.0f) {
        const float dividerY = card.bottom - (layout.compact ? 30.0f : 44.0f);
        if (!layout.compact && !p.highContrast) {
            ComPtr<ID2D1SolidColorBrush> divB;
            ColorRgba dc = p.hairlineBorder;
            dc.a *= 0.65f;
            if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(dc), divB.put()))) {
                d2dContext_->DrawLine(D2D1::Point2F(card.left + padX, dividerY),
                                      D2D1::Point2F(card.right - padX, dividerY), divB.get(), 0.9f);
            }
        }
        DipRect hintR{card.left + padX, dividerY + (layout.compact ? 2.0f : 6.0f),
                      card.right - padX, card.bottom - (layout.compact ? 6.0f : 10.0f)};
        drawOpticalText(L"Click to customize what gets locked, shortcut, or startup \u203A",
                        fmtBody_.get(), hintR, cardSecondaryB, p);
    }

    if (vm.showFocusRing && vm.focused == HitTarget::lockSummaryCard) {
        drawFocusOutline(r, rad, p);
    }
}

void GlassRenderer::drawSettingsView(const GlassViewModel& vm, const GlassLayout& layout,
                                     const GlassPalette& p, ID2D1Brush* textPrimaryB,
                                     ID2D1Brush* textSecondaryB, ID2D1Brush* textMutedB,
                                     ID2D1Brush* warnB) {
    if (layout.settingsViewportRect.empty() || !d2dContext_) return;
    const float rad = layout.micro ? 8.0f : (layout.compact ? 12.0f : 16.0f);

    d2dContext_->PushAxisAlignedClip(toD2D(layout.settingsViewportRect), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    // Card 1: What to Lock
    drawGlassPill(layout.lockCardRect, rad, false, false, p);
    drawOpticalText(L"What to Lock", layout.micro ? fmtCaption_.get() : fmtCardTitle_.get(),
                    layout.lockCardHeaderRect, textPrimaryB, p);

    const auto drawLockRow = [&](const DipRect& textR, const DipRect& swR,
                                 const wchar_t* label, const wchar_t* desc,
                                 bool checked, HitTarget target) {
        if (layout.micro || layout.compact) {
            drawOpticalText(label, layout.micro ? fmtCaption_.get() : fmtBody_.get(), textR, textPrimaryB, p);
        } else {
            const float mid = textR.top + textR.height() * 0.50f;
            DipRect lblR{textR.left, textR.top + 1.0f, textR.right, mid + 2.0f};
            DipRect subR{textR.left, mid, textR.right, textR.bottom - 1.0f};
            drawOpticalText(label, fmtBody_.get(), lblR, textPrimaryB, p);
            if (subR.height() >= 12.0f) {
                drawOpticalText(desc, fmtBody_.get(), subR, textSecondaryB, p);
            }
        }
        drawCrystalSwitch(swR, checked, false, checked ? 1.0f : 0.0f,
                          vm.hovered == target, vm.showFocusRing && vm.focused == target, p);
    };

    drawLockRow(layout.lockKeyboardTextRect, layout.lockKeyboardSwitchRect,
                L"Keyboard", L"Blocks keys, modifiers, and shortcuts",
                vm.targets.keyboard, HitTarget::lockKeyboardSwitch);
    drawLockRow(layout.lockPointerTextRect, layout.lockPointerSwitchRect,
                L"Mouse & Trackpad", L"Freezes cursor, clicks, and scrolling",
                vm.targets.pointer, HitTarget::lockPointerSwitch);

    if (!layout.lockNoteRect.empty() && !vm.lockNoteText.empty()) {
        drawOpticalText(vm.lockNoteText.c_str(), fmtBody_.get(), layout.lockNoteRect,
                        (vm.lockNoteError && warnB) ? warnB : textSecondaryB, p);
    }

    // Card 2: Lock & Unlock Shortcut
    drawGlassPill(layout.shortcutCardRect, rad, false, false, p);
    drawOpticalText(layout.micro ? L"Shortcut" : L"Lock & Unlock Shortcut (hold 2s to unlock)",
                    layout.micro ? fmtCaption_.get() : fmtCardTitle_.get(),
                    layout.shortcutHeaderRect, textPrimaryB, p);

    // Shortcut well
    {
        const bool hov = (vm.hovered == HitTarget::shortcutRecordButton);
        const bool prs = (vm.pressed == HitTarget::shortcutRecordButton);
        drawGlassPill(layout.shortcutWellRect, 10.0f, hov || vm.recordingShortcut, prs, p);
        if (vm.recordingShortcut && !p.highContrast) {
            ComPtr<ID2D1SolidColorBrush> recRim;
            if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(p.focusRing), recRim.put()))) {
                d2dContext_->DrawRoundedRectangle(toRounded(layout.shortcutWellRect, 10.0f), recRim.get(), 1.6f);
            }
        }
        const auto& displayParts = (vm.recordingShortcut && !vm.recordingPreviewParts.empty())
            ? vm.recordingPreviewParts
            : vm.shortcutParts;
        if (vm.recordingShortcut && vm.recordingPreviewParts.empty()) {
            DipRect pr{layout.shortcutWellRect.left + 10.0f, layout.shortcutWellRect.top,
                       layout.shortcutWellRect.right - 10.0f, layout.shortcutWellRect.bottom};
            drawOpticalText(L"Press shortcut...", fmtBody_.get(), pr, textSecondaryB, p);
        } else if (!layout.micro && !displayParts.empty()) {
            const float kh = std::min(24.0f, std::max(16.0f, layout.shortcutWellRect.height() - 10.0f));
            drawMiniKeycapRow(layout.shortcutWellRect.left + 10.0f,
                              layout.shortcutWellRect.centerY() - kh * 0.5f,
                              kh, displayParts, p, false, vm.recordingShortcut);
        } else {
            drawOpticalText(vm.shortcutLabel.c_str(), fmtCaption_.get(), layout.shortcutWellRect, textPrimaryB, p);
        }
    }

    // Record / Cancel button
    {
        const bool hov = (vm.hovered == HitTarget::shortcutRecordButton);
        const bool prs = (vm.pressed == HitTarget::shortcutRecordButton);
        drawGlassPill(layout.shortcutRecordRect, 10.0f, hov || vm.recordingShortcut, prs, p);
        drawOpticalText(vm.recordingShortcut ? L"Cancel" : (layout.micro ? L"Edit" : L"Change"),
                        fmtCaption_.get(), layout.shortcutRecordRect, textPrimaryB, p);
        if (vm.showFocusRing && vm.focused == HitTarget::shortcutRecordButton) {
            drawFocusOutline(layout.shortcutRecordRect, 10.0f, p);
        }
    }

    // Reset button
    {
        const bool enabled = vm.canResetShortcut && !vm.recordingShortcut;
        const bool hov = enabled && (vm.hovered == HitTarget::shortcutResetButton);
        const bool prs = enabled && (vm.pressed == HitTarget::shortcutResetButton);
        drawGlassPill(layout.shortcutResetRect, 10.0f, hov, prs, p);
        drawOpticalText(L"Reset", fmtCaption_.get(), layout.shortcutResetRect,
                        enabled ? textPrimaryB : textMutedB, p);
        if (vm.showFocusRing && vm.focused == HitTarget::shortcutResetButton) {
            drawFocusOutline(layout.shortcutResetRect, 10.0f, p);
        }
    }

    if (!layout.shortcutFeedbackRect.empty() && !vm.shortcutFeedback.empty()) {
        drawOpticalText(vm.shortcutFeedback.c_str(), fmtBody_.get(), layout.shortcutFeedbackRect,
                        (vm.shortcutFeedbackError && warnB) ? warnB : textSecondaryB, p);
    }

    // Card 3: Launch at Login
    drawGlassPill(layout.autoStartCardRect, rad, false, false, p);
    if (!layout.micro) {
        const float textBlockH = 38.0f;
        const float textStartY = layout.autoStartTextRect.top
            + std::max(0.0f, (layout.autoStartTextRect.height() - textBlockH) * 0.5f);
        DipRect lblR{layout.autoStartTextRect.left, textStartY,
                     layout.autoStartTextRect.right, textStartY + 20.0f};
        drawOpticalText(L"Launch at Login", fmtCardTitle_.get(), lblR, textPrimaryB, p);
        DipRect subR{layout.autoStartTextRect.left, lblR.bottom + 2.0f,
                     layout.autoStartTextRect.right, std::min(layout.autoStartTextRect.bottom, lblR.bottom + 20.0f)};
        if (!subR.empty()) {
            const bool isAlert = (vm.autoStartState == AutoStartVisualState::disabledByWindows
                               || vm.autoStartState == AutoStartVisualState::indeterminate);
            drawOpticalText(vm.autoStartSubtext.c_str(), fmtBody_.get(), subR,
                            (isAlert && warnB) ? warnB : textSecondaryB, p);
        }
    } else {
        drawOpticalText(L"Startup", fmtCaption_.get(), layout.autoStartTextRect, textPrimaryB, p);
    }

    const float targetPos = (vm.autoStartState == AutoStartVisualState::on) ? 1.0f
                          : (vm.autoStartState == AutoStartVisualState::indeterminate ? 0.5f : 0.0f);
    drawCrystalSwitch(layout.autoStartSwitchRect,
                      vm.autoStartState == AutoStartVisualState::on,
                      vm.autoStartState == AutoStartVisualState::indeterminate,
                      vm.reducedMotion ? targetPos : vm.togglePos,
                      vm.hovered == HitTarget::autoStartSwitch,
                      vm.showFocusRing && vm.focused == HitTarget::autoStartSwitch, p);

    if (vm.showStartupLink && !layout.startupSettingsRect.empty()) {
        const bool hov = (vm.hovered == HitTarget::startupSettings);
        drawGlassPill(layout.startupSettingsRect, 8.0f, hov, false, p);
        drawOpticalText(L"Open Startup Settings", fmtCaption_.get(), layout.startupSettingsRect,
                        textPrimaryB, p);
        if (vm.showFocusRing && vm.focused == HitTarget::startupSettings) {
            drawFocusOutline(layout.startupSettingsRect, 8.0f, p);
        }
    }

    d2dContext_->PopAxisAlignedClip();
}

void GlassRenderer::drawTranslucentButton(const DipRect& baseRect, float radius,
                                          bool enabled, bool hovered, bool pressed,
                                          const std::wstring& label, const GlassPalette& p) {
    if (baseRect.empty() || !d2dContext_) return;
    const float travel = (enabled && pressed) ? 1.3f : 0.0f;
    DipRect r{baseRect.left, baseRect.top + travel, baseRect.right, baseRect.bottom + travel};
    const float pillR = std::min(r.height() * 0.5f, std::max(radius, r.height() * 0.5f));
    const auto rr = toRounded(r, pillR);

    if (shaderBacked_) {
        // Capsule glass body, refraction, caustic shadow & specular rim already rendered by HLSL!
        if (fmtCta_ && !label.empty()) {
            if (enabled && !p.highContrast) {
                ComPtr<ID2D1SolidColorBrush> shTxt;
                if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(D2D1::ColorF(0.01f, 0.08f, 0.24f, 0.65f), shTxt.put()))) {
                    DipRect sr{r.left, r.top + 1.0f, r.right, r.bottom + 1.0f};
                    d2dContext_->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()),
                                           fmtCta_.get(), toD2D(sr), shTxt.get());
                }
            }
            ComPtr<ID2D1SolidColorBrush> txtB;
            if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(enabled ? p.textOnAccent : p.textMuted), txtB.put()))) {
                d2dContext_->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()),
                                       fmtCta_.get(), toD2D(r), txtB.get());
            }
        }
        return;
    }

    ComPtr<ID2D1RoundedRectangleGeometry> btnGeo;
    d2dFactory_->CreateRoundedRectangleGeometry(rr, btnGeo.put());

    // 1. Ref 1 Colored Translucent Caustic Light Shadow strictly OUTSIDE bottom-right of jelly-crystal capsule!
    if (enabled && !p.highContrast && btnGeo) {
        const auto fillOut = [&](const D2D1_ROUNDED_RECT& outerRR, ID2D1Brush* br) {
            ComPtr<ID2D1RoundedRectangleGeometry> shGeo;
            ComPtr<ID2D1PathGeometry> band;
            ComPtr<ID2D1GeometrySink> sink;
            if (SUCCEEDED(d2dFactory_->CreateRoundedRectangleGeometry(outerRR, shGeo.put()))
                && SUCCEEDED(d2dFactory_->CreatePathGeometry(band.put()))
                && SUCCEEDED(band->Open(sink.put()))
                && SUCCEEDED(shGeo->CombineWithGeometry(btnGeo.get(), D2D1_COMBINE_MODE_EXCLUDE, nullptr, sink.get()))
                && SUCCEEDED(sink->Close())) {
                d2dContext_->FillGeometry(band.get(), br);
            }
        };
        // Deep grounded ambient contact shadow
        for (int s = 5; s >= 1; --s) {
            const float sp = static_cast<float>(s) * 1.6f;
            DipRect sh{r.left + 1.0f + s * 0.8f - sp * 0.35f, r.top + 3.0f + s * 1.5f - sp * 0.25f,
                       r.right + 1.0f + s * 0.9f + sp * 0.40f, r.bottom + 3.5f + s * 1.8f + sp * 0.35f};
            ColorRgba sc = p.slabShadow;
            sc.a *= ((pressed ? 0.16f : 0.32f) / static_cast<float>(s + 1));
            ComPtr<ID2D1SolidColorBrush> sb;
            if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(sc), sb.put()))) {
                fillOut(toRounded(sh, pillR + sp * 0.35f), sb.get());
            }
        }
        // Luminous colored turquoise-sapphire caustic light transmitted THROUGH the glass pill (Ref 1!)
        if (!pressed) {
            for (int c = 4; c >= 1; --c) {
                const float sp = static_cast<float>(c) * 2.2f;
                DipRect ca{r.left + 2.0f + c * 0.8f - sp * 0.2f, r.top + 4.0f + c * 1.6f,
                           r.right + 2.5f + c * 1.0f + sp * 0.3f, r.bottom + 5.0f + c * 2.0f + sp * 0.2f};
                D2D1_GRADIENT_STOP cStops[2] = {
                    {0.0f, D2D1::ColorF(0.14f, 0.52f, 1.00f, (hovered ? 0.28f : 0.22f) / static_cast<float>(c))},
                    {1.0f, D2D1::ColorF(0.24f, 0.92f, 1.00f, (hovered ? 0.32f : 0.26f) / static_cast<float>(c))}
                };
                ComPtr<ID2D1GradientStopCollection> cCol;
                ComPtr<ID2D1LinearGradientBrush> cGrad;
                if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(cStops, 2, cCol.put()))
                    && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(D2D1::Point2F(ca.left, ca.top), D2D1::Point2F(ca.right, ca.bottom)),
                        cCol.get(), cGrad.put()))) {
                    fillOut(toRounded(ca, pillR + sp * 0.4f), cGrad.get());
                }
            }
        }
    }

    // 2. Translucent luminous aqua-cobalt jelly-crystal glass fill (Ref 1 glowing colored glass capsule!)
    if (enabled && !p.highContrast) {
        const float aMul = hovered ? 1.08f : (pressed ? 1.12f : 1.0f);
        D2D1_GRADIENT_STOP gStops[3] = {
            {0.00f, D2D1::ColorF(0.12f, 0.64f, 0.98f, std::min(0.84f, 0.66f * aMul))},
            {0.52f, D2D1::ColorF(0.08f, 0.44f, 0.92f, std::min(0.88f, 0.74f * aMul))},
            {1.00f, D2D1::ColorF(0.10f, 0.32f, 0.80f, std::min(0.90f, 0.78f * aMul))}
        };
        ComPtr<ID2D1GradientStopCollection> gCol;
        ComPtr<ID2D1LinearGradientBrush> gGrad;
        if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(gStops, 3, gCol.put()))
            && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.right, r.bottom)),
                gCol.get(), gGrad.put()))) {
            d2dContext_->FillRoundedRectangle(rr, gGrad.get());
        }

        // 3. Ref 1 & Ref 3 Thick Pillowed Inner Crystal Bevel + Double Curved Specular Glass Highlights!
        ComPtr<ID2D1Layer> btnLayer;
        if (btnGeo && SUCCEEDED(d2dContext_->CreateLayer(btnLayer.put()))) {
            d2dContext_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), btnGeo.get()), btnLayer.get());

            // Broad soft pillowed inner luminous frost rim
            for (int b = 3; b >= 1; --b) {
                const float t = static_cast<float>(b) / 3.0f;
                D2D1_GRADIENT_STOP pbStops[2] = {
                    {0.0f, D2D1::ColorF(0.86f, 0.99f, 1.0f, 0.22f * (1.25f - t * 0.7f))},
                    {1.0f, D2D1::ColorF(0.40f, 0.96f, 1.0f, 0.28f * (1.25f - t * 0.7f))}
                };
                ComPtr<ID2D1GradientStopCollection> pbCol;
                ComPtr<ID2D1LinearGradientBrush> pbGrad;
                if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(pbStops, 2, pbCol.put()))
                    && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.right, r.bottom)),
                        pbCol.get(), pbGrad.put()))) {
                    d2dContext_->DrawRoundedRectangle(rr, pbGrad.get(), 8.5f * t);
                }
            }

            // Bold curved upper jelly-glass glossy highlight (Ref 1!)
            DipRect glossR{r.left + 4.0f, r.top + 2.5f, r.right - 4.0f, r.top + r.height() * 0.50f};
            D2D1_GRADIENT_STOP sheenStops[3] = {
                {0.00f, D2D1::ColorF(1.00f, 1.00f, 1.00f, hovered ? 0.52f : 0.44f)},
                {0.52f, D2D1::ColorF(0.78f, 0.98f, 1.00f, 0.14f)},
                {1.00f, D2D1::ColorF(0.78f, 0.98f, 1.00f, 0.00f)}
            };
            ComPtr<ID2D1GradientStopCollection> shCol;
            ComPtr<ID2D1LinearGradientBrush> shGrad;
            if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(sheenStops, 3, shCol.put()))
                && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.centerX(), glossR.top),
                                                        D2D1::Point2F(r.centerX(), glossR.bottom)),
                    shCol.get(), shGrad.put()))) {
                d2dContext_->FillRoundedRectangle(toRounded(glossR, glossR.height() * 0.5f), shGrad.get());
            }

            // Luminous lower internal turquoise caustic bounce (Ref 1 bright refracted bottom edge!)
            D2D1_GRADIENT_STOP botGlow[2] = {
                {0.0f, D2D1::ColorF(0.42f, 0.98f, 1.0f, hovered ? 0.54f : 0.44f)},
                {1.0f, D2D1::ColorF(0.28f, 0.88f, 1.0f, 0.00f)}
            };
            ComPtr<ID2D1GradientStopCollection> bgCol;
            ComPtr<ID2D1RadialGradientBrush> bgRad;
            if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(botGlow, 2, bgCol.put()))
                && SUCCEEDED(d2dContext_->CreateRadialGradientBrush(
                    D2D1::RadialGradientBrushProperties(
                        D2D1::Point2F(r.centerX() + r.width() * 0.08f, r.bottom + r.height() * 0.10f),
                        D2D1::Point2F(0, 0), r.width() * 0.48f, r.height() * 0.52f),
                    bgCol.get(), bgRad.put()))) {
                d2dContext_->FillRectangle(toD2D(r), bgRad.get());
            }
            d2dContext_->PopLayer();
        }
    } else {
        ColorRgba fill = enabled ? (hovered ? p.ctaGlassHoverFill : p.ctaGlassFill) : p.controlFill;
        ComPtr<ID2D1SolidColorBrush> bgB;
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(fill), bgB.put()))) {
            d2dContext_->FillRoundedRectangle(rr, bgB.get());
        }
    }

    // 4. Crisp Dark-Bright-Dark Optical Capsule Rim (Ref 1 & Ref 2!)
    if (!p.highContrast) {
        ComPtr<ID2D1SolidColorBrush> tirB;
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(D2D1::ColorF(0.02f, 0.14f, 0.36f, 0.48f), tirB.put()))) {
            DipRect tirR{r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f};
            d2dContext_->DrawRoundedRectangle(toRounded(tirR, std::max(2.0f, pillR - 0.5f)), tirB.get(), 1.8f);
        }
        D2D1_GRADIENT_STOP rimStops[3] = {
            {0.00f, D2D1::ColorF(1.00f, 1.00f, 1.00f, enabled ? 0.94f : 0.40f)},
            {0.48f, D2D1::ColorF(0.62f, 0.94f, 1.00f, enabled ? 0.52f : 0.22f)},
            {1.00f, D2D1::ColorF(0.56f, 0.98f, 1.00f, enabled ? 0.88f : 0.32f)}
        };
        ComPtr<ID2D1GradientStopCollection> rCol;
        ComPtr<ID2D1LinearGradientBrush> rGrad;
        if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(rimStops, 3, rCol.put()))
            && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.right, r.bottom)),
                rCol.get(), rGrad.put()))) {
            d2dContext_->DrawRoundedRectangle(rr, rGrad.get(), 1.45f);
        }
    } else {
        ComPtr<ID2D1SolidColorBrush> hc;
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(p.litEdge), hc.put()))) {
            d2dContext_->DrawRoundedRectangle(rr, hc.get(), 1.8f);
        }
    }

    // 5. Crisp white label text with subtle deep-sapphire optical backing for razor readability
    if (fmtCta_ && !label.empty()) {
        if (enabled && !p.highContrast) {
            ComPtr<ID2D1SolidColorBrush> shTxt;
            if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(D2D1::ColorF(0.01f, 0.08f, 0.24f, 0.62f), shTxt.put()))) {
                DipRect sr{r.left, r.top + 1.0f, r.right, r.bottom + 1.0f};
                d2dContext_->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()),
                                       fmtCta_.get(), toD2D(sr), shTxt.get());
            }
        }
        ComPtr<ID2D1SolidColorBrush> txtB;
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(enabled ? p.textOnAccent : p.textMuted), txtB.put()))) {
            d2dContext_->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()),
                                   fmtCta_.get(), toD2D(r), txtB.get());
        }
    }
}

void GlassRenderer::drawGlassPill(const DipRect& baseRect, float radius, bool hovered, bool pressed,
                                  const GlassPalette& p) {
    if (shaderBacked_) return;
    drawThickGlassPanel(baseRect, radius, std::min(8.5f, baseRect.height() * 0.26f), hovered, pressed, false, p);
}

void GlassRenderer::drawRoundGlassButton(const DipRect& baseRect, bool hovered, bool pressed,
                                         const GlassPalette& p) {
    if (shaderBacked_ || baseRect.empty() || !d2dContext_) return;
    const float travel = pressed ? 1.0f : 0.0f;
    const float cx = baseRect.centerX();
    const float cy = baseRect.centerY() + travel;
    const float r = std::min(baseRect.width(), baseRect.height()) * 0.5f;

    ComPtr<ID2D1EllipseGeometry> btnGeo;
    d2dFactory_->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), btnGeo.put());

    // 1. Ref 1 & Ref 2 Offset Soft Drop Shadow + Focused Caustic Bright Spot inside the shadow!
    if (!p.highContrast && btnGeo) {
        for (int s = 4; s >= 1; --s) {
            ComPtr<ID2D1EllipseGeometry> shGeo;
            ComPtr<ID2D1PathGeometry> band;
            ComPtr<ID2D1GeometrySink> sink;
            ColorRgba sc = p.slabShadow;
            sc.a *= ((pressed ? 0.18f : 0.36f) / static_cast<float>(s + 1));
            ComPtr<ID2D1SolidColorBrush> sb;
            if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(sc), sb.put()))
                && SUCCEEDED(d2dFactory_->CreateEllipseGeometry(
                    D2D1::Ellipse(D2D1::Point2F(cx + 0.8f + s * 0.9f, cy + 1.5f + s * 1.2f),
                                  r + s * 0.6f, r + s * 0.6f), shGeo.put()))
                && SUCCEEDED(d2dFactory_->CreatePathGeometry(band.put()))
                && SUCCEEDED(band->Open(sink.put()))
                && SUCCEEDED(shGeo->CombineWithGeometry(btnGeo.get(), D2D1_COMBINE_MODE_EXCLUDE, nullptr, sink.get()))
                && SUCCEEDED(sink->Close())) {
                d2dContext_->FillGeometry(band.get(), sb.get());
            }
        }
        // Focused bright caustic light dot passing through the convex glass waterdrop button (Ref 1!)
        if (!pressed) {
            D2D1_GRADIENT_STOP caStops[2] = {
                {0.0f, D2D1::ColorF(0.76f, 0.98f, 1.0f, p.isDark ? 0.34f : 0.58f)},
                {1.0f, D2D1::ColorF(0.76f, 0.98f, 1.0f, 0.00f)}
            };
            ComPtr<ID2D1GradientStopCollection> caCol;
            ComPtr<ID2D1RadialGradientBrush> caRad;
            const float caX = cx + r * 0.45f, caY = cy + r * 0.62f;
            if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(caStops, 2, caCol.put()))
                && SUCCEEDED(d2dContext_->CreateRadialGradientBrush(
                    D2D1::RadialGradientBrushProperties(D2D1::Point2F(caX, caY), D2D1::Point2F(0, 0), r * 0.55f, r * 0.55f),
                    caCol.get(), caRad.put()))) {
                d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(caX, caY), r * 0.55f, r * 0.55f), caRad.get());
            }
        }
    }

    // 2. Ultra-clear convex glass waterdrop fill + Ref 3 pillowed Fresnel rim + Ref 2 curved studio specular!
    ComPtr<ID2D1SolidColorBrush> bgB;
    if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(hovered ? p.controlHoverFill : p.controlFill), bgB.put()))) {
        d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), bgB.get());
    }

    if (!p.highContrast) {
        // Broad pillowed Fresnel inner dome ring
        D2D1_GRADIENT_STOP frStops[4] = {
            {0.48f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.00f)},
            {0.78f, D2D1::ColorF(0.86f, 0.98f, 1.0f, p.isDark ? 0.14f : 0.24f)},
            {0.93f, D2D1::ColorF(1.0f, 1.0f, 1.0f, p.isDark ? 0.34f : 0.56f)},
            {1.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, p.isDark ? 0.52f : 0.78f)}
        };
        ComPtr<ID2D1GradientStopCollection> frCol;
        ComPtr<ID2D1RadialGradientBrush> frGrad;
        if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(frStops, 4, frCol.put()))
            && SUCCEEDED(d2dContext_->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(0, 0), r, r),
                frCol.get(), frGrad.put()))) {
            d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), frGrad.get());
        }

        // Curved top-left specular window glint
        ComPtr<ID2D1SolidColorBrush> glintB;
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, p.isDark ? 0.44f : 0.76f), glintB.put()))) {
            d2dContext_->SetTransform(D2D1::Matrix3x2F::Rotation(-34.0f, D2D1::Point2F(cx - r * 0.28f, cy - r * 0.36f)));
            d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - r * 0.28f, cy - r * 0.36f), r * 0.32f, r * 0.14f), glintB.get());
            d2dContext_->SetTransform(D2D1::Matrix3x2F::Identity());
        }

        // Ref 2 Dark TIR outer refraction contour + bright double-lit outer specular rim
        ComPtr<ID2D1SolidColorBrush> tirB;
        const ColorRgba tirCol = p.isDark ? ColorRgba::fromHex(0x020A16, 0.72f) : ColorRgba::fromHex(0x0A2A4A, 0.36f);
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(tirCol), tirB.put()))) {
            d2dContext_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r - 0.6f, r - 0.6f), tirB.get(), 1.6f);
        }
        D2D1_GRADIENT_STOP rimStops[3] = {
            {0.0f, toD2D(p.litEdge)},
            {0.5f, D2D1::ColorF(0.72f, 0.94f, 1.0f, hovered ? 0.56f : 0.28f)},
            {1.0f, D2D1::ColorF(0.62f, 0.96f, 1.0f, p.isDark ? 0.68f : 0.86f)}
        };
        ComPtr<ID2D1GradientStopCollection> rCol;
        ComPtr<ID2D1LinearGradientBrush> rGrad;
        if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(rimStops, 3, rCol.put()))
            && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx - r, cy - r), D2D1::Point2F(cx + r, cy + r)),
                rCol.get(), rGrad.put()))) {
            d2dContext_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r - 0.4f, r - 0.4f), rGrad.get(), 1.35f);
        }
    } else {
        ComPtr<ID2D1SolidColorBrush> rimB;
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(hovered ? p.litEdge : p.hairlineBorder), rimB.put()))) {
            d2dContext_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r - 0.5f, r - 0.5f), rimB.get(), 1.8f);
        }
    }
}

void GlassRenderer::drawCrystalWaterDrop(float cx, float cy, float radius, bool onDark, bool luminous) {
    if (!d2dContext_ || radius <= 0.5f) return;
    D2D1_GRADIENT_STOP stops[4] = {
        {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, onDark ? 0.55f : 0.82f)},
        {0.38f, D2D1::ColorF(0.70f, 1.0f, 0.98f, luminous ? 0.24f : 0.14f)},
        {0.82f, D2D1::ColorF(0.18f, 0.80f, 1.0f, onDark ? 0.28f : 0.24f)},
        {1.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.90f)}
    };
    ComPtr<ID2D1GradientStopCollection> col;
    ComPtr<ID2D1RadialGradientBrush> rad;
    if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(stops, 4, col.put()))
        && SUCCEEDED(d2dContext_->CreateRadialGradientBrush(
            D2D1::RadialGradientBrushProperties(
                D2D1::Point2F(cx - radius * 0.26f, cy - radius * 0.28f),
                D2D1::Point2F(0, 0), radius * 1.15f, radius * 1.15f),
            col.get(), rad.put()))) {
        d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), rad.get());
    }
    ComPtr<ID2D1SolidColorBrush> rimB, hiB;
    d2dContext_->CreateSolidColorBrush(D2D1::ColorF(0.88f, 1.0f, 1.0f, onDark ? 0.65f : 0.82f), rimB.put());
    d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.92f), hiB.put());
    if (rimB) {
        d2dContext_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), radius, radius), rimB.get(),
                                 radius >= 5.0f ? 1.1f : 0.7f);
    }
    if (hiB) {
        const float dotR = std::max(0.7f, radius * 0.22f);
        d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - radius * 0.30f, cy - radius * 0.30f),
                                               dotR, dotR * 0.78f), hiB.get());
    }
}

void GlassRenderer::drawLiquidCrystalSphere(const GlassViewModel& vm, const GlassLayout& layout,
                                            const GlassPalette& p, bool hasCarvedDigits, ID2D1Brush* textPrimaryB) {
    const float cx = layout.dialCenterX;
    const float cy = layout.dialCenterY;
    const float R = layout.dialOuterRadius;
    const float r = layout.dialInnerRadius;
    const bool isLocked = (vm.phase == Phase::locked);
    const float q = isLocked ? std::clamp(vm.remainingRatio, 0.0f, 1.0f) : 1.0f;

    if (shaderBacked_) {
        // HLSL already rendered the concentric dial housing, concave cradle, spherical lens refraction,
        // living turbulent underwater wave perturbation, caustics & thick blown-crystal glass walls!
        // Draw crisp rising specular micro-bubbles + giant front-surface carved countdown numerals cleanly on top.
        if (!p.highContrast && !layout.micro && q > 0.02f && q < 0.998f && r >= 54.0f) {
            const float z = sphericalCapHeightFraction(q);
            const float y0 = cy + r - 2.0f * r * z;
            const float scale = r / 164.0f;
            struct MicroBubble { float nx, phase, speed, rad; };
            static constexpr MicroBubble kMicro[5] = {
                {-0.64f, 0.12f, 4.2f, 2.7f},
                {-0.46f, 0.58f, 5.4f, 1.8f},
                { 0.50f, 0.34f, 3.8f, 2.4f},
                { 0.67f, 0.79f, 4.9f, 1.6f},
                {-0.22f, 0.84f, 3.2f, 1.5f}
            };
            const float liqHeight = std::max(1.0f, (cy + r) - y0);
            for (const auto& mb : kMicro) {
                const float bx = cx + mb.nx * r;
                const float travel = vm.reducedMotion ? (mb.phase * liqHeight)
                    : std::fmod(mb.phase * liqHeight + vm.pulsePhase * mb.speed, liqHeight + 12.0f);
                const float by = (cy + r - 6.0f) - travel;
                const float br = std::max(1.0f, mb.rad * scale);
                const float distToSurf = by - (y0 + 6.0f * scale);
                const float distFromC = std::hypot(bx - cx, by - cy);
                if (distToSurf <= br * 0.5f || distFromC + br >= r - 4.0f) continue;
                const float fade = std::clamp(distToSurf / (br * 2.5f), 0.0f, 1.0f);
                if (fade > 0.05f) {
                    ComPtr<ID2D1SolidColorBrush> bb, bh;
                    if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(D2D1::ColorF(0.88f, 1.0f, 1.0f, 0.44f * fade), bb.put()))) {
                        d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(bx, by), br, br), bb.get());
                    }
                    if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.92f * fade), bh.put()))) {
                        d2dContext_->FillEllipse(D2D1::Ellipse(
                            D2D1::Point2F(bx - br * 0.28f, by - br * 0.28f),
                            std::max(0.55f, br * 0.34f), std::max(0.55f, br * 0.34f)), bh.get());
                    }
                }
            }
        }

        drawLiquidSphereForeground(vm, layout, p, hasCarvedDigits, textPrimaryB);
        return;
    }

    ComPtr<ID2D1EllipseGeometry> outerCircleGeo, innerCircleGeo;
    d2dFactory_->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(cx, cy), R, R), outerCircleGeo.put());
    d2dFactory_->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), innerCircleGeo.put());

    // 0. Concentric Raised Pillowed Crystal Housing Ring + Deeply Debossed Concave Circular Cradle (Ref 3 dial motif!)
    if (!p.highContrast && !layout.micro && R >= 76.0f && outerCircleGeo) {
        const float ringOutR = R + (layout.compact ? 11.0f : 16.0f);
        const float cradleR  = R + (layout.compact ? 2.5f : 3.5f);
        ComPtr<ID2D1EllipseGeometry> housingOutGeo, cradleGeo;
        d2dFactory_->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(cx, cy), ringOutR, ringOutR), housingOutGeo.put());
        d2dFactory_->CreateEllipseGeometry(D2D1::Ellipse(D2D1::Point2F(cx, cy), cradleR, cradleR), cradleGeo.put());

        if (housingOutGeo && cradleGeo) {
            // Soft outer elevation shadow cast by the concentric raised crystal dial ring
            for (int s = 5; s >= 1; --s) {
                ComPtr<ID2D1EllipseGeometry> shGeo;
                ComPtr<ID2D1PathGeometry> band;
                ComPtr<ID2D1GeometrySink> sink;
                ColorRgba sc = p.slabShadow;
                sc.a *= (0.30f / static_cast<float>(s + 1));
                ComPtr<ID2D1SolidColorBrush> sb;
                if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(sc), sb.put()))
                    && SUCCEEDED(d2dFactory_->CreateEllipseGeometry(
                        D2D1::Ellipse(D2D1::Point2F(cx + 1.5f + s * 1.4f, cy + 3.0f + s * 1.9f),
                                      ringOutR + s * 1.1f, ringOutR + s * 1.1f), shGeo.put()))
                    && SUCCEEDED(d2dFactory_->CreatePathGeometry(band.put()))
                    && SUCCEEDED(band->Open(sink.put()))
                    && SUCCEEDED(shGeo->CombineWithGeometry(housingOutGeo.get(), D2D1_COMBINE_MODE_EXCLUDE, nullptr, sink.get()))
                    && SUCCEEDED(sink->Close())) {
                    d2dContext_->FillGeometry(band.get(), sb.get());
                }
            }

            // Raised pillowed concentric crystal ring (housingOutGeo EXCLUDE cradleGeo) — Ref 3 thick glass dial!
            ComPtr<ID2D1PathGeometry> ringGeo;
            ComPtr<ID2D1GeometrySink> rSink;
            if (SUCCEEDED(d2dFactory_->CreatePathGeometry(ringGeo.put()))
                && SUCCEEDED(ringGeo->Open(rSink.put()))
                && SUCCEEDED(housingOutGeo->CombineWithGeometry(cradleGeo.get(), D2D1_COMBINE_MODE_EXCLUDE, nullptr, rSink.get()))
                && SUCCEEDED(rSink->Close())) {
                D2D1_GRADIENT_STOP rgStops[3] = {
                    {0.00f, D2D1::ColorF(1.00f, 1.00f, 1.00f, p.isDark ? 0.28f : 0.52f)},
                    {0.50f, D2D1::ColorF(0.76f, 0.94f, 1.00f, p.isDark ? 0.11f : 0.22f)},
                    {1.00f, D2D1::ColorF(0.62f, 0.94f, 1.00f, p.isDark ? 0.24f : 0.42f)}
                };
                ComPtr<ID2D1GradientStopCollection> rgCol;
                ComPtr<ID2D1LinearGradientBrush> rgGrad;
                if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(rgStops, 3, rgCol.put()))
                    && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx - ringOutR, cy - ringOutR),
                                                            D2D1::Point2F(cx + ringOutR, cy + ringOutR)),
                        rgCol.get(), rgGrad.put()))) {
                    d2dContext_->FillGeometry(ringGeo.get(), rgGrad.get());
                }
                // Soft pillowed inner bevel along the housing ring itself (Ref 3!)
                ComPtr<ID2D1Layer> ringLayer;
                if (SUCCEEDED(d2dContext_->CreateLayer(ringLayer.put()))) {
                    d2dContext_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), ringGeo.get()), ringLayer.get());
                    ComPtr<ID2D1SolidColorBrush> pillowB;
                    if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(
                            D2D1::ColorF(1.0f, 1.0f, 1.0f, p.isDark ? 0.16f : 0.34f), pillowB.put()))) {
                        d2dContext_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), ringOutR, ringOutR), pillowB.get(), 8.0f);
                    }
                    d2dContext_->PopLayer();
                }
                // Dark TIR outer ring contour + crisp bright pillowed rim
                ComPtr<ID2D1SolidColorBrush> tirB;
                if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(
                        toD2D(p.isDark ? ColorRgba::fromHex(0x020A16, 0.60f) : ColorRgba::fromHex(0x0B2D4E, 0.28f)),
                        tirB.put()))) {
                    d2dContext_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), ringOutR - 0.5f, ringOutR - 0.5f), tirB.get(), 1.6f);
                }
                D2D1_GRADIENT_STOP orStops[3] = {
                    {0.0f, toD2D(p.litEdge)},
                    {0.5f, D2D1::ColorF(0.75f, 0.95f, 1.0f, p.isDark ? 0.24f : 0.38f)},
                    {1.0f, D2D1::ColorF(0.72f, 0.96f, 1.0f, p.isDark ? 0.58f : 0.84f)}
                };
                ComPtr<ID2D1GradientStopCollection> orCol;
                ComPtr<ID2D1LinearGradientBrush> orGrad;
                if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(orStops, 3, orCol.put()))
                    && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx - ringOutR, cy - ringOutR),
                                                            D2D1::Point2F(cx + ringOutR, cy + ringOutR)),
                        orCol.get(), orGrad.put()))) {
                    d2dContext_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), ringOutR, ringOutR), orGrad.get(), 1.45f);
                }
            }

            // Deeply debossed concave circular cradle wall (top-left inner shadow + bottom-right bright ridge!)
            D2D1_GRADIENT_STOP crStops[3] = {
                {0.00f, toD2D(p.carvedShadow)},
                {0.48f, D2D1::ColorF(0.50f, 0.72f, 0.92f, 0.08f)},
                {1.00f, toD2D(p.carvedLip)}
            };
            ComPtr<ID2D1GradientStopCollection> crCol;
            ComPtr<ID2D1LinearGradientBrush> crGrad;
            if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(crStops, 3, crCol.put()))
                && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx - cradleR, cy - cradleR),
                                                        D2D1::Point2F(cx + cradleR, cy + cradleR)),
                    crCol.get(), crGrad.put()))) {
                d2dContext_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), cradleR, cradleR), crGrad.get(), 2.6f);
            }
        }
    }

    // 1. Strong Offset Contact Shadow + Luminous Focused Colored Caustic Light Pool strictly OUTSIDE sphere (Refs 1 & 2!)
    if (!p.highContrast && outerCircleGeo) {
        for (int s = 5; s >= 1; --s) {
            ComPtr<ID2D1EllipseGeometry> shGeo;
            ComPtr<ID2D1PathGeometry> band;
            ComPtr<ID2D1GeometrySink> sink;
            ColorRgba sc = p.slabShadow;
            sc.a *= (0.34f / static_cast<float>(s + 1));
            ComPtr<ID2D1SolidColorBrush> sb;
            if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(sc), sb.put()))
                && SUCCEEDED(d2dFactory_->CreateEllipseGeometry(
                    D2D1::Ellipse(D2D1::Point2F(cx + 0.03f * R + s * 1.4f, cy + 3.5f + static_cast<float>(s) * 2.4f),
                                  R + static_cast<float>(s) * 1.5f, R + static_cast<float>(s) * 1.5f), shGeo.put()))
                && SUCCEEDED(d2dFactory_->CreatePathGeometry(band.put()))
                && SUCCEEDED(band->Open(sink.put()))
                && SUCCEEDED(shGeo->CombineWithGeometry(outerCircleGeo.get(), D2D1_COMBINE_MODE_EXCLUDE, nullptr, sink.get()))
                && SUCCEEDED(sink->Close())) {
                d2dContext_->FillGeometry(band.get(), sb.get());
            }
        }

        // Focused colored aqua/amber caustic light transmitted THROUGH the liquid crystal sphere (Ref 1 & Ref 2!)
        const ColorRgba cCol = ColorRgba::lerp(p.sphereCaustic,
                                               ColorRgba{1.0f, 0.72f, 0.40f, p.sphereCaustic.a}, vm.urgencyMix);
        D2D1_GRADIENT_STOP caStops[3] = {
            {0.00f, D2D1::ColorF(1.00f, 1.00f, 1.00f, p.isDark ? 0.24f : 0.36f)},
            {0.42f, D2D1::ColorF(cCol.r, cCol.g, cCol.b, p.isDark ? 0.32f : 0.34f)},
            {1.00f, D2D1::ColorF(cCol.r, cCol.g, cCol.b, 0.00f)}
        };
        ComPtr<ID2D1GradientStopCollection> caCol;
        ComPtr<ID2D1RadialGradientBrush> caGrad;
        const float caCx = cx + 0.14f * R;
        const float caCy = cy + R + 7.0f;
        const float caRx = 0.56f * R;
        const float caRy = std::max(5.0f, 0.10f * R);
        if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(caStops, 3, caCol.put()))
            && SUCCEEDED(d2dContext_->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties(D2D1::Point2F(caCx, caCy), D2D1::Point2F(0, 0), caRx, caRy),
                caCol.get(), caGrad.put()))) {
            d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(caCx, caCy), caRx, caRy), caGrad.get());
        }
    }

    // 2. Ultra-clear sphere cavity (desktop visibly shines right through empty upper hemisphere!)
    ComPtr<ID2D1SolidColorBrush> cavityB;
    if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(p.sphereCavity), cavityB.put()))) {
        d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), R, R), cavityB.get());
    }

    // 3. Living Translucent Liquid Volume Fill (physically exact spherical-cap volume!)
    const ColorRgba liqTop = ColorRgba::lerp(p.liquidTop, p.liquidUrgentTop, vm.urgencyMix);
    const ColorRgba liqMid = ColorRgba::lerp(p.liquidMid, ColorRgba::lerp(p.liquidUrgentTop, p.liquidUrgentBottom, 0.5f), vm.urgencyMix);
    const ColorRgba liqBot = ColorRgba::lerp(p.liquidBottom, p.liquidUrgentBottom, vm.urgencyMix);
    const ColorRgba liqBack = ColorRgba::lerp(p.liquidSurfaceBack,
                                              ColorRgba{p.liquidUrgentTop.r, p.liquidUrgentTop.g, p.liquidUrgentTop.b,
                                                        p.liquidSurfaceBack.a}, vm.urgencyMix);

    if (q > 0.001f && innerCircleGeo) {
        ComPtr<ID2D1Layer> innerLayer;
        if (SUCCEEDED(d2dContext_->CreateLayer(innerLayer.put()))) {
            d2dContext_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), innerCircleGeo.get()), innerLayer.get());

            D2D1_GRADIENT_STOP lStops[3] = {
                {0.0f, toD2D(liqTop)},
                {0.48f, toD2D(liqMid)},
                {1.0f, toD2D(liqBot)}
            };
            ComPtr<ID2D1GradientStopCollection> lCol;
            ComPtr<ID2D1LinearGradientBrush> lGrad;
            const bool gradOk = SUCCEEDED(d2dContext_->CreateGradientStopCollection(lStops, 3, lCol.put()))
                && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx, cy - r), D2D1::Point2F(cx, cy + r)),
                    lCol.get(), lGrad.put()));

            if (q >= 0.999f) {
                // Full sphere (Preparing / 100% full): fill inner circle cleanly with zero top seam!
                if (gradOk) {
                    d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), lGrad.get());
                }
            } else {
                const float z = sphericalCapHeightFraction(q);
                const float y0 = cy + r - 2.0f * r * z;
                const float b = 2.0f * r * std::sqrt(std::max(0.0f, z * (1.0f - z)));
                const float poleDist = std::min(y0 - (cy - r), (cy + r) - y0);
                const float scale = r / 164.0f;
                const bool still = vm.reducedMotion || !isLocked || p.highContrast;
                const float A = still ? 0.0f : std::min(4.2f * scale, poleDist * 0.16f);
                const float d = p.highContrast ? 0.0f : std::min(7.0f * scale, poleDist * 0.22f);
                const float omegaT = vm.pulsePhase * (2.0f * kPi / 6.0f);

                constexpr int kSamples = 48;
                D2D1_POINT_2F frontPts[kSamples + 1];
                D2D1_POINT_2F backPts[kSamples + 1];
                for (int i = 0; i <= kSamples; ++i) {
                    const float u = -1.0f + 2.0f * (static_cast<float>(i) / static_cast<float>(kSamples));
                    const float x = cx + b * u;
                    const float e = std::max(0.0f, 1.0f - u * u);
                    const float waveF = A * std::sin(3.4f * u + omegaT) + 0.35f * A * std::cos(6.2f * u - 1.3f * omegaT);
                    const float waveB = 0.65f * A * std::sin(2.8f * u - omegaT * 0.9f);
                    const float yf = y0 + e * (0.45f * d + waveF);
                    const float yb = y0 - e * (0.55f * d - waveB);
                    frontPts[i] = D2D1::Point2F(x, yf);
                    backPts[i] = D2D1::Point2F(x, yb);
                }

                // Build front liquid path extending to FULL inner-circle bounding box [cx-r-4 .. cx+r+4]
                // so liquid NEVER leaves side gaps when more than half full!
                ComPtr<ID2D1PathGeometry> frontGeo, surfGeo, crestGeo;
                ComPtr<ID2D1GeometrySink> fSink, sSink, cSink;
                if (SUCCEEDED(d2dFactory_->CreatePathGeometry(frontGeo.put())) && SUCCEEDED(frontGeo->Open(fSink.put()))) {
                    fSink->BeginFigure(D2D1::Point2F(cx - r - 4.0f, frontPts[0].y), D2D1_FIGURE_BEGIN_FILLED);
                    fSink->AddLine(frontPts[0]);
                    for (int i = 1; i <= kSamples; ++i) fSink->AddLine(frontPts[i]);
                    fSink->AddLine(D2D1::Point2F(cx + r + 4.0f, frontPts[kSamples].y));
                    fSink->AddLine(D2D1::Point2F(cx + r + 4.0f, cy + r + 4.0f));
                    fSink->AddLine(D2D1::Point2F(cx - r - 4.0f, cy + r + 4.0f));
                    fSink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    fSink->Close();
                }

                // Back-to-front translucent 3D liquid surface oval
                if (!p.highContrast && d > 0.4f
                    && SUCCEEDED(d2dFactory_->CreatePathGeometry(surfGeo.put())) && SUCCEEDED(surfGeo->Open(sSink.put()))) {
                    sSink->BeginFigure(backPts[0], D2D1_FIGURE_BEGIN_FILLED);
                    for (int i = 1; i <= kSamples; ++i) sSink->AddLine(backPts[i]);
                    for (int i = kSamples; i >= 0; --i) sSink->AddLine(frontPts[i]);
                    sSink->EndFigure(D2D1_FIGURE_END_CLOSED);
                    sSink->Close();
                    ComPtr<ID2D1SolidColorBrush> surfB;
                    if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(liqBack), surfB.put()))) {
                        d2dContext_->FillGeometry(surfGeo.get(), surfB.get());
                    }
                }

                // Single-pass translucent liquid body fill
                if (frontGeo && gradOk) {
                    d2dContext_->FillGeometry(frontGeo.get(), lGrad.get());
                }

                // 4. Internal rising micro-bubbles doubly clipped to (innerCircle ∩ frontLiquidPath), avoiding center digits!
                if (!p.highContrast && !layout.micro && frontGeo && r >= 54.0f) {
                    ComPtr<ID2D1Layer> liqClipLayer;
                    if (SUCCEEDED(d2dContext_->CreateLayer(liqClipLayer.put()))) {
                        d2dContext_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), frontGeo.get()), liqClipLayer.get());
                        struct MicroBubble { float nx, phase, speed, rad; };
                        static constexpr MicroBubble kMicro[4] = {
                            {-0.64f, 0.12f, 4.2f, 2.5f},
                            {-0.46f, 0.58f, 5.4f, 1.6f},
                            { 0.50f, 0.34f, 3.8f, 2.2f},
                            { 0.67f, 0.79f, 4.9f, 1.4f}
                        };
                        const float liqHeight = std::max(1.0f, (cy + r) - y0);
                        for (const auto& mb : kMicro) {
                            const float bx = cx + mb.nx * r;
                            const float travel = vm.reducedMotion ? (mb.phase * liqHeight)
                                : std::fmod(mb.phase * liqHeight + vm.pulsePhase * mb.speed, liqHeight + 12.0f);
                            const float by = (cy + r - 4.0f) - travel;
                            const float br = std::max(1.0f, mb.rad * scale);
                            const float distToSurf = by - y0;
                            if (distToSurf <= br * 0.5f) continue;
                            const float fade = std::clamp(distToSurf / (br * 2.5f), 0.0f, 1.0f);
                            if (fade > 0.05f) {
                                ComPtr<ID2D1SolidColorBrush> bb;
                                if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(
                                        D2D1::ColorF(0.90f, 1.0f, 1.0f, 0.45f * fade), bb.put()))) {
                                    d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(bx, by), br, br), bb.get());
                                }
                                ComPtr<ID2D1SolidColorBrush> bh;
                                if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(
                                        D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.85f * fade), bh.put()))) {
                                    d2dContext_->FillEllipse(D2D1::Ellipse(
                                        D2D1::Point2F(bx - br * 0.28f, by - br * 0.28f),
                                        std::max(0.5f, br * 0.32f), std::max(0.5f, br * 0.32f)), bh.get());
                                }
                            }
                        }
                        d2dContext_->PopLayer();
                    }
                }

                // Crisp 1.1 DIP meniscus surface-tension specular highlight along front wave (tapered at edges!)
                if (SUCCEEDED(d2dFactory_->CreatePathGeometry(crestGeo.put())) && SUCCEEDED(crestGeo->Open(cSink.put()))) {
                    cSink->BeginFigure(frontPts[0], D2D1_FIGURE_BEGIN_HOLLOW);
                    for (int i = 1; i <= kSamples; ++i) cSink->AddLine(frontPts[i]);
                    cSink->EndFigure(D2D1_FIGURE_END_OPEN);
                    cSink->Close();

                    const ColorRgba mh = p.meniscusHighlight;
                    D2D1_GRADIENT_STOP mStops[4] = {
                        {0.00f, D2D1::ColorF(mh.r, mh.g, mh.b, 0.0f)},
                        {0.14f, toD2D(mh)},
                        {0.86f, toD2D(mh)},
                        {1.00f, D2D1::ColorF(mh.r, mh.g, mh.b, 0.0f)}
                    };
                    ComPtr<ID2D1GradientStopCollection> mCol;
                    ComPtr<ID2D1LinearGradientBrush> mGrad;
                    if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(mStops, 4, mCol.put()))
                        && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                            D2D1::LinearGradientBrushProperties(frontPts[0], frontPts[kSamples]),
                            mCol.get(), mGrad.put()))) {
                        d2dContext_->DrawGeometry(crestGeo.get(), mGrad.get(), p.highContrast ? 2.0f : 1.15f);
                    }
                }
            }

            // Internal luminous caustic bounce inside lower crystal glass bowl when liquid is present
            if (!p.highContrast && q > 0.03f) {
                const ColorRgba bcCol = ColorRgba::lerp(ColorRgba::fromHex(0x62F6FF, 1.0f),
                                                        ColorRgba::fromHex(0xFFD080, 1.0f), vm.urgencyMix);
                D2D1_GRADIENT_STOP bcStops[2] = {
                    {0.0f, D2D1::ColorF(bcCol.r, bcCol.g, bcCol.b, p.isDark ? 0.24f : 0.26f)},
                    {1.0f, D2D1::ColorF(bcCol.r, bcCol.g, bcCol.b, 0.00f)}
                };
                ComPtr<ID2D1GradientStopCollection> bcColG;
                ComPtr<ID2D1RadialGradientBrush> bcGrad;
                if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(bcStops, 2, bcColG.put()))
                    && SUCCEEDED(d2dContext_->CreateRadialGradientBrush(
                        D2D1::RadialGradientBrushProperties(
                            D2D1::Point2F(cx + 0.08f * r, cy + 0.88f * r),
                            D2D1::Point2F(0, 0), 0.56f * r, 0.24f * r),
                        bcColG.get(), bcGrad.put()))) {
                    d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + 0.08f * r, cy + 0.88f * r),
                                                           0.56f * r, 0.24f * r), bcGrad.get());
                }
            }

            d2dContext_->PopLayer();
        }
    }

    // 5. Ref 2 & Ref 3 Thick Blown-Crystal Wall Cross-Section + TIR Rim + Prismatic Dispersion + Studio Specular!
    if (!p.highContrast) {
        // 5a. Broad luminous pillowed Fresnel glass wall (0.72 -> 1.00 thick blown glass depth!)
        const ColorRgba fe = p.sphereFresnelEdge;
        D2D1_GRADIENT_STOP frStops[5] = {
            {0.68f, D2D1::ColorF(fe.r, fe.g, fe.b, 0.00f)},
            {0.84f, D2D1::ColorF(fe.r, fe.g, fe.b, p.isDark ? 0.07f : 0.12f)},
            {0.93f, D2D1::ColorF(fe.r, fe.g, fe.b, p.isDark ? 0.24f : 0.36f)},
            {0.97f, D2D1::ColorF(fe.r, fe.g, fe.b, p.isDark ? 0.44f : 0.62f)},
            {1.00f, D2D1::ColorF(fe.r, fe.g, fe.b, p.isDark ? 0.56f : 0.78f)}
        };
        ComPtr<ID2D1GradientStopCollection> frCol;
        ComPtr<ID2D1RadialGradientBrush> frGrad;
        if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(frStops, 5, frCol.put()))
            && SUCCEEDED(d2dContext_->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(0, 0), R, R),
                frCol.get(), frGrad.put()))) {
            d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), R, R), frGrad.get());
        }

        // Tapered optical wall arcs helper
        const auto drawTaperedArc = [&](float arcR, float a0, float a1, const ColorRgba& col, float strokeW) {
            ComPtr<ID2D1PathGeometry> arc;
            ComPtr<ID2D1GeometrySink> sink;
            ComPtr<ID2D1StrokeStyle> roundCap;
            D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
                D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND);
            d2dFactory_->CreateStrokeStyle(&sp, nullptr, 0, roundCap.put());
            const D2D1_POINT_2F p0{cx + arcR * std::cos(a0), cy + arcR * std::sin(a0)};
            const D2D1_POINT_2F p1{cx + arcR * std::cos(a1), cy + arcR * std::sin(a1)};
            if (SUCCEEDED(d2dFactory_->CreatePathGeometry(arc.put())) && SUCCEEDED(arc->Open(sink.put()))) {
                sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddArc(D2D1::ArcSegment(p1, D2D1::SizeF(arcR, arcR), 0.0f,
                                              D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                D2D1_GRADIENT_STOP gStops[3] = {
                    {0.0f, D2D1::ColorF(col.r, col.g, col.b, 0.0f)},
                    {0.5f, toD2D(col)},
                    {1.0f, D2D1::ColorF(col.r, col.g, col.b, 0.0f)}
                };
                ComPtr<ID2D1GradientStopCollection> gCol;
                ComPtr<ID2D1LinearGradientBrush> gGrad;
                if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(gStops, 3, gCol.put()))
                    && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(p0, p1), gCol.get(), gGrad.put()))) {
                    d2dContext_->DrawGeometry(arc.get(), gGrad.get(), strokeW, roundCap.get());
                }
            }
        };

        // 5b. Thick double-wall blown-glass cross-section (inset 7 DIP inner glass refraction wall!)
        if (!layout.micro && R >= 60.0f) {
            const float innerWallR = std::max(4.0f, R - 7.5f);
            drawTaperedArc(innerWallR, -kPi * 0.94f, -kPi * 0.36f,
                           ColorRgba{1.0f, 1.0f, 1.0f, p.isDark ? 0.50f : 0.78f}, 3.2f);
            const ColorRgba pipeCol = ColorRgba::lerp(ColorRgba{0.46f, 0.96f, 1.0f, p.isDark ? 0.68f : 0.76f},
                                                      ColorRgba{1.0f, 0.84f, 0.48f, 0.74f}, vm.urgencyMix);
            drawTaperedArc(innerWallR, kPi * 0.06f, kPi * 0.54f, pipeCol, 3.8f);

            // Delicate prismatic rainbow dispersion hugging outer curved glass grazing wall (Ref 1!)
            drawTaperedArc(R - 3.2f,  kPi * 0.12f,  kPi * 0.42f, ColorRgba{0.78f, 0.56f, 1.00f, 0.36f}, 4.5f);
            drawTaperedArc(R - 3.2f, -kPi * 0.88f, -kPi * 0.56f, ColorRgba{0.40f, 0.96f, 1.00f, 0.30f}, 4.2f);
        }

        // 5c. Bold Curved Studio Softbox Specular Reflection + Crisp Crystal Glints (Ref 2!)
        if (!layout.micro) {
            const float hx = cx - 0.34f * R;
            const float hy = cy - 0.50f * R;
            const float hrx = 0.27f * R;
            const float hry = 0.115f * R;
            d2dContext_->SetTransform(D2D1::Matrix3x2F::Rotation(-34.0f, D2D1::Point2F(hx, hy)));
            D2D1_GRADIENT_STOP hStops[3] = {
                {0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, p.isDark ? 0.58f : 0.82f)},
                {0.48f, D2D1::ColorF(0.92f, 0.99f, 1.0f, p.isDark ? 0.22f : 0.38f)},
                {1.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.00f)}
            };
            ComPtr<ID2D1GradientStopCollection> hCol;
            ComPtr<ID2D1RadialGradientBrush> hGrad;
            if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(hStops, 3, hCol.put()))
                && SUCCEEDED(d2dContext_->CreateRadialGradientBrush(
                    D2D1::RadialGradientBrushProperties(D2D1::Point2F(hx, hy), D2D1::Point2F(0, 0), hrx, hry),
                    hCol.get(), hGrad.put()))) {
                d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(hx, hy), hrx, hry), hGrad.get());
            }
            d2dContext_->SetTransform(D2D1::Matrix3x2F::Identity());

            // Crisp curved top-left tubular glass highlight arc + secondary crystal sparkle
            drawTaperedArc(R - 4.2f, -kPi * 0.84f, -kPi * 0.56f, ColorRgba{1.0f, 1.0f, 1.0f, 0.92f}, 3.0f);
            ComPtr<ID2D1SolidColorBrush> glintB;
            if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, p.isDark ? 0.78f : 0.94f), glintB.put()))) {
                d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx - 0.50f * R, cy - 0.58f * R),
                                                       std::max(2.4f, 0.030f * R), std::max(1.6f, 0.020f * R)), glintB.get());
            }
        }

        // 5d. Ref 2 Crisp Dark TIR Outer Refraction Contour + Intense Bright Specular Outer Rim!
        ComPtr<ID2D1SolidColorBrush> tirB;
        const ColorRgba tirCol = p.isDark ? ColorRgba::fromHex(0x010712, 0.78f)
                                          : ColorRgba::fromHex(0x0A2644, 0.44f);
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(tirCol), tirB.put()))) {
            d2dContext_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), R - 0.8f, R - 0.8f), tirB.get(), 2.4f);
        }

        D2D1_GRADIENT_STOP oStops[4] = {
            {0.00f, toD2D(p.litEdge)},
            {0.35f, D2D1::ColorF(0.76f, 0.95f, 1.0f, p.isDark ? 0.34f : 0.48f)},
            {0.70f, D2D1::ColorF(0.54f, 0.92f, 1.0f, p.isDark ? 0.44f : 0.58f)},
            {1.00f, D2D1::ColorF(0.90f, 0.99f, 1.0f, p.isDark ? 0.84f : 0.96f)}
        };
        ComPtr<ID2D1GradientStopCollection> oCol;
        ComPtr<ID2D1LinearGradientBrush> oGrad;
        if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(oStops, 4, oCol.put()))
            && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(cx - R, cy - R), D2D1::Point2F(cx + R, cy + R)),
                oCol.get(), oGrad.put()))) {
            d2dContext_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), R, R), oGrad.get(), 1.65f);
        }
    } else {
        ComPtr<ID2D1SolidColorBrush> hc;
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(p.litEdge), hc.put()))) {
            d2dContext_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), R, R), hc.get(), 2.0f);
        }
    }

    // 6. Front-Surface Giant (~116 DIP) Translucent Crystal Countdown Numerals
    drawLiquidSphereForeground(vm, layout, p, hasCarvedDigits, textPrimaryB);
}

void GlassRenderer::drawLiquidSphereForeground(const GlassViewModel& vm, const GlassLayout& layout,
                                               const GlassPalette& p, bool hasCarvedDigits,
                                               ID2D1Brush* textPrimaryB) {
    if (!d2dContext_) return;
    if (vm.phase == Phase::locked) {
        if (hasCarvedDigits && carvedDigitBmp_) {
            const float m = carvedDigitMargin_;
            DipRect dest{
                layout.countdownTextRect.left - m,
                layout.countdownTextRect.top - m,
                layout.countdownTextRect.right + m,
                layout.countdownTextRect.bottom + m
            };
            d2dContext_->DrawBitmap(carvedDigitBmp_.get(), toD2D(dest), 1.0f, D2D1_INTERPOLATION_MODE_LINEAR);
        } else if (fmtCountdown_ && textPrimaryB && dwriteFactory_) {
            wchar_t digits[32]{};
            swprintf_s(digits, L"%d:%02d", vm.seconds / 60, vm.seconds % 60);
            ComPtr<IDWriteTextLayout> numLayout;
            const UINT32 len = static_cast<UINT32>(wcslen(digits));
            if (SUCCEEDED(dwriteFactory_->CreateTextLayout(digits, len, fmtCountdown_.get(),
                                                           layout.countdownTextRect.width(),
                                                           layout.countdownTextRect.height(),
                                                           numLayout.put())) && numLayout) {
                if (tabularTypography_) {
                    numLayout->SetTypography(tabularTypography_.get(), DWRITE_TEXT_RANGE{0, len});
                }
                if (p.highContrast) {
                    // Size solid COLOR_WINDOW pill directly from measured ink bounds of numLayout so contrast stays
                    // system-maximum (COLOR_WINDOWTEXT on COLOR_WINDOW) as COLOR_HIGHLIGHT liquid crosses it.
                    const float drawX = layout.countdownTextRect.left + countdownInkOffsetX_;
                    const float drawY = layout.countdownTextRect.top + countdownInkOffsetY_;
                    const float boxW = layout.countdownTextRect.width();
                    const float boxH = layout.countdownTextRect.height();
                    DWRITE_OVERHANG_METRICS ov{};
                    DipRect badge = layout.countdownTextRect;
                    if (SUCCEEDED(numLayout->GetOverhangMetrics(&ov))) {
                        const float inkL = drawX - ov.left;
                        const float inkT = drawY - ov.top;
                        const float inkR = drawX + boxW + ov.right;
                        const float inkB = drawY + boxH + ov.bottom;
                        const float padX = layout.micro ? 4.0f : 12.0f;
                        const float padY = layout.micro ? 3.0f : 6.0f;
                        badge = DipRect{inkL - padX, inkT - padY, inkR + padX, inkB + padY};
                    }
                    ComPtr<ID2D1SolidColorBrush> bgB, borderB;
                    if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(p.textBackplate), bgB.put()))
                        && SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(p.litEdge), borderB.put()))) {
                        const auto rr = toRounded(badge, std::min(16.0f, badge.height() * 0.30f));
                        d2dContext_->FillRoundedRectangle(rr, bgB.get());
                        d2dContext_->DrawRoundedRectangle(rr, borderB.get(), 2.0f);
                    }
                }
                d2dContext_->DrawTextLayout(
                    D2D1::Point2F(layout.countdownTextRect.left + countdownInkOffsetX_,
                                  layout.countdownTextRect.top + countdownInkOffsetY_),
                    numLayout.get(), textPrimaryB);
            }
        }
    } else if (textPrimaryB && dwriteFactory_) {
        const wchar_t* prepText = L"Release Keys";
        const UINT32 prepLen = static_cast<UINT32>(wcslen(prepText));
        const wchar_t* family = preferredDisplayFontFamily(dwriteFactory_.get());
        const float boxW = std::max(12.0f, layout.countdownTextRect.width());
        const float boxH = std::max(12.0f, layout.countdownTextRect.height());
        const float padX = layout.micro ? 4.0f : 12.0f;
        const float padY = layout.micro ? 3.0f : 6.0f;
        const float maxInkW = std::max(8.0f, boxW - (p.highContrast ? padX * 2.0f : 0.0f));
        const float maxInkH = std::max(8.0f, boxH - (p.highContrast ? padY * 2.0f : 0.0f));

        float prepSize = layout.micro ? 11.5f : (layout.compact ? 22.0f : 32.0f);
        ComPtr<IDWriteTextFormat> prepFmt;
        ComPtr<IDWriteTextLayout> prepLayout;
        DWRITE_OVERHANG_METRICS ov{};
        bool hasOv = false;

        for (int attempt = 0; attempt < 5; ++attempt) {
            ComPtr<IDWriteTextFormat> candFmt;
            ComPtr<IDWriteTextLayout> candLayout;
            if (FAILED(dwriteFactory_->CreateTextFormat(family, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                                        DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                                        prepSize, L"en-us", candFmt.put())) || !candFmt) {
                break;
            }
            candFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            candFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            candFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
            if (FAILED(dwriteFactory_->CreateTextLayout(prepText, prepLen, candFmt.get(),
                                                        maxInkW, maxInkH, candLayout.put())) || !candLayout) {
                break;
            }
            DWRITE_TEXT_METRICS tm{};
            DWRITE_OVERHANG_METRICS candOv{};
            const bool gotMetrics = SUCCEEDED(candLayout->GetMetrics(&tm))
                && SUCCEEDED(candLayout->GetOverhangMetrics(&candOv));
            prepFmt = std::move(candFmt);
            prepLayout = std::move(candLayout);
            if (gotMetrics) {
                ov = candOv;
                hasOv = true;
                const float inkW = std::max(1.0f, maxInkW + candOv.left + candOv.right);
                const float inkH = std::max(1.0f, maxInkH + candOv.top + candOv.bottom);
                const float usedW = std::max(tm.width, inkW);
                const float usedH = std::max(tm.height, inkH);
                float scale = 1.0f;
                if (usedW > maxInkW) scale = std::min(scale, (maxInkW / usedW) * 0.96f);
                if (usedH > maxInkH) scale = std::min(scale, (maxInkH / usedH) * 0.96f);
                if (scale < 0.99f && prepSize > 7.5f) {
                    prepSize = std::max(7.5f, prepSize * scale);
                    continue;
                }
            }
            break;
        }

        if (prepLayout) {
            const float drawX = layout.countdownTextRect.centerX() - maxInkW * 0.5f;
            const float drawY = layout.countdownTextRect.centerY() - maxInkH * 0.5f;
            if (p.highContrast) {
                DipRect badge = layout.countdownTextRect;
                if (hasOv) {
                    const float inkL = drawX - ov.left;
                    const float inkT = drawY - ov.top;
                    const float inkR = drawX + maxInkW + ov.right;
                    const float inkB = drawY + maxInkH + ov.bottom;
                    badge = DipRect{inkL - padX, inkT - padY, inkR + padX, inkB + padY};
                }
                ComPtr<ID2D1SolidColorBrush> bgB, borderB;
                if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(p.textBackplate), bgB.put()))
                    && SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(p.litEdge), borderB.put()))) {
                    const auto rr = toRounded(badge, std::min(12.0f, badge.height() * 0.30f));
                    d2dContext_->FillRoundedRectangle(rr, bgB.get());
                    d2dContext_->DrawRoundedRectangle(rr, borderB.get(), 2.0f);
                }
                d2dContext_->DrawTextLayout(D2D1::Point2F(drawX, drawY), prepLayout.get(), textPrimaryB);
            } else if (prepFmt) {
                drawOpticalText(prepText, prepFmt.get(), layout.countdownTextRect, textPrimaryB, p);
            }
        }
    }
}

void GlassRenderer::drawFocusOutline(const DipRect& r, float radius, const GlassPalette& p) {
    if (r.empty() || !d2dContext_) return;
    DipRect out{r.left - 2.5f, r.top - 2.5f, r.right + 2.5f, r.bottom + 2.5f};
    ComPtr<ID2D1SolidColorBrush> b;
    if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(p.focusRing), b.put()))) {
        d2dContext_->DrawRoundedRectangle(toRounded(out, radius + 2.5f), b.get(), 2.0f);
    }
}

void GlassRenderer::drawKeyboardIcon(float cx, float cy, float size, const ColorRgba& color) {
    if (!d2dContext_) return;
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(d2dContext_->CreateSolidColorBrush(toD2D(color), brush.put()))) return;
    const float w = size;
    const float h = size * 0.68f;
    DipRect body{cx - w * 0.5f, cy - h * 0.5f, cx + w * 0.5f, cy + h * 0.5f};
    d2dContext_->DrawRoundedRectangle(toRounded(body, size * 0.16f), brush.get(), 1.6f);

    const float keyW = w * 0.11f;
    const float keyH = h * 0.16f;
    for (int row = 0; row < 2; ++row) {
        const float y = body.top + h * (0.24f + row * 0.25f);
        for (int col = 0; col < 4; ++col) {
            const float x = body.left + w * (0.14f + col * 0.20f);
            d2dContext_->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(x, y, x + keyW, y + keyH), 1.1f, 1.1f), brush.get());
        }
    }
    const float spaceY = body.top + h * 0.72f;
    d2dContext_->FillRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(body.left + w * 0.24f, spaceY, body.right - w * 0.24f, spaceY + keyH * 0.9f),
                          1.1f, 1.1f), brush.get());
}

void GlassRenderer::drawMouseIcon(float cx, float cy, float size, const ColorRgba& color) {
    if (!d2dContext_) return;
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(d2dContext_->CreateSolidColorBrush(toD2D(color), brush.put()))) return;
    const float w = size * 0.62f;
    const float h = size * 0.92f;
    DipRect body{cx - w * 0.5f, cy - h * 0.5f, cx + w * 0.5f, cy + h * 0.5f};
    d2dContext_->DrawRoundedRectangle(toRounded(body, w * 0.48f), brush.get(), 1.6f);
    d2dContext_->DrawLine(D2D1::Point2F(cx, body.top + h * 0.20f),
                          D2D1::Point2F(cx, body.top + h * 0.42f), brush.get(), 1.7f);
}

void GlassRenderer::drawGearIcon(float cx, float cy, float radius, const ColorRgba& color) {
    if (!d2dContext_ || radius <= 1.0f) return;
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(d2dContext_->CreateSolidColorBrush(toD2D(color), brush.put()))) return;
    const float innerR = radius * 0.36f;
    const float ringR = radius * 0.68f;
    d2dContext_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), innerR, innerR), brush.get(), 1.5f);
    d2dContext_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), ringR, ringR), brush.get(), 1.5f);
    for (int i = 0; i < 8; ++i) {
        const float a = static_cast<float>(i) * (kPi * 0.25f);
        const float x0 = cx + (ringR - 0.5f) * std::cos(a);
        const float y0 = cy + (ringR - 0.5f) * std::sin(a);
        const float x1 = cx + radius * std::cos(a);
        const float y1 = cy + radius * std::sin(a);
        d2dContext_->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1), brush.get(), 1.7f);
    }
}

void GlassRenderer::drawBackArrowIcon(float cx, float cy, float size, const ColorRgba& color) {
    if (!d2dContext_ || size <= 1.0f) return;
    ComPtr<ID2D1SolidColorBrush> brush;
    if (FAILED(d2dContext_->CreateSolidColorBrush(toD2D(color), brush.put()))) return;
    const float half = size * 0.44f;
    d2dContext_->DrawLine(D2D1::Point2F(cx - half, cy), D2D1::Point2F(cx + half, cy), brush.get(), 1.7f);
    d2dContext_->DrawLine(D2D1::Point2F(cx - half, cy), D2D1::Point2F(cx - half * 0.12f, cy - half * 0.72f), brush.get(), 1.7f);
    d2dContext_->DrawLine(D2D1::Point2F(cx - half, cy), D2D1::Point2F(cx - half * 0.12f, cy + half * 0.72f), brush.get(), 1.7f);
}

void GlassRenderer::drawMiniKeycapRow(float x, float y, float h, const std::vector<std::wstring>& keys,
                                      const GlassPalette& p, bool rightAlign, bool glowing) {
    if (!d2dContext_ || !fmtKeycap_ || keys.empty()) return;
    std::vector<float> widths(keys.size(), 0.0f);
    float totalW = 0.0f;
    const float gap = 6.0f;
    for (std::size_t i = 0; i < keys.size(); ++i) {
        const float w = std::max(26.0f, static_cast<float>(keys[i].size()) * 6.8f + 15.0f);
        widths[i] = w;
        totalW += w + (i > 0 ? gap : 0.0f);
    }
    float curX = rightAlign ? (x - totalW) : x;
    ComPtr<ID2D1SolidColorBrush> txtB;
    d2dContext_->CreateSolidColorBrush(toD2D(p.textPrimary), txtB.put());

    for (std::size_t i = 0; i < keys.size(); ++i) {
        const float w = widths[i];
        DipRect kr{curX, y, curX + w, y + h};
        drawThickGlassPanel(kr, 7.5f, 5.0f, false, false, glowing, p);
        drawOpticalText(keys[i].c_str(), fmtKeycap_.get(), kr, txtB.get(), p);
        curX += w + gap;
    }
}

bool GlassRenderer::render(const GlassViewModel& vm, const GlassLayout& layout) {
    if (!hwnd_) return false;
    applyWindowBackdrop(vm.isActive, vm.isDark, vm.transparencyEnabled, vm.highContrast);

    if (!useGdiFallback_) {
        if (renderGpuFrame(vm, layout)) return true;
        if (!forceGdiAfterLoss_ && createGpuPipeline()) {
            ++gpuRecoveryCount_;
            applyWindowBackdrop(vm.isActive, vm.isDark, vm.transparencyEnabled, vm.highContrast);
            if (renderGpuFrame(vm, layout)) return true;
        }
        enterGdiFallback();
    }

    HDC dc = GetDC(hwnd_);
    if (!dc) return false;
    const bool ok = paintFallbackGdi(dc, vm, layout);
    ReleaseDC(hwnd_, dc);
    return ok;
}

bool GlassRenderer::renderGpuFrame(const GlassViewModel& vm, const GlassLayout& layout) {
    if (!d2dContext_ || !swapChain_ || !d2dTarget_) return false;
    if (!useWinRtComp_) {
        if (!dcompDevice_) return false;
        BOOL valid = FALSE;
        if (FAILED(dcompDevice_->CheckDeviceState(&valid)) || !valid) return false;
    }

    const bool effectiveTransparent = useWinRtComp_ && vm.transparencyEnabled && !vm.highContrast;
    const auto p = GlassPalette::make(vm.isDark, effectiveTransparent, vm.highContrast);

    const bool isLocked = (vm.phase == Phase::locked);
    const bool isPreparing = (vm.phase == Phase::preparing);
    const bool isReady = !isLocked && !isPreparing;

    // Pre-build cached GPU carved-in-glass countdown bitmap BEFORE BeginDraw()!
    bool hasCarvedDigits = false;
    if (isLocked && !layout.countdownTextRect.empty()) {
        ensureCountdownFormat(layout.dialSafeChordWidth, layout.countdownTextRect.height(), layout.dialTargetFontSize);
        if (!p.highContrast) {
            wchar_t digits[32]{};
            swprintf_s(digits, L"%d:%02d", vm.seconds / 60, vm.seconds % 60);
            hasCarvedDigits = ensureCarvedCountdownBitmap(
                digits, layout.countdownTextRect.width(), layout.countdownTextRect.height(),
                resolvedCountdownFontSize_, vm.isDark);
        }
    }

    // Pass 1: Real-Time D3D11 HLSL Liquid Glass Refractive & Perturbation Shader!
    // Only hides WinRT HostBackdropBrush AFTER renderLiquidGlassPass actually succeeds with a valid live backdrop!
    shaderBacked_ = false;
    bool shaderHasLiveBg = false;
    if (effectiveTransparent && !layout.micro && isLiquidShaderReady()) {
        ID3D11ShaderResourceView* activeSrv = nullptr;
        int bgOx = 0, bgOy = 0, bgW = 0, bgH = 0;
        if (externalBackdropSrv_) {
            activeSrv = externalBackdropSrv_.get();
            bgOx = externalOriginX_; bgOy = externalOriginY_; bgW = externalW_; bgH = externalH_;
        } else if (consumeLatestCapturedBackdrop() && monitorBackdropSrv_) {
            activeSrv = monitorBackdropSrv_.get();
            bgOx = monitorOriginX_; bgOy = monitorOriginY_; bgW = monitorW_; bgH = monitorH_;
        }
        shaderBacked_ = renderLiquidGlassPass(vm, layout, activeSrv, bgOx, bgOy, bgW, bgH);
        shaderHasLiveBg = shaderBacked_ && (activeSrv != nullptr);
    } else {
        setBackdropCaptureActive(false);
    }
    updateWinRtBackdropGeometry(vm, layout, effectiveTransparent && !shaderHasLiveBg);

    // Pass 2: Direct2D crisp typography, official 256x256 icon, vector glyphs, micro-bubbles & carved numerals!
    d2dContext_->SetTarget(d2dTarget_.get());
    d2dContext_->BeginDraw();
    d2dContext_->SetTransform(D2D1::Matrix3x2F::Identity());
    if (!shaderBacked_) {
        d2dContext_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    }

    // 1. Ultra-Clear Single-Layer Optical Crystal Slab
    drawCrystalSlab(layout, p);

    ComPtr<ID2D1SolidColorBrush> textPrimaryB, textSecondaryB, textMutedB, textOnAccentB, warnB;
    d2dContext_->CreateSolidColorBrush(toD2D(p.textPrimary), textPrimaryB.put());
    d2dContext_->CreateSolidColorBrush(toD2D(p.textSecondary), textSecondaryB.put());
    d2dContext_->CreateSolidColorBrush(toD2D(p.textMuted), textMutedB.put());
    d2dContext_->CreateSolidColorBrush(toD2D(p.textOnAccent), textOnAccentB.put());
    d2dContext_->CreateSolidColorBrush(toD2D(p.warningAccent), warnB.put());

    // 2. Top Header
    const bool isSettings = isReady && (vm.page == AppPage::settings);
    if (isSettings) {
        if (!layout.backButtonRect.empty()) {
            const bool hov = (vm.hovered == HitTarget::backButton);
            const bool prs = (vm.pressed == HitTarget::backButton);
            drawRoundGlassButton(layout.backButtonRect, hov, prs, p);
            drawBackArrowIcon(layout.backButtonRect.centerX(),
                              layout.backButtonRect.centerY() + (prs ? 1.0f : 0.0f),
                              layout.backButtonRect.width() * 0.44f, p.textPrimary);
            if (vm.showFocusRing && vm.focused == HitTarget::backButton) {
                drawFocusOutline(layout.backButtonRect, layout.backButtonRect.width() * 0.5f, p);
            }
        }
    } else {
        drawMiniAppKeycapEmblem(layout.iconBadgeRect, isLocked, p);
    }

    const wchar_t* titleStr = isSettings ? L"Settings"
                            : isLocked ? (layout.micro ? L"Locked" : L"Cleaning in Progress")
                            : isPreparing ? L"Starting"
                            : L"KeyboardClean";
    drawOpticalText(titleStr, layout.micro ? fmtCaption_.get() : fmtTitle_.get(),
                    layout.titleRect, textPrimaryB.get(), p);

    if (!layout.settingsButtonRect.empty()) {
        const bool hov = (vm.hovered == HitTarget::settingsButton);
        const bool prs = (vm.pressed == HitTarget::settingsButton);
        drawRoundGlassButton(layout.settingsButtonRect, hov, prs, p);
        drawGearIcon(layout.settingsButtonRect.centerX(),
                     layout.settingsButtonRect.centerY() + (prs ? 1.0f : 0.0f),
                     layout.settingsButtonRect.width() * 0.27f, p.textPrimary);
        if (vm.showFocusRing && vm.focused == HitTarget::settingsButton) {
            drawFocusOutline(layout.settingsButtonRect, layout.settingsButtonRect.width() * 0.5f, p);
        }
    }

    if (!layout.closeButtonRect.empty()) {
        const bool hov = (vm.hovered == HitTarget::closeButton);
        const bool prs = (vm.pressed == HitTarget::closeButton);
        drawRoundGlassButton(layout.closeButtonRect, hov, prs, p);
        const float travel = prs ? 1.0f : 0.0f;
        const float cx = layout.closeButtonRect.centerX();
        const float cy = layout.closeButtonRect.centerY() + travel;
        const float arm = layout.closeButtonRect.width() * 0.16f;
        if (textPrimaryB) {
            d2dContext_->DrawLine(D2D1::Point2F(cx - arm, cy - arm), D2D1::Point2F(cx + arm, cy + arm),
                                  textPrimaryB.get(), 1.6f);
            d2dContext_->DrawLine(D2D1::Point2F(cx + arm, cy - arm), D2D1::Point2F(cx - arm, cy + arm),
                                  textPrimaryB.get(), 1.6f);
        }
        if (vm.showFocusRing && vm.focused == HitTarget::closeButton) {
            drawFocusOutline(layout.closeButtonRect, layout.closeButtonRect.width() * 0.5f, p);
        }
    }

    if (isReady && isSettings) {
        drawSettingsView(vm, layout, p, textPrimaryB.get(), textSecondaryB.get(), textMutedB.get(), warnB.get());
    } else if (isReady) {
        // 3A. Single Unified Lock Summary Card
        drawLockSummaryCard(vm, layout, p, textPrimaryB.get(), textSecondaryB.get(), textOnAccentB.get());

        // 3B. Primary Translucent CTA (left) + Borderless Floating Guidance / Error (right)
        const float ctaRadius = layout.primaryActionRect.height() * 0.5f;
        drawTranslucentButton(layout.primaryActionRect, ctaRadius,
                              vm.phase != Phase::draining,
                              vm.hovered == HitTarget::primaryAction,
                              vm.pressed == HitTarget::primaryAction,
                              vm.primaryActionText, p);
        if (vm.showFocusRing && vm.focused == HitTarget::primaryAction) {
            drawFocusOutline(layout.primaryActionRect, ctaRadius, p);
        }

        if (!layout.statusStripRect.empty() && !vm.statusText.empty()) {
            const bool isWarn = (vm.issue == Issue::shortcutUnavailable || vm.issue == Issue::renderFailed
                              || vm.issue == Issue::keyboardHook || vm.issue == Issue::mouseHook
                              || vm.issue == Issue::cursor || vm.issue == Issue::desktopUnavailable);
            drawOpticalText(vm.statusText.c_str(),
                            layout.micro ? fmtCaption_.get() : fmtBodyWrap_.get(),
                            layout.statusStripRect,
                            (isWarn && warnB) ? warnB.get() : textSecondaryB.get(), p);
        }

        // 3C. Bottom Utility Row: Lock Shortcut Keycaps + View Last Log Pill
        if (!layout.footerShortcutRect.empty()) {
            if (!layout.compact && !vm.shortcutParts.empty()) {
                DipRect lblHint{layout.footerShortcutRect.left, layout.footerShortcutRect.top,
                                layout.footerShortcutRect.left + 62.0f, layout.footerShortcutRect.bottom};
                drawOpticalText(L"Shortcut", fmtBody_.get(), lblHint, textSecondaryB.get(), p);
                const float kh = 24.0f;
                drawMiniKeycapRow(lblHint.right + 4.0f, layout.footerShortcutRect.centerY() - kh * 0.5f,
                                  kh, vm.shortcutParts, p, false, false);
            } else if (!layout.micro) {
                drawOpticalText(vm.shortcutLabel.c_str(), fmtBody_.get(), layout.footerShortcutRect,
                                textSecondaryB.get(), p);
            }
        }

        if (!layout.viewLogRect.empty()) {
            const bool enabled = vm.hasLog && vm.phase == Phase::ready;
            const bool hov = enabled && (vm.hovered == HitTarget::viewLog);
            const bool prs = enabled && (vm.pressed == HitTarget::viewLog);
            drawGlassPill(layout.viewLogRect, 10.0f, hov, prs, p);
            const wchar_t* logLbl = layout.micro ? L"Log"
                                  : (vm.diagnosticsIncomplete ? L"Last Log (!)" : L"View Last Log");
            drawOpticalText(logLbl, fmtCaption_.get(), layout.viewLogRect,
                            enabled ? textPrimaryB.get() : textMutedB.get(), p);
            if (vm.showFocusRing && vm.focused == HitTarget::viewLog) {
                drawFocusOutline(layout.viewLogRect, 10.0f, p);
            }
        }
    } else {
        // 4. LOCKED / PREPARING — HERO LIQUID-FILLED CRYSTAL SPHERE!
        drawLiquidCrystalSphere(vm, layout, p, hasCarvedDigits, textPrimaryB.get());

        // 4B. Dynamic Unlock Guidance + Independent 4 DIP Hairline Hold Bar
        if (isLocked) {
            auto* noticeBrush = !p.highContrast && warnB ? warnB.get() : textPrimaryB.get();
            drawOpticalText(vm.bluetoothNoticeTitle.c_str(), fmtCaption_.get(),
                            layout.bluetoothNoticeTitleRect, noticeBrush, p);
            drawOpticalText(vm.bluetoothNoticeHint.c_str(), fmtCaption_.get(),
                            layout.bluetoothNoticeHintRect, textPrimaryB.get(), p);
            if (vm.targets.pointer || layout.compact) {
                const std::wstring fullHint = (vm.holdPercent > 0)
                    ? (L"Keep holding " + vm.shortcutLabel + L"...")
                    : (L"Hold " + vm.shortcutLabel + L" for 2s to unlock");
                drawOpticalText(fullHint.c_str(), fmtCaption_.get(), layout.holdLabelRect, textPrimaryB.get(), p);
            } else {
                const wchar_t* holdTxt = (vm.holdPercent > 0)
                    ? L"Keep holding to unlock..."
                    : L"Hold 2s to unlock";
                drawOpticalText(holdTxt, fmtBody_.get(), layout.holdLabelRect, textPrimaryB.get(), p);
                const float kh = 23.0f;
                drawMiniKeycapRow(layout.holdLabelRect.right,
                                  layout.holdLabelRect.centerY() - kh * 0.5f, kh, vm.shortcutParts, p, true,
                                  vm.holdPercent > 0);
            }

            // Deeply debossed neumorphic glass groove for Hold-to-Unlock progress (HLSL draws groove & bar when shaderBacked_!)
            const float barR = layout.holdBarRect.height() * 0.5f;
            if (!shaderBacked_) {
                const auto barRR = toRounded(layout.holdBarRect, barR);
                ComPtr<ID2D1RoundedRectangleGeometry> barGeo;
                d2dFactory_->CreateRoundedRectangleGeometry(barRR, barGeo.put());
                ComPtr<ID2D1SolidColorBrush> barBg;
                ColorRgba grooveBg = p.isDark ? ColorRgba::fromHex(0x040E1C, 0.42f) : ColorRgba::fromHex(0x0B2E52, 0.14f);
                if (p.highContrast) grooveBg = p.hairlineBorder;
                if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(grooveBg), barBg.put()))) {
                    d2dContext_->FillRoundedRectangle(barRR, barBg.get());
                }
                if (!p.highContrast && barGeo) {
                    ComPtr<ID2D1Layer> gLayer;
                    if (SUCCEEDED(d2dContext_->CreateLayer(gLayer.put()))) {
                        d2dContext_->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), barGeo.get()), gLayer.get());
                        DipRect shR{layout.holdBarRect.left + 0.8f, layout.holdBarRect.top + 1.4f,
                                    layout.holdBarRect.right + 0.8f, layout.holdBarRect.bottom + 1.4f};
                        ComPtr<ID2D1SolidColorBrush> shB;
                        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(p.carvedShadow), shB.put()))) {
                            d2dContext_->DrawRoundedRectangle(toRounded(shR, barR), shB.get(), 2.2f);
                        }
                        DipRect hiR{layout.holdBarRect.left - 0.5f, layout.holdBarRect.top - 0.8f,
                                    layout.holdBarRect.right - 0.5f, layout.holdBarRect.bottom - 0.8f};
                        ComPtr<ID2D1SolidColorBrush> hiB;
                        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(p.carvedLip), hiB.put()))) {
                            d2dContext_->DrawRoundedRectangle(toRounded(hiR, barR), hiB.get(), 1.2f);
                        }
                        d2dContext_->PopLayer();
                    }
                    ComPtr<ID2D1SolidColorBrush> outLip;
                    if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(
                            D2D1::ColorF(1.0f, 1.0f, 1.0f, p.isDark ? 0.24f : 0.54f), outLip.put()))) {
                        d2dContext_->DrawRoundedRectangle(barRR, outLip.get(), 0.9f);
                    }
                }
            }
            if (vm.holdPercent > 0) {
                const float frac = std::clamp(static_cast<float>(vm.holdPercent) / 100.0f, 0.0f, 1.0f);
                DipRect fillR{layout.holdBarRect.left + 1.0f, layout.holdBarRect.top + 1.0f,
                              layout.holdBarRect.left + std::max(layout.holdBarRect.height(),
                                                                 layout.holdBarRect.width() * frac) - 1.0f,
                              layout.holdBarRect.bottom - 1.0f};
                fillR.right = std::min(fillR.right, layout.holdBarRect.right - 1.0f);
                if (!shaderBacked_) {
                    D2D1_GRADIENT_STOP hStops[2] = {
                        {0.0f, toD2D(p.holdStart)},
                        {1.0f, toD2D(p.holdEnd)}
                    };
                    ComPtr<ID2D1GradientStopCollection> hCol;
                    ComPtr<ID2D1LinearGradientBrush> hGrad;
                    if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(hStops, 2, hCol.put()))
                        && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                            D2D1::LinearGradientBrushProperties(D2D1::Point2F(fillR.left, fillR.top),
                                                                D2D1::Point2F(fillR.right, fillR.bottom)),
                            hCol.get(), hGrad.put()))) {
                        d2dContext_->FillRoundedRectangle(toRounded(fillR, std::max(1.0f, barR - 1.0f)), hGrad.get());
                    }
                }
                // Convex glowing crystal bead at leading edge of hold progress (Ref 3 slider bead!)
                if (!p.highContrast && !layout.micro) {
                    const float beadR = std::max(5.5f, layout.holdBarRect.height() * 0.72f);
                    drawCrystalWaterDrop(fillR.right, layout.holdBarRect.centerY(), beadR, p.isDark, true);
                }
            }
        } else {
            drawOpticalText(vm.statusText.c_str(), fmtCaption_.get(), layout.holdSectionRect,
                            textPrimaryB.get(), p);
        }

        // 4C. Bottom Action (End Cleaning / Cancel) or Pointer-locked safety caption
        if (!layout.primaryActionRect.empty()) {
            const float ctaRadius = layout.primaryActionRect.height() * 0.5f;
            drawTranslucentButton(layout.primaryActionRect, ctaRadius,
                                  vm.phase != Phase::draining,
                                  vm.hovered == HitTarget::primaryAction,
                                  vm.pressed == HitTarget::primaryAction,
                                  vm.primaryActionText, p);
            if (vm.showFocusRing && vm.focused == HitTarget::primaryAction) {
                drawFocusOutline(layout.primaryActionRect, ctaRadius, p);
            }
        } else if (!layout.lockedFooterRect.empty()) {
            const std::wstring footerNote = layout.micro
                ? (L"Hold " + vm.shortcutLabel)
                : (vm.targets.keyboard
                    ? L"Keyboard, trackpad & mouse paused"
                    : L"Trackpad & mouse paused · Keyboard stays active");
            drawOpticalText(footerNote.c_str(), fmtCaption_.get(), layout.lockedFooterRect, textSecondaryB.get(), p);
        }
    }

    const HRESULT endHr = d2dContext_->EndDraw();
    shaderBacked_ = false;
    if (FAILED(endHr)) return false;

    const HRESULT presentHr = swapChain_->Present(1, 0);
    if (FAILED(presentHr)) return false;

    if (!useWinRtComp_ && dcompDevice_) {
        return SUCCEEDED(dcompDevice_->Commit());
    }
    return true;
}

void GlassRenderer::paintGpuBackingZeroAlpha(HDC dc) const {
    if (!dc || widthPx_ <= 0 || heightPx_ <= 0) return;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = widthPx_;
    bmi.bmiHeader.biHeight = -heightPx_;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        if (dib) DeleteObject(dib);
        return;
    }
    memset(bits, 0, static_cast<std::size_t>(widthPx_) * static_cast<std::size_t>(heightPx_) * 4);
    HDC mem = CreateCompatibleDC(dc);
    if (mem) {
        HGDIOBJ old = SelectObject(mem, dib);
        BitBlt(dc, 0, 0, widthPx_, heightPx_, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteDC(mem);
    }
    DeleteObject(dib);
}

bool GlassRenderer::paintFallbackGdi(HDC dc, const GlassViewModel& vm, const GlassLayout& layout) {
    if (!dc || widthPx_ <= 0 || heightPx_ <= 0) return false;
    ensureWin32Icons();
    const auto p = GlassPalette::make(vm.isDark, false, vm.highContrast);

    HDC mem = CreateCompatibleDC(dc);
    if (!mem) return false;
    HBITMAP bmp = CreateCompatibleBitmap(dc, widthPx_, heightPx_);
    if (!bmp) { DeleteDC(mem); return false; }
    HGDIOBJ oldBmp = SelectObject(mem, bmp);

    const auto px = [&](const DipRect& r) { return dipToPxRect(r, dpi_); };
    const auto fillSolid = [&](const RECT& r, COLORREF c) {
        HBRUSH br = CreateSolidBrush(c);
        FillRect(mem, &r, br);
        DeleteObject(br);
    };
    const auto drawBox = [&](const RECT& r, COLORREF fill, COLORREF border, int thickness = 1) {
        fillSolid(r, fill);
        HPEN pen = CreatePen(PS_SOLID, thickness, border);
        HGDIOBJ oldPen = SelectObject(mem, pen);
        HGDIOBJ oldBrush = SelectObject(mem, GetStockObject(HOLLOW_BRUSH));
        Rectangle(mem, r.left, r.top, r.right, r.bottom);
        SelectObject(mem, oldBrush);
        SelectObject(mem, oldPen);
        DeleteObject(pen);
    };
    const auto drawFocus = [&](const RECT& r, HitTarget target) {
        if (!vm.showFocusRing || vm.focused != target) return;
        HPEN pen = CreatePen(PS_SOLID, 2, p.focusRing.toColorRef());
        HGDIOBJ oldPen = SelectObject(mem, pen);
        HGDIOBJ oldBrush = SelectObject(mem, GetStockObject(HOLLOW_BRUSH));
        Rectangle(mem, r.left - 2, r.top - 2, r.right + 2, r.bottom + 2);
        SelectObject(mem, oldBrush);
        SelectObject(mem, oldPen);
        DeleteObject(pen);
    };
    const auto makeFont = [&](int dipHeight, int weight) {
        return CreateFontW(-dipToPx(static_cast<float>(dipHeight), dpi_), 0, 0, 0, weight, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                           DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    };

    const RECT full{0, 0, widthPx_, heightPx_};
    drawBox(full, p.slabWashMid.toColorRef(), p.litEdge.toColorRef(), 2);
    SetBkMode(mem, TRANSPARENT);

    HFONT fTitle = makeFont(layout.micro ? 11 : 19, FW_SEMIBOLD);
    HFONT fBody = makeFont(layout.micro ? 9 : 12, FW_NORMAL);
    HFONT fCta = makeFont(layout.micro ? 10 : 15, FW_SEMIBOLD);
    HFONT fBig = makeFont(static_cast<int>(std::clamp(layout.dialTargetFontSize, 14.0f, 112.0f)), FW_SEMIBOLD);

    const bool isReady = (vm.phase == Phase::ready || vm.phase == Phase::draining);
    const bool isSettings = isReady && (vm.page == AppPage::settings);

    if (isSettings) {
        if (!layout.backButtonRect.empty()) {
            RECT br = px(layout.backButtonRect);
            drawBox(br, p.controlFill.toColorRef(), p.hairlineBorder.toColorRef());
            SelectObject(mem, fBody);
            SetTextColor(mem, p.textPrimary.toColorRef());
            DrawTextW(mem, L"<", -1, &br, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            drawFocus(br, HitTarget::backButton);
        }
    } else {
        HICON badgeIco = (vm.phase == Phase::locked) ? hIconLocked_ : hIconReady_;
        if (badgeIco && !layout.iconBadgeRect.empty()) {
            RECT ir = px(layout.iconBadgeRect);
            DrawIconEx(mem, ir.left, ir.top, badgeIco, ir.right - ir.left, ir.bottom - ir.top, 0, nullptr, DI_NORMAL);
        }
    }

    SelectObject(mem, fTitle);
    SetTextColor(mem, p.textPrimary.toColorRef());
    RECT tr = px(layout.titleRect);
    const wchar_t* titleStr = isSettings ? L"Settings"
                            : vm.phase == Phase::locked ? L"Cleaning in Progress"
                            : vm.phase == Phase::preparing ? L"Starting Cleaning" : L"KeyboardClean";
    DrawTextW(mem, titleStr, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    if (!layout.settingsButtonRect.empty()) {
        RECT gr = px(layout.settingsButtonRect);
        drawBox(gr, p.controlFill.toColorRef(), p.hairlineBorder.toColorRef());
        SelectObject(mem, fBody);
        DrawTextW(mem, L"*", -1, &gr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        drawFocus(gr, HitTarget::settingsButton);
    }

    if (!layout.closeButtonRect.empty()) {
        RECT cr = px(layout.closeButtonRect);
        drawBox(cr, p.controlFill.toColorRef(), p.hairlineBorder.toColorRef());
        SelectObject(mem, fBody);
        DrawTextW(mem, L"X", -1, &cr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        drawFocus(cr, HitTarget::closeButton);
    }

    if (isReady && isSettings) {
        const RECT vp = px(layout.settingsViewportRect);
        const int saved = SaveDC(mem);
        IntersectClipRect(mem, vp.left, vp.top, vp.right, vp.bottom);

        drawBox(px(layout.lockCardRect), p.controlFill.toColorRef(), p.hairlineBorder.toColorRef());
        SelectObject(mem, fBody);
        SetTextColor(mem, p.textPrimary.toColorRef());
        RECT lh = px(layout.lockCardHeaderRect);
        DrawTextW(mem, L"What to Lock", -1, &lh, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT kt = px(layout.lockKeyboardTextRect);
        DrawTextW(mem, L"Keyboard", -1, &kt, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT ksw = px(layout.lockKeyboardSwitchRect);
        drawBox(ksw, vm.targets.keyboard ? p.ctaGlassFill.toColorRef() : p.modeIdleFill.toColorRef(),
                p.hairlineBorder.toColorRef());
        drawFocus(ksw, HitTarget::lockKeyboardSwitch);
        RECT pt = px(layout.lockPointerTextRect);
        DrawTextW(mem, L"Mouse & Trackpad", -1, &pt, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT psw = px(layout.lockPointerSwitchRect);
        drawBox(psw, vm.targets.pointer ? p.ctaGlassFill.toColorRef() : p.modeIdleFill.toColorRef(),
                p.hairlineBorder.toColorRef());
        drawFocus(psw, HitTarget::lockPointerSwitch);
        if (!vm.lockNoteText.empty() && !layout.lockNoteRect.empty()) {
            RECT ln = px(layout.lockNoteRect);
            SetTextColor(mem, vm.lockNoteError ? p.warningAccent.toColorRef() : p.textSecondary.toColorRef());
            DrawTextW(mem, vm.lockNoteText.c_str(), -1, &ln, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SetTextColor(mem, p.textPrimary.toColorRef());
        }

        drawBox(px(layout.shortcutCardRect), p.controlFill.toColorRef(), p.hairlineBorder.toColorRef());
        RECT sh = px(layout.shortcutHeaderRect);
        DrawTextW(mem, L"Lock & Unlock Shortcut", -1, &sh, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT sw = px(layout.shortcutWellRect);
        drawBox(sw, p.modeIdleFill.toColorRef(),
                vm.recordingShortcut ? p.focusRing.toColorRef() : p.hairlineBorder.toColorRef(),
                vm.recordingShortcut ? 2 : 1);
        std::wstring wellLabel = vm.shortcutLabel;
        if (vm.recordingShortcut) {
            if (vm.recordingPreviewParts.empty()) {
                wellLabel = L"Press shortcut...";
            } else {
                wellLabel.clear();
                for (std::size_t i = 0; i < vm.recordingPreviewParts.size(); ++i) {
                    if (i > 0) wellLabel += L"+";
                    wellLabel += vm.recordingPreviewParts[i];
                }
                wellLabel += L"+...";
            }
        }
        DrawTextW(mem, wellLabel.c_str(), -1, &sw, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        RECT srec = px(layout.shortcutRecordRect);
        drawBox(srec, p.modeSelectedFill.toColorRef(), p.hairlineBorder.toColorRef());
        DrawTextW(mem, vm.recordingShortcut ? L"Cancel" : L"Change", -1, &srec, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        drawFocus(srec, HitTarget::shortcutRecordButton);
        RECT sres = px(layout.shortcutResetRect);
        drawBox(sres, p.controlFill.toColorRef(), p.hairlineBorder.toColorRef());
        SetTextColor(mem, (vm.canResetShortcut && !vm.recordingShortcut) ? p.textPrimary.toColorRef() : p.textMuted.toColorRef());
        DrawTextW(mem, L"Reset", -1, &sres, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SetTextColor(mem, p.textPrimary.toColorRef());
        drawFocus(sres, HitTarget::shortcutResetButton);
        if (!vm.shortcutFeedback.empty() && !layout.shortcutFeedbackRect.empty()) {
            RECT sf = px(layout.shortcutFeedbackRect);
            SetTextColor(mem, vm.shortcutFeedbackError ? p.warningAccent.toColorRef() : p.textSecondary.toColorRef());
            DrawTextW(mem, vm.shortcutFeedback.c_str(), -1, &sf, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SetTextColor(mem, p.textPrimary.toColorRef());
        }

        RECT ar = px(layout.autoStartCardRect);
        drawBox(ar, p.controlFill.toColorRef(), p.hairlineBorder.toColorRef());
        RECT atr = px(layout.autoStartTextRect);
        const std::wstring autoTxt = L"Launch at Login \u2014 " + vm.autoStartSubtext;
        DrawTextW(mem, autoTxt.c_str(), -1, &atr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        RECT asw = px(layout.autoStartSwitchRect);
        drawBox(asw, vm.autoStartState == AutoStartVisualState::on ? p.ctaGlassFill.toColorRef() : p.modeIdleFill.toColorRef(),
                p.hairlineBorder.toColorRef());
        drawFocus(asw, HitTarget::autoStartSwitch);
        if (vm.showStartupLink && !layout.startupSettingsRect.empty()) {
            RECT lr = px(layout.startupSettingsRect);
            drawBox(lr, p.modeSelectedFill.toColorRef(), p.ctaGlassFill.toColorRef());
            SetTextColor(mem, p.highContrast ? p.textOnAccent.toColorRef() : p.textPrimary.toColorRef());
            DrawTextW(mem, L"Startup Settings", -1, &lr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SetTextColor(mem, p.textPrimary.toColorRef());
            drawFocus(lr, HitTarget::startupSettings);
        }
        RestoreDC(mem, saved);
    } else if (isReady) {
        RECT sumR = px(layout.lockSummaryRect);
        drawBox(sumR, p.modeSelectedFill.toColorRef(), p.innerSelectedRim.toColorRef(), 2);
        SelectObject(mem, fCta);
        SetTextColor(mem, p.highContrast ? p.textOnAccent.toColorRef() : p.textPrimary.toColorRef());
        const std::wstring sumTxt = std::wstring(targetsSummary(vm.targets))
            + (vm.targets.pointer ? L" (01:00)" : L" (10:00)");
        DrawTextW(mem, sumTxt.c_str(), -1, &sumR, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        SetTextColor(mem, p.textPrimary.toColorRef());
        drawFocus(sumR, HitTarget::lockSummaryCard);

        if (!layout.statusStripRect.empty()) {
            RECT sr = px(layout.statusStripRect);
            SelectObject(mem, fBody);
            SetTextColor(mem, p.textPrimary.toColorRef());
            DrawTextW(mem, vm.statusText.c_str(), -1, &sr, DT_LEFT | DT_VCENTER | DT_WORDBREAK);
        }
        if (!layout.viewLogRect.empty()) {
            RECT lr = px(layout.viewLogRect);
            drawBox(lr, p.controlFill.toColorRef(), p.hairlineBorder.toColorRef());
            SelectObject(mem, fBody);
            SetTextColor(mem, (vm.hasLog && vm.phase == Phase::ready) ? p.textPrimary.toColorRef() : p.textMuted.toColorRef());
            DrawTextW(mem, L"View Last Log", -1, &lr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SetTextColor(mem, p.textPrimary.toColorRef());
            drawFocus(lr, HitTarget::viewLog);
        }
    } else {
        const RECT sr = px(layout.dialAreaRect);
        const int innerInset = std::max(1, dipToPx(layout.dialOuterRadius - layout.dialInnerRadius, dpi_));
        const RECT ir{sr.left + innerInset, sr.top + innerInset, sr.right - innerInset, sr.bottom - innerInset};

        HBRUSH cavBr = CreateSolidBrush(p.sphereCavity.toColorRef());
        HPEN rimPen = CreatePen(PS_SOLID, 2, p.litEdge.toColorRef());
        HGDIOBJ oB = SelectObject(mem, cavBr);
        HGDIOBJ oP = SelectObject(mem, rimPen);
        Ellipse(mem, sr.left, sr.top, sr.right, sr.bottom);
        SelectObject(mem, oB);
        SelectObject(mem, oP);
        DeleteObject(cavBr);
        DeleteObject(rimPen);

        const float q = (vm.phase == Phase::locked) ? std::clamp(vm.remainingRatio, 0.0f, 1.0f) : 1.0f;
        if (q > 0.001f && ir.right > ir.left && ir.bottom > ir.top) {
            const float z = sphericalCapHeightFraction(q);
            const int yWater = ir.bottom - static_cast<int>(std::lround(static_cast<float>(ir.bottom - ir.top) * z));
            const int saved = SaveDC(mem);
            BeginPath(mem);
            Ellipse(mem, ir.left, ir.top, ir.right, ir.bottom);
            EndPath(mem);
            SelectClipPath(mem, RGN_COPY);
            const ColorRgba liq = ColorRgba::lerp(p.liquidMid, p.liquidUrgentBottom, vm.urgencyMix);
            RECT liqR{ir.left, yWater, ir.right, ir.bottom};
            fillSolid(liqR, liq.toColorRef());
            RestoreDC(mem, saved);
        }

        wchar_t buf[64]{};
        if (vm.phase == Phase::locked) swprintf_s(buf, L"%d:%02d", vm.seconds / 60, vm.seconds % 60);
        else wcscpy_s(buf, L"Release Keys");

        const int padX = layout.micro ? 4 : 12;
        const int padY = layout.micro ? 3 : 6;
        const int maxTextW = std::max<int>(8, (ir.right - ir.left) - (p.highContrast ? padX * 2 + 8 : 16));
        const int maxTextH = std::max<int>(8, (ir.bottom - ir.top) - (p.highContrast ? padY * 2 + 8 : 16));
        int fontDip = (vm.phase == Phase::locked)
            ? static_cast<int>(std::clamp(layout.dialTargetFontSize, 14.0f, 112.0f))
            : (layout.micro ? 11 : (layout.compact ? 22 : 32));
        HFONT fittedFont = nullptr;
        RECT calc{0, 0, maxTextW, maxTextH};
        UINT drawFlags = DT_CENTER | DT_VCENTER | DT_SINGLELINE;
        for (int attempt = 0; attempt < 5; ++attempt) {
            if (fittedFont) {
                SelectObject(mem, fBig);
                DeleteObject(fittedFont);
                fittedFont = nullptr;
            }
            fittedFont = makeFont(fontDip, FW_SEMIBOLD);
            SelectObject(mem, fittedFont ? fittedFont : fBig);
            calc = RECT{0, 0, maxTextW, maxTextH};
            DrawTextW(mem, buf, -1, &calc, DT_CALCRECT | DT_SINGLELINE);
            const int mw = std::max<int>(1, calc.right - calc.left);
            const int mh = std::max<int>(1, calc.bottom - calc.top);
            float scale = 1.0f;
            if (mw > maxTextW) scale = std::min(scale, (static_cast<float>(maxTextW) / static_cast<float>(mw)) * 0.96f);
            if (mh > maxTextH) scale = std::min(scale, (static_cast<float>(maxTextH) / static_cast<float>(mh)) * 0.96f);
            if (scale < 0.99f && fontDip > 8) {
                fontDip = std::max(8, static_cast<int>(std::floor(static_cast<float>(fontDip) * scale)));
                continue;
            }
            break;
        }
        if ((calc.right - calc.left) > maxTextW && vm.phase != Phase::locked) {
            calc = RECT{0, 0, maxTextW, maxTextH};
            DrawTextW(mem, buf, -1, &calc, DT_CALCRECT | DT_WORDBREAK | DT_CENTER);
            drawFlags = DT_CENTER | DT_WORDBREAK;
        }
        const int measW = std::max<int>(1, calc.right - calc.left);
        const int measH = std::max<int>(1, calc.bottom - calc.top);
        const int cx = (sr.left + sr.right) / 2;
        const int cy = (sr.top + sr.bottom) / 2;
        RECT nr = (drawFlags == (DT_CENTER | DT_WORDBREAK))
            ? RECT{cx - measW / 2, cy - measH / 2, cx + (measW + 1) / 2, cy + (measH + 1) / 2}
            : sr;
        if (p.highContrast) {
            const int bw = std::min<int>(std::max<int>(8, ir.right - ir.left - 4), measW + padX * 2);
            const int bh = std::min<int>(std::max<int>(8, ir.bottom - ir.top - 4), measH + padY * 2);
            RECT badge{cx - bw / 2, cy - bh / 2, cx + (bw + 1) / 2, cy + (bh + 1) / 2};
            drawBox(badge, p.textBackplate.toColorRef(), p.litEdge.toColorRef(), 2);
            SetTextColor(mem, p.textPrimary.toColorRef());
            if (drawFlags != (DT_CENTER | DT_WORDBREAK)) nr = badge;
        } else {
            SetTextColor(mem, p.digitCarveTop.toColorRef());
        }
        DrawTextW(mem, buf, -1, &nr, drawFlags);
        if (fittedFont) {
            SelectObject(mem, fBig);
            DeleteObject(fittedFont);
        }

        RECT hr = px(layout.holdSectionRect);
        SelectObject(mem, fBody);
        SetTextColor(mem, p.textPrimary.toColorRef());
        if (vm.phase == Phase::locked) {
            constexpr UINT noticeFlags = DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX;
            if (!layout.bluetoothNoticeTitleRect.empty()) {
                RECT title = px(layout.bluetoothNoticeTitleRect);
                RECT hint = px(layout.bluetoothNoticeHintRect);
                SetTextColor(mem, (p.highContrast ? p.textPrimary : p.warningAccent).toColorRef());
                DrawTextW(mem, vm.bluetoothNoticeTitle.c_str(), -1, &title, noticeFlags);
                SetTextColor(mem, p.textPrimary.toColorRef());
                DrawTextW(mem, vm.bluetoothNoticeHint.c_str(), -1, &hint, noticeFlags);
            }
            RECT hlr = px(layout.holdLabelRect);
            const std::wstring hint = L"Hold " + vm.shortcutLabel + L" for 2s to unlock";
            DrawTextW(mem, hint.c_str(), -1, &hlr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            RECT hbr = px(layout.holdBarRect);
            drawBox(hbr, p.modeIdleFill.toColorRef(), p.hairlineBorder.toColorRef());
            if (vm.holdPercent > 0) {
                RECT fill = hbr;
                fill.right = fill.left + ((hbr.right - hbr.left) * std::clamp(vm.holdPercent, 0, 100)) / 100;
                fillSolid(fill, p.holdStart.toColorRef());
            }
        } else {
            DrawTextW(mem, vm.statusText.c_str(), -1, &hr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    }

    if (!layout.primaryActionRect.empty()) {
        RECT pr = px(layout.primaryActionRect);
        drawBox(pr, p.ctaGlassFill.toColorRef(), p.litEdge.toColorRef(), 2);
        SelectObject(mem, fCta);
        SetTextColor(mem, p.textOnAccent.toColorRef());
        DrawTextW(mem, vm.primaryActionText.c_str(), -1, &pr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        drawFocus(pr, HitTarget::primaryAction);
    }

    const BOOL blitted = BitBlt(dc, 0, 0, widthPx_, heightPx_, mem, 0, 0, SRCCOPY);
    DeleteObject(fTitle);
    DeleteObject(fBody);
    DeleteObject(fCta);
    DeleteObject(fBig);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    return blitted != FALSE;
}

}
