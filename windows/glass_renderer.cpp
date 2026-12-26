#include "glass_renderer.hpp"
#include "backdrop_capture_utils.hpp"
#include "liquid_glass_shader.hpp"
#include "text_fit.hpp"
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
#include <windows.foundation.h>
#include <winstring.h>
#include <windows.graphics.effects.h>
#include <windows.graphics.effects.interop.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <limits>
#include <new>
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
constexpr DWORD kWin10ImmersiveDarkModeBuild = 19041;
constexpr DWORD kWin11HostBackdropBuild = 22000;
constexpr DWORD kWin11SystemBackdropBuild = 22621;
constexpr DWORD kDwmSystemBackdropNone = 1;    // DWMSBT_NONE
constexpr DWORD kDwmWindowCornerDoNotRound = 1; // DWMWCP_DONOTROUND
constexpr DWORD kWinRtCommitTimeoutMs = 500;
constexpr DWORD kWinRtCommitPollMs = 5;
constexpr float kDpiBase = 96.0f;
constexpr int kMinDpi = 96;
constexpr float kHostBackdropMinBlurPx = 0.05f;
constexpr float kBackdropGeomEpsilonDip = 0.01f;
constexpr UINT32 kColorMatrixElementCount = 20u;
constexpr float kGammaIdentityAmplitude = 1.0f;
constexpr float kGammaIdentityExponent = 1.0f;
constexpr float kGammaIdentityOffset = 0.0f;
constexpr int kMaxDwmOptOutRetries = 3;
constexpr int kMaxBrushBindRetries = 2;
constexpr int kDegradeRankNone = 0;
constexpr int kDegradeRankBlurOnly = 1;
constexpr int kDegradeRankRawHostBackdrop = 2;
constexpr int kBrushBindTierCount = 3;
constexpr int kNeverResolvePendingPolls = -1;
constexpr int kTestSolidBackdropTexSize = 16;
constexpr UINT kBgraPixelStride = 4u;
constexpr int kMaxEffectGraphDepth = 16;
constexpr wchar_t kBackdropEffectSourceName[] = L"Source";
constexpr float kMiniKeycapRadiusDip = 7.5f;
constexpr float kMiniKeycapDarkRimAlpha = 0.14f;
constexpr float kMiniKeycapLightRimAlpha = 0.10f;
constexpr float kMiniKeycapStrokeDip = 1.0f;
constexpr float kMiniKeycapHighContrastStrokeDip = 1.8f;
constexpr float kTransparentClearColor[4] = {0.0f, 0.0f, 0.0f, 0.0f};

static_assert(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION == 0);
static_assert(D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION == 1);
static_assert(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE == 2);
static_assert(D2D1_COLORMATRIX_PROP_COLOR_MATRIX == 0);
static_assert(D2D1_COLORMATRIX_PROP_ALPHA_MODE == 1);
static_assert(D2D1_COLORMATRIX_PROP_CLAMP_OUTPUT == 2);
static_assert(D2D1_GAMMATRANSFER_PROP_RED_AMPLITUDE == 0);
static_assert(D2D1_GAMMATRANSFER_PROP_RED_EXPONENT == 1);
static_assert(D2D1_GAMMATRANSFER_PROP_RED_OFFSET == 2);
static_assert(D2D1_GAMMATRANSFER_PROP_RED_DISABLE == 3);
static_assert(D2D1_GAMMATRANSFER_PROP_GREEN_AMPLITUDE == 4);
static_assert(D2D1_GAMMATRANSFER_PROP_GREEN_EXPONENT == 5);
static_assert(D2D1_GAMMATRANSFER_PROP_GREEN_OFFSET == 6);
static_assert(D2D1_GAMMATRANSFER_PROP_GREEN_DISABLE == 7);
static_assert(D2D1_GAMMATRANSFER_PROP_BLUE_AMPLITUDE == 8);
static_assert(D2D1_GAMMATRANSFER_PROP_BLUE_EXPONENT == 9);
static_assert(D2D1_GAMMATRANSFER_PROP_BLUE_OFFSET == 10);
static_assert(D2D1_GAMMATRANSFER_PROP_BLUE_DISABLE == 11);
static_assert(D2D1_GAMMATRANSFER_PROP_ALPHA_AMPLITUDE == 12);
static_assert(D2D1_GAMMATRANSFER_PROP_ALPHA_EXPONENT == 13);
static_assert(D2D1_GAMMATRANSFER_PROP_ALPHA_OFFSET == 14);
static_assert(D2D1_GAMMATRANSFER_PROP_ALPHA_DISABLE == 15);
static_assert(D2D1_GAMMATRANSFER_PROP_CLAMP_OUTPUT == 16);
constexpr BYTE kGdiHiddenAlpha = 0;
constexpr BYTE kGdiOpaqueAlpha = 255;
constexpr float kGdiArcRayLength = 1000.0f;
constexpr float kMiniKeycapGapDip = 6.0f;
constexpr float kMiniKeycapMinWidthDip = 26.0f;
constexpr float kMiniKeycapCharWidthDip = 6.8f;
constexpr float kMiniKeycapPadDip = 15.0f;
constexpr float kHoldInlineGroupGapDip = 10.0f;
constexpr float kOrbBeadMinFrac = 0.008f;
constexpr float kOrbBeadMaxFrac = 0.998f;
constexpr float kOrbBeadCoreRatio = 0.72f;
constexpr float kOrbBeadMinCoreRadiusDip = 1.8f;
constexpr float kOrbBeadMicroMinCoreRadiusDip = 1.0f;
constexpr float kOrbBeadHaloRadiusScale = 3.2f;
constexpr float kOrbBeadHaloMinRadiusDip = 3.0f;
constexpr float kOrbBeadHaloWhiteMix = 0.35f;
constexpr float kOrbBeadHaloDarkAlpha = 0.58f;
constexpr float kOrbBeadHaloLightAlpha = 0.40f;
constexpr float kOrbInnerGlowDarkAlpha = 0.11f;
constexpr float kOrbInnerGlowLightAlpha = 0.07f;
constexpr float kOrbUrgencyBlendEnd = 0.45f;
constexpr float kCountdownCacheToleranceDip = 0.25f;
constexpr float kPreparingCircleShrinkFactor = 0.90f;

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

struct ScopedBoolFlag {
    bool& flag;
    bool prev;
    explicit ScopedBoolFlag(bool& f) noexcept : flag(f), prev(f) { flag = true; }
    ~ScopedBoolFlag() noexcept { flag = prev; }
    ScopedBoolFlag(const ScopedBoolFlag&) = delete;
    ScopedBoolFlag& operator=(const ScopedBoolFlag&) = delete;
};

struct OpticsProp {
    enum class Kind { f32, u32, boolean, floatArray20 } kind = Kind::f32;
    float f = 0.0f;
    UINT32 u = 0;
    bool b = false;
    float arr[kColorMatrixElementCount]{};

    static OpticsProp makeFloat(float v) noexcept {
        OpticsProp p{};
        p.kind = Kind::f32;
        p.f = v;
        return p;
    }

    static OpticsProp makeUint32(UINT32 v) noexcept {
        OpticsProp p{};
        p.kind = Kind::u32;
        p.u = v;
        return p;
    }

    static OpticsProp makeBool(bool v) noexcept {
        OpticsProp p{};
        p.kind = Kind::boolean;
        p.b = v;
        return p;
    }

    static OpticsProp makeFloatArray20(const float (&values)[kColorMatrixElementCount]) noexcept {
        OpticsProp p{};
        p.kind = Kind::floatArray20;
        std::memcpy(p.arr, values, sizeof(p.arr));
        return p;
    }
};

void makeRec709SaturationMatrix(float sat, float (&out)[kColorMatrixElementCount]) noexcept {
    const float inv = 1.0f - sat;
    const float r = inv * kRec709LumaR;
    const float g = inv * kRec709LumaG;
    const float b = inv * kRec709LumaB;
    const float m[kColorMatrixElementCount] = {
        r + sat, r,       r,       0.0f,
        g,       g + sat, g,       0.0f,
        b,       b,       b + sat, 0.0f,
        0.0f,    0.0f,    0.0f,    1.0f,
        0.0f,    0.0f,    0.0f,    0.0f
    };
    std::memcpy(out, m, sizeof(out));
}

// Reusable zero-dependency Direct2D effect descriptor for live Win11 HostBackdropBrush frosted blur & vibrancy graph.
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
        if (!ppv) return E_POINTER;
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
    IFACEMETHODIMP GetIids(ULONG* c, IID** iids) override {
        if (!c || !iids) return E_POINTER;
        *c = 0;
        *iids = nullptr;
        return S_OK;
    }
    IFACEMETHODIMP GetRuntimeClassName(HSTRING* s) override {
        return WindowsCreateString(L"KeyboardClean.OpticsFxNode", 26, s);
    }
    IFACEMETHODIMP GetTrustLevel(TrustLevel* t) override {
        if (!t) return E_POINTER;
        *t = BaseTrust;
        return S_OK;
    }
    IFACEMETHODIMP get_Name(HSTRING* name) override {
        return WindowsCreateString(name_.c_str(), static_cast<UINT32>(name_.size()), name);
    }
    IFACEMETHODIMP put_Name(HSTRING) override { return S_OK; }
    IFACEMETHODIMP GetEffectId(GUID* id) override {
        if (!id) return E_POINTER;
        *id = clsid_;
        return S_OK;
    }
    IFACEMETHODIMP GetNamedPropertyMapping(LPCWSTR, UINT*, WGE::GRAPHICS_EFFECT_PROPERTY_MAPPING*) override {
        return E_INVALIDARG;
    }
    IFACEMETHODIMP GetPropertyCount(UINT* count) override {
        if (!count) return E_POINTER;
        *count = static_cast<UINT>(props_.size());
        return S_OK;
    }
    IFACEMETHODIMP GetProperty(UINT index, IPropertyValue** value) override {
        if (!value) return E_POINTER;
        *value = nullptr;
        if (index >= props_.size()) return E_INVALIDARG;
        ComPtr<IPropertyValueStatics> pvs;
        HStringRef pvCls(RuntimeClass_Windows_Foundation_PropertyValue);
        if (FAILED(RoGetActivationFactory(pvCls.get(), IID_PPV_ARGS(pvs.put()))) || !pvs) return E_FAIL;
        ComPtr<IInspectable> insp;
        const OpticsProp& pr = props_[index];
        HRESULT hr = E_INVALIDARG;
        switch (pr.kind) {
        case OpticsProp::Kind::f32:
            hr = pvs->CreateSingle(pr.f, insp.put());
            break;
        case OpticsProp::Kind::u32:
            hr = pvs->CreateUInt32(pr.u, insp.put());
            break;
        case OpticsProp::Kind::boolean:
            hr = pvs->CreateBoolean(static_cast<::boolean>(pr.b ? TRUE : FALSE), insp.put());
            break;
        case OpticsProp::Kind::floatArray20:
            hr = pvs->CreateSingleArray(kColorMatrixElementCount, const_cast<float*>(pr.arr), insp.put());
            break;
        }
        if (FAILED(hr) || !insp) return FAILED(hr) ? hr : E_FAIL;
        return insp->QueryInterface(IID_PPV_ARGS(value));
    }
    IFACEMETHODIMP GetSource(UINT index, WGE::IGraphicsEffectSource** src) override {
        if (!src) return E_POINTER;
        if (index >= sources_.size()) {
            *src = nullptr;
            return E_INVALIDARG;
        }
        *src = sources_[index];
        if (*src) (*src)->AddRef();
        return S_OK;
    }
    IFACEMETHODIMP GetSourceCount(UINT* count) override {
        if (!count) return E_POINTER;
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

enum class FrostedBackdropEffectStatus {
    failed = 0,
    pending = 1,
    ready = 2
};

struct FrostedBackdropEffectResult {
    FrostedBackdropEffectStatus status = FrostedBackdropEffectStatus::failed;
    ComPtr<WUC::ICompositionEffectFactory> factory;
    ComPtr<WUC::ICompositionBrush> brush;
    int remainingTestPolls = 0;
};

[[nodiscard]] int degradeRank(HostBackdropEffectDegradeMode mode) noexcept {
    switch (mode) {
    case HostBackdropEffectDegradeMode::none: return kDegradeRankNone;
    case HostBackdropEffectDegradeMode::blurOnly: return kDegradeRankBlurOnly;
    case HostBackdropEffectDegradeMode::rawHostBackdrop: return kDegradeRankRawHostBackdrop;
    }
    return kDegradeRankRawHostBackdrop;
}

[[nodiscard]] HostBackdropEffectDegradeMode modeFromRank(int rank) noexcept {
    if (rank <= kDegradeRankNone) return HostBackdropEffectDegradeMode::none;
    if (rank == kDegradeRankBlurOnly) return HostBackdropEffectDegradeMode::blurOnly;
    return HostBackdropEffectDegradeMode::rawHostBackdrop;
}

// Single production builder for the WinRT Composition HostBackdropBrush frosted blur & luminosity-guard
// Direct2D effect graph, shared directly by live CreateEffectFactory and the D2D1 parity evaluator.
ComPtr<WGE::IGraphicsEffect> buildFrostedHostBackdropEffectGraph(
    float blurSigmaPx,
    bool includeSatColorMatrix,
    bool includeGammaTransfer,
    bool isDark) {
    ComPtr<WGE::IGraphicsEffect> rootEffect;
    const bool includeBlur = (blurSigmaPx > kHostBackdropMinBlurPx);
    if (!includeBlur && !includeSatColorMatrix && !includeGammaTransfer) {
        return rootEffect;
    }

    ComPtr<WUC::ICompositionEffectSourceParameterFactory> spFac;
    HStringRef spCls(RuntimeClass_Windows_UI_Composition_CompositionEffectSourceParameter);
    if (FAILED(RoGetActivationFactory(spCls.get(), IID_PPV_ARGS(spFac.put()))) || !spFac) return rootEffect;
    ComPtr<WUC::ICompositionEffectSourceParameter> sp;
    HStringRef srcName(kBackdropEffectSourceName);
    if (FAILED(spFac->Create(srcName.get(), sp.put())) || !sp) return rootEffect;
    ComPtr<WGE::IGraphicsEffectSource> currentSource;
    if (FAILED(sp->QueryInterface(IID_PPV_ARGS(currentSource.put()))) || !currentSource) return rootEffect;

    ComPtr<OpticsFxNode> blurNode;
    ComPtr<OpticsFxNode> satNode;
    ComPtr<OpticsFxNode> gammaNode;
    OpticsFxNode* rootNode = nullptr;

    if (includeBlur) {
        blurNode.reset(new (std::nothrow) OpticsFxNode(
            CLSID_D2D1GaussianBlur,
            L"Blur",
            {currentSource.get()},
            {
                OpticsProp::makeFloat(blurSigmaPx),
                OpticsProp::makeUint32(static_cast<UINT32>(D2D1_GAUSSIANBLUR_OPTIMIZATION_BALANCED)),
                OpticsProp::makeUint32(static_cast<UINT32>(D2D1_BORDER_MODE_HARD))
            }));
        if (!blurNode) return rootEffect;
        currentSource.reset();
        if (FAILED(blurNode->QueryInterface(IID_PPV_ARGS(currentSource.put()))) || !currentSource) return rootEffect;
        rootNode = blurNode.get();
    }

    if (includeSatColorMatrix) {
        const float sat = isDark ? kDarkBackdropSaturation : kLightBackdropSaturation;
        float satMatrix[kColorMatrixElementCount]{};
        makeRec709SaturationMatrix(sat, satMatrix);
        satNode.reset(new (std::nothrow) OpticsFxNode(
            CLSID_D2D1ColorMatrix,
            L"SatMatrix",
            {currentSource.get()},
            {
                OpticsProp::makeFloatArray20(satMatrix),
                OpticsProp::makeUint32(static_cast<UINT32>(D2D1_COLORMATRIX_ALPHA_MODE_PREMULTIPLIED)),
                OpticsProp::makeBool(true)
            }));
        if (!satNode) return rootEffect;
        currentSource.reset();
        if (FAILED(satNode->QueryInterface(IID_PPV_ARGS(currentSource.put()))) || !currentSource) return rootEffect;
        rootNode = satNode.get();
    }

    if (includeGammaTransfer) {
        const float amp = isDark ? kDarkTransferAmplitude : kLightTransferAmplitude;
        const float exp = isDark ? kDarkTransferExponent : kLightTransferExponent;
        const float off = isDark ? kDarkTransferOffset : kLightTransferOffset;
        gammaNode.reset(new (std::nothrow) OpticsFxNode(
            CLSID_D2D1GammaTransfer,
            L"LuminosityGuard",
            {currentSource.get()},
            {
                OpticsProp::makeFloat(amp),
                OpticsProp::makeFloat(exp),
                OpticsProp::makeFloat(off),
                OpticsProp::makeBool(false),
                OpticsProp::makeFloat(amp),
                OpticsProp::makeFloat(exp),
                OpticsProp::makeFloat(off),
                OpticsProp::makeBool(false),
                OpticsProp::makeFloat(amp),
                OpticsProp::makeFloat(exp),
                OpticsProp::makeFloat(off),
                OpticsProp::makeBool(false),
                OpticsProp::makeFloat(kGammaIdentityAmplitude),
                OpticsProp::makeFloat(kGammaIdentityExponent),
                OpticsProp::makeFloat(kGammaIdentityOffset),
                OpticsProp::makeBool(true),
                OpticsProp::makeBool(true)
            }));
        if (!gammaNode) return rootEffect;
        rootNode = gammaNode.get();
    }

    if (!rootNode || FAILED(rootNode->QueryInterface(IID_PPV_ARGS(rootEffect.put()))) || !rootEffect) {
        rootEffect.reset();
        return rootEffect;
    }
    return rootEffect;
}

bool buildD2dEffectFromInterop(
    ID2D1DeviceContext* d2dCtx,
    ID2D1Bitmap1* srcBitmap,
    WGE::IGraphicsEffectD2D1Interop* interop,
    int depth,
    ComPtr<ID2D1Effect>& outEffect) {
    outEffect.reset();
    if (!d2dCtx || !srcBitmap || !interop || depth > kMaxEffectGraphDepth) {
        return false;
    }

    CLSID clsid{};
    if (FAILED(interop->GetEffectId(&clsid))) {
        return false;
    }

    ComPtr<ID2D1Effect> d2dEffect;
    if (FAILED(d2dCtx->CreateEffect(clsid, d2dEffect.put())) || !d2dEffect) {
        return false;
    }

    UINT propCount = 0;
    if (FAILED(interop->GetPropertyCount(&propCount))) {
        return false;
    }
    for (UINT i = 0; i < propCount; ++i) {
        ComPtr<IPropertyValue> pv;
        if (FAILED(interop->GetProperty(i, pv.put())) || !pv) {
            return false;
        }
        ABI::Windows::Foundation::PropertyType propType = ABI::Windows::Foundation::PropertyType_Empty;
        if (FAILED(pv->get_Type(&propType))) {
            return false;
        }
        switch (propType) {
        case ABI::Windows::Foundation::PropertyType_Single: {
            FLOAT v = 0.0f;
            if (FAILED(pv->GetSingle(&v)) || FAILED(d2dEffect->SetValue(i, v))) {
                return false;
            }
            break;
        }
        case ABI::Windows::Foundation::PropertyType_UInt32: {
            UINT32 v = 0;
            if (FAILED(pv->GetUInt32(&v)) || FAILED(d2dEffect->SetValue(i, v))) {
                return false;
            }
            break;
        }
        case ABI::Windows::Foundation::PropertyType_Boolean: {
            ::boolean v = FALSE;
            if (FAILED(pv->GetBoolean(&v))
                || FAILED(d2dEffect->SetValue(i, static_cast<BOOL>(v != 0 ? TRUE : FALSE)))) {
                return false;
            }
            break;
        }
        case ABI::Windows::Foundation::PropertyType_SingleArray: {
            UINT32 len = 0;
            FLOAT* arr = nullptr;
            if (FAILED(pv->GetSingleArray(&len, &arr)) || !arr) {
                if (arr) CoTaskMemFree(arr);
                return false;
            }
            struct ScopedCoTaskMem {
                void* ptr = nullptr;
                ~ScopedCoTaskMem() noexcept {
                    if (ptr) CoTaskMemFree(ptr);
                }
            } arrGuard{arr};
            if (len != kColorMatrixElementCount) {
                return false;
            }
            D2D1_MATRIX_5X4_F mat{};
            static_assert(sizeof(D2D1_MATRIX_5X4_F) == sizeof(FLOAT) * kColorMatrixElementCount);
            std::memcpy(&mat, arr, sizeof(mat));
            if (FAILED(d2dEffect->SetValue(i, mat))) {
                return false;
            }
            break;
        }
        default:
            return false;
        }
    }

    UINT srcCount = 0;
    if (FAILED(interop->GetSourceCount(&srcCount)) || srcCount != d2dEffect->GetInputCount()) {
        return false;
    }
    for (UINT s = 0; s < srcCount; ++s) {
        ComPtr<WGE::IGraphicsEffectSource> src;
        if (FAILED(interop->GetSource(s, src.put())) || !src) {
            return false;
        }
        ComPtr<WGE::IGraphicsEffectD2D1Interop> childInterop;
        if (SUCCEEDED(src->QueryInterface(IID_PPV_ARGS(childInterop.put()))) && childInterop) {
            ComPtr<ID2D1Effect> childEffect;
            if (!buildD2dEffectFromInterop(d2dCtx, srcBitmap, childInterop.get(), depth + 1, childEffect)
                || !childEffect) {
                return false;
            }
            d2dEffect->SetInputEffect(s, childEffect.get());
        } else {
            ComPtr<WUC::ICompositionEffectSourceParameter> srcParam;
            if (FAILED(src->QueryInterface(IID_PPV_ARGS(srcParam.put()))) || !srcParam) {
                return false;
            }
            HSTRING rawName = nullptr;
            if (FAILED(srcParam->get_Name(&rawName)) || !rawName) {
                return false;
            }
            struct ScopedHString {
                HSTRING str = nullptr;
                ~ScopedHString() noexcept {
                    if (str) WindowsDeleteString(str);
                }
            } nameGuard{rawName};
            UINT32 nameLen = 0;
            const wchar_t* nameBuf = WindowsGetStringRawBuffer(rawName, &nameLen);
            if (!nameBuf || std::wstring_view(nameBuf, nameLen) != kBackdropEffectSourceName) {
                return false;
            }
            d2dEffect->SetInput(s, srcBitmap);
        }
    }

    outEffect = std::move(d2dEffect);
    return true;
}

// Creates a live WinRT Composition effect brush over HostBackdropBrush with GaussianBlur, optional Rec.709
// saturation + clamped ColorMatrix, and optional GammaTransfer luminosity guard, validating factory
// LoadStatus & ExtendedError cleanly.
FrostedBackdropEffectResult createFrostedHostBackdropEffect(
    WUC::ICompositor* comp,
    WUC::ICompositionBrush* hostBase,
    float blurSigmaPx,
    bool includeSatColorMatrix,
    bool includeGammaTransfer,
    bool isDark,
    int simulatedPendingPolls) {
    FrostedBackdropEffectResult out{};
    if (!comp || !hostBase) {
        return out;
    }

    ComPtr<WGE::IGraphicsEffect> rootEffect = buildFrostedHostBackdropEffectGraph(
        blurSigmaPx, includeSatColorMatrix, includeGammaTransfer, isDark);
    if (!rootEffect) return out;

    ComPtr<WUC::ICompositionEffectFactory> fac;
    if (FAILED(comp->CreateEffectFactory(rootEffect.get(), fac.put())) || !fac) return out;

    WUC::CompositionEffectFactoryLoadStatus loadStatus = WUC::CompositionEffectFactoryLoadStatus_Other;
    HRESULT extErr = E_FAIL;
    if (FAILED(fac->get_LoadStatus(&loadStatus)) || FAILED(fac->get_ExtendedError(&extErr)) || FAILED(extErr)) {
        return out;
    }
    if (loadStatus != WUC::CompositionEffectFactoryLoadStatus_Success
        && loadStatus != WUC::CompositionEffectFactoryLoadStatus_Pending) {
        return out;
    }

    HStringRef srcName(kBackdropEffectSourceName);
    ComPtr<WUC::ICompositionEffectBrush> effBrush;
    ComPtr<WUC::ICompositionBrush> baseBrush;
    if (FAILED(fac->CreateBrush(effBrush.put())) || !effBrush
        || FAILED(effBrush->SetSourceParameter(srcName.get(), hostBase))
        || FAILED(effBrush->QueryInterface(IID_PPV_ARGS(baseBrush.put()))) || !baseBrush) {
        return out;
    }

    out.factory = std::move(fac);
    out.brush = std::move(baseBrush);
    if (loadStatus == WUC::CompositionEffectFactoryLoadStatus_Pending) {
        out.status = FrostedBackdropEffectStatus::pending;
        out.remainingTestPolls = (simulatedPendingPolls < 0)
            ? kNeverResolvePendingPolls
            : std::max(0, simulatedPendingPolls);
    } else if (simulatedPendingPolls != 0) {
        out.status = FrostedBackdropEffectStatus::pending;
        out.remainingTestPolls = (simulatedPendingPolls < 0)
            ? kNeverResolvePendingPolls
            : simulatedPendingPolls;
    } else {
        out.status = FrostedBackdropEffectStatus::ready;
        out.remainingTestPolls = 0;
    }
    return out;
}

class WinRtCommitHandler final
    : public ABI::Windows::Foundation::IAsyncActionCompletedHandler,
      public IAgileObject {
public:
    WinRtCommitHandler() noexcept
        : event_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}
    ~WinRtCommitHandler() {
        if (event_) {
            CloseHandle(event_);
            event_ = nullptr;
        }
    }

    WinRtCommitHandler(const WinRtCommitHandler&) = delete;
    WinRtCommitHandler& operator=(const WinRtCommitHandler&) = delete;

    [[nodiscard]] HANDLE event() const noexcept { return event_; }
    [[nodiscard]] ABI::Windows::Foundation::AsyncStatus status() const noexcept {
        return static_cast<ABI::Windows::Foundation::AsyncStatus>(status_.load(std::memory_order_acquire));
    }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown
            || riid == __uuidof(ABI::Windows::Foundation::IAsyncActionCompletedHandler)) {
            *ppv = static_cast<ABI::Windows::Foundation::IAsyncActionCompletedHandler*>(this);
            AddRef();
            return S_OK;
        }
        if (riid == __uuidof(IAgileObject)) {
            *ppv = static_cast<IAgileObject*>(this);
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
    IFACEMETHODIMP Invoke(ABI::Windows::Foundation::IAsyncAction*,
                          ABI::Windows::Foundation::AsyncStatus asyncStatus) override {
        status_.store(static_cast<int>(asyncStatus), std::memory_order_release);
        if (event_) {
            SetEvent(event_);
        }
        return S_OK;
    }

private:
    std::atomic<ULONG> refs_{1};
    std::atomic<int> status_{static_cast<int>(ABI::Windows::Foundation::AsyncStatus::Started)};
    HANDLE event_ = nullptr;
};

float computeMiniKeycapWidths(const std::vector<std::wstring>& keys, std::vector<float>& outWidths) {
    outWidths.resize(keys.size());
    float totalW = 0.0f;
    for (std::size_t i = 0; i < keys.size(); ++i) {
        const float w = std::max(kMiniKeycapMinWidthDip,
                                 static_cast<float>(keys[i].size()) * kMiniKeycapCharWidthDip + kMiniKeycapPadDip);
        outWidths[i] = w;
        totalW += w + (i > 0 ? kMiniKeycapGapDip : 0.0f);
    }
    return totalW;
}

} // namespace

bool GlassRenderer::isWin11HostBackdropSupported() {
    return windowsBuildNumber() >= kWin11HostBackdropBuild;
}

bool GlassRenderer::isWin11AcrylicSupported() {
    return windowsBuildNumber() >= kWin11SystemBackdropBuild;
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
    const bool sameWindow = (hwnd_ == hwnd);
    stopCaptureWorker();
    restoreGdiLayeredStyleIfNeeded();
    hwnd_ = hwnd;
    if (!sameWindow) {
        gdiAddedLayeredStyle_ = false;
        gdiSurfaceHidden_ = false;
    }
    widthPx_ = std::max(1, widthPx);
    heightPx_ = std::max(1, heightPx);
    dpi_ = std::max(96, dpi);
    useGdiFallback_ = false;
    useWinRtComp_ = false;
    forceGdiAfterLoss_ = false;
    backdropApplied_ = false;
    surfaceVisualHidden_ = false;
    dcompContentAttached_ = false;
    hasPresentedFrame_ = false;
    pendingFirstFrameCommit_ = false;
    quitObserved_ = false;
    pendingResize_ = false;
    pendingWidthPx_ = 0;
    pendingHeightPx_ = 0;
    pendingDpi_ = 0;
    gpuRecoveryCount_ = 0;
    gpuFrameCount_ = 0;
    gpuDeviceGeneration_ = 0;
    lastPresentedGpuGeneration_ = 0;
    backdropPixelDiscardCount_ = 0;
    presentedFrameClearCount_ = 0;
    cachedOpticsDpi_ = 0;
    cachedOpticsDark_ = false;
    cachedOpticsActualMode_ = HostBackdropEffectDegradeMode::none;
    frostedHostBackdropEffect_ = false;
    frostedBackdropLuminosityGuarded_ = false;
    winRtBackdropVisible_ = false;
    committedBackdropGeom_ = {};
    appliedHostBackdropDwmEnabled_ = false;
    needsBackdropFollowupRepaint_ = false;
    lastHostBackdropTransitionOrder_ = HostBackdropTransitionOrder::none;
    lastRenderedFrameLuminosityGuarded_ = false;
    lastHostBackdropBindFailed_ = false;
    lastRenderOps_.clear();
    dwmOptOutFailureCount_ = 0;
    deferredGdiHostBackdropDisable_ = false;
    timedOutPendingValid_ = false;
    timedOutPendingDpi_ = 0;
    timedOutPendingDark_ = false;
    timedOutPendingDegradeMode_ = HostBackdropEffectDegradeMode::none;
    degradedBrushSettledValid_ = false;
    degradedBrushSettledDpi_ = 0;
    degradedBrushSettledDark_ = false;
    degradedBrushSettledRequestedMode_ = HostBackdropEffectDegradeMode::none;
    failedBrushBindValid_ = false;
    failedBrushBindDpi_ = 0;
    failedBrushBindDark_ = false;
    failedBrushBindRequestedMode_ = HostBackdropEffectDegradeMode::none;
    failedBrushBindAttempts_ = 0;
    simulateHostBackdropPutBrushFailureCountForTest_ = 0;
    hostBackdropBindCount_ = 0;
    hostBackdropTransitionFlushCount_ = 0;
    clearPendingHostBackdropEffect();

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
    restoreGdiLayeredStyleIfNeeded();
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
    backdropApplied_ = false;
    surfaceVisualHidden_ = false;
    dcompContentAttached_ = false;
    hasPresentedFrame_ = false;
    pendingFirstFrameCommit_ = false;
    quitObserved_ = false;
    pendingResize_ = false;
    pendingWidthPx_ = 0;
    pendingHeightPx_ = 0;
    pendingDpi_ = 0;
    hwnd_ = nullptr;
    gdiAddedLayeredStyle_ = false;
    gdiSurfaceHidden_ = false;
    appliedHostBackdropDwmEnabled_ = false;
    needsBackdropFollowupRepaint_ = false;
    lastHostBackdropTransitionOrder_ = HostBackdropTransitionOrder::none;
    lastRenderedFrameLuminosityGuarded_ = false;
    lastHostBackdropBindFailed_ = false;
    lastRenderOps_.clear();
    dwmOptOutFailureCount_ = 0;
    deferredGdiHostBackdropDisable_ = false;
    timedOutPendingValid_ = false;
    timedOutPendingDpi_ = 0;
    timedOutPendingDark_ = false;
    timedOutPendingDegradeMode_ = HostBackdropEffectDegradeMode::none;
    degradedBrushSettledValid_ = false;
    degradedBrushSettledDpi_ = 0;
    degradedBrushSettledDark_ = false;
    degradedBrushSettledRequestedMode_ = HostBackdropEffectDegradeMode::none;
    committedBackdropGeom_ = {};
    failedBrushBindValid_ = false;
    failedBrushBindDpi_ = 0;
    failedBrushBindDark_ = false;
    failedBrushBindRequestedMode_ = HostBackdropEffectDegradeMode::none;
    failedBrushBindAttempts_ = 0;
    hostBackdropBindCount_ = 0;
    hostBackdropTransitionFlushCount_ = 0;
    backdropCaptureDisabledForTest_ = false;
    hostBackdropDegradeMode_ = HostBackdropEffectDegradeMode::none;
    hostBackdropPendingPollsForTest_ = 0;
    pendingHostBackdropTimeoutMs_ = kMaxPendingHostBackdropRecheckMs;
    simulateHostBackdropPutBrushFailureForTest_ = false;
    simulateHostBackdropPutBrushFailureCountForTest_ = 0;
    simulatePresentFailureForTest_ = false;
    simulateFlushFailureForTest_ = false;
    simulateCommitFailureForTest_ = false;
    simulateLiquidCbMapFailureForTest_ = false;
    simulateHostBackdropDwmOptInFailureForTest_ = false;
    simulateHostBackdropDwmOptOutFailureForTest_ = false;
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
    if (!makeFormat(fmtCaption_, kCaptionFontDip, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false)) return false;
    if (!makeFormat(fmtKeycap_, 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false)) return false;
    if (!makeFormat(fmtCta_, kPrimaryActionFontDip, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                    DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false)) return false;

    cachedCountdownChord_ = 0.0f;
    cachedCountdownHeight_ = 0.0f;
    cachedCountdownTarget_ = 0.0f;
    cachedCountdownCenterY_ = 0.0f;
    cachedCountdownTop_ = 0.0f;
    cachedCountdownClearR_ = 0.0f;
    return true;
}

void GlassRenderer::clearPendingHostBackdropEffect() {
    pendingBackdropFactory_.reset();
    pendingBackdropBrush_.reset();
    pendingBackdropDpi_ = 0;
    pendingBackdropDark_ = false;
    pendingBackdropDegradeMode_ = HostBackdropEffectDegradeMode::none;
    pendingBackdropActualMode_ = HostBackdropEffectDegradeMode::none;
    pendingBackdropHasBlur_ = false;
    pendingBackdropHasGuard_ = false;
    pendingBackdropIncludedSatMatrix_ = false;
    pendingBackdropTestPollsRemaining_ = 0;
    pendingBackdropStartTick_ = 0;
    pendingBackdropHasStartTick_ = false;
}

void GlassRenderer::resetWinRtCompTree() {
    clearPendingHostBackdropEffect();
    if (desktopTarget_) {
        ComPtr<WUC::ICompositionTarget> baseTarget;
        if (SUCCEEDED(desktopTarget_->QueryInterface(IID_PPV_ARGS(baseTarget.put()))) && baseTarget) {
            baseTarget->put_Root(nullptr);
        }
    }
    swapChainSurface_.reset();
    surfaceBrush_.reset();
    surfaceVisual_.reset();
    backdropGeom_.reset();
    blurBackdropBrush_.reset();
    backdropVisual_.reset();
    hostBackdropBase_.reset();
    backdropGroup_.reset();
    rootContainer_.reset();
    if (desktopTarget_) {
        ComPtr<ABI::Windows::Foundation::IClosable> closable;
        if (SUCCEEDED(desktopTarget_->QueryInterface(IID_PPV_ARGS(closable.put()))) && closable) {
            closable->Close();
        }
    }
    desktopTarget_.reset();
    if (compositor_) {
        ComPtr<ABI::Windows::Foundation::IClosable> closable;
        if (SUCCEEDED(compositor_->QueryInterface(IID_PPV_ARGS(closable.put()))) && closable) {
            closable->Close();
        }
    }
    compositor_.reset();
    cachedOpticsDpi_ = 0;
    cachedOpticsDark_ = false;
    cachedOpticsActualMode_ = HostBackdropEffectDegradeMode::none;
    frostedHostBackdropEffect_ = false;
    frostedBackdropLuminosityGuarded_ = false;
    winRtBackdropVisible_ = false;
    committedBackdropGeom_ = {};
    needsBackdropFollowupRepaint_ = false;
    timedOutPendingValid_ = false;
    timedOutPendingDpi_ = 0;
    timedOutPendingDark_ = false;
    timedOutPendingDegradeMode_ = HostBackdropEffectDegradeMode::none;
    degradedBrushSettledValid_ = false;
    degradedBrushSettledDpi_ = 0;
    degradedBrushSettledDark_ = false;
    degradedBrushSettledRequestedMode_ = HostBackdropEffectDegradeMode::none;
    failedBrushBindValid_ = false;
    failedBrushBindDpi_ = 0;
    failedBrushBindDark_ = false;
    failedBrushBindRequestedMode_ = HostBackdropEffectDegradeMode::none;
    failedBrushBindAttempts_ = 0;
    lastHostBackdropBindFailed_ = false;
    useWinRtComp_ = false;
    surfaceVisualHidden_ = false;
}

bool GlassRenderer::shouldAbortPresentation() {
    if (!hwnd_ || quitObserved_) return true;

    // A pending send can interrupt a posted-only peek. Allow sent callbacks under
    // the caller's reentrancy guard and leave queued messages for the owning loop.
    // PostQuitMessage is synthesized only after earlier posted messages are gone.
    MSG quitMsg{};
    if (PeekMessageW(&quitMsg, nullptr, WM_QUIT, WM_QUIT,
                     PM_NOREMOVE | PM_QS_POSTMESSAGE | PM_QS_SENDMESSAGE) != FALSE) {
        quitObserved_ = true;
    }
    return !hwnd_ || quitObserved_;
}

bool GlassRenderer::commitWinRtComposition() {
    if (!hwnd_ || quitObserved_ || committingComposition_ || !compositor_) return false;
    ScopedBoolFlag commitGuard(committingComposition_);
    if (shouldAbortPresentation() || simulateCommitFailureForTest_) {
        return false;
    }

    ComPtr<WUC::ICompositor5> comp5;
    if (FAILED(compositor_->QueryInterface(IID_PPV_ARGS(comp5.put()))) || !comp5) {
        return false;
    }

    ComPtr<ABI::Windows::Foundation::IAsyncAction> action;
    if (FAILED(comp5->RequestCommitAsync(action.put())) || !action) {
        return false;
    }

    ComPtr<WinRtCommitHandler> handler;
    handler.reset(new (std::nothrow) WinRtCommitHandler());
    if (!handler || !handler->event()) {
        return false;
    }

    if (FAILED(action->put_Completed(handler.get()))) {
        return false;
    }

    const DWORD selfTid = GetCurrentThreadId();
    const ULONGLONG deadline = GetTickCount64() + kWinRtCommitTimeoutMs;
    for (;;) {
        if (shouldAbortPresentation()) {
            return false;
        }
        if (WaitForSingleObject(handler->event(), 0) == WAIT_OBJECT_0) {
            break;
        }

        // Pump ONLY message-only (HWND_MESSAGE) windows owned by this thread (e.g., CoreMessaging /
        // DispatcherQueue) so RequestCommitAsync can complete without ever touching hwnd_ or veil_.
        bool dispatched = false;
        for (HWND hw = FindWindowExW(HWND_MESSAGE, nullptr, nullptr, nullptr);
             hw != nullptr;
             hw = FindWindowExW(HWND_MESSAGE, hw, nullptr, nullptr)) {
            if (GetWindowThreadProcessId(hw, nullptr) != selfTid) {
                continue;
            }
            MSG msg{};
            while (PeekMessageW(&msg, hw, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    quitObserved_ = true;
                    PostQuitMessage(static_cast<int>(msg.wParam));
                    return false;
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                dispatched = true;
                if (shouldAbortPresentation()) {
                    return false;
                }
                if (WaitForSingleObject(handler->event(), 0) == WAIT_OBJECT_0
                    || GetTickCount64() >= deadline) {
                    break;
                }
            }
            if (shouldAbortPresentation()) {
                return false;
            }
            if (WaitForSingleObject(handler->event(), 0) == WAIT_OBJECT_0
                || GetTickCount64() >= deadline) {
                break;
            }
        }

        if (shouldAbortPresentation()) {
            return false;
        }
        if (WaitForSingleObject(handler->event(), 0) == WAIT_OBJECT_0) {
            break;
        }
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) {
            break;
        }
        if (!dispatched) {
            const DWORD remainingMs = static_cast<DWORD>(deadline - now);
            const DWORD waitMs = std::min(kWinRtCommitPollMs, remainingMs);
            if (WaitForSingleObject(handler->event(), waitMs) == WAIT_OBJECT_0) {
                break;
            }
        }
    }

    if (shouldAbortPresentation()) {
        return false;
    }
    if (WaitForSingleObject(handler->event(), 0) != WAIT_OBJECT_0) {
        return false;
    }
    if (handler->status() != ABI::Windows::Foundation::AsyncStatus::Completed) {
        return false;
    }
    if (FAILED(action->GetResults())) {
        return false;
    }
    if (simulateFlushFailureForTest_) {
        return false;
    }
    const HRESULT flushResult = DwmFlush();
    return !shouldAbortPresentation() && SUCCEEDED(flushResult);
}

void GlassRenderer::dropMonitorBackdrop() {
    monitorBackdropSrv_.reset();
    monitorBackdropTex_.reset();
    monitorHandle_ = nullptr;
    monitorOriginX_ = monitorOriginY_ = monitorW_ = monitorH_ = 0;
    monitorTexW_ = monitorTexH_ = 0;
    monitorBackdropHasMips_ = false;
}

void GlassRenderer::teardownGpuResources() {
    setBackdropCaptureActive(false);
    iconReadyBmp_.reset();
    iconLockedBmp_.reset();
    frostedGrainBrushDark_.reset();
    frostedGrainBrushLight_.reset();

    resetWinRtCompTree();

    if (dcompTarget_) {
        dcompTarget_->SetRoot(nullptr);
    }
    if (dcompDevice_) {
        BOOL valid = FALSE;
        if (SUCCEEDED(dcompDevice_->CheckDeviceState(&valid)) && valid) {
            dcompDevice_->Commit();
            dcompDevice_->WaitForCommitCompletion();
        }
    }
    dcompVisual_.reset();
    dcompTarget_.reset();
    dcompDevice_.reset();
    dcompContentAttached_ = false;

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
    hasPresentedFrame_ = false;
    pendingFirstFrameCommit_ = false;
}

bool GlassRenderer::createWinRtBackdropTree(IDXGIDevice* /*dxgiDevice*/) {
    if (!hwnd_ || !swapChain_ || !dispatcherQueue_ || !isWin11HostBackdropSupported()) return false;

    const bool wasDwmEnabledBefore = appliedHostBackdropDwmEnabled_;
    bool committed = false;
    struct WinRtCleanupGuard {
        GlassRenderer* self = nullptr;
        bool* committedFlag = nullptr;
        bool wasDwmEnabled = false;
        ~WinRtCleanupGuard() {
            if (self && committedFlag && !*committedFlag) {
                self->resetWinRtCompTree();
                if (!wasDwmEnabled && self->appliedHostBackdropDwmEnabled_) {
                    (void)self->applyHostBackdropDwmAttribute(false);
                }
            }
        }
    } cleanupGuard{this, &committed, wasDwmEnabledBefore};

    // Windows 11 22000+ requirement: opt top-level Win32 HWND into live HostBackdropBrush.
    if (!applyHostBackdropDwmAttribute(true)) {
        return false;
    }

    ComPtr<IInspectable> compInsp;
    HStringRef compCls(RuntimeClass_Windows_UI_Composition_Compositor);
    if (FAILED(RoActivateInstance(compCls.get(), compInsp.put())) || !compInsp) return false;

    ComPtr<WUC::ICompositor3> comp3;
    ComPtr<WUC::ICompositor5> comp5;
    ComPtr<WUC::ICompositor6> comp6;
    ComPtr<WUC::Desktop::ICompositorDesktopInterop> desktopInterop;
    ComPtr<WUC::ICompositorInterop> interop;
    if (FAILED(compInsp->QueryInterface(IID_PPV_ARGS(compositor_.put()))) || !compositor_
        || FAILED(compInsp->QueryInterface(IID_PPV_ARGS(comp3.put())))
        || FAILED(compInsp->QueryInterface(IID_PPV_ARGS(comp5.put())))
        || FAILED(compInsp->QueryInterface(IID_PPV_ARGS(comp6.put())))
        || FAILED(compInsp->QueryInterface(IID_PPV_ARGS(desktopInterop.put())))
        || FAILED(compInsp->QueryInterface(IID_PPV_ARGS(interop.put())))) {
        return false;
    }
    WUC::ICompositor* const comp = compositor_.get();

    if (FAILED(desktopInterop->CreateDesktopWindowTarget(hwnd_, TRUE, desktopTarget_.put())) || !desktopTarget_) {
        return false;
    }
    if (FAILED(comp->CreateContainerVisual(rootContainer_.put())) || !rootContainer_) return false;
    if (FAILED(comp->CreateContainerVisual(backdropGroup_.put())) || !backdropGroup_) return false;

    // 1. Live HostBackdropBrush base; first renderGpuFrame() builds & binds the DPI+theme-exact frosted brush.
    ComPtr<WUC::ICompositionBackdropBrush> hostBrush;
    if (FAILED(comp3->CreateHostBackdropBrush(hostBrush.put())) || !hostBrush) return false;
    if (FAILED(hostBrush->QueryInterface(IID_PPV_ARGS(hostBackdropBase_.put()))) || !hostBackdropBase_) return false;
    if (FAILED(hostBackdropBase_->QueryInterface(IID_PPV_ARGS(blurBackdropBrush_.put()))) || !blurBackdropBrush_) {
        return false;
    }

    ComPtr<WUC::IVisualCollection> bgKids;
    if (FAILED(backdropGroup_->get_Children(bgKids.put())) || !bgKids) return false;

    // Single uniform clipped frosted backdrop visual inside backdropGroup_, strictly below surfaceVisual_
    if (FAILED(comp->CreateSpriteVisual(backdropVisual_.put())) || !backdropVisual_) return false;
    if (FAILED(comp5->CreateRoundedRectangleGeometry(backdropGeom_.put())) || !backdropGeom_) return false;
    {
        ComPtr<WUC::ICompositionGeometry> baseG;
        ComPtr<WUC::ICompositionGeometricClip> gc;
        ComPtr<WUC::ICompositionClip> clip;
        ComPtr<WUC::IVisual> baseV;
        if (FAILED(backdropGeom_->QueryInterface(IID_PPV_ARGS(baseG.put())))
            || FAILED(comp6->CreateGeometricClipWithGeometry(baseG.get(), gc.put()))
            || FAILED(gc->QueryInterface(IID_PPV_ARGS(clip.put())))
            || FAILED(backdropVisual_->QueryInterface(IID_PPV_ARGS(baseV.put())))) {
            return false;
        }
        if (FAILED(backdropVisual_->put_Brush(blurBackdropBrush_.get()))
            || FAILED(baseV->put_Clip(clip.get()))
            || FAILED(baseV->put_Size({static_cast<float>(widthPx_), static_cast<float>(heightPx_)}))
            || FAILED(bgKids->InsertAtTop(baseV.get()))) {
            return false;
        }
    }

    // 2. Top visual: Premultiplied BGRA8 DXGI SwapChain carrying the frosted HUD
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
    if (FAILED(surfaceVisual_->put_Brush(baseSurfBrush.get()))
        || FAILED(surfaceBaseVis->put_Size({static_cast<float>(widthPx_), static_cast<float>(heightPx_)}))
        || FAILED(bgGroupBaseVis->put_Size({static_cast<float>(widthPx_), static_cast<float>(heightPx_)}))
        || FAILED(bgGroupBaseVis->put_Opacity(0.0f))
        || FAILED(surfaceBaseVis->put_Opacity(0.0f))) {
        return false;
    }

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

    clearPendingHostBackdropEffect();
    cachedOpticsDpi_ = 0;
    cachedOpticsDark_ = false;
    cachedOpticsActualMode_ = HostBackdropEffectDegradeMode::none;
    frostedHostBackdropEffect_ = false;
    frostedBackdropLuminosityGuarded_ = false;
    winRtBackdropVisible_ = false;
    committedBackdropGeom_ = {};
    needsBackdropFollowupRepaint_ = false;
    timedOutPendingValid_ = false;
    timedOutPendingDpi_ = 0;
    timedOutPendingDark_ = false;
    timedOutPendingDegradeMode_ = HostBackdropEffectDegradeMode::none;
    degradedBrushSettledValid_ = false;
    degradedBrushSettledDpi_ = 0;
    degradedBrushSettledDark_ = false;
    degradedBrushSettledRequestedMode_ = HostBackdropEffectDegradeMode::none;
    failedBrushBindValid_ = false;
    failedBrushBindDpi_ = 0;
    failedBrushBindDark_ = false;
    failedBrushBindRequestedMode_ = HostBackdropEffectDegradeMode::none;
    failedBrushBindAttempts_ = 0;
    lastHostBackdropBindFailed_ = false;
    useWinRtComp_ = true;
    surfaceVisualHidden_ = true;
    committed = true;
    return true;
}

bool GlassRenderer::backdropGeometryChanged(const GlassLayout& layout) const noexcept {
    if (!committedBackdropGeom_.valid) {
        return true;
    }
    if (widthPx_ != committedBackdropGeom_.widthPx
        || heightPx_ != committedBackdropGeom_.heightPx
        || dpi_ != committedBackdropGeom_.dpi) {
        return true;
    }
    return std::fabs(layout.slabRect.left - committedBackdropGeom_.slabLeft) >= kBackdropGeomEpsilonDip
        || std::fabs(layout.slabRect.top - committedBackdropGeom_.slabTop) >= kBackdropGeomEpsilonDip
        || std::fabs(layout.slabRect.right - committedBackdropGeom_.slabRight) >= kBackdropGeomEpsilonDip
        || std::fabs(layout.slabRect.bottom - committedBackdropGeom_.slabBottom) >= kBackdropGeomEpsilonDip
        || std::fabs(layout.slabRadius - committedBackdropGeom_.slabRadius) >= kBackdropGeomEpsilonDip;
}

void GlassRenderer::recordCommittedBackdropGeometry(const GlassLayout& layout) noexcept {
    committedBackdropGeom_.valid = true;
    committedBackdropGeom_.widthPx = widthPx_;
    committedBackdropGeom_.heightPx = heightPx_;
    committedBackdropGeom_.dpi = dpi_;
    committedBackdropGeom_.slabLeft = layout.slabRect.left;
    committedBackdropGeom_.slabTop = layout.slabRect.top;
    committedBackdropGeom_.slabRight = layout.slabRect.right;
    committedBackdropGeom_.slabBottom = layout.slabRect.bottom;
    committedBackdropGeom_.slabRadius = layout.slabRadius;
}

bool GlassRenderer::hasRemainingBrushBindRetries(HostBackdropEffectDegradeMode requestedMode) const noexcept {
    if (!failedBrushBindValid_) {
        return false;
    }
    const int stepDowns = failedBrushBindAttempts_ / kMaxBrushBindRetries;
    const int targetRank = degradeRank(requestedMode) + stepDowns;
    return targetRank < kBrushBindTierCount;
}

GlassRenderer::StagedWinRtBackdropBrush GlassRenderer::prepareWinRtBackdropBrush(bool isDark) {
    StagedWinRtBackdropBrush staged{};
    if (!useWinRtComp_ || !compositor_ || !hostBackdropBase_) {
        return staged;
    }

    const HostBackdropEffectDegradeMode requestedMode = hostBackdropDegradeMode_;

    // If this exact optics request already timed out while pending, stay fail-closed with zero churn.
    if (timedOutPendingValid_) {
        const bool matchesTimedOut = (timedOutPendingDpi_ == dpi_)
            && (timedOutPendingDark_ == isDark)
            && (timedOutPendingDegradeMode_ == requestedMode);
        if (matchesTimedOut) {
            staged.needsBind = false;
            staged.isPending = false;
            staged.hasBlur = frostedHostBackdropEffect_;
            staged.hasGuard = frostedBackdropLuminosityGuarded_;
            return staged;
        }
        timedOutPendingValid_ = false;
    }

    // Discard stale pending factory immediately if DPI, theme, or degrade mode changed.
    if (pendingBackdropFactory_) {
        const bool matchesPending = (pendingBackdropDpi_ == dpi_)
            && (pendingBackdropDark_ == isDark)
            && (pendingBackdropDegradeMode_ == requestedMode);
        if (!matchesPending) {
            clearPendingHostBackdropEffect();
        }
    }

    // Fast path 1: committed brush already matches current optics parameters AND requested tier.
    if (!pendingBackdropFactory_
        && cachedOpticsDpi_ == dpi_
        && cachedOpticsDark_ == isDark
        && cachedOpticsActualMode_ == requestedMode) {
        failedBrushBindValid_ = false;
        failedBrushBindDpi_ = 0;
        failedBrushBindDark_ = false;
        failedBrushBindRequestedMode_ = HostBackdropEffectDegradeMode::none;
        failedBrushBindAttempts_ = 0;
        degradedBrushSettledValid_ = false;
        degradedBrushSettledDpi_ = 0;
        degradedBrushSettledDark_ = false;
        degradedBrushSettledRequestedMode_ = HostBackdropEffectDegradeMode::none;
        lastHostBackdropBindFailed_ = false;
        staged.dpi = cachedOpticsDpi_;
        staged.dark = cachedOpticsDark_;
        staged.requestedMode = requestedMode;
        staged.actualMode = cachedOpticsActualMode_;
        staged.hasBlur = frostedHostBackdropEffect_;
        staged.hasGuard = frostedBackdropLuminosityGuarded_;
        staged.needsBind = false;
        staged.isPending = false;
        return staged;
    }

    // Fast path 2: settled degraded fallback for this exact request (cleared by invalidateWindowBackdrop()
    // or any DPI / theme / requestedMode change) — avoid endless Tier 1 rebuild churn on steady frames.
    if (!pendingBackdropFactory_ && degradedBrushSettledValid_) {
        const bool matchesSettled = (degradedBrushSettledDpi_ == dpi_)
            && (degradedBrushSettledDark_ == isDark)
            && (degradedBrushSettledRequestedMode_ == requestedMode)
            && (cachedOpticsDpi_ == dpi_)
            && (cachedOpticsDark_ == isDark);
        if (matchesSettled) {
            staged.dpi = cachedOpticsDpi_;
            staged.dark = cachedOpticsDark_;
            staged.requestedMode = requestedMode;
            staged.actualMode = cachedOpticsActualMode_;
            staged.hasBlur = frostedHostBackdropEffect_;
            staged.hasGuard = frostedBackdropLuminosityGuarded_;
            staged.needsBind = false;
            staged.isPending = false;
            return staged;
        }
        degradedBrushSettledValid_ = false;
        degradedBrushSettledDpi_ = 0;
        degradedBrushSettledDark_ = false;
        degradedBrushSettledRequestedMode_ = HostBackdropEffectDegradeMode::none;
    }

    if (failedBrushBindValid_) {
        const bool matchesFailed = (failedBrushBindDpi_ == dpi_)
            && (failedBrushBindDark_ == isDark)
            && (failedBrushBindRequestedMode_ == requestedMode);
        if (!matchesFailed) {
            failedBrushBindValid_ = false;
            failedBrushBindDpi_ = 0;
            failedBrushBindDark_ = false;
            failedBrushBindRequestedMode_ = HostBackdropEffectDegradeMode::none;
            failedBrushBindAttempts_ = 0;
        }
    }

    HostBackdropEffectDegradeMode startMode = requestedMode;
    bool steppedFromPendingFailure = false;
    if (pendingBackdropFactory_) {
        WUC::CompositionEffectFactoryLoadStatus status = WUC::CompositionEffectFactoryLoadStatus_Other;
        HRESULT extErr = E_FAIL;
        const bool polledOk = SUCCEEDED(pendingBackdropFactory_->get_LoadStatus(&status))
            && SUCCEEDED(pendingBackdropFactory_->get_ExtendedError(&extErr))
            && SUCCEEDED(extErr);
        if (polledOk && status == WUC::CompositionEffectFactoryLoadStatus_Success) {
            if (pendingBackdropTestPollsRemaining_ < 0) {
                status = WUC::CompositionEffectFactoryLoadStatus_Pending;
            } else {
                if (pendingBackdropTestPollsRemaining_ > 0) {
                    --pendingBackdropTestPollsRemaining_;
                }
                if (pendingBackdropTestPollsRemaining_ > 0) {
                    status = WUC::CompositionEffectFactoryLoadStatus_Pending;
                }
            }
        }
        if (polledOk && status == WUC::CompositionEffectFactoryLoadStatus_Pending) {
            if (pendingBackdropHasStartTick_
                && (GetTickCount64() - pendingBackdropStartTick_) >= pendingHostBackdropTimeoutMs_) {
                clearPendingHostBackdropEffect();
                timedOutPendingValid_ = true;
                timedOutPendingDpi_ = dpi_;
                timedOutPendingDark_ = isDark;
                timedOutPendingDegradeMode_ = requestedMode;
                staged.needsBind = false;
                staged.isPending = false;
                staged.hasBlur = frostedHostBackdropEffect_;
                staged.hasGuard = frostedBackdropLuminosityGuarded_;
                return staged;
            }
            staged.needsBind = false;
            staged.isPending = true;
            staged.hasBlur = frostedHostBackdropEffect_;
            staged.hasGuard = frostedBackdropLuminosityGuarded_;
            return staged;
        }
        if (polledOk && status == WUC::CompositionEffectFactoryLoadStatus_Success && pendingBackdropBrush_) {
            staged.brush = std::move(pendingBackdropBrush_);
            staged.dpi = pendingBackdropDpi_;
            staged.dark = pendingBackdropDark_;
            staged.requestedMode = pendingBackdropDegradeMode_;
            staged.actualMode = pendingBackdropActualMode_;
            staged.hasBlur = pendingBackdropHasBlur_;
            staged.hasGuard = pendingBackdropHasGuard_;
            staged.needsBind = true;
            staged.isPending = false;
            clearPendingHostBackdropEffect();
            return staged;
        }
        const bool failedWasBlurOnly = !pendingBackdropIncludedSatMatrix_;
        clearPendingHostBackdropEffect();
        startMode = failedWasBlurOnly
            ? HostBackdropEffectDegradeMode::rawHostBackdrop
            : HostBackdropEffectDegradeMode::blurOnly;
        steppedFromPendingFailure = true;
    }

    if (!steppedFromPendingFailure && failedBrushBindValid_) {
        const int stepDowns = failedBrushBindAttempts_ / kMaxBrushBindRetries;
        const int targetRank = degradeRank(requestedMode) + stepDowns;
        if (targetRank >= kBrushBindTierCount) {
            staged.needsBind = false;
            staged.isPending = false;
            staged.hasBlur = frostedHostBackdropEffect_;
            staged.hasGuard = frostedBackdropLuminosityGuarded_;
            return staged;
        }
        startMode = modeFromRank(targetRank);
    }

    const float scale = static_cast<float>(dpi_) / kDpiBase;
    const float blurSigmaPx = kHostBackdropBlurDip * scale;
    const bool blurActive = (blurSigmaPx > kHostBackdropMinBlurPx);

    const auto recordPendingAndReturn = [&](FrostedBackdropEffectResult& res,
                                            HostBackdropEffectDegradeMode actualMode,
                                            bool hasBlur, bool hasGuard, bool includedSatMatrix) {
        pendingBackdropFactory_ = std::move(res.factory);
        pendingBackdropBrush_ = std::move(res.brush);
        pendingBackdropDpi_ = dpi_;
        pendingBackdropDark_ = isDark;
        pendingBackdropDegradeMode_ = requestedMode;
        pendingBackdropActualMode_ = actualMode;
        pendingBackdropHasBlur_ = hasBlur;
        pendingBackdropHasGuard_ = hasGuard;
        pendingBackdropIncludedSatMatrix_ = includedSatMatrix;
        pendingBackdropTestPollsRemaining_ = res.remainingTestPolls;
        pendingBackdropStartTick_ = GetTickCount64();
        pendingBackdropHasStartTick_ = true;

        StagedWinRtBackdropBrush pendingOut{};
        pendingOut.needsBind = false;
        pendingOut.isPending = true;
        pendingOut.hasBlur = frostedHostBackdropEffect_;
        pendingOut.hasGuard = frostedBackdropLuminosityGuarded_;
        return pendingOut;
    };

    const auto makeReadyStaged = [&](ComPtr<WUC::ICompositionBrush> brush,
                                     HostBackdropEffectDegradeMode actualMode,
                                     bool hasBlur, bool hasGuard) {
        StagedWinRtBackdropBrush readyOut{};
        readyOut.brush = std::move(brush);
        readyOut.dpi = dpi_;
        readyOut.dark = isDark;
        readyOut.requestedMode = requestedMode;
        readyOut.actualMode = actualMode;
        readyOut.hasBlur = hasBlur;
        readyOut.hasGuard = hasGuard;
        readyOut.needsBind = static_cast<bool>(readyOut.brush);
        readyOut.isPending = false;
        return readyOut;
    };

    // Tier 1: GaussianBlur + ColorMatrix(Rec.709 Saturation + ClampOutput) + GammaTransfer(Luminosity Guard)
    if (startMode == HostBackdropEffectDegradeMode::none) {
        auto res = createFrostedHostBackdropEffect(
            compositor_.get(), hostBackdropBase_.get(), blurSigmaPx,
            /*includeSatColorMatrix=*/true, /*includeGammaTransfer=*/true,
            isDark, hostBackdropPendingPollsForTest_);
        if (res.status == FrostedBackdropEffectStatus::ready && res.brush) {
            return makeReadyStaged(std::move(res.brush), HostBackdropEffectDegradeMode::none, blurActive, true);
        }
        if (res.status == FrostedBackdropEffectStatus::pending && res.factory && res.brush) {
            return recordPendingAndReturn(res, HostBackdropEffectDegradeMode::none, blurActive, true, true);
        }
    }

    // Tier 2: GaussianBlur only
    if ((startMode == HostBackdropEffectDegradeMode::none || startMode == HostBackdropEffectDegradeMode::blurOnly)
        && blurActive) {
        auto res = createFrostedHostBackdropEffect(
            compositor_.get(), hostBackdropBase_.get(), blurSigmaPx,
            /*includeSatColorMatrix=*/false, /*includeGammaTransfer=*/false,
            isDark, hostBackdropPendingPollsForTest_);
        if (res.status == FrostedBackdropEffectStatus::ready && res.brush) {
            return makeReadyStaged(std::move(res.brush), HostBackdropEffectDegradeMode::blurOnly, true, false);
        }
        if (res.status == FrostedBackdropEffectStatus::pending && res.factory && res.brush) {
            return recordPendingAndReturn(res, HostBackdropEffectDegradeMode::blurOnly, true, false, false);
        }
    }

    // Tier 3: Raw HostBackdropBrush fallback (fail-closed)
    ComPtr<WUC::ICompositionBrush> rawBrush;
    hostBackdropBase_->QueryInterface(IID_PPV_ARGS(rawBrush.put()));
    return makeReadyStaged(std::move(rawBrush), HostBackdropEffectDegradeMode::rawHostBackdrop, false, false);
}

bool GlassRenderer::applyStagedWinRtBackdropBrush(const StagedWinRtBackdropBrush& staged) {
    if (!staged.needsBind) return true;
    if (simulateHostBackdropPutBrushFailureForTest_) {
        lastHostBackdropBindFailed_ = true;
        return false;
    }
    if (simulateHostBackdropPutBrushFailureCountForTest_ > 0) {
        --simulateHostBackdropPutBrushFailureCountForTest_;
        lastHostBackdropBindFailed_ = true;
        return false;
    }
    if (!backdropVisual_ || !staged.brush) {
        lastHostBackdropBindFailed_ = true;
        return false;
    }
    if (FAILED(backdropVisual_->put_Brush(staged.brush.get()))) {
        lastHostBackdropBindFailed_ = true;
        return false;
    }
    lastRenderOps_.push_back(HostBackdropOp::bindBrush);
    return true;
}

void GlassRenderer::finalizeStagedWinRtBackdropBrush(StagedWinRtBackdropBrush& staged, bool putSucceeded) {
    if (!staged.needsBind) return;
    if (!putSucceeded) {
        lastHostBackdropBindFailed_ = true;
        const bool sameFailedRequest = failedBrushBindValid_
            && (failedBrushBindDpi_ == staged.dpi)
            && (failedBrushBindDark_ == staged.dark)
            && (failedBrushBindRequestedMode_ == staged.requestedMode);
        if (sameFailedRequest) {
            ++failedBrushBindAttempts_;
        } else {
            failedBrushBindValid_ = true;
            failedBrushBindDpi_ = staged.dpi;
            failedBrushBindDark_ = staged.dark;
            failedBrushBindRequestedMode_ = staged.requestedMode;
            failedBrushBindAttempts_ = 1;
        }
        return;
    }
    blurBackdropBrush_ = std::move(staged.brush);
    cachedOpticsDpi_ = staged.dpi;
    cachedOpticsDark_ = staged.dark;
    cachedOpticsActualMode_ = staged.actualMode;
    frostedHostBackdropEffect_ = staged.hasBlur;
    frostedBackdropLuminosityGuarded_ = staged.hasGuard;
    if (staged.actualMode != staged.requestedMode) {
        degradedBrushSettledValid_ = true;
        degradedBrushSettledDpi_ = staged.dpi;
        degradedBrushSettledDark_ = staged.dark;
        degradedBrushSettledRequestedMode_ = staged.requestedMode;
    } else {
        degradedBrushSettledValid_ = false;
        degradedBrushSettledDpi_ = 0;
        degradedBrushSettledDark_ = false;
        degradedBrushSettledRequestedMode_ = HostBackdropEffectDegradeMode::none;
    }
    ++hostBackdropBindCount_;
    lastHostBackdropBindFailed_ = false;
    failedBrushBindValid_ = false;
    failedBrushBindDpi_ = 0;
    failedBrushBindDark_ = false;
    failedBrushBindRequestedMode_ = HostBackdropEffectDegradeMode::none;
    failedBrushBindAttempts_ = 0;
}

bool GlassRenderer::createLegacyDCompTree(IDXGIDevice* dxgiDevice) {
    dcompContentAttached_ = false;
    const auto cleanupOnFailure = [&]() {
        if (dcompTarget_) {
            dcompTarget_->SetRoot(nullptr);
        }
        if (dcompDevice_) {
            BOOL valid = FALSE;
            if (SUCCEEDED(dcompDevice_->CheckDeviceState(&valid)) && valid) {
                dcompDevice_->Commit();
                dcompDevice_->WaitForCommitCompletion();
            }
        }
        dcompVisual_.reset();
        dcompTarget_.reset();
        dcompDevice_.reset();
        dcompContentAttached_ = false;
    };

    if (FAILED(DCompositionCreateDevice(dxgiDevice, __uuidof(IDCompositionDevice),
                                        reinterpret_cast<void**>(dcompDevice_.put())))
        || FAILED(dcompDevice_->CreateTargetForHwnd(hwnd_, TRUE, dcompTarget_.put()))
        || FAILED(dcompDevice_->CreateVisual(dcompVisual_.put()))
        || FAILED(dcompVisual_->SetContent(swapChain_.get()))
        || FAILED(dcompTarget_->SetRoot(dcompVisual_.get()))
        || FAILED(dcompDevice_->Commit())) {
        cleanupOnFailure();
        return false;
    }
    dcompContentAttached_ = true;
    return true;
}

bool GlassRenderer::updateWinRtBackdropGeometry(const GlassViewModel& /*vm*/, const GlassLayout& layout, bool showBlur) {
    if (!useWinRtComp_) return true;
    if (!backdropGroup_ || !backdropVisual_ || !backdropGeom_ || !surfaceVisual_ || !rootContainer_) return false;

    const float scale = static_cast<float>(dpi_) / kDpiBase;
    const float wPx = static_cast<float>(widthPx_);
    const float hPx = static_cast<float>(heightPx_);

    const auto setVisSize = [&](IUnknown* unk) -> bool {
        if (!unk) return false;
        ComPtr<WUC::IVisual> v;
        return SUCCEEDED(unk->QueryInterface(IID_PPV_ARGS(v.put()))) && v
            && SUCCEEDED(v->put_Size({wPx, hPx}));
    };
    if (!setVisSize(rootContainer_.get())
        || !setVisSize(backdropGroup_.get())
        || !setVisSize(surfaceVisual_.get())
        || !setVisSize(backdropVisual_.get())) {
        return false;
    }

    ComPtr<WUC::IVisual> bgGroupVis;
    if (FAILED(backdropGroup_->QueryInterface(IID_PPV_ARGS(bgGroupVis.put()))) || !bgGroupVis
        || FAILED(bgGroupVis->put_Opacity(showBlur ? 1.0f : 0.0f))) {
        return false;
    }

    // Clip single uniform frosted HostBackdropBrush directly to the full slabRect (zero bevel inset)
    const float rr = std::max(2.0f, layout.slabRadius);
    if (FAILED(backdropGeom_->put_Offset({layout.slabRect.left * scale, layout.slabRect.top * scale}))
        || FAILED(backdropGeom_->put_Size({std::max(1.0f, layout.slabRect.width()) * scale,
                                           std::max(1.0f, layout.slabRect.height()) * scale}))
        || FAILED(backdropGeom_->put_CornerRadius({rr * scale, rr * scale}))) {
        return false;
    }
    lastRenderOps_.push_back(HostBackdropOp::updateGeometry);
    return true;
}

bool GlassRenderer::createGpuPipeline() {
    if (!hwnd_ || !d2dFactory_) return false;
    restoreGdiLayeredStyleIfNeeded();
    teardownGpuResources();
    backdropApplied_ = false;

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
    ++gpuDeviceGeneration_;
    surfaceVisualHidden_ = useWinRtComp_;
    dcompContentAttached_ = !useWinRtComp_;
    hasPresentedFrame_ = false;
    pendingFirstFrameCommit_ = true;
    return true;
}

void GlassRenderer::invalidateBackdropCapture(bool dropExisting) {
    {
        std::lock_guard<std::mutex> lk(captureMutex_);
        if (hwnd_) {
            captureTargetMon_ = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
        }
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
        ++backdropPixelDiscardCount_;
    }
    captureCv_.notify_one();
}

void GlassRenderer::invalidateWindowBackdrop() {
    clearPendingHostBackdropEffect();
    backdropApplied_ = false;
    timedOutPendingValid_ = false;
    timedOutPendingDpi_ = 0;
    timedOutPendingDark_ = false;
    timedOutPendingDegradeMode_ = HostBackdropEffectDegradeMode::none;
    degradedBrushSettledValid_ = false;
    degradedBrushSettledDpi_ = 0;
    degradedBrushSettledDark_ = false;
    degradedBrushSettledRequestedMode_ = HostBackdropEffectDegradeMode::none;
    dwmOptOutFailureCount_ = 0;
    deferredGdiHostBackdropDisable_ = false;
    failedBrushBindValid_ = false;
    failedBrushBindDpi_ = 0;
    failedBrushBindDark_ = false;
    failedBrushBindRequestedMode_ = HostBackdropEffectDegradeMode::none;
    failedBrushBindAttempts_ = 0;
    lastHostBackdropBindFailed_ = false;
}

bool GlassRenderer::clearPresentedFrame() {
    if (!hwnd_ || quitObserved_ || clearingPresentedFrame_ || committingComposition_) return false;
    ScopedBoolFlag clearGuard(clearingPresentedFrame_);
    if (shouldAbortPresentation()) return false;

    setBackdropCaptureActive(false);
    invalidateBackdropCapture(true);
    invalidateWindowBackdrop();
    if (shouldAbortPresentation()) return false;

    bool retired = true;
    if (!useGdiFallback_) {
        if (!d3dContext_ || !backBufferRTV_ || !swapChain_) {
            retired = false;
        } else {
            d3dContext_->ClearRenderTargetView(backBufferRTV_.get(), kTransparentClearColor);
            if (FAILED(swapChain_->Present(0, 0))) {
                retired = false;
            }
            if (shouldAbortPresentation()) return false;

            if (retired && useWinRtComp_) {
                const auto hideVisual = [](IUnknown* unk) -> bool {
                    if (!unk) return false;
                    ComPtr<WUC::IVisual> vis;
                    return SUCCEEDED(unk->QueryInterface(IID_PPV_ARGS(vis.put()))) && vis
                        && SUCCEEDED(vis->put_Opacity(0.0f));
                };
                const bool hidBackdrop = hideVisual(backdropGroup_.get());
                const bool hidSurface = hideVisual(surfaceVisual_.get());
                if (hidSurface) {
                    surfaceVisualHidden_ = true;
                }
                if (!hidBackdrop || !hidSurface || !commitWinRtComposition()) {
                    retired = false;
                } else {
                    winRtBackdropVisible_ = false;
                    committedBackdropGeom_ = {};
                    needsBackdropFollowupRepaint_ = false;
                }
            } else if (retired && dcompVisual_ && dcompDevice_) {
                BOOL valid = FALSE;
                if (SUCCEEDED(dcompVisual_->SetContent(nullptr))
                    && SUCCEEDED(dcompDevice_->CheckDeviceState(&valid)) && valid
                    && SUCCEEDED(dcompDevice_->Commit())
                    && SUCCEEDED(dcompDevice_->WaitForCommitCompletion())) {
                    dcompContentAttached_ = false;
                } else {
                    retired = false;
                }
            } else if (retired) {
                retired = false;
            }
        }

        if (shouldAbortPresentation()) {
            return false;
        }

        if (!retired && !forceGdiAfterLoss_ && createGpuPipeline()) {
            if (shouldAbortPresentation()) return false;
            if (useWinRtComp_) {
                retired = commitWinRtComposition();
            } else if (dcompDevice_) {
                BOOL valid = FALSE;
                retired = SUCCEEDED(dcompDevice_->CheckDeviceState(&valid)) && valid
                    && SUCCEEDED(dcompDevice_->Commit())
                    && SUCCEEDED(dcompDevice_->WaitForCommitCompletion());
            }
        }
    } else {
        if (!hwnd_) {
            retired = false;
        } else {
            const LONG_PTR exStyle = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
            bool layeredReady = (exStyle & WS_EX_LAYERED) != 0;
            if (!layeredReady) {
                SetLastError(0);
                const LONG_PTR prev = SetWindowLongPtrW(hwnd_, GWL_EXSTYLE,
                                                        exStyle | static_cast<LONG_PTR>(WS_EX_LAYERED));
                layeredReady = (prev != 0 || GetLastError() == 0)
                    && ((GetWindowLongPtrW(hwnd_, GWL_EXSTYLE) & WS_EX_LAYERED) != 0);
                if (layeredReady) {
                    gdiAddedLayeredStyle_ = true;
                }
            }
            if (shouldAbortPresentation()) return false;
            if (!layeredReady || SetLayeredWindowAttributes(hwnd_, 0, kGdiHiddenAlpha, LWA_ALPHA) == FALSE) {
                retired = false;
            } else {
                gdiSurfaceHidden_ = true;
                if (FAILED(DwmFlush())) {
                    retired = false;
                }
            }
        }
    }

    if (shouldAbortPresentation() || !retired) {
        return false;
    }
    committedBackdropGeom_ = {};
    hasPresentedFrame_ = false;
    lastRenderedFrameLuminosityGuarded_ = false;
    ++presentedFrameClearCount_;
    return true;
}

void GlassRenderer::setBackdropCaptureActive(bool active) {
    const bool enableCapture = active && !externalBackdropSrv_ && !backdropCaptureDisabledForTest_;
    {
        std::unique_lock<std::mutex> lk(captureMutex_);
        captureActive_ = enableCapture;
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
    if (enableCapture) {
        startCaptureWorkerIfNeeded();
    } else {
        dropMonitorBackdrop();
        uploadedBackdropSeq_ = 0;
    }
    captureCv_.notify_one();
}

void GlassRenderer::setBackdropCaptureDisabledForTest(bool disabled) {
    backdropCaptureDisabledForTest_ = disabled;
    if (disabled) {
        setBackdropCaptureActive(false);
    }
}

void GlassRenderer::setHostBackdropEffectDegradeModeForTest(HostBackdropEffectDegradeMode mode) {
    hostBackdropDegradeMode_ = mode;
}

void GlassRenderer::setHostBackdropPendingPollsForTest(int pendingPolls) {
    hostBackdropPendingPollsForTest_ = pendingPolls;
    timedOutPendingValid_ = false;
    timedOutPendingDpi_ = 0;
    timedOutPendingDark_ = false;
    timedOutPendingDegradeMode_ = HostBackdropEffectDegradeMode::none;
}

void GlassRenderer::setPendingHostBackdropTimeoutMsForTest(ULONGLONG timeoutMs) {
    pendingHostBackdropTimeoutMs_ = timeoutMs;
}

void GlassRenderer::setSimulateHostBackdropPutBrushFailureForTest(bool fail) {
    simulateHostBackdropPutBrushFailureForTest_ = fail;
}

void GlassRenderer::setSimulateHostBackdropPutBrushFailureCountForTest(int count) {
    simulateHostBackdropPutBrushFailureCountForTest_ = std::max(0, count);
}

void GlassRenderer::setSimulatePresentFailureForTest(bool fail) {
    simulatePresentFailureForTest_ = fail;
}

void GlassRenderer::setSimulateFlushFailureForTest(bool fail) {
    simulateFlushFailureForTest_ = fail;
}

void GlassRenderer::setSimulateCommitFailureForTest(bool fail) {
    simulateCommitFailureForTest_ = fail;
}

void GlassRenderer::setSimulateLiquidCbMapFailureForTest(bool fail) {
    simulateLiquidCbMapFailureForTest_ = fail;
}

void GlassRenderer::setSimulateHostBackdropDwmOptInFailureForTest(bool fail) {
    simulateHostBackdropDwmOptInFailureForTest_ = fail;
}

void GlassRenderer::setSimulateHostBackdropDwmOptOutFailureForTest(bool fail) {
    simulateHostBackdropDwmOptOutFailureForTest_ = fail;
}

bool GlassRenderer::setSolidExternalBackdropForTest(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    if (!d3dDevice_) return false;
    std::vector<std::uint8_t> pixels(
        static_cast<std::size_t>(kTestSolidBackdropTexSize)
        * static_cast<std::size_t>(kTestSolidBackdropTexSize)
        * kBgraPixelStride);
    for (std::size_t i = 0; i < pixels.size(); i += kBgraPixelStride) {
        pixels[i + 0] = b;
        pixels[i + 1] = g;
        pixels[i + 2] = r;
        pixels[i + 3] = kOpaqueAlphaByte;
    }

    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(kTestSolidBackdropTexSize);
    td.Height = static_cast<UINT>(kTestSolidBackdropTexSize);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA init{};
    init.pSysMem = pixels.data();
    init.SysMemPitch = static_cast<UINT>(kTestSolidBackdropTexSize) * kBgraPixelStride;

    ComPtr<ID3D11Texture2D> tex;
    if (FAILED(d3dDevice_->CreateTexture2D(&td, &init, tex.put())) || !tex) {
        return false;
    }
    return setExternalBackdropTexture(tex.get(), 0, 0, kTestSolidBackdropTexSize, kTestSolidBackdropTexSize);
}

bool GlassRenderer::evaluateProductionHostBackdropGraphForTest(bool isDark, int dpi,
                                                               const std::uint8_t* inputBgra,
                                                               int width, int height,
                                                               std::vector<std::uint8_t>& outBgra) {
    outBgra.clear();
    if (!inputBgra || width <= 0 || height <= 0 || dpi < kMinDpi) {
        return false;
    }
    if (static_cast<std::size_t>(width) > ((std::numeric_limits<UINT32>::max)() / kBgraPixelStride)) {
        return false;
    }

    struct ScopedRoInit {
        bool shouldUninit = false;
        ScopedRoInit() noexcept {
            HRESULT hr = RoInitialize(RO_INIT_SINGLETHREADED);
            if (hr == RPC_E_CHANGED_MODE) {
                hr = RoInitialize(RO_INIT_MULTITHREADED);
            }
            if (SUCCEEDED(hr)) {
                shouldUninit = true;
            }
        }
        ~ScopedRoInit() noexcept {
            if (shouldUninit) {
                RoUninitialize();
            }
        }
        ScopedRoInit(const ScopedRoInit&) = delete;
        ScopedRoInit& operator=(const ScopedRoInit&) = delete;
    } roInit;

    const float blurSigmaPx = kHostBackdropBlurDip * (static_cast<float>(dpi) / kDpiBase);
    ComPtr<WGE::IGraphicsEffect> rootEffect = buildFrostedHostBackdropEffectGraph(
        blurSigmaPx, /*includeSatColorMatrix=*/true, /*includeGammaTransfer=*/true, isDark);
    if (!rootEffect) {
        return false;
    }
    ComPtr<WGE::IGraphicsEffectD2D1Interop> rootInterop;
    if (FAILED(rootEffect->QueryInterface(IID_PPV_ARGS(rootInterop.put()))) || !rootInterop) {
        return false;
    }

    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1};
    ComPtr<ID3D11Device> d3dDev;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                 levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
                                 d3dDev.put(), nullptr, nullptr)) || !d3dDev) {
        return false;
    }
    ComPtr<IDXGIDevice> dxgiDev;
    if (FAILED(d3dDev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(dxgiDev.put())))
        || !dxgiDev) {
        return false;
    }

    D2D1_FACTORY_OPTIONS factoryOpts{};
    ComPtr<ID2D1Factory1> d2dFactory;
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1),
                                 &factoryOpts, reinterpret_cast<void**>(d2dFactory.put()))) || !d2dFactory) {
        return false;
    }
    ComPtr<ID2D1Device> d2dDev;
    ComPtr<ID2D1DeviceContext> d2dCtx;
    if (FAILED(d2dFactory->CreateDevice(dxgiDev.get(), d2dDev.put())) || !d2dDev
        || FAILED(d2dDev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, d2dCtx.put())) || !d2dCtx) {
        return false;
    }
    d2dCtx->SetDpi(kDpiBase, kDpiBase);
    d2dCtx->SetUnitMode(D2D1_UNIT_MODE_PIXELS);

    const UINT32 uW = static_cast<UINT32>(width);
    const UINT32 uH = static_cast<UINT32>(height);
    const UINT32 rowBytes = uW * kBgraPixelStride;
    const D2D1_PIXEL_FORMAT pxFmt = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);

    ComPtr<ID2D1Bitmap1> srcBitmap;
    const D2D1_BITMAP_PROPERTIES1 srcProps = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE, pxFmt, kDpiBase, kDpiBase);
    if (FAILED(d2dCtx->CreateBitmap(D2D1::SizeU(uW, uH), inputBgra, rowBytes, &srcProps, srcBitmap.put()))
        || !srcBitmap) {
        return false;
    }

    ComPtr<ID2D1Bitmap1> targetBitmap;
    const D2D1_BITMAP_PROPERTIES1 targetProps = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET, pxFmt, kDpiBase, kDpiBase);
    if (FAILED(d2dCtx->CreateBitmap(D2D1::SizeU(uW, uH), nullptr, 0, &targetProps, targetBitmap.put()))
        || !targetBitmap) {
        return false;
    }

    ComPtr<ID2D1Bitmap1> stagingBitmap;
    const D2D1_BITMAP_PROPERTIES1 stagingProps = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, pxFmt, kDpiBase, kDpiBase);
    if (FAILED(d2dCtx->CreateBitmap(D2D1::SizeU(uW, uH), nullptr, 0, &stagingProps, stagingBitmap.put()))
        || !stagingBitmap) {
        return false;
    }

    ComPtr<ID2D1Effect> rootD2dEffect;
    if (!buildD2dEffectFromInterop(d2dCtx.get(), srcBitmap.get(), rootInterop.get(), 0, rootD2dEffect)
        || !rootD2dEffect) {
        return false;
    }

    d2dCtx->SetTarget(targetBitmap.get());
    d2dCtx->BeginDraw();
    d2dCtx->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    d2dCtx->DrawImage(rootD2dEffect.get());
    const HRESULT endHr = d2dCtx->EndDraw();
    d2dCtx->SetTarget(nullptr);
    if (FAILED(endHr)) {
        return false;
    }

    const D2D1_POINT_2U dstPt = D2D1::Point2U(0, 0);
    const D2D1_RECT_U srcRect = D2D1::RectU(0, 0, uW, uH);
    if (FAILED(stagingBitmap->CopyFromBitmap(&dstPt, targetBitmap.get(), &srcRect))) {
        return false;
    }

    D2D1_MAPPED_RECT mapped{};
    if (FAILED(stagingBitmap->Map(D2D1_MAP_OPTIONS_READ, &mapped)) || !mapped.bits) {
        return false;
    }
    struct ScopedBitmapUnmap {
        ID2D1Bitmap1* bmp = nullptr;
        ~ScopedBitmapUnmap() noexcept {
            if (bmp) bmp->Unmap();
        }
    } unmapGuard{stagingBitmap.get()};

    if (mapped.pitch < rowBytes) {
        return false;
    }
    outBgra.resize(static_cast<std::size_t>(rowBytes) * static_cast<std::size_t>(uH));
    for (UINT32 y = 0; y < uH; ++y) {
        std::memcpy(outBgra.data() + static_cast<std::size_t>(y) * rowBytes,
                    mapped.bits + static_cast<std::size_t>(y) * mapped.pitch,
                    rowBytes);
    }
    return true;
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
    if (backdropCaptureDisabledForTest_ || !hwnd_ || !d3dDevice_ || !d3dContext_ || !IsWindowVisible(hwnd_)) {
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
            if (monitorBackdropHasMips_) {
                d3dContext_->UpdateSubresource(monitorBackdropTex_.get(), 0, nullptr,
                                               ready.bgra.data(), static_cast<UINT>(ready.width * 4), 0);
                d3dContext_->GenerateMips(monitorBackdropSrv_.get());
            } else {
                int downW = 0, downH = 0;
                std::vector<BYTE> downBgra;
                clean::downsampleBackdropForSingleMip(ready.bgra.data(), ready.width, ready.height, downW, downH, downBgra);
                if (downW == monitorTexW_ && downH == monitorTexH_ && !downBgra.empty()) {
                    d3dContext_->UpdateSubresource(monitorBackdropTex_.get(), 0, nullptr,
                                                   downBgra.data(),
                                                   static_cast<UINT>(static_cast<std::size_t>(downW) * kBgraBytesPerPixel),
                                                   0);
                }
            }
            monitorHandle_ = ready.monitor;
            monitorOriginX_ = ready.originX;
            monitorOriginY_ = ready.originY;
            uploadedBackdropSeq_ = ready.seq;
        } else {
            UINT fmtSupport = 0;
            const bool canAutoGenMips = SUCCEEDED(d3dDevice_->CheckFormatSupport(DXGI_FORMAT_B8G8R8A8_UNORM, &fmtSupport))
                && (fmtSupport & D3D11_FORMAT_SUPPORT_MIP_AUTOGEN) != 0
                && (fmtSupport & D3D11_FORMAT_SUPPORT_RENDER_TARGET) != 0;

            ComPtr<ID3D11Texture2D> newTex;
            ComPtr<ID3D11ShaderResourceView> newSrv;
            int texW = ready.width;
            int texH = ready.height;
            bool hasMips = false;

            if (canAutoGenMips) {
                D3D11_TEXTURE2D_DESC td{};
                td.Width = static_cast<UINT>(ready.width);
                td.Height = static_cast<UINT>(ready.height);
                td.MipLevels = 0;
                td.ArraySize = 1;
                td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                td.SampleDesc.Count = 1;
                td.Usage = D3D11_USAGE_DEFAULT;
                td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
                td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
                if (SUCCEEDED(d3dDevice_->CreateTexture2D(&td, nullptr, newTex.put()))
                    && SUCCEEDED(d3dDevice_->CreateShaderResourceView(newTex.get(), nullptr, newSrv.put()))) {
                    d3dContext_->UpdateSubresource(newTex.get(), 0, nullptr,
                                                   ready.bgra.data(), static_cast<UINT>(ready.width * 4), 0);
                    d3dContext_->GenerateMips(newSrv.get());
                    hasMips = true;
                } else {
                    newTex.reset();
                    newSrv.reset();
                }
            }

            if (!newTex || !newSrv) {
                int downW = 0, downH = 0;
                std::vector<BYTE> downBgra;
                clean::downsampleBackdropForSingleMip(ready.bgra.data(), ready.width, ready.height, downW, downH, downBgra);
                if (downW > 0 && downH > 0 && !downBgra.empty()) {
                    texW = downW;
                    texH = downH;
                    D3D11_TEXTURE2D_DESC td{};
                    td.Width = static_cast<UINT>(downW);
                    td.Height = static_cast<UINT>(downH);
                    td.MipLevels = 1;
                    td.ArraySize = 1;
                    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                    td.SampleDesc.Count = 1;
                    td.Usage = D3D11_USAGE_DEFAULT;
                    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                    D3D11_SUBRESOURCE_DATA init{
                        downBgra.data(),
                        static_cast<UINT>(static_cast<std::size_t>(downW) * kBgraBytesPerPixel),
                        0
                    };
                    if (FAILED(d3dDevice_->CreateTexture2D(&td, &init, newTex.put()))
                        || FAILED(d3dDevice_->CreateShaderResourceView(newTex.get(), nullptr, newSrv.put()))) {
                        newTex.reset();
                        newSrv.reset();
                    }
                }
            }

            if (newTex && newSrv) {
                monitorBackdropTex_ = std::move(newTex);
                monitorBackdropSrv_ = std::move(newSrv);
                monitorHandle_ = ready.monitor;
                monitorOriginX_ = ready.originX;
                monitorOriginY_ = ready.originY;
                monitorW_ = ready.width;
                monitorH_ = ready.height;
                monitorTexW_ = texW;
                monitorTexH_ = texH;
                monitorBackdropHasMips_ = hasMips;
                uploadedBackdropSeq_ = ready.seq;
            }
        }
    }

    return static_cast<bool>(monitorBackdropSrv_) && (monitorHandle_ == curMon);
}

bool GlassRenderer::renderLiquidGlassPass(const GlassViewModel& vm, const GlassLayout& layout,
                                          ID3D11ShaderResourceView* bgSrv,
                                          int bgOriginX, int bgOriginY, int bgW, int bgH,
                                          bool winRtLuminosityGuarded) {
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
    cb.slabParams[1] = vm.isDark ? 1.0f : 0.0f;
    cb.slabParams[2] = (bgSrv && bgW > 0 && bgH > 0) ? 1.0f : 0.0f;
    cb.slabParams[3] = winRtLuminosityGuarded ? 1.0f : 0.0f;

    const bool isLocked = (vm.phase == Phase::locked);
    const bool isPreparing = (vm.phase == Phase::preparing);
    const bool isReady = !isLocked && !isPreparing;
    const bool isSettings = isReady && (vm.page == AppPage::settings);

    if (isLocked || isPreparing) {
        const float q = isLocked ? std::clamp(vm.remainingRatio, 0.0f, 1.0f) : 1.0f;
        const OrbRingMetrics ring = computeOrbRingMetrics(layout.dialOuterRadius, layout.micro);
        cb.orbGeom[0] = layout.dialCenterX;
        cb.orbGeom[1] = layout.dialCenterY;
        cb.orbGeom[2] = layout.dialOuterRadius;
        cb.orbGeom[3] = ring.strokeWidth;
        cb.orbState[0] = isPreparing ? 1.0f : 0.0f;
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
    if (simulateLiquidCbMapFailureForTest_) return false;
    if (FAILED(d3dContext_->Map(liquidCB_.get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
    std::memcpy(mapped.pData, &cb, sizeof(cb));
    d3dContext_->Unmap(liquidCB_.get(), 0);

    ID3D11RenderTargetView* rtv = backBufferRTV_.get();
    d3dContext_->OMSetRenderTargets(1, &rtv, nullptr);
    d3dContext_->OMSetDepthStencilState(nullptr, 0);
    const float blendFactor[4] = {0, 0, 0, 0};
    d3dContext_->OMSetBlendState(liquidBlend_.get(), blendFactor, 0xFFFFFFFFu);

    D3D11_VIEWPORT vp{};
    vp.Width = static_cast<float>(widthPx_);
    vp.Height = static_cast<float>(heightPx_);
    vp.MaxDepth = 1.0f;
    d3dContext_->RSSetState(nullptr);
    d3dContext_->RSSetScissorRects(0, nullptr);
    d3dContext_->RSSetViewports(1, &vp);
    d3dContext_->IASetInputLayout(nullptr);
    d3dContext_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    d3dContext_->VSSetShader(liquidVS_.get(), nullptr, 0);
    d3dContext_->HSSetShader(nullptr, nullptr, 0);
    d3dContext_->DSSetShader(nullptr, nullptr, 0);
    d3dContext_->GSSetShader(nullptr, nullptr, 0);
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

void GlassRenderer::restoreGdiLayeredStyleIfNeeded() {
    if (!hwnd_) {
        gdiAddedLayeredStyle_ = false;
        gdiSurfaceHidden_ = false;
        return;
    }

    if (gdiAddedLayeredStyle_) {
        const LONG_PTR exStyle = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
        if ((exStyle & WS_EX_LAYERED) != 0) {
            SetLastError(0);
            SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, exStyle & ~static_cast<LONG_PTR>(WS_EX_LAYERED));
            if ((GetWindowLongPtrW(hwnd_, GWL_EXSTYLE) & WS_EX_LAYERED) == 0) {
                gdiAddedLayeredStyle_ = false;
                gdiSurfaceHidden_ = false;
            } else if (gdiSurfaceHidden_) {
                if (SetLayeredWindowAttributes(hwnd_, 0, kGdiOpaqueAlpha, LWA_ALPHA) != FALSE) {
                    gdiSurfaceHidden_ = false;
                }
            }
        } else {
            gdiAddedLayeredStyle_ = false;
            gdiSurfaceHidden_ = false;
        }
        return;
    }

    if (gdiSurfaceHidden_) {
        if (SetLayeredWindowAttributes(hwnd_, 0, kGdiOpaqueAlpha, LWA_ALPHA) != FALSE) {
            gdiSurfaceHidden_ = false;
        }
    }
}

void GlassRenderer::enterGdiFallback(bool deferHostBackdropDisable) {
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

    const bool hadLiveDwm = appliedHostBackdropDwmEnabled_;
    const bool hadVisibleSurface = hasPresentedFrame_ && !surfaceVisualHidden_;
    bool retireConfirmed = false;
    if (hadLiveDwm && hadVisibleSurface && !deferHostBackdropDisable && useWinRtComp_) {
        const auto hideVisual = [](IUnknown* unk) -> bool {
            if (!unk) return false;
            ComPtr<WUC::IVisual> vis;
            return SUCCEEDED(unk->QueryInterface(IID_PPV_ARGS(vis.put()))) && vis
                && SUCCEEDED(vis->put_Opacity(0.0f));
        };
        const bool hidBackdrop = hideVisual(backdropGroup_.get());
        const bool hidSurface = hideVisual(surfaceVisual_.get());
        if (hidBackdrop && hidSurface && commitWinRtComposition()) {
            retireConfirmed = true;
        }
    }

    if (hadLiveDwm && (deferHostBackdropDisable || (hadVisibleSurface && !retireConfirmed))) {
        deferredGdiHostBackdropDisable_ = true;
    }

    teardownGpuResources();
    lastRenderOps_.push_back(HostBackdropOp::teardownToGdi);
    useGdiFallback_ = true;
    backdropApplied_ = false;
    hasPresentedFrame_ = false;
    if (hwnd_) {
        const MARGINS zero{0, 0, 0, 0};
        DwmExtendFrameIntoClientArea(hwnd_, &zero);
        if (!deferredGdiHostBackdropDisable_) {
            if (isWin11HostBackdropSupported() && dwmOptOutFailureCount_ < kMaxDwmOptOutRetries) {
                if (applyHostBackdropDwmAttribute(false)) {
                    dwmOptOutFailureCount_ = 0;
                } else if (appliedHostBackdropDwmEnabled_) {
                    ++dwmOptOutFailureCount_;
                    needsBackdropFollowupRepaint_ = (dwmOptOutFailureCount_ < kMaxDwmOptOutRetries);
                }
            }
            if (isWin11AcrylicSupported()) {
                const DWORD none = kDwmSystemBackdropNone;
                DwmSetWindowAttribute(hwnd_, DWMWA_SYSTEMBACKDROP_TYPE, &none, sizeof(none));
            }
            RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW | RDW_FRAME);
        }
    }
}

bool GlassRenderer::applyHostBackdropDwmAttribute(bool enabled) {
    if (!hwnd_) return false;
    if (!isWin11HostBackdropSupported()) {
        appliedHostBackdropDwmEnabled_ = false;
        return true;
    }
    if (enabled && simulateHostBackdropDwmOptInFailureForTest_) {
        return false;
    }
    if (!enabled && simulateHostBackdropDwmOptOutFailureForTest_) {
        return false;
    }
    const BOOL useHost = enabled ? TRUE : FALSE;
    if (FAILED(DwmSetWindowAttribute(hwnd_, DWMWA_USE_HOSTBACKDROPBRUSH, &useHost, sizeof(useHost)))) {
        return false;
    }
    appliedHostBackdropDwmEnabled_ = enabled;
    lastRenderOps_.push_back(enabled ? HostBackdropOp::dwmOptIn : HostBackdropOp::dwmOptOut);
    return true;
}

void GlassRenderer::applyWindowBackdropInternal(
    bool /*active*/, bool dark, bool transparencyEnabled, bool highContrast, bool deferHostBackdropDisable) {
    if (!hwnd_) return;
    const bool wantHostBackdropDwm = !useGdiFallback_ && useWinRtComp_ && transparencyEnabled && !highContrast;
    if (wantHostBackdropDwm) {
        dwmOptOutFailureCount_ = 0;
    }
    const bool deferDisableNow = deferHostBackdropDisable && appliedHostBackdropDwmEnabled_ && !wantHostBackdropDwm;
    const bool deferGdiDisableNow = useGdiFallback_ && appliedHostBackdropDwmEnabled_
        && (deferredGdiHostBackdropDisable_ || !hasPresentedFrame_);
    const bool skipExhaustedDwmOptOut = !wantHostBackdropDwm
        && appliedHostBackdropDwmEnabled_
        && (dwmOptOutFailureCount_ >= kMaxDwmOptOutRetries);

    if (backdropApplied_
        && appliedGdiFallback_ == useGdiFallback_
        && appliedWinRtComp_ == useWinRtComp_
        && appliedDark_ == dark
        && appliedTransparency_ == transparencyEnabled
        && appliedHighContrast_ == highContrast
        && appliedHostBackdropDwmEnabled_ == wantHostBackdropDwm) {
        return;
    }

    // Clear cached state immediately before mutating any DWM attribute so a partial failure
    // never leaves stale cache state or suppresses a retry on the next frame.
    backdropApplied_ = false;
    bool allSucceeded = true;
    const auto recordDwmResult = [&](HRESULT hr) {
        if (FAILED(hr)) {
            allSucceeded = false;
        }
    };

    if (useGdiFallback_) {
        const MARGINS zero{0, 0, 0, 0};
        recordDwmResult(DwmExtendFrameIntoClientArea(hwnd_, &zero));
        if (!deferGdiDisableNow) {
            if (isWin11HostBackdropSupported()) {
                if (skipExhaustedDwmOptOut) {
                    allSucceeded = false;
                } else if (applyHostBackdropDwmAttribute(false)) {
                    dwmOptOutFailureCount_ = 0;
                } else {
                    allSucceeded = false;
                    if (appliedHostBackdropDwmEnabled_) {
                        ++dwmOptOutFailureCount_;
                    }
                }
            }
            if (isWin11AcrylicSupported()) {
                const DWORD none = kDwmSystemBackdropNone;
                recordDwmResult(DwmSetWindowAttribute(hwnd_, DWMWA_SYSTEMBACKDROP_TYPE, &none, sizeof(none)));
            }
        }
    } else {
        const MARGINS margins{-1, -1, -1, -1};
        recordDwmResult(DwmExtendFrameIntoClientArea(hwnd_, &margins));

        if (windowsBuildNumber() >= kWin10ImmersiveDarkModeBuild) {
            const BOOL darkAttr = dark ? TRUE : FALSE;
            recordDwmResult(DwmSetWindowAttribute(hwnd_, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkAttr, sizeof(darkAttr)));
        }

        if (isWin11HostBackdropSupported()) {
            if (!deferDisableNow) {
                if (skipExhaustedDwmOptOut) {
                    allSucceeded = false;
                } else if (!applyHostBackdropDwmAttribute(wantHostBackdropDwm)) {
                    allSucceeded = false;
                    if (!wantHostBackdropDwm && appliedHostBackdropDwmEnabled_) {
                        ++dwmOptOutFailureCount_;
                    }
                }
            }
            const DWORD noRound = kDwmWindowCornerDoNotRound;
            recordDwmResult(DwmSetWindowAttribute(hwnd_, DWMWA_WINDOW_CORNER_PREFERENCE, &noRound, sizeof(noRound)));
            const COLORREF noBorder = DWMWA_COLOR_NONE;
            recordDwmResult(DwmSetWindowAttribute(hwnd_, DWMWA_BORDER_COLOR, &noBorder, sizeof(noBorder)));
        }
        if (isWin11AcrylicSupported()) {
            const DWORD none = kDwmSystemBackdropNone;
            recordDwmResult(DwmSetWindowAttribute(hwnd_, DWMWA_SYSTEMBACKDROP_TYPE, &none, sizeof(none)));
        }
    }

    if (allSucceeded && !deferDisableNow && !deferGdiDisableNow) {
        appliedGdiFallback_ = useGdiFallback_;
        appliedWinRtComp_ = useWinRtComp_;
        appliedDark_ = dark;
        appliedTransparency_ = transparencyEnabled;
        appliedHighContrast_ = highContrast;
        backdropApplied_ = true;
    }
}

bool GlassRenderer::resize(int widthPx, int heightPx, int dpi) {
    const int newW = std::max(1, widthPx);
    const int newH = std::max(1, heightPx);
    const int newDpi = std::max(96, dpi);
    if (clearingPresentedFrame_ || committingComposition_) {
        pendingResize_ = true;
        pendingWidthPx_ = newW;
        pendingHeightPx_ = newH;
        pendingDpi_ = newDpi;
        return false;
    }
    pendingResize_ = false;
    if (!useGdiFallback_ && swapChain_ && d2dContext_ && d2dTarget_ && backBufferRTV_
        && widthPx_ == newW && heightPx_ == newH && dpi_ == newDpi) {
        return true;
    }
    widthPx_ = newW;
    heightPx_ = newH;
    dpi_ = newDpi;

    if (useGdiFallback_) return true;
    if (!swapChain_ || !d2dContext_) {
        const bool hadLiveDwm = appliedHostBackdropDwmEnabled_;
        if (!createGpuPipeline()) {
            enterGdiFallback(/*deferHostBackdropDisable=*/hadLiveDwm);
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
        const bool hadLiveDwm = appliedHostBackdropDwmEnabled_;
        if (!forceGdiAfterLoss_ && createGpuPipeline()) {
            ++gpuRecoveryCount_;
            return true;
        }
        enterGdiFallback(/*deferHostBackdropDisable=*/hadLiveDwm);
        return true;
    }
    if (!createSwapChainTarget()) {
        const bool hadLiveDwm = appliedHostBackdropDwmEnabled_;
        if (!forceGdiAfterLoss_ && createGpuPipeline()) {
            ++gpuRecoveryCount_;
            return true;
        }
        enterGdiFallback(/*deferHostBackdropDisable=*/hadLiveDwm);
        return true;
    }
    return true;
}

bool GlassRenderer::simulateDeviceLoss(bool forceFallbackToGdi) {
    if (clearingPresentedFrame_ || committingComposition_) return false;
    forceGdiAfterLoss_ = forceFallbackToGdi;
    if (useGdiFallback_) return true;
    if (!forceGdiAfterLoss_) {
        const bool hadLiveDwm = appliedHostBackdropDwmEnabled_;
        teardownGpuResources();
        if (createGpuPipeline()) {
            ++gpuRecoveryCount_;
            return true;
        }
        enterGdiFallback(/*deferHostBackdropDisable=*/hadLiveDwm);
        return true;
    }
    enterGdiFallback();
    return true;
}

bool GlassRenderer::ensureCountdownFormat(const GlassLayout& layout) {
    if (!dwriteFactory_ || layout.countdownTextRect.empty()) return false;
    const float boxW = layout.countdownTextRect.width();
    const float boxH = layout.countdownTextRect.height();
    const float targetFont = layout.dialTargetFontSize;
    const float centerY = layout.dialCenterY;
    const float top = layout.countdownTextRect.top;
    const float clearR = layout.dialInnerClearRadius;

    if (fmtCountdown_
        && std::fabs(cachedCountdownChord_ - boxW) < kCountdownCacheToleranceDip
        && std::fabs(cachedCountdownHeight_ - boxH) < kCountdownCacheToleranceDip
        && std::fabs(cachedCountdownTarget_ - targetFont) < kCountdownCacheToleranceDip
        && std::fabs(cachedCountdownCenterY_ - centerY) < kCountdownCacheToleranceDip
        && std::fabs(cachedCountdownTop_ - top) < kCountdownCacheToleranceDip
        && std::fabs(cachedCountdownClearR_ - clearR) < kCountdownCacheToleranceDip) {
        return true;
    }

    const wchar_t* family = preferredDisplayFontFamily(dwriteFactory_.get());
    CountdownFitMetrics fit{};
    ComPtr<IDWriteTextFormat> fitted;
    if (!fitCountdownFormatDWrite(dwriteFactory_.get(), tabularTypography_.get(), family,
                                  boxW, boxH, targetFont,
                                  layout.dialCenterX, layout.dialCenterY,
                                  layout.countdownTextRect, clearR,
                                  fitted.put(), fit) || !fitted) {
        return static_cast<bool>(fmtCountdown_);
    }

    fmtCountdown_ = std::move(fitted);
    cachedCountdownChord_ = boxW;
    cachedCountdownHeight_ = boxH;
    cachedCountdownTarget_ = targetFont;
    cachedCountdownCenterY_ = centerY;
    cachedCountdownTop_ = top;
    cachedCountdownClearR_ = clearR;
    resolvedCountdownFontSize_ = fit.fontSizeDip;
    countdownInkOffsetX_ = fit.inkOffsetX;
    countdownInkOffsetY_ = fit.inkOffsetY;
    return true;
}

ID2D1BitmapBrush* GlassRenderer::ensureFrostedGrainBrush(bool isDark) {
    if (!d2dContext_) return nullptr;
    auto& slot = isDark ? frostedGrainBrushDark_ : frostedGrainBrushLight_;
    if (slot) return slot.get();

    constexpr UINT kTile = 128;
    std::vector<BYTE> px(static_cast<std::size_t>(kTile) * kTile * 4, 0);
    const auto hash21 = [](float x, float y) -> float {
        float pxv = std::fmod(x * 123.34f, 1.0f);
        float pyv = std::fmod(y * 456.21f, 1.0f);
        if (pxv < 0.0f) pxv += 1.0f;
        if (pyv < 0.0f) pyv += 1.0f;
        const float d = pxv * (pxv + 45.32f) + pyv * (pyv + 45.32f);
        pxv += d;
        pyv += d;
        const float prod = pxv * pyv;
        return prod - std::floor(prod);
    };

    const float amp = isDark ? 0.016f : 0.011f;
    for (UINT y = 0; y < kTile; ++y) {
        for (UINT x = 0; x < kTile; ++x) {
            const float n1 = hash21(static_cast<float>(x) + 17.13f, static_cast<float>(y) + 31.71f);
            const float n2 = hash21(std::floor(static_cast<float>(x) * 0.5f) + 73.41f,
                                    std::floor(static_cast<float>(y) * 0.5f) + 11.29f);
            const float delta = ((n1 * 0.72f + n2 * 0.28f) - 0.5f) * amp;
            const float a = std::min(1.0f, std::fabs(delta) * 2.0f);
            const float tone = (delta >= 0.0f) ? 1.0f : 0.0f;
            const BYTE premul = static_cast<BYTE>(std::lround(tone * a * 255.0f));
            const BYTE alphaB = static_cast<BYTE>(std::lround(a * 255.0f));
            const std::size_t i = (static_cast<std::size_t>(y) * kTile + x) * 4;
            px[i + 0] = premul;
            px[i + 1] = premul;
            px[i + 2] = premul;
            px[i + 3] = alphaB;
        }
    }

    D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_NONE,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f);
    ComPtr<ID2D1Bitmap1> bmp;
    if (FAILED(d2dContext_->CreateBitmap(D2D1::SizeU(kTile, kTile), px.data(), kTile * 4, &props, bmp.put())) || !bmp) {
        return nullptr;
    }

    D2D1_BITMAP_BRUSH_PROPERTIES bbp{};
    bbp.extendModeX = D2D1_EXTEND_MODE_WRAP;
    bbp.extendModeY = D2D1_EXTEND_MODE_WRAP;
    bbp.interpolationMode = D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR;
    if (FAILED(d2dContext_->CreateBitmapBrush(bmp.get(), &bbp, nullptr, slot.put()))) {
        slot.reset();
        return nullptr;
    }
    return slot.get();
}

// --- v5 THICK OPTICAL REFRACTIVE LIQUID-GLASS & STRONG NEUMORPHISM PRIMITIVES ---

void GlassRenderer::drawCrystalSlab(const GlassLayout& layout, const GlassPalette& p) {
    if (shaderBacked_) return;
    const DipRect& r = layout.slabRect;
    const float rad = layout.slabRadius;
    const auto slabRR = toRounded(r, rad);

    ComPtr<ID2D1RoundedRectangleGeometry> slabGeo;
    d2dFactory_->CreateRoundedRectangleGeometry(slabRR, slabGeo.put());

    // 1. Soft neutral macOS window drop shadow strictly OUTSIDE slabRect (no neon skirt or caustic spill)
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

        const float gScale = std::clamp((layout.height - r.bottom) / 24.0f, 0.12f, 1.0f);
        for (int s = 5; s >= 1; --s) {
            const float sp = static_cast<float>(s) * 1.8f * gScale;
            const float dy = (2.0f + static_cast<float>(s) * 1.6f) * gScale;
            DipRect sh{
                std::max(1.0f, r.left - sp * 0.40f),
                std::max(1.0f, r.top + dy - sp * 0.30f),
                std::min(layout.width - 1.0f, r.right + sp * 0.40f),
                std::min(layout.height - 1.0f, r.bottom + dy + sp * 0.45f)
            };
            ColorRgba sc = p.slabShadow;
            sc.a *= (0.30f / static_cast<float>(s + 1));
            ComPtr<ID2D1SolidColorBrush> sb;
            if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(sc), sb.put()))) {
                fillExcluded(toRounded(sh, rad + sp * 0.25f), sb.get());
            }
        }
    }

    // 2. Clean neutral frosted interior wash + delicate 1px satin micro-grain
    D2D1_GRADIENT_STOP wStops[3] = {
        {0.0f, toD2D(p.slabWashTopLeft)},
        {0.5f, toD2D(p.slabWashMid)},
        {1.0f, toD2D(p.slabWashBottomRight)}
    };
    ComPtr<ID2D1GradientStopCollection> wCol;
    ComPtr<ID2D1LinearGradientBrush> wGrad;
    if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(wStops, 3, wCol.put()))
        && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.left, r.bottom)),
            wCol.get(), wGrad.put()))) {
        d2dContext_->FillRoundedRectangle(slabRR, wGrad.get());
    }
    if (!p.highContrast) {
        if (ID2D1BitmapBrush* grainBrush = ensureFrostedGrainBrush(p.isDark)) {
            const float invScale = 96.0f / static_cast<float>(std::max(96, dpi_));
            grainBrush->SetTransform(D2D1::Matrix3x2F::Scale(invScale, invScale));
            d2dContext_->FillRoundedRectangle(slabRR, grainBrush);
        }
    }

    // 3. Restrained 1px macOS glass hairline border (outer separator + subtle inner top catchlight)
    if (!p.highContrast) {
        ComPtr<ID2D1SolidColorBrush> outerB, innerB;
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(
                D2D1::ColorF(0.0f, 0.0f, 0.0f, p.isDark ? 0.42f : 0.11f), outerB.put()))) {
            d2dContext_->DrawRoundedRectangle(slabRR, outerB.get(), 1.0f);
        }
        D2D1_GRADIENT_STOP eStops[2] = {
            {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, p.isDark ? 0.24f : 0.80f)},
            {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, p.isDark ? 0.10f : 0.42f)}
        };
        ComPtr<ID2D1GradientStopCollection> eCol;
        ComPtr<ID2D1LinearGradientBrush> eGrad;
        if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(eStops, 2, eCol.put()))
            && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.left, r.bottom)),
                eCol.get(), eGrad.put()))) {
            DipRect inR{r.left + 1.0f, r.top + 1.0f, r.right - 1.0f, r.bottom - 1.0f};
            d2dContext_->DrawRoundedRectangle(toRounded(inR, std::max(1.0f, rad - 1.0f)), eGrad.get(), 1.0f);
        }
    } else {
        ComPtr<ID2D1SolidColorBrush> hc;
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(p.litEdge), hc.put()))) {
            d2dContext_->DrawRoundedRectangle(slabRR, hc.get(), 2.0f);
        }
    }
}

void GlassRenderer::drawThickGlassPanel(const DipRect& baseRect, float radius,
                                        bool hovered, bool pressed, bool accentGlow, const GlassPalette& p) {
    if (baseRect.empty() || !d2dContext_) return;
    const float travel = pressed ? 0.8f : 0.0f;
    DipRect r{baseRect.left, baseRect.top + travel, baseRect.right, baseRect.bottom + travel};
    const auto rr = toRounded(r, radius);

    // Restrained macOS translucent card / pill / keycap surface (zero neon glow or thick bevel)
    const ColorRgba fill = cardFillForState(p, hovered, pressed, accentGlow);
    ComPtr<ID2D1SolidColorBrush> bgB;
    if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(fill), bgB.put()))) {
        d2dContext_->FillRoundedRectangle(rr, bgB.get());
    }

    if (!p.highContrast) {
        ComPtr<ID2D1SolidColorBrush> rimB;
        const ColorRgba rimCol = p.isDark
            ? ColorRgba{1.0f, 1.0f, 1.0f, hovered ? 0.18f : (accentGlow ? 0.14f : 0.11f)}
            : ColorRgba{0.0f, 0.0f, 0.0f, hovered ? 0.13f : 0.085f};
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(rimCol), rimB.put()))) {
            d2dContext_->DrawRoundedRectangle(rr, rimB.get(), 1.0f);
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
        // Ultra-subtle micro-backing for calm frosted glass without fuzzy glow
        ColorRgba hc = p.textBackplate;
        hc.a *= p.isDark ? 0.08f : 0.12f;
        ComPtr<ID2D1SolidColorBrush> haloB;
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(hc), haloB.put()))) {
            static constexpr float kOff[4][2] = {
                {-0.6f, 0.0f}, {0.6f, 0.0f}, {0.0f, -0.6f}, {0.0f, 0.6f}
            };
            for (const auto& o : kOff) {
                DipRect hr{rect.left + o[0], rect.top + o[1], rect.right + o[0], rect.bottom + o[1]};
                d2dContext_->DrawTextW(str, len, fmt, toD2D(hr), haloB.get());
            }
        }
    }
    d2dContext_->DrawTextW(str, len, fmt, toD2D(rect), fg);
}

void GlassRenderer::drawFittedSingleLineText(std::wstring_view text, const DipRect& rect, float startFontDip,
                                             DWRITE_FONT_WEIGHT weight, ID2D1Brush* fg, const GlassPalette& p) {
    if (text.empty() || rect.empty() || !d2dContext_ || !dwriteFactory_ || !fg) return;
    ComPtr<IDWriteTextFormat> fmt;
    ComPtr<IDWriteTextLayout> layout;
    SingleLineFitMetrics metrics{};
    if (!fitSingleLineFormatDWrite(dwriteFactory_.get(), preferredUiFontFamily(dwriteFactory_.get()),
                                   weight, text, rect.width(), rect.height(), startFontDip,
                                   fmt.put(), layout.put(), metrics, true) || !layout) {
        return;
    }
    if (!p.highContrast && p.transparent) {
        ColorRgba hc = p.textBackplate;
        hc.a *= p.isDark ? 0.08f : 0.12f;
        ComPtr<ID2D1SolidColorBrush> haloB;
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(hc), haloB.put()))) {
            static constexpr float kOff[4][2] = {
                {-0.6f, 0.0f}, {0.6f, 0.0f}, {0.0f, -0.6f}, {0.0f, 0.6f}
            };
            for (const auto& o : kOff) {
                d2dContext_->DrawTextLayout(D2D1::Point2F(rect.left + o[0], rect.top + o[1]),
                                            layout.get(), haloB.get());
            }
        }
    }
    d2dContext_->DrawTextLayout(D2D1::Point2F(rect.left, rect.top), layout.get(), fg);
}

void GlassRenderer::drawCrystalSwitch(const DipRect& swR, bool on, bool indeterminate, float pos,
                                      bool hovered, bool focused, const GlassPalette& p) {
    if (swR.empty() || !d2dContext_) return;
    const float swRadius = swR.height() * 0.5f;
    const auto rr = toRounded(swR, swRadius);

    // 1. Clean native macOS capsule track (drawn by HLSL when shaderBacked_)
    if (!shaderBacked_) {
        if (p.highContrast) {
            ComPtr<ID2D1SolidColorBrush> bgB, rimB;
            if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(on ? p.modeSelectedFill : p.controlFill), bgB.put()))) {
                d2dContext_->FillRoundedRectangle(rr, bgB.get());
            }
            if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(hovered ? p.litEdge : p.hairlineBorder), rimB.put()))) {
                d2dContext_->DrawRoundedRectangle(rr, rimB.get(), 1.8f);
            }
        } else {
            if (on) {
                const float lift = hovered ? 0.04f : 0.0f;
                D2D1_GRADIENT_STOP onStops[2] = {
                    {0.0f, D2D1::ColorF(std::min(1.0f, 0.055f + lift), std::min(1.0f, 0.535f + lift), 1.000f, 0.95f)},
                    {1.0f, D2D1::ColorF(std::min(1.0f, 0.000f + lift), std::min(1.0f, 0.445f + lift),
                                        std::min(1.0f, 0.920f + lift), 0.95f)}
                };
                ComPtr<ID2D1GradientStopCollection> onCol;
                ComPtr<ID2D1LinearGradientBrush> onGrad;
                if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(onStops, 2, onCol.put()))
                    && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                        D2D1::LinearGradientBrushProperties(D2D1::Point2F(swR.left, swR.top),
                                                            D2D1::Point2F(swR.left, swR.bottom)),
                        onCol.get(), onGrad.put()))) {
                    d2dContext_->FillRoundedRectangle(rr, onGrad.get());
                }
            } else {
                const ColorRgba offCol = p.isDark
                    ? ColorRgba{1.0f, 1.0f, 1.0f, hovered ? 0.22f : 0.16f}
                    : ColorRgba{0.0f, 0.0f, 0.0f, hovered ? 0.16f : 0.11f};
                ComPtr<ID2D1SolidColorBrush> offB;
                if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(offCol), offB.put()))) {
                    d2dContext_->FillRoundedRectangle(rr, offB.get());
                }
            }
            ComPtr<ID2D1SolidColorBrush> rimB;
            const ColorRgba rimCol = p.isDark ? ColorRgba{1.0f, 1.0f, 1.0f, 0.12f}
                                              : ColorRgba{0.0f, 0.0f, 0.0f, 0.08f};
            if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(rimCol), rimB.put()))) {
                d2dContext_->DrawRoundedRectangle(rr, rimB.get(), 1.0f);
            }
        }
    }

    // 2. Crisp native macOS solid white circular thumb
    const float knobPad = 2.5f;
    const float knobR = std::max(3.5f, (swR.height() - 2.0f * knobPad) * 0.5f);
    const float travel = std::max(0.0f, swR.width() - 2.0f * knobPad - knobR * 2.0f);
    const float clampedPos = std::clamp(pos, 0.0f, 1.0f);
    const float knobCx = swR.left + knobPad + knobR + travel * clampedPos;
    const float knobCy = swR.centerY();
    if (p.highContrast) {
        ComPtr<ID2D1SolidColorBrush> kb;
        const ColorRgba kc = on ? p.textOnAccent : controlForegroundColor(p);
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(kc), kb.put()))) {
            d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobCx, knobCy), knobR, knobR), kb.get());
        }
    } else if (indeterminate) {
        ComPtr<ID2D1SolidColorBrush> kb;
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(p.warningAccent), kb.put()))) {
            d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobCx, knobCy), knobR, knobR), kb.get());
        }
    } else {
        ComPtr<ID2D1SolidColorBrush> shB, knobB, outlineB;
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, p.isDark ? 0.30f : 0.18f), shB.put()))) {
            d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobCx, knobCy + 1.0f), knobR + 0.3f, knobR + 0.3f), shB.get());
        }
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.99f), knobB.put()))) {
            d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(knobCx, knobCy), knobR, knobR), knobB.get());
        }
        if (!p.isDark && SUCCEEDED(d2dContext_->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.08f), outlineB.put()))) {
            d2dContext_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(knobCx, knobCy), knobR, knobR), outlineB.get(), 0.75f);
        }
    }
    if (focused) {
        drawFocusOutline(swR, swRadius, p);
    }
}

void GlassRenderer::drawLockSummaryCard(const GlassViewModel& vm, const GlassLayout& layout,
                                        const GlassPalette& p, ID2D1Brush* cardPrimaryB,
                                        ID2D1Brush* cardSecondaryB, ID2D1Brush* controlTextB) {
    const DipRect& r = layout.lockSummaryRect;
    if (r.empty() || !d2dContext_) return;
    const float rad = layout.micro ? 8.0f : (layout.compact ? 16.0f : 26.0f);
    const bool hov = (vm.hovered == HitTarget::lockSummaryCard);
    const bool prs = (vm.pressed == HitTarget::lockSummaryCard);
    const float travel = prs ? 1.2f : 0.0f;
    DipRect card{r.left, r.top + travel, r.right, r.bottom + travel};

    // Sculpted pillowed thick-glass summary card (drawn by HLSL when shaderBacked_!)
    if (!shaderBacked_) {
        drawThickGlassPanel(r, rad, hov, prs, true, p);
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
    const ColorRgba iconCol = p.highContrast ? selectedCardForegroundColor(p) : p.accentIcon;

    float iconX = card.left + padX;
    if (vm.targets.keyboard) {
        drawKeyboardIcon(iconX + 12.0f, iconY, layout.compact ? 20.0f : 24.0f, iconCol);
        iconX += layout.compact ? 30.0f : 36.0f;
    }
    if (vm.targets.pointer) {
        drawMouseIcon(iconX + 8.0f, iconY, layout.compact ? 15.0f : 18.0f, iconCol);
    }

    // Top-right auto-unlock duration badge (uses controlFill -> controlForegroundColor)
    const wchar_t* durText = vm.targets.pointer ? L"Auto-unlock 01:00" : L"Auto-unlock 10:00";
    DipRect durR{card.right - padX - 134.0f, card.top + padTop + 1.0f, card.right - padX, card.top + padTop + 23.0f};
    drawGlassPill(durR, 11.0f, false, false, p);
    drawOpticalText(durText, fmtCaption_.get(), durR, controlTextB, p);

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
                                     const GlassPalette& p, ID2D1Brush* controlPrimaryB,
                                     ID2D1Brush* controlSecondaryB, ID2D1Brush* textMutedB,
                                     ID2D1Brush* selectedPrimaryB, ID2D1Brush* warnB) {
    if (layout.settingsViewportRect.empty() || !d2dContext_) return;
    const float rad = layout.micro ? 8.0f : (layout.compact ? 12.0f : 16.0f);
    ID2D1Brush* const cardWarnB = (!p.highContrast && warnB) ? warnB : controlPrimaryB;

    d2dContext_->PushAxisAlignedClip(toD2D(layout.settingsViewportRect), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    // Card 1: What to Lock
    drawGlassPill(layout.lockCardRect, rad, false, false, p);
    drawOpticalText(L"What to Lock", layout.micro ? fmtCaption_.get() : fmtCardTitle_.get(),
                    layout.lockCardHeaderRect, controlPrimaryB, p);

    const auto drawLockRow = [&](const DipRect& textR, const DipRect& swR,
                                 const wchar_t* label, const wchar_t* desc,
                                 bool checked, HitTarget target) {
        if (layout.micro || layout.compact) {
            drawOpticalText(label, layout.micro ? fmtCaption_.get() : fmtBody_.get(), textR, controlPrimaryB, p);
        } else {
            const float mid = textR.top + textR.height() * 0.50f;
            DipRect lblR{textR.left, textR.top + 1.0f, textR.right, mid + 2.0f};
            DipRect subR{textR.left, mid, textR.right, textR.bottom - 1.0f};
            drawOpticalText(label, fmtBody_.get(), lblR, controlPrimaryB, p);
            if (subR.height() >= 12.0f) {
                drawOpticalText(desc, fmtBody_.get(), subR, controlSecondaryB, p);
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
                        vm.lockNoteError ? cardWarnB : controlSecondaryB, p);
    }

    // Card 2: Lock & Unlock Shortcut
    drawGlassPill(layout.shortcutCardRect, rad, false, false, p);
    drawOpticalText(layout.micro ? L"Shortcut" : L"Lock & Unlock Shortcut (hold 2s to unlock)",
                    layout.micro ? fmtCaption_.get() : fmtCardTitle_.get(),
                    layout.shortcutHeaderRect, controlPrimaryB, p);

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
            drawOpticalText(L"Press shortcut...", fmtBody_.get(), pr, controlSecondaryB, p);
        } else if (!layout.micro && !displayParts.empty()) {
            const float kh = std::min(24.0f, std::max(16.0f, layout.shortcutWellRect.height() - 10.0f));
            drawMiniKeycapRow(layout.shortcutWellRect.left + 10.0f,
                              layout.shortcutWellRect.centerY() - kh * 0.5f,
                              kh, displayParts, p, false, vm.recordingShortcut);
        } else {
            drawOpticalText(vm.shortcutLabel.c_str(), fmtCaption_.get(), layout.shortcutWellRect, controlPrimaryB, p);
        }
    }

    // Record / Cancel button
    {
        const bool hov = (vm.hovered == HitTarget::shortcutRecordButton);
        const bool prs = (vm.pressed == HitTarget::shortcutRecordButton);
        drawGlassPill(layout.shortcutRecordRect, 10.0f, hov || vm.recordingShortcut, prs, p);
        drawOpticalText(vm.recordingShortcut ? L"Cancel" : (layout.micro ? L"Edit" : L"Change"),
                        fmtCaption_.get(), layout.shortcutRecordRect, controlPrimaryB, p);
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
                        enabled ? controlPrimaryB : textMutedB, p);
        if (vm.showFocusRing && vm.focused == HitTarget::shortcutResetButton) {
            drawFocusOutline(layout.shortcutResetRect, 10.0f, p);
        }
    }

    if (!layout.shortcutFeedbackRect.empty() && !vm.shortcutFeedback.empty()) {
        drawOpticalText(vm.shortcutFeedback.c_str(), fmtBody_.get(), layout.shortcutFeedbackRect,
                        vm.shortcutFeedbackError ? cardWarnB : controlSecondaryB, p);
    }

    // Card 3: Launch at Login
    drawGlassPill(layout.autoStartCardRect, rad, false, false, p);
    if (!layout.micro) {
        const float textBlockH = 38.0f;
        const float textStartY = layout.autoStartTextRect.top
            + std::max(0.0f, (layout.autoStartTextRect.height() - textBlockH) * 0.5f);
        DipRect lblR{layout.autoStartTextRect.left, textStartY,
                     layout.autoStartTextRect.right, textStartY + 20.0f};
        drawOpticalText(L"Launch at Login", fmtCardTitle_.get(), lblR, controlPrimaryB, p);
        DipRect subR{layout.autoStartTextRect.left, lblR.bottom + 2.0f,
                     layout.autoStartTextRect.right, std::min(layout.autoStartTextRect.bottom, lblR.bottom + 20.0f)};
        if (!subR.empty()) {
            const bool isAlert = (vm.autoStartState == AutoStartVisualState::disabledByWindows
                               || vm.autoStartState == AutoStartVisualState::indeterminate);
            drawOpticalText(vm.autoStartSubtext.c_str(), fmtBody_.get(), subR,
                            isAlert ? cardWarnB : controlSecondaryB, p);
        }
    } else {
        drawOpticalText(L"Startup", fmtCaption_.get(), layout.autoStartTextRect, controlPrimaryB, p);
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
        if (!shaderBacked_) {
            drawThickGlassPanel(layout.startupSettingsRect, 8.0f, hov, false, true, p);
        }
        drawOpticalText(L"Open Startup Settings", fmtCaption_.get(), layout.startupSettingsRect,
                        selectedPrimaryB, p);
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
    const float travel = (enabled && pressed) ? 1.0f : 0.0f;
    DipRect r{baseRect.left, baseRect.top + travel, baseRect.right, baseRect.bottom + travel};
    const float pillR = std::min(r.height() * 0.5f, std::max(radius, r.height() * 0.5f));
    const auto rr = toRounded(r, pillR);

    if (!shaderBacked_) {
        // Clean native macOS accent pill (matching HLSL ctaRect, zero colored caustic spill)
        if (enabled && !p.highContrast) {
            ComPtr<ID2D1SolidColorBrush> shB;
            if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(
                    D2D1::ColorF(0.0f, 0.0f, 0.0f, pressed ? 0.10f : (p.isDark ? 0.24f : 0.14f)), shB.put()))) {
                DipRect sh{r.left, r.top + (pressed ? 1.5f : 3.0f), r.right, r.bottom + (pressed ? 1.5f : 3.5f)};
                d2dContext_->FillRoundedRectangle(toRounded(sh, pillR), shB.get());
            }

            const D2D1_COLOR_F topC = pressed ? D2D1::ColorF(0.024f, 0.190f, 0.505f, 0.96f)
                                    : (hovered ? D2D1::ColorF(0.050f, 0.295f, 0.680f, 0.96f)
                                               : D2D1::ColorF(0.036f, 0.260f, 0.625f, 0.96f));
            const D2D1_COLOR_F botC = pressed ? D2D1::ColorF(0.018f, 0.155f, 0.440f, 0.96f)
                                    : (hovered ? D2D1::ColorF(0.034f, 0.235f, 0.585f, 0.96f)
                                               : D2D1::ColorF(0.024f, 0.200f, 0.535f, 0.96f));
            D2D1_GRADIENT_STOP gStops[2] = {{0.0f, topC}, {1.0f, botC}};
            ComPtr<ID2D1GradientStopCollection> gCol;
            ComPtr<ID2D1LinearGradientBrush> gGrad;
            if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(gStops, 2, gCol.put()))
                && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.left, r.bottom)),
                    gCol.get(), gGrad.put()))) {
                d2dContext_->FillRoundedRectangle(rr, gGrad.get());
            }

            D2D1_GRADIENT_STOP rStops[2] = {
                {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.26f)},
                {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.08f)}
            };
            ComPtr<ID2D1GradientStopCollection> rCol;
            ComPtr<ID2D1LinearGradientBrush> rGrad;
            if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(rStops, 2, rCol.put()))
                && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.left, r.bottom)),
                    rCol.get(), rGrad.put()))) {
                d2dContext_->DrawRoundedRectangle(rr, rGrad.get(), 1.0f);
            }
        } else {
            ColorRgba fill = enabled ? (hovered ? p.ctaGlassHoverFill : p.ctaGlassFill) : p.controlFill;
            ComPtr<ID2D1SolidColorBrush> bgB;
            if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(fill), bgB.put()))) {
                d2dContext_->FillRoundedRectangle(rr, bgB.get());
            }
            if (p.highContrast) {
                ComPtr<ID2D1SolidColorBrush> hc;
                if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(p.litEdge), hc.put()))) {
                    d2dContext_->DrawRoundedRectangle(rr, hc.get(), 1.8f);
                }
            }
        }
    }

    auto* labelFormat = usesCaptionForPrimaryAction(baseRect) ? fmtCaption_.get() : fmtCta_.get();
    if (labelFormat && !label.empty()) {
        if (enabled && !p.highContrast) {
            ComPtr<ID2D1SolidColorBrush> shTxt;
            if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.22f), shTxt.put()))) {
                DipRect sr{r.left, r.top + 0.75f, r.right, r.bottom + 0.75f};
                d2dContext_->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()),
                                       labelFormat, toD2D(sr), shTxt.get());
            }
        }
        ComPtr<ID2D1SolidColorBrush> txtB;
        if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(enabled ? p.textOnAccent : p.textMuted), txtB.put()))) {
            d2dContext_->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()),
                                   labelFormat, toD2D(r), txtB.get());
        }
    }
}

void GlassRenderer::drawGlassPill(const DipRect& baseRect, float radius, bool hovered, bool pressed,
                                  const GlassPalette& p) {
    if (shaderBacked_) return;
    drawThickGlassPanel(baseRect, radius, hovered, pressed, false, p);
}

void GlassRenderer::drawRoundGlassButton(const DipRect& baseRect, bool hovered, bool pressed,
                                         const GlassPalette& p) {
    if (shaderBacked_ || baseRect.empty() || !d2dContext_) return;
    const float travel = pressed ? 0.8f : 0.0f;
    const float cx = baseRect.centerX();
    const float cy = baseRect.centerY() + travel;
    const float r = std::min(baseRect.width(), baseRect.height()) * 0.5f;

    // Clean flat macOS circular toolbar button (matching HLSL roundBtns)
    const ColorRgba fill = p.highContrast
        ? (hovered ? p.controlHoverFill : p.controlFill)
        : (p.isDark
            ? ColorRgba{1.0f, 1.0f, 1.0f, pressed ? 0.18f : (hovered ? 0.14f : 0.07f)}
            : ColorRgba{0.0f, 0.0f, 0.0f, pressed ? 0.12f : (hovered ? 0.085f : 0.045f)});
    ComPtr<ID2D1SolidColorBrush> bgB;
    if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(fill), bgB.put()))) {
        d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r, r), bgB.get());
    }

    const ColorRgba rimCol = p.highContrast
        ? (hovered ? p.litEdge : p.hairlineBorder)
        : (p.isDark ? ColorRgba{1.0f, 1.0f, 1.0f, 0.12f} : ColorRgba{0.0f, 0.0f, 0.0f, 0.08f});
    ComPtr<ID2D1SolidColorBrush> rimB;
    if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(rimCol), rimB.put()))) {
        d2dContext_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), r - 0.5f, r - 0.5f),
                                 rimB.get(), p.highContrast ? 1.8f : 1.0f);
    }
}

void GlassRenderer::drawLiquidCrystalSphere(const GlassViewModel& vm, const GlassLayout& layout,
                                            const GlassPalette& p, ID2D1Brush* textPrimaryB,
                                            ID2D1Brush* textSecondaryB) {
    if (shaderBacked_) {
        // HLSL already rendered the clean macOS frosted dial face, ambient glow, progress ring & droplet bead.
        drawLiquidSphereForeground(vm, layout, p, textPrimaryB, textSecondaryB);
        return;
    }

    const float cx = layout.dialCenterX;
    const float cy = layout.dialCenterY;
    const float R = layout.dialOuterRadius;
    const bool isLocked = (vm.phase == Phase::locked);
    const float q = isLocked ? std::clamp(vm.remainingRatio, 0.0f, 1.0f) : 1.0f;
    const OrbRingMetrics ring = computeOrbRingMetrics(R, layout.micro);
    const float strokeW = ring.strokeWidth;
    const float halfW = strokeW * 0.5f;
    const float ringR = ring.ringRadius;
    const float urg = std::clamp(vm.urgencyMix, 0.0f, 1.0f);
    const auto smoothstep01 = [](float edge0, float edge1, float x) -> float {
        const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    const float urgBlend = smoothstep01(0.0f, kOrbUrgencyBlendEnd, urg);

    // 1. Subtle frosted dial face + macOS ambient inner radial glow + crisp 1px outer hairline
    ComPtr<ID2D1SolidColorBrush> cavityB;
    if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(p.sphereCavity), cavityB.put()))) {
        d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), R, R), cavityB.get());
    }
    if (!p.highContrast) {
        const float cavityR = std::max(1.0f, ringR - halfW);
        const ColorRgba glowNorm = p.isDark ? ColorRgba{0.08f, 0.38f, 0.72f, kOrbInnerGlowDarkAlpha}
                                            : ColorRgba{0.45f, 0.80f, 1.00f, kOrbInnerGlowLightAlpha};
        const ColorRgba glowUrg  = p.isDark ? ColorRgba{0.68f, 0.26f, 0.12f, kOrbInnerGlowDarkAlpha}
                                            : ColorRgba{1.00f, 0.74f, 0.42f, kOrbInnerGlowLightAlpha};
        const ColorRgba glowCenter = ColorRgba::lerp(glowNorm, glowUrg, urgBlend);
        ColorRgba glowMid = glowCenter;
        glowMid.a *= 0.35f;
        ColorRgba glowEdge = glowCenter;
        glowEdge.a = 0.0f;
        D2D1_GRADIENT_STOP glowStops[3] = {
            {0.0f, toD2D(glowCenter)},
            {0.55f, toD2D(glowMid)},
            {1.0f, toD2D(glowEdge)}
        };
        ComPtr<ID2D1GradientStopCollection> glowCol;
        ComPtr<ID2D1RadialGradientBrush> glowGrad;
        if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(glowStops, 3, glowCol.put()))
            && SUCCEEDED(d2dContext_->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties(D2D1::Point2F(cx, cy), D2D1::Point2F(0.0f, 0.0f),
                                                    cavityR, cavityR),
                glowCol.get(), glowGrad.put()))) {
            d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), cavityR, cavityR), glowGrad.get());
        }
    }

    ComPtr<ID2D1SolidColorBrush> faceRimB;
    const ColorRgba faceRimCol = p.highContrast ? p.litEdge
        : (p.isDark ? ColorRgba{1.0f, 1.0f, 1.0f, 0.08f} : ColorRgba{0.0f, 0.0f, 0.0f, 0.06f});
    if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(faceRimCol), faceRimB.put()))) {
        d2dContext_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), R - 0.5f, R - 0.5f),
                                 faceRimB.get(), p.highContrast ? 2.0f : 1.0f);
    }

    // 2. Clean macOS circular progress track + clockwise rounded-cap accent arc starting at 12 o'clock
    ComPtr<ID2D1SolidColorBrush> trackB;
    const ColorRgba trackCol = p.highContrast ? p.hairlineBorder
        : (p.isDark ? ColorRgba{1.0f, 1.0f, 1.0f, 0.10f} : ColorRgba{0.0f, 0.0f, 0.0f, 0.075f});
    if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(trackCol), trackB.put()))) {
        d2dContext_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), ringR, ringR),
                                 trackB.get(), p.highContrast ? 1.5f : strokeW);
    }

    if (q > 1e-6f) {
        ComPtr<ID2D1Brush> arcBrush;
        ColorRgba arcStop0 = p.progressArcNormal;
        ColorRgba arcStop1 = p.progressArcNormal;
        if (p.highContrast) {
            const ColorRgba hcCol = (urg > 0.5f) ? p.progressArcUrgent : p.progressArcNormal;
            ComPtr<ID2D1SolidColorBrush> hcArc;
            if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(hcCol), hcArc.put()))) {
                arcBrush.reset(hcArc.get());
                arcBrush->AddRef();
            }
        } else {
            const ColorRgba norm0 = p.isDark ? ColorRgba{0.06f, 0.54f, 1.00f, 0.96f}
                                             : ColorRgba{0.00f, 0.48f, 1.00f, 0.96f};
            const ColorRgba norm1 = p.isDark ? ColorRgba{0.24f, 0.78f, 0.98f, 0.96f}
                                             : ColorRgba{0.14f, 0.66f, 0.98f, 0.96f};
            const ColorRgba urgBase = ColorRgba::lerp(ColorRgba{1.00f, 0.62f, 0.04f, 0.96f},
                                                      ColorRgba{1.00f, 0.25f, 0.20f, 0.96f},
                                                      smoothstep01(0.20f, 1.0f, urg));
            const ColorRgba urg0{std::min(1.0f, urgBase.r * 1.02f), std::min(1.0f, urgBase.g * 1.02f),
                                 std::min(1.0f, urgBase.b * 1.02f), 0.96f};
            const ColorRgba urg1{urgBase.r * 0.95f, urgBase.g * 0.95f, urgBase.b * 0.95f, 0.96f};
            arcStop0 = ColorRgba::lerp(norm0, urg0, urgBlend);
            arcStop1 = ColorRgba::lerp(norm1, urg1, urgBlend);
            D2D1_GRADIENT_STOP aStops[2] = {
                {0.0f, toD2D(arcStop0)},
                {1.0f, toD2D(arcStop1)}
            };
            ComPtr<ID2D1GradientStopCollection> aCol;
            ComPtr<ID2D1LinearGradientBrush> aGrad;
            if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(aStops, 2, aCol.put()))
                && SUCCEEDED(d2dContext_->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties(
                        D2D1::Point2F(cx - ringR * 0.5f, cy - ringR * 0.866f),
                        D2D1::Point2F(cx + ringR * 0.5f, cy + ringR * 0.866f)),
                    aCol.get(), aGrad.put()))) {
                arcBrush.reset(aGrad.get());
                arcBrush->AddRef();
            }
        }

        const float sweep = q * 2.0f * kPi;
        if (arcBrush) {
            if (q >= kOrbBeadMaxFrac) {
                d2dContext_->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), ringR, ringR),
                                         arcBrush.get(), strokeW);
            } else if (sweep < 0.004f) {
                d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy - ringR),
                                                       halfW, halfW),
                                         arcBrush.get());
            } else {
                const D2D1_POINT_2F p0{cx, cy - ringR};
                const D2D1_POINT_2F p1{cx + ringR * std::sin(sweep), cy - ringR * std::cos(sweep)};
                ComPtr<ID2D1PathGeometry> arcGeo;
                ComPtr<ID2D1GeometrySink> sink;
                ComPtr<ID2D1StrokeStyle> roundCap;
                const D2D1_STROKE_STYLE_PROPERTIES sp = D2D1::StrokeStyleProperties(
                    D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND);
                d2dFactory_->CreateStrokeStyle(&sp, nullptr, 0, roundCap.put());
                if (SUCCEEDED(d2dFactory_->CreatePathGeometry(arcGeo.put()))
                    && SUCCEEDED(arcGeo->Open(sink.put()))) {
                    sink->BeginFigure(p0, D2D1_FIGURE_BEGIN_HOLLOW);
                    sink->AddArc(D2D1::ArcSegment(
                        p1, D2D1::SizeF(ringR, ringR), 0.0f,
                        D2D1_SWEEP_DIRECTION_CLOCKWISE,
                        (sweep > kPi) ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
                    sink->EndFigure(D2D1_FIGURE_END_OPEN);
                    sink->Close();
                    d2dContext_->DrawGeometry(arcGeo.get(), arcBrush.get(), strokeW, roundCap.get());
                }
            }
        }

        // macOS-aligned leading-edge luminous white droplet bead (omitted in High Contrast)
        if (!p.highContrast && isLocked && q > kOrbBeadMinFrac && q < kOrbBeadMaxFrac) {
            const float tipX = cx + ringR * std::sin(sweep);
            const float tipY = cy - ringR * std::cos(sweep);
            const float tipGradT = std::clamp(((tipX - cx) * 0.5f + (tipY - cy) * 0.866f + ringR)
                                              / std::max(1.0f, 2.0f * ringR), 0.0f, 1.0f);
            const ColorRgba tipCol = ColorRgba::lerp(arcStop0, arcStop1, tipGradT);
            const ColorRgba haloCol = ColorRgba::lerp(tipCol, ColorRgba{1.0f, 1.0f, 1.0f, 1.0f}, kOrbBeadHaloWhiteMix);
            const float haloR = std::max(kOrbBeadHaloMinRadiusDip, halfW * kOrbBeadHaloRadiusScale);
            const float haloPeakA = p.isDark ? kOrbBeadHaloDarkAlpha : kOrbBeadHaloLightAlpha;
            D2D1_GRADIENT_STOP hStops[3] = {
                {0.0f, D2D1::ColorF(haloCol.r, haloCol.g, haloCol.b, haloPeakA)},
                {0.42f, D2D1::ColorF(haloCol.r, haloCol.g, haloCol.b, haloPeakA * 0.35f)},
                {1.0f, D2D1::ColorF(haloCol.r, haloCol.g, haloCol.b, 0.0f)}
            };
            ComPtr<ID2D1GradientStopCollection> hCol;
            ComPtr<ID2D1RadialGradientBrush> hGrad;
            if (SUCCEEDED(d2dContext_->CreateGradientStopCollection(hStops, 3, hCol.put()))
                && SUCCEEDED(d2dContext_->CreateRadialGradientBrush(
                    D2D1::RadialGradientBrushProperties(D2D1::Point2F(tipX, tipY), D2D1::Point2F(0.0f, 0.0f),
                                                        haloR, haloR),
                    hCol.get(), hGrad.put()))) {
                d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tipX, tipY), haloR, haloR), hGrad.get());
            }
            const float beadR = std::max(layout.micro ? kOrbBeadMicroMinCoreRadiusDip : kOrbBeadMinCoreRadiusDip,
                                         halfW * kOrbBeadCoreRatio);
            ComPtr<ID2D1SolidColorBrush> beadB;
            if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.98f), beadB.put()))) {
                d2dContext_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(tipX, tipY), beadR, beadR), beadB.get());
            }
        }
    }

    // 3. Crisp centered countdown numerals + secondary subtitle
    drawLiquidSphereForeground(vm, layout, p, textPrimaryB, textSecondaryB);
}

void GlassRenderer::drawLiquidSphereForeground(const GlassViewModel& vm, const GlassLayout& layout,
                                               const GlassPalette& p, ID2D1Brush* textPrimaryB,
                                               ID2D1Brush* textSecondaryB) {
    if (!d2dContext_ || !dwriteFactory_) return;
    if (vm.phase == Phase::locked) {
        if (fmtCountdown_ && textPrimaryB && !layout.countdownTextRect.empty()) {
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
                d2dContext_->DrawTextLayout(
                    D2D1::Point2F(layout.countdownTextRect.left + countdownInkOffsetX_,
                                  layout.countdownTextRect.top + countdownInkOffsetY_),
                    numLayout.get(), textPrimaryB);
            }
        }
    } else if (textPrimaryB && !layout.countdownTextRect.empty()) {
        constexpr std::wstring_view kPrepText = kOrbPreparingText;
        const wchar_t* family = preferredDisplayFontFamily(dwriteFactory_.get());
        const float boxW = layout.countdownTextRect.width();
        const float boxH = layout.countdownTextRect.height();
        const float startPrepDip = layout.micro ? kOrbPreparingMicroFontDip
            : (layout.compact ? kOrbPreparingCompactFontDip : kOrbPreparingNominalFontDip);

        bool drewSingleLine = false;
        {
            ComPtr<IDWriteTextFormat> prepFmt;
            CountdownFitMetrics prepFit{};
            if (fitCountdownFormatDWrite(dwriteFactory_.get(), nullptr, family,
                                         boxW, boxH,
                                         startPrepDip,
                                         layout.dialCenterX, layout.dialCenterY,
                                         layout.countdownTextRect, layout.dialInnerClearRadius,
                                         prepFmt.put(), prepFit, kPrepText)
                && prepFmt && prepFit.fitsBox && prepFit.fitsCircle) {
                ComPtr<IDWriteTextLayout> prepLayout;
                if (SUCCEEDED(dwriteFactory_->CreateTextLayout(
                        kPrepText.data(), static_cast<UINT32>(kPrepText.size()),
                        prepFmt.get(), boxW, boxH, prepLayout.put())) && prepLayout) {
                    d2dContext_->DrawTextLayout(
                        D2D1::Point2F(layout.countdownTextRect.left + prepFit.inkOffsetX,
                                      layout.countdownTextRect.top + prepFit.inkOffsetY),
                        prepLayout.get(), textPrimaryB);
                    drewSingleLine = true;
                }
            }
        }

        if (!drewSingleLine) {
            float prepSize = startPrepDip;
            ComPtr<IDWriteTextLayout> prepLayout;
            for (int attempt = 0; attempt < kMaxTextFitAttempts; ++attempt) {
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
                if (FAILED(dwriteFactory_->CreateTextLayout(kPrepText.data(), static_cast<UINT32>(kPrepText.size()),
                                                            candFmt.get(), boxW, boxH, candLayout.put())) || !candLayout) {
                    break;
                }
                DWRITE_TEXT_METRICS tm{};
                DWRITE_OVERHANG_METRICS ov{};
                prepLayout = std::move(candLayout);
                if (SUCCEEDED(prepLayout->GetMetrics(&tm)) && SUCCEEDED(prepLayout->GetOverhangMetrics(&ov))) {
                    const float inkLeft = layout.countdownTextRect.left - ov.left;
                    const float inkRight = layout.countdownTextRect.left + boxW + ov.right;
                    const float inkTop = layout.countdownTextRect.top - ov.top;
                    const float inkBottom = layout.countdownTextRect.top + boxH + ov.bottom;
                    const float usedW = std::max(tm.width, std::max(1.0f, inkRight - inkLeft));
                    const float usedH = std::max(tm.height, std::max(1.0f, inkBottom - inkTop));
                    const bool fitsCircle = circleContainsRectCorners(
                        layout.dialCenterX, layout.dialCenterY, layout.dialInnerClearRadius,
                        inkLeft, inkTop, inkRight, inkBottom);
                    float scale = 1.0f;
                    if (usedW > boxW) scale = std::min(scale, (boxW / usedW) * kTextFitWidthSafetyFactor);
                    if (usedH > boxH) scale = std::min(scale, (boxH / usedH) * kTextFitHeightSafetyFactor);
                    if (!fitsCircle) scale = std::min(scale, kPreparingCircleShrinkFactor);
                    if (scale < kTextFitScaleConvergence && prepSize > kMinCountdownFontDip) {
                        prepSize = std::max(kMinCountdownFontDip, prepSize * scale);
                        continue;
                    }
                }
                break;
            }
            if (prepLayout) {
                d2dContext_->DrawTextLayout(
                    D2D1::Point2F(layout.countdownTextRect.left, layout.countdownTextRect.top),
                    prepLayout.get(), textPrimaryB);
            }
        }
    }

    if (!layout.dialSubtitleRect.empty() && textSecondaryB) {
        const wchar_t* subtitle = orbSubtitleForState(vm.phase, vm.targets);
        const float startSubDip = layout.compact ? kOrbSubtitleCompactFontDip : kOrbSubtitleNominalFontDip;
        ComPtr<IDWriteTextFormat> subFmt;
        ComPtr<IDWriteTextLayout> subLayout;
        SingleLineFitMetrics subMetrics{};
        if (fitSingleLineFormatDWrite(dwriteFactory_.get(), preferredUiFontFamily(dwriteFactory_.get()),
                                      DWRITE_FONT_WEIGHT_MEDIUM, subtitle,
                                      layout.dialSubtitleRect.width(), layout.dialSubtitleRect.height(),
                                      startSubDip, subFmt.put(), subLayout.put(), subMetrics, true) && subLayout) {
            d2dContext_->DrawTextLayout(
                D2D1::Point2F(layout.dialSubtitleRect.left, layout.dialSubtitleRect.top),
                subLayout.get(), textSecondaryB);
        }
    }
    (void)p;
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

float GlassRenderer::measureMiniKeycapRow(const std::vector<std::wstring>& keys) const {
    std::vector<float> widths;
    return computeMiniKeycapWidths(keys, widths);
}

void GlassRenderer::drawMiniKeycapRow(float x, float y, float h, const std::vector<std::wstring>& keys,
                                      const GlassPalette& p, bool rightAlign, bool glowing) {
    if (!d2dContext_ || !fmtKeycap_ || keys.empty()) return;
    std::vector<float> widths;
    const float totalW = computeMiniKeycapWidths(keys, widths);
    float curX = rightAlign ? (x - totalW) : x;

    const ColorRgba fillCol = (p.highContrast && glowing) ? p.modeSelectedFill : p.keycapFill;
    const ColorRgba rimCol = p.highContrast
        ? p.hairlineBorder
        : (glowing
            ? p.innerSelectedRim
            : (p.isDark
                ? ColorRgba{1.0f, 1.0f, 1.0f, kMiniKeycapDarkRimAlpha}
                : ColorRgba{0.0f, 0.0f, 0.0f, kMiniKeycapLightRimAlpha}));
    const float rimStroke = p.highContrast ? kMiniKeycapHighContrastStrokeDip : kMiniKeycapStrokeDip;

    ComPtr<ID2D1SolidColorBrush> fillB, rimB, txtB;
    d2dContext_->CreateSolidColorBrush(toD2D(fillCol), fillB.put());
    d2dContext_->CreateSolidColorBrush(toD2D(rimCol), rimB.put());
    d2dContext_->CreateSolidColorBrush(toD2D(keycapForegroundColor(p, glowing)), txtB.put());

    for (std::size_t i = 0; i < keys.size(); ++i) {
        const float w = widths[i];
        const DipRect kr{curX, y, curX + w, y + h};
        const auto rr = toRounded(kr, kMiniKeycapRadiusDip);
        if (fillB) {
            d2dContext_->FillRoundedRectangle(rr, fillB.get());
        }
        if (rimB) {
            d2dContext_->DrawRoundedRectangle(rr, rimB.get(), rimStroke);
        }
        drawOpticalText(keys[i].c_str(), fmtKeycap_.get(), kr, txtB.get(), p);
        curX += w + kMiniKeycapGapDip;
    }
}

bool GlassRenderer::render(const GlassViewModel& vm, const GlassLayout& layout) {
    if (!hwnd_ || quitObserved_ || clearingPresentedFrame_ || committingComposition_) return false;
    lastRenderOps_.clear();
    if (pendingResize_) {
        resize(pendingWidthPx_, pendingHeightPx_, pendingDpi_);
    }
    const bool deferHostBackdropDisable = !useGdiFallback_ && appliedHostBackdropDwmEnabled_;
    applyWindowBackdropInternal(vm.isActive, vm.isDark, vm.transparencyEnabled, vm.highContrast,
                                deferHostBackdropDisable);

    if (!useGdiFallback_) {
        if (renderGpuFrame(vm, layout)) return true;
        if (!hwnd_ || quitObserved_) return false;
        if (pendingResize_) {
            widthPx_ = pendingWidthPx_;
            heightPx_ = pendingHeightPx_;
            dpi_ = pendingDpi_;
            pendingResize_ = false;
        }
        if (!forceGdiAfterLoss_ && createGpuPipeline()) {
            ++gpuRecoveryCount_;
            const bool retryDeferDisable = !useGdiFallback_ && appliedHostBackdropDwmEnabled_;
            applyWindowBackdropInternal(vm.isActive, vm.isDark, vm.transparencyEnabled, vm.highContrast,
                                        retryDeferDisable);
            if (renderGpuFrame(vm, layout)) return true;
            if (!hwnd_ || quitObserved_) return false;
        }
        if (!hwnd_ || quitObserved_) return false;
        enterGdiFallback(/*deferHostBackdropDisable=*/appliedHostBackdropDwmEnabled_);
    }

    if (pendingResize_) {
        widthPx_ = pendingWidthPx_;
        heightPx_ = pendingHeightPx_;
        dpi_ = pendingDpi_;
        pendingResize_ = false;
    }
    if (!hwnd_ || quitObserved_) return false;
    HWND targetHwnd = hwnd_;
    HDC dc = GetDC(targetHwnd);
    if (!dc) return false;
    const bool ok = paintFallbackGdi(dc, vm, layout, true);
    ReleaseDC(targetHwnd, dc);
    return ok && hasPresentedFrame_ && !gdiSurfaceHidden_;
}

bool GlassRenderer::renderGpuFrame(const GlassViewModel& vm, const GlassLayout& layout) {
    if (!hwnd_ || quitObserved_ || clearingPresentedFrame_ || committingComposition_) return false;
    if (!d2dContext_ || !swapChain_ || !d2dTarget_) return false;
    if (!useWinRtComp_) {
        if (!dcompDevice_) return false;
        BOOL valid = FALSE;
        if (FAILED(dcompDevice_->CheckDeviceState(&valid)) || !valid) return false;
    }

    const bool effectiveTransparent = useWinRtComp_ && vm.transparencyEnabled && !vm.highContrast;
    const bool wantHostBackdropDwm = effectiveTransparent;
    if (wantHostBackdropDwm) {
        dwmOptOutFailureCount_ = 0;
    }

    const bool isLocked = (vm.phase == Phase::locked);
    const bool isPreparing = (vm.phase == Phase::preparing);
    const bool isReady = !isLocked && !isPreparing;

    // Ensure tabular monospace countdown typography is sized strictly inside the circular progress ring.
    // Render crisp native DirectWrite numerals directly.
    if (isLocked && !layout.countdownTextRect.empty()) {
        ensureCountdownFormat(layout);
    }

    // Acquire live desktop backdrop SRV (skip capture cleanly when disabled for deterministic testing).
    ID3D11ShaderResourceView* activeSrv = nullptr;
    int bgOx = 0, bgOy = 0, bgW = 0, bgH = 0;
    if (effectiveTransparent && !layout.micro && isLiquidShaderReady()) {
        if (externalBackdropSrv_) {
            activeSrv = externalBackdropSrv_.get();
            bgOx = externalOriginX_; bgOy = externalOriginY_; bgW = externalW_; bgH = externalH_;
        } else if (!backdropCaptureDisabledForTest_
                   && consumeLatestCapturedBackdrop() && monitorBackdropSrv_) {
            activeSrv = monitorBackdropSrv_.get();
            bgOx = monitorOriginX_; bgOy = monitorOriginY_; bgW = monitorW_; bgH = monitorH_;
        }
    } else {
        setBackdropCaptureActive(false);
    }

    // Two-phase safe HostBackdrop transition planning:
    // - When a live Capture SRV is present, execute the Capture HLSL pass first (hasBg = 1.0 does not
    //   depend on WinRT composition state) so WinRT transition planning uses the ACTUAL draw result
    //   (a failed CB Map immediately falls back to WinRT HostBackdropBrush without looping sync churn).
    // - Hidden surface (fresh tree or post-clearPresentedFrame) stages brush before Present and atomically
    //   reveals backdropGroup_ + surfaceVisual_ in one post-Present commit (atomicHiddenReveal).
    // - Visible upgrade / show commits BEFORE Present (prePresentBind).
    // - Disabling DWMWA_USE_HOSTBACKDROPBRUSH, hiding backdrop, downgrading brush, or swapping theme
    //   commits AFTER Present + DwmFlush (postPresentBind) so the screen never flashes raw wallpaper.
    const bool winRtHostBackdropReady = useWinRtComp_ && appliedHostBackdropDwmEnabled_;
    const bool expectShaderLiveBg = effectiveTransparent && !layout.micro
        && isLiquidShaderReady() && (activeSrv != nullptr) && (bgW > 0) && (bgH > 0);

    shaderBacked_ = false;
    bool shaderHasLiveBg = false;
    if (expectShaderLiveBg) {
        shaderBacked_ = renderLiquidGlassPass(vm, layout, activeSrv, bgOx, bgOy, bgW, bgH, false);
        shaderHasLiveBg = shaderBacked_;
    }

    const bool wantWinRtBackdrop = effectiveTransparent && !shaderHasLiveBg && winRtHostBackdropReady;

    StagedWinRtBackdropBrush staged{};
    if (useWinRtComp_) {
        if (wantWinRtBackdrop) {
            staged = prepareWinRtBackdropBrush(vm.isDark);
        } else if (!effectiveTransparent) {
            clearPendingHostBackdropEffect();
        }
    }

    const bool dwmOptOutPending = useWinRtComp_ && appliedHostBackdropDwmEnabled_ && !wantHostBackdropDwm;
    const bool dwmOptOut = dwmOptOutPending && (dwmOptOutFailureCount_ < kMaxDwmOptOutRetries);
    const bool backdropHide = useWinRtComp_ && winRtBackdropVisible_ && !wantWinRtBackdrop;
    const bool brushDowngradeOrThemeSwap = useWinRtComp_ && staged.needsBind && winRtBackdropVisible_
        && ((frostedBackdropLuminosityGuarded_ && !staged.hasGuard)
            || (frostedHostBackdropEffect_ && !staged.hasBlur)
            || (cachedOpticsDpi_ != 0 && cachedOpticsDark_ != vm.isDark));
    const bool geometryChangedWhileVisible = useWinRtComp_
        && winRtBackdropVisible_
        && wantWinRtBackdrop
        && !surfaceVisualHidden_
        && backdropGeometryChanged(layout);
    const bool needPostPresentTransition = dwmOptOut || backdropHide
        || brushDowngradeOrThemeSwap || geometryChangedWhileVisible;
    const bool needPrePresentTransition = useWinRtComp_ && !needPostPresentTransition
        && wantWinRtBackdrop && (!winRtBackdropVisible_ || staged.needsBind);

    bool stagedBrushApplied = false;
    bool stagedBrushPutSucceeded = true;
    bool prePresentCommitted = false;

    if (useWinRtComp_) {
        if (surfaceVisualHidden_) {
            if (!needPostPresentTransition && wantWinRtBackdrop && staged.needsBind) {
                stagedBrushPutSucceeded = applyStagedWinRtBackdropBrush(staged);
                stagedBrushApplied = true;
            }
        } else if (needPrePresentTransition) {
            if (staged.needsBind) {
                stagedBrushPutSucceeded = applyStagedWinRtBackdropBrush(staged);
                stagedBrushApplied = true;
            }
            if (!updateWinRtBackdropGeometry(vm, layout, true)) {
                return false;
            }
            if (!commitWinRtComposition()) {
                return false;
            }
            lastRenderOps_.push_back(HostBackdropOp::commitPrePresent);
            finalizeStagedWinRtBackdropBrush(staged, stagedBrushPutSucceeded);
            recordCommittedBackdropGeometry(layout);
            winRtBackdropVisible_ = true;
            pendingFirstFrameCommit_ = false;
            lastHostBackdropTransitionOrder_ = HostBackdropTransitionOrder::prePresentBind;
            prePresentCommitted = true;
        }
    }

    const bool boundGuardMatchesTheme = frostedBackdropLuminosityGuarded_
        && (cachedOpticsDpi_ == dpi_) && (cachedOpticsDark_ == vm.isDark);
    bool activeWinRtGuard = false;
    if (!winRtHostBackdropReady || !wantWinRtBackdrop || needPostPresentTransition) {
        activeWinRtGuard = false;
    } else if (surfaceVisualHidden_) {
        activeWinRtGuard = stagedBrushApplied
            ? (stagedBrushPutSucceeded && staged.hasGuard)
            : (boundGuardMatchesTheme && !staged.isPending);
    } else {
        activeWinRtGuard = boundGuardMatchesTheme;
    }

    // Pass 1 (WinRT backdrop path): Real-Time D3D11 HLSL Frosted Glass Shader
    // Select guarded 0.26 palette ONLY AFTER Pass 1 confirms a live captured backdrop or
    // an already-committed / atomically-revealed WinRT guarded brush with confirmed DWM opt-in.
    if (!expectShaderLiveBg && effectiveTransparent && !layout.micro && isLiquidShaderReady()) {
        shaderBacked_ = renderLiquidGlassPass(vm, layout, nullptr, 0, 0, 0, 0, activeWinRtGuard);
    }
    const bool frameLuminosityGuarded = shaderHasLiveBg || activeWinRtGuard;
    const auto p = GlassPalette::make(vm.isDark, effectiveTransparent, vm.highContrast,
                                      frameLuminosityGuarded);

    // Pass 2: Direct2D crisp typography, official 256x256 icon, vector glyphs & native numerals
    d2dContext_->SetTarget(d2dTarget_.get());
    d2dContext_->BeginDraw();
    d2dContext_->SetTransform(D2D1::Matrix3x2F::Identity());
    if (!shaderBacked_) {
        d2dContext_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    }

    // 1. Ultra-Clear Single-Layer Optical Crystal Slab
    drawCrystalSlab(layout, p);

    ComPtr<ID2D1SolidColorBrush> textPrimaryB, textSecondaryB, textOnControlB, textSecondaryOnControlB;
    ComPtr<ID2D1SolidColorBrush> selectedPrimaryB, selectedSecondaryB, textMutedB, warnB;
    d2dContext_->CreateSolidColorBrush(toD2D(p.textPrimary), textPrimaryB.put());
    d2dContext_->CreateSolidColorBrush(toD2D(p.textSecondary), textSecondaryB.put());
    d2dContext_->CreateSolidColorBrush(toD2D(controlForegroundColor(p, false)), textOnControlB.put());
    d2dContext_->CreateSolidColorBrush(toD2D(controlForegroundColor(p, true)), textSecondaryOnControlB.put());
    d2dContext_->CreateSolidColorBrush(toD2D(selectedCardForegroundColor(p, false)), selectedPrimaryB.put());
    d2dContext_->CreateSolidColorBrush(toD2D(selectedCardForegroundColor(p, true)), selectedSecondaryB.put());
    d2dContext_->CreateSolidColorBrush(toD2D(p.textMuted), textMutedB.put());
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
                              layout.backButtonRect.width() * 0.44f, controlForegroundColor(p));
            if (vm.showFocusRing && vm.focused == HitTarget::backButton) {
                drawFocusOutline(layout.backButtonRect, layout.backButtonRect.width() * 0.5f, p);
            }
        }
    } else {
        drawMiniAppKeycapEmblem(layout.iconBadgeRect, isLocked, p);
    }

    const wchar_t* titleStr = isSettings ? L"Settings"
                            : isLocked ? (layout.micro ? kMicroLockedTitle : L"Cleaning in Progress")
                            : isPreparing ? kPreparingTitle
                            : L"KeyboardClean";
    drawOpticalText(titleStr, layout.micro ? fmtCaption_.get() : fmtTitle_.get(),
                    layout.titleRect, textPrimaryB.get(), p);

    if (!layout.settingsButtonRect.empty()) {
        const bool hov = (vm.hovered == HitTarget::settingsButton);
        const bool prs = (vm.pressed == HitTarget::settingsButton);
        drawRoundGlassButton(layout.settingsButtonRect, hov, prs, p);
        drawGearIcon(layout.settingsButtonRect.centerX(),
                     layout.settingsButtonRect.centerY() + (prs ? 1.0f : 0.0f),
                     layout.settingsButtonRect.width() * 0.27f, controlForegroundColor(p));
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
        if (textOnControlB) {
            d2dContext_->DrawLine(D2D1::Point2F(cx - arm, cy - arm), D2D1::Point2F(cx + arm, cy + arm),
                                  textOnControlB.get(), 1.6f);
            d2dContext_->DrawLine(D2D1::Point2F(cx + arm, cy - arm), D2D1::Point2F(cx - arm, cy + arm),
                                  textOnControlB.get(), 1.6f);
        }
        if (vm.showFocusRing && vm.focused == HitTarget::closeButton) {
            drawFocusOutline(layout.closeButtonRect, layout.closeButtonRect.width() * 0.5f, p);
        }
    }

    if (isReady && isSettings) {
        drawSettingsView(vm, layout, p, textOnControlB.get(), textSecondaryOnControlB.get(),
                         textMutedB.get(), selectedPrimaryB.get(), warnB.get());
    } else if (isReady) {
        // 3A. Single Unified Lock Summary Card
        drawLockSummaryCard(vm, layout, p, selectedPrimaryB.get(), selectedSecondaryB.get(), textOnControlB.get());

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
                            (!p.highContrast && isWarn && warnB) ? warnB.get() : textSecondaryB.get(), p);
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
                            enabled ? textOnControlB.get() : textMutedB.get(), p);
            if (vm.showFocusRing && vm.focused == HitTarget::viewLog) {
                drawFocusOutline(layout.viewLogRect, 10.0f, p);
            }
        }
    } else {
        // 4. LOCKED / PREPARING — CLEAN CIRCULAR PROGRESS COUNTDOWN DIAL
        drawLiquidCrystalSphere(vm, layout, p, textPrimaryB.get(), textSecondaryB.get());

        // 4B. Dynamic Unlock Guidance + Centered Slim Hold Bar
        if (isLocked) {
            auto* noticeBrush = !p.highContrast && warnB ? warnB.get() : textPrimaryB.get();
            if (!layout.bluetoothNoticeTitleRect.empty() && !vm.bluetoothNoticeTitle.empty()) {
                drawFittedSingleLineText(vm.bluetoothNoticeTitle, layout.bluetoothNoticeTitleRect,
                                         layout.micro ? kNoticeTitleMicroFontDip : kNoticeTitleNominalFontDip,
                                         DWRITE_FONT_WEIGHT_SEMI_BOLD, noticeBrush, p);
            }
            if (!layout.bluetoothNoticeHintRect.empty() && !vm.bluetoothNoticeHint.empty()) {
                drawFittedSingleLineText(vm.bluetoothNoticeHint, layout.bluetoothNoticeHintRect,
                                         layout.micro ? kNoticeHintMicroFontDip : kNoticeHintNominalFontDip,
                                         DWRITE_FONT_WEIGHT_MEDIUM, textPrimaryB.get(), p);
            }

            bool drewInlineKeycaps = false;
            if (!layout.micro && !layout.compact && !layout.holdLabelRect.empty()
                && !vm.shortcutParts.empty() && dwriteFactory_ && fmtBody_) {
                const wchar_t* holdTxt = (vm.holdPercent > 0)
                    ? L"Keep holding to unlock..."
                    : L"Hold 2s to unlock";
                const UINT32 holdLen = static_cast<UINT32>(wcslen(holdTxt));
                ComPtr<IDWriteTextLayout> lblLayout;
                DWRITE_TEXT_METRICS tm{};
                if (SUCCEEDED(dwriteFactory_->CreateTextLayout(
                        holdTxt, holdLen, fmtBody_.get(),
                        layout.holdLabelRect.width(), layout.holdLabelRect.height(),
                        lblLayout.put()))
                    && lblLayout && SUCCEEDED(lblLayout->GetMetrics(&tm))) {
                    const float textW = std::ceil(tm.widthIncludingTrailingWhitespace);
                    const float keycapsW = measureMiniKeycapRow(vm.shortcutParts);
                    const float totalGroupW = textW + kHoldInlineGroupGapDip + keycapsW;
                    if (totalGroupW <= layout.holdLabelRect.width()) {
                        const float startX = layout.holdLabelRect.centerX() - totalGroupW * 0.5f;
                        const DipRect txtR{
                            startX, layout.holdLabelRect.top,
                            startX + textW + 2.0f, layout.holdLabelRect.bottom
                        };
                        drawOpticalText(holdTxt, fmtBody_.get(), txtR, textPrimaryB.get(), p);
                        const float kh = std::min(23.0f, std::max(18.0f, layout.holdLabelRect.height() - 1.0f));
                        drawMiniKeycapRow(startX + textW + kHoldInlineGroupGapDip,
                                          layout.holdLabelRect.centerY() - kh * 0.5f,
                                          kh, vm.shortcutParts, p, false, vm.holdPercent > 0);
                        drewInlineKeycaps = true;
                    }
                }
            }
            if (!drewInlineKeycaps && !layout.holdLabelRect.empty()) {
                const std::wstring fallbackHint = layout.micro
                    ? microHoldLabelText(vm.shortcutLabel, vm.holdPercent > 0)
                    : ((vm.holdPercent > 0)
                        ? (L"Keep holding " + vm.shortcutLabel + L"...")
                        : (L"Hold " + vm.shortcutLabel + L" for 2s to unlock"));
                drawFittedSingleLineText(fallbackHint, layout.holdLabelRect,
                                         layout.micro ? kHoldLabelMicroFontDip : kHoldLabelNominalFontDip,
                                         DWRITE_FONT_WEIGHT_SEMI_BOLD, textPrimaryB.get(), p);
            }

            // Clean slim macOS hold-to-unlock progress bar (drawn by HLSL when shaderBacked_)
            if (!shaderBacked_) {
                const float barR = layout.holdBarRect.height() * 0.5f;
                const auto barRR = toRounded(layout.holdBarRect, barR);
                const ColorRgba trackBg = p.highContrast ? p.hairlineBorder
                    : (p.isDark ? ColorRgba{1.0f, 1.0f, 1.0f, 0.12f} : ColorRgba{0.0f, 0.0f, 0.0f, 0.09f});
                ComPtr<ID2D1SolidColorBrush> barBg;
                if (SUCCEEDED(d2dContext_->CreateSolidColorBrush(toD2D(trackBg), barBg.put()))) {
                    d2dContext_->FillRoundedRectangle(barRR, barBg.get());
                }
                if (vm.holdPercent > 0) {
                    const float frac = std::clamp(static_cast<float>(vm.holdPercent) / 100.0f, 0.0f, 1.0f);
                    DipRect fillR{layout.holdBarRect.left, layout.holdBarRect.top,
                                  layout.holdBarRect.left + std::max(layout.holdBarRect.height(),
                                                                     layout.holdBarRect.width() * frac),
                                  layout.holdBarRect.bottom};
                    fillR.right = std::min(fillR.right, layout.holdBarRect.right);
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
                        d2dContext_->FillRoundedRectangle(toRounded(fillR, barR), hGrad.get());
                    }
                }
            }
        } else {
            drawFittedSingleLineText(vm.statusText, layout.holdLabelRect,
                                     layout.micro ? kNoticeHintMicroFontDip : kHoldLabelNominalFontDip,
                                     DWRITE_FONT_WEIGHT_SEMI_BOLD, textPrimaryB.get(), p);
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
                ? microHoldLabelText(vm.shortcutLabel, vm.holdPercent > 0)
                : (vm.targets.keyboard
                    ? L"Keyboard, trackpad & mouse paused"
                    : L"Trackpad & mouse paused · Keyboard stays active");
            drawFittedSingleLineText(footerNote, layout.lockedFooterRect,
                                     layout.micro ? kLockedFooterMicroFontDip : kLockedFooterNominalFontDip,
                                     DWRITE_FONT_WEIGHT_SEMI_BOLD, textSecondaryB.get(), p);
        }
    }

    const HRESULT endHr = d2dContext_->EndDraw();
    shaderBacked_ = false;
    if (FAILED(endHr)) return false;

    if (simulatePresentFailureForTest_) return false;
    const HRESULT presentHr = swapChain_->Present(1, 0);
    if (FAILED(presentHr)) return false;
    lastRenderOps_.push_back(HostBackdropOp::present);

    if (useWinRtComp_) {
        const bool effectivePostPresentTransition = needPostPresentTransition
            || (winRtBackdropVisible_ && !wantWinRtBackdrop);

        if (effectivePostPresentTransition) {
            if (simulateFlushFailureForTest_ || FAILED(DwmFlush())) {
                return false;
            }
            lastRenderOps_.push_back(HostBackdropOp::dwmFlush);
            ++hostBackdropTransitionFlushCount_;

            if (staged.needsBind && wantWinRtBackdrop && !stagedBrushApplied) {
                stagedBrushPutSucceeded = applyStagedWinRtBackdropBrush(staged);
                stagedBrushApplied = true;
            }
            if (!updateWinRtBackdropGeometry(vm, layout, wantWinRtBackdrop)) {
                return false;
            }
            if (surfaceVisualHidden_) {
                ComPtr<WUC::IVisual> surfVis;
                if (!surfaceVisual_
                    || FAILED(surfaceVisual_->QueryInterface(IID_PPV_ARGS(surfVis.put()))) || !surfVis
                    || FAILED(surfVis->put_Opacity(1.0f))) {
                    return false;
                }
            }
            if (!commitWinRtComposition()) {
                return false;
            }
            lastRenderOps_.push_back(HostBackdropOp::commitPostPresent);
            if (stagedBrushApplied) {
                finalizeStagedWinRtBackdropBrush(staged, stagedBrushPutSucceeded);
            }
            if (wantWinRtBackdrop) {
                recordCommittedBackdropGeometry(layout);
            } else {
                committedBackdropGeom_ = {};
            }
            bool dwmOptOutNeedsRetry = false;
            if (dwmOptOut) {
                if (applyHostBackdropDwmAttribute(false)) {
                    dwmOptOutFailureCount_ = 0;
                } else {
                    backdropApplied_ = false;
                    ++dwmOptOutFailureCount_;
                    dwmOptOutNeedsRetry = (dwmOptOutFailureCount_ < kMaxDwmOptOutRetries);
                }
            }
            winRtBackdropVisible_ = wantWinRtBackdrop;
            surfaceVisualHidden_ = false;
            pendingFirstFrameCommit_ = false;
            lastHostBackdropTransitionOrder_ = HostBackdropTransitionOrder::postPresentBind;
            const bool committedGuardMatchesTheme = frostedBackdropLuminosityGuarded_
                && (cachedOpticsDpi_ == dpi_)
                && (cachedOpticsDark_ == vm.isDark);
            const bool brushBindNeedsRetry = stagedBrushApplied
                && !stagedBrushPutSucceeded
                && failedBrushBindValid_
                && hasRemainingBrushBindRetries(hostBackdropDegradeMode_);
            const bool guardCommittedAfterFailClosed = !frameLuminosityGuarded
                && wantWinRtBackdrop
                && winRtBackdropVisible_
                && committedGuardMatchesTheme
                && stagedBrushPutSucceeded
                && !staged.isPending;
            needsBackdropFollowupRepaint_ = dwmOptOutNeedsRetry
                || brushBindNeedsRetry
                || guardCommittedAfterFailClosed
                || (wantWinRtBackdrop && committedGuardMatchesTheme && stagedBrushPutSucceeded
                    && (brushDowngradeOrThemeSwap || geometryChangedWhileVisible));
        } else {
            if (staged.needsBind && wantWinRtBackdrop && !stagedBrushApplied) {
                stagedBrushPutSucceeded = applyStagedWinRtBackdropBrush(staged);
                stagedBrushApplied = true;
            }
            if (!prePresentCommitted) {
                if (!updateWinRtBackdropGeometry(vm, layout, wantWinRtBackdrop)) {
                    return false;
                }
            }
            const bool needPostCommit = surfaceVisualHidden_ || pendingFirstFrameCommit_
                || (wantWinRtBackdrop != winRtBackdropVisible_)
                || (stagedBrushApplied && !prePresentCommitted)
                || (wantWinRtBackdrop && backdropGeometryChanged(layout));
            if (needPostCommit) {
                const bool wasHiddenReveal = surfaceVisualHidden_;
                if (wasHiddenReveal) {
                    ComPtr<WUC::IVisual> surfVis;
                    if (!surfaceVisual_
                        || FAILED(surfaceVisual_->QueryInterface(IID_PPV_ARGS(surfVis.put()))) || !surfVis
                        || FAILED(surfVis->put_Opacity(1.0f))) {
                        return false;
                    }
                }
                if (!commitWinRtComposition()) {
                    return false;
                }
                lastRenderOps_.push_back(wasHiddenReveal
                    ? HostBackdropOp::commitAtomicHiddenReveal
                    : HostBackdropOp::commitPostPresent);
                if (stagedBrushApplied && !prePresentCommitted) {
                    finalizeStagedWinRtBackdropBrush(staged, stagedBrushPutSucceeded);
                }
                if (wantWinRtBackdrop) {
                    recordCommittedBackdropGeometry(layout);
                } else {
                    committedBackdropGeom_ = {};
                }
                winRtBackdropVisible_ = wantWinRtBackdrop;
                surfaceVisualHidden_ = false;
                pendingFirstFrameCommit_ = false;
                lastHostBackdropTransitionOrder_ = wasHiddenReveal
                    ? HostBackdropTransitionOrder::atomicHiddenReveal
                    : HostBackdropTransitionOrder::postPresentBind;
            } else if (!wantWinRtBackdrop) {
                committedBackdropGeom_ = {};
            }
            const bool committedGuardMatchesTheme = frostedBackdropLuminosityGuarded_
                && (cachedOpticsDpi_ == dpi_)
                && (cachedOpticsDark_ == vm.isDark);
            const bool brushBindNeedsRetry = stagedBrushApplied
                && !stagedBrushPutSucceeded
                && failedBrushBindValid_
                && hasRemainingBrushBindRetries(hostBackdropDegradeMode_);
            const bool guardCommittedAfterFailClosed = !frameLuminosityGuarded
                && wantWinRtBackdrop
                && winRtBackdropVisible_
                && committedGuardMatchesTheme
                && stagedBrushPutSucceeded
                && !staged.isPending;
            needsBackdropFollowupRepaint_ = brushBindNeedsRetry || guardCommittedAfterFailClosed;
        }
    } else if (dcompDevice_) {
        const bool legacyDwmOptOut = appliedHostBackdropDwmEnabled_
            && (dwmOptOutFailureCount_ < kMaxDwmOptOutRetries);
        const bool needCommitWait = !dcompContentAttached_ || pendingFirstFrameCommit_
            || legacyDwmOptOut;
        if (!dcompContentAttached_) {
            if (!dcompVisual_ || FAILED(dcompVisual_->SetContent(swapChain_.get()))) {
                return false;
            }
        }
        if (FAILED(dcompDevice_->Commit())) {
            return false;
        }
        if (needCommitWait) {
            if (FAILED(dcompDevice_->WaitForCommitCompletion())) {
                return false;
            }
            dcompContentAttached_ = true;
            pendingFirstFrameCommit_ = false;
        }
        if (legacyDwmOptOut) {
            if (applyHostBackdropDwmAttribute(false)) {
                dwmOptOutFailureCount_ = 0;
                needsBackdropFollowupRepaint_ = false;
            } else {
                backdropApplied_ = false;
                ++dwmOptOutFailureCount_;
                needsBackdropFollowupRepaint_ = (dwmOptOutFailureCount_ < kMaxDwmOptOutRetries);
            }
        } else if (appliedHostBackdropDwmEnabled_) {
            needsBackdropFollowupRepaint_ = false;
        }
    }

    lastRenderedFrameLuminosityGuarded_ = p.luminosityGuarded;
    ++gpuFrameCount_;
    lastPresentedGpuGeneration_ = gpuDeviceGeneration_;
    hasPresentedFrame_ = true;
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

bool GlassRenderer::paintFallbackGdi(HDC dc, const GlassViewModel& vm, const GlassLayout& layout, bool fullSurfacePaint) {
    if (!dc || !hwnd_ || quitObserved_ || clearingPresentedFrame_ || committingComposition_) return false;
    if (pendingResize_) {
        resize(pendingWidthPx_, pendingHeightPx_, pendingDpi_);
    }
    if (widthPx_ <= 0 || heightPx_ <= 0) return false;
    ensureWin32Icons();
    const auto p = GlassPalette::make(vm.isDark, false, vm.highContrast);

    HDC mem = CreateCompatibleDC(dc);
    if (!mem) return false;
    HBITMAP bmp = CreateCompatibleBitmap(dc, widthPx_, heightPx_);
    if (!bmp) { DeleteDC(mem); return false; }
    HGDIOBJ oldBmp = SelectObject(mem, bmp);
    HGDIOBJ defaultFont = GetCurrentObject(mem, OBJ_FONT);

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

    HFONT fTitle = makeFont(layout.micro ? kGdiMicroTitleFontDip : 19, FW_SEMIBOLD);
    HFONT fBody = makeFont(layout.micro ? 9 : 12, FW_NORMAL);
    HFONT fCta = makeFont(layout.micro ? kGdiMicroActionFontDip : kPrimaryActionFontDip, FW_SEMIBOLD);
    const auto drawFittedGdiSingleLine = [&](const RECT& r, std::wstring_view text, int weight,
                                             float startDip, COLORREF color, UINT flags) {
        const int rw = static_cast<int>(r.right - r.left);
        const int rh = static_cast<int>(r.bottom - r.top);
        if (text.empty() || rw <= 0 || rh <= 0) return;
        int fittedPx = 0;
        SIZE meas{};
        const int fitW = std::max(1, rw - 2 * kGdiTextInkPadPx);
        HFONT font = fitSingleLineFontGdi(mem, dpi_, L"Segoe UI", weight, text, fitW, rh, startDip, fittedPx, meas);
        HGDIOBJ prevFont = font ? SelectObject(mem, font) : nullptr;
        SetTextColor(mem, color);
        RECT drawR = r;
        DrawTextW(mem, text.data(), static_cast<int>(text.size()), &drawR, flags);
        if (prevFont) SelectObject(mem, prevFont);
        if (font) DeleteObject(font);
    };

    const bool isReady = (vm.phase == Phase::ready || vm.phase == Phase::draining);
    const bool isSettings = isReady && (vm.page == AppPage::settings);

    const COLORREF controlFg = controlForegroundColor(p, false).toColorRef();
    const COLORREF controlSecFg = controlForegroundColor(p, true).toColorRef();
    const COLORREF selectedFg = selectedCardForegroundColor(p, false).toColorRef();
    const COLORREF cardWarnFg = p.highContrast ? controlFg : p.warningAccent.toColorRef();

    if (isSettings) {
        if (!layout.backButtonRect.empty()) {
            RECT br = px(layout.backButtonRect);
            drawBox(br, p.controlFill.toColorRef(), p.hairlineBorder.toColorRef());
            SelectObject(mem, fBody);
            SetTextColor(mem, controlFg);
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
                            : vm.phase == Phase::locked ? (layout.micro ? kMicroLockedTitle : L"Cleaning in Progress")
                            : vm.phase == Phase::preparing ? (layout.micro ? kPreparingTitle : L"Starting Cleaning")
                            : L"KeyboardClean";
    DrawTextW(mem, titleStr, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    if (!layout.settingsButtonRect.empty()) {
        RECT gr = px(layout.settingsButtonRect);
        drawBox(gr, p.controlFill.toColorRef(), p.hairlineBorder.toColorRef());
        SelectObject(mem, fBody);
        SetTextColor(mem, controlFg);
        DrawTextW(mem, L"*", -1, &gr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        drawFocus(gr, HitTarget::settingsButton);
    }

    if (!layout.closeButtonRect.empty()) {
        RECT cr = px(layout.closeButtonRect);
        drawBox(cr, p.controlFill.toColorRef(), p.hairlineBorder.toColorRef());
        SelectObject(mem, fBody);
        SetTextColor(mem, controlFg);
        DrawTextW(mem, L"X", -1, &cr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        drawFocus(cr, HitTarget::closeButton);
    }

    if (isReady && isSettings) {
        const RECT vp = px(layout.settingsViewportRect);
        const int saved = SaveDC(mem);
        IntersectClipRect(mem, vp.left, vp.top, vp.right, vp.bottom);

        drawBox(px(layout.lockCardRect), p.controlFill.toColorRef(), p.hairlineBorder.toColorRef());
        SelectObject(mem, fBody);
        SetTextColor(mem, controlFg);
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
            SetTextColor(mem, vm.lockNoteError ? cardWarnFg : controlSecFg);
            DrawTextW(mem, vm.lockNoteText.c_str(), -1, &ln, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SetTextColor(mem, controlFg);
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
        drawBox(srec, (vm.recordingShortcut ? p.controlHoverFill : p.controlFill).toColorRef(),
                p.hairlineBorder.toColorRef());
        DrawTextW(mem, vm.recordingShortcut ? L"Cancel" : L"Change", -1, &srec, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        drawFocus(srec, HitTarget::shortcutRecordButton);
        RECT sres = px(layout.shortcutResetRect);
        drawBox(sres, p.controlFill.toColorRef(), p.hairlineBorder.toColorRef());
        SetTextColor(mem, (vm.canResetShortcut && !vm.recordingShortcut) ? controlFg : p.textMuted.toColorRef());
        DrawTextW(mem, L"Reset", -1, &sres, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SetTextColor(mem, controlFg);
        drawFocus(sres, HitTarget::shortcutResetButton);
        if (!vm.shortcutFeedback.empty() && !layout.shortcutFeedbackRect.empty()) {
            RECT sf = px(layout.shortcutFeedbackRect);
            SetTextColor(mem, vm.shortcutFeedbackError ? cardWarnFg : controlSecFg);
            DrawTextW(mem, vm.shortcutFeedback.c_str(), -1, &sf, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            SetTextColor(mem, controlFg);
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
            SetTextColor(mem, selectedFg);
            DrawTextW(mem, L"Startup Settings", -1, &lr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SetTextColor(mem, controlFg);
            drawFocus(lr, HitTarget::startupSettings);
        }
        RestoreDC(mem, saved);
    } else if (isReady) {
        RECT sumR = px(layout.lockSummaryRect);
        drawBox(sumR, p.modeSelectedFill.toColorRef(), p.innerSelectedRim.toColorRef(), 2);
        SelectObject(mem, fCta);
        SetTextColor(mem, selectedFg);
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
            SetTextColor(mem, (vm.hasLog && vm.phase == Phase::ready) ? controlFg : p.textMuted.toColorRef());
            DrawTextW(mem, L"View Last Log", -1, &lr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SetTextColor(mem, p.textPrimary.toColorRef());
            drawFocus(lr, HitTarget::viewLog);
        }
    } else {
        const RECT sr = px(layout.dialAreaRect);
        const int cx = (sr.left + sr.right) / 2;
        const int cy = (sr.top + sr.bottom) / 2;

        // 1. Clean dial face + outer hairline rim
        const ColorRgba faceRimColor = p.highContrast
            ? p.litEdge
            : compositeOver(p.isDark ? ColorRgba{1.0f, 1.0f, 1.0f, 0.12f}
                                     : ColorRgba{0.0f, 0.0f, 0.0f, 0.10f},
                            p.slabWashMid);
        HBRUSH cavBr = CreateSolidBrush(p.sphereCavity.toColorRef());
        HPEN rimPen = CreatePen(PS_SOLID, p.highContrast ? 2 : 1, faceRimColor.toColorRef());
        HGDIOBJ oB = SelectObject(mem, cavBr);
        HGDIOBJ oP = SelectObject(mem, rimPen);
        Ellipse(mem, sr.left, sr.top, sr.right, sr.bottom);
        SelectObject(mem, oB);
        SelectObject(mem, oP);
        DeleteObject(cavBr);
        DeleteObject(rimPen);

        // 2. Circular progress track + clockwise rounded-cap progress arc starting at 12 o'clock
        const OrbRingMetrics ring = computeOrbRingMetrics(layout.dialOuterRadius, layout.micro);
        const int ringRPx = std::max(2, dipToPx(ring.ringRadius, dpi_));
        const int strokePx = std::max(2, dipToPx(ring.strokeWidth, dpi_));
        const int trackStrokePx = p.highContrast ? std::max(1, dipToPx(1.5f, dpi_)) : strokePx;
        const RECT ringRect{cx - ringRPx, cy - ringRPx, cx + ringRPx, cy + ringRPx};

        const ColorRgba trackColor = p.highContrast
            ? p.hairlineBorder
            : compositeOver(p.isDark ? ColorRgba{1.0f, 1.0f, 1.0f, 0.14f}
                                     : ColorRgba{0.0f, 0.0f, 0.0f, 0.10f},
                            p.sphereCavity);
        {
            LOGBRUSH trackLb{};
            trackLb.lbStyle = BS_SOLID;
            trackLb.lbColor = trackColor.toColorRef();
            HPEN trackPen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND | PS_JOIN_ROUND,
                                         static_cast<DWORD>(trackStrokePx), &trackLb, 0, nullptr);
            if (trackPen) {
                HGDIOBJ oldTrP = SelectObject(mem, trackPen);
                HGDIOBJ oldTrB = SelectObject(mem, GetStockObject(HOLLOW_BRUSH));
                Ellipse(mem, ringRect.left, ringRect.top, ringRect.right, ringRect.bottom);
                SelectObject(mem, oldTrB);
                SelectObject(mem, oldTrP);
                DeleteObject(trackPen);
            }
        }

        const float q = (vm.phase == Phase::locked) ? std::clamp(vm.remainingRatio, 0.0f, 1.0f) : 1.0f;
        if (q > 0.001f && ringRect.right > ringRect.left && ringRect.bottom > ringRect.top) {
            const float urg = std::clamp(vm.urgencyMix, 0.0f, 1.0f);
            const ColorRgba urgColor = ColorRgba::lerp(
                p.progressArcUrgent, ColorRgba::fromHex(0xFF4033, 1.0f),
                std::clamp((urg - 0.20f) / 0.80f, 0.0f, 1.0f));
            const ColorRgba arcColor = p.highContrast
                ? (urg > 0.5f ? p.progressArcUrgent : p.progressArcNormal)
                : ColorRgba::lerp(p.progressArcNormal, urgColor, std::clamp(urg / 0.45f, 0.0f, 1.0f));

            LOGBRUSH arcLb{};
            arcLb.lbStyle = BS_SOLID;
            arcLb.lbColor = arcColor.toColorRef();
            HPEN arcPen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND | PS_JOIN_ROUND,
                                       static_cast<DWORD>(strokePx), &arcLb, 0, nullptr);
            if (arcPen) {
                HGDIOBJ oldArcP = SelectObject(mem, arcPen);
                HGDIOBJ oldArcB = SelectObject(mem, GetStockObject(HOLLOW_BRUSH));
                if (q >= kOrbBeadMaxFrac) {
                    Ellipse(mem, ringRect.left, ringRect.top, ringRect.right, ringRect.bottom);
                } else {
                    const float sweep = q * 2.0f * kPi;
                    const int xStart = cx;
                    const int yStart = cy - static_cast<int>(kGdiArcRayLength);
                    const int xEnd = cx + static_cast<int>(std::lround(kGdiArcRayLength * std::sin(sweep)));
                    const int yEnd = cy - static_cast<int>(std::lround(kGdiArcRayLength * std::cos(sweep)));
                    if (xEnd == xStart && yEnd == yStart) {
                        if (q >= 0.5f) {
                            Ellipse(mem, ringRect.left, ringRect.top, ringRect.right, ringRect.bottom);
                        } else {
                            const int dotR = std::max(1, strokePx / 2);
                            HBRUSH dotBr = CreateSolidBrush(arcColor.toColorRef());
                            if (dotBr) {
                                SelectObject(mem, GetStockObject(NULL_PEN));
                                SelectObject(mem, dotBr);
                                Ellipse(mem, cx - dotR, ringRect.top - dotR, cx + dotR + 1, ringRect.top + dotR + 1);
                                SelectObject(mem, GetStockObject(HOLLOW_BRUSH));
                                SelectObject(mem, arcPen);
                                DeleteObject(dotBr);
                            }
                        }
                    } else {
                        const int prevDir = SetArcDirection(mem, AD_CLOCKWISE);
                        Arc(mem, ringRect.left, ringRect.top, ringRect.right, ringRect.bottom,
                            xStart, yStart, xEnd, yEnd);
                        SetArcDirection(mem, prevDir);
                    }
                }
                SelectObject(mem, oldArcB);
                SelectObject(mem, oldArcP);
                DeleteObject(arcPen);
            }
        }

        wchar_t buf[64]{};
        if (vm.phase == Phase::locked) swprintf_s(buf, L"%d:%02d", vm.seconds / 60, vm.seconds % 60);
        else wcscpy_s(buf, kOrbPreparingText);

        const RECT cdRect = px(layout.countdownTextRect);
        const int cdW = std::max(1, static_cast<int>(cdRect.right - cdRect.left));
        const int cdH = std::max(1, static_cast<int>(cdRect.bottom - cdRect.top));
        const float startDip = (vm.phase == Phase::locked)
            ? layout.dialTargetFontSize
            : (layout.micro ? kOrbPreparingMicroFontDip
               : (layout.compact ? kOrbPreparingCompactFontDip : kOrbPreparingNominalFontDip));
        int fittedPx = 0;
        SIZE measSz{};
        const int cdFitW = std::max(1, cdW - 2 * kGdiTextInkPadPx);
        HFONT fittedFont = fitSingleLineFontGdi(mem, dpi_, L"Segoe UI", FW_SEMIBOLD,
                                                buf, cdFitW, cdH, startDip, fittedPx, measSz);
        HGDIOBJ prevCdFont = fittedFont ? SelectObject(mem, fittedFont) : nullptr;
        SetTextColor(mem, p.textPrimary.toColorRef());
        if (vm.phase != Phase::locked && measSz.cx > cdW) {
            RECT calc{0, 0, cdW, cdH};
            DrawTextW(mem, buf, -1, &calc, DT_CALCRECT | DT_WORDBREAK | DT_CENTER | DT_NOPREFIX);
            const int wrapW = std::min(cdW, std::max(1, static_cast<int>(calc.right - calc.left)));
            const int wrapH = std::min(cdH, std::max(1, static_cast<int>(calc.bottom - calc.top)));
            const int midX = (cdRect.left + cdRect.right) / 2;
            const int midY = (cdRect.top + cdRect.bottom) / 2;
            RECT nr{midX - wrapW / 2, midY - wrapH / 2, midX + (wrapW + 1) / 2, midY + (wrapH + 1) / 2};
            DrawTextW(mem, buf, -1, &nr, DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
        } else {
            RECT nr = cdRect;
            DrawTextW(mem, buf, -1, &nr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        if (prevCdFont) SelectObject(mem, prevCdFont);
        if (fittedFont) DeleteObject(fittedFont);

        if (!layout.dialSubtitleRect.empty()) {
            drawFittedGdiSingleLine(px(layout.dialSubtitleRect), orbSubtitleForState(vm.phase, vm.targets),
                                    FW_MEDIUM,
                                    layout.compact ? kOrbSubtitleGdiCompactFontDip : kOrbSubtitleGdiNominalFontDip,
                                    p.textSecondary.toColorRef(),
                                    DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }

        constexpr UINT kFittedLabelFlags = DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX;
        if (vm.phase == Phase::locked) {
            if (!layout.bluetoothNoticeTitleRect.empty() && !vm.bluetoothNoticeTitle.empty()) {
                drawFittedGdiSingleLine(px(layout.bluetoothNoticeTitleRect), vm.bluetoothNoticeTitle,
                                        FW_SEMIBOLD,
                                        layout.micro ? kNoticeTitleMicroFontDip : kNoticeTitleNominalFontDip,
                                        (p.highContrast ? p.textPrimary : p.warningAccent).toColorRef(),
                                        kFittedLabelFlags);
            }
            if (!layout.bluetoothNoticeHintRect.empty() && !vm.bluetoothNoticeHint.empty()) {
                drawFittedGdiSingleLine(px(layout.bluetoothNoticeHintRect), vm.bluetoothNoticeHint,
                                        FW_NORMAL,
                                        layout.micro ? kNoticeHintMicroFontDip : kNoticeHintNominalFontDip,
                                        p.textPrimary.toColorRef(), kFittedLabelFlags);
            }
            const std::wstring holdHint = layout.micro
                ? microHoldLabelText(vm.shortcutLabel, vm.holdPercent > 0)
                : ((vm.holdPercent > 0)
                    ? (L"Keep holding " + vm.shortcutLabel + L"...")
                    : (L"Hold " + vm.shortcutLabel + L" for 2s to unlock"));
            drawFittedGdiSingleLine(px(layout.holdLabelRect), holdHint, FW_SEMIBOLD,
                                    layout.micro ? kHoldLabelMicroFontDip : kHoldLabelNominalFontDip,
                                    p.textPrimary.toColorRef(), kFittedLabelFlags);
            RECT hbr = px(layout.holdBarRect);
            drawBox(hbr, p.modeIdleFill.toColorRef(), p.hairlineBorder.toColorRef());
            if (vm.holdPercent > 0) {
                RECT fill = hbr;
                fill.right = fill.left + ((hbr.right - hbr.left) * std::clamp(vm.holdPercent, 0, 100)) / 100;
                fillSolid(fill, p.holdStart.toColorRef());
            }
        } else {
            drawFittedGdiSingleLine(px(layout.holdLabelRect), vm.statusText, FW_SEMIBOLD,
                                    layout.micro ? kNoticeHintMicroFontDip : kHoldLabelNominalFontDip,
                                    p.textPrimary.toColorRef(), kFittedLabelFlags);
        }

        if (!layout.lockedFooterRect.empty()) {
            const std::wstring footerNote = layout.micro
                ? microHoldLabelText(vm.shortcutLabel, vm.holdPercent > 0)
                : (vm.targets.keyboard
                    ? L"Keyboard, trackpad & mouse paused"
                    : L"Trackpad & mouse paused · Keyboard stays active");
            drawFittedGdiSingleLine(px(layout.lockedFooterRect), footerNote, FW_NORMAL,
                                    layout.micro ? kLockedFooterMicroFontDip : kLockedFooterNominalFontDip,
                                    p.textSecondary.toColorRef(), kFittedLabelFlags);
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

    bool fullCoverage = fullSurfacePaint;
    if (fullCoverage) {
        RECT clipBox{};
        const int clipType = GetClipBox(dc, &clipBox);
        fullCoverage = (clipType == SIMPLEREGION)
            && clipBox.left <= 0 && clipBox.top <= 0
            && clipBox.right >= widthPx_ && clipBox.bottom >= heightPx_;
    }

    const BOOL blitted = BitBlt(dc, 0, 0, widthPx_, heightPx_, mem, 0, 0, SRCCOPY);
    const BOOL flushed = (blitted != FALSE) ? GdiFlush() : FALSE;
    if (defaultFont) {
        SelectObject(mem, defaultFont);
    }
    DeleteObject(fTitle);
    DeleteObject(fBody);
    DeleteObject(fCta);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);

    const auto finishFullGdiFrame = [&]() -> bool {
        hasPresentedFrame_ = true;
        lastRenderedFrameLuminosityGuarded_ = false;
        lastRenderOps_.push_back(HostBackdropOp::paintGdiFallback);
        if (appliedHostBackdropDwmEnabled_) {
            if (dwmOptOutFailureCount_ < kMaxDwmOptOutRetries) {
                if (applyHostBackdropDwmAttribute(false)) {
                    deferredGdiHostBackdropDisable_ = false;
                    dwmOptOutFailureCount_ = 0;
                    needsBackdropFollowupRepaint_ = false;
                    if (hwnd_) {
                        if (isWin11AcrylicSupported()) {
                            const DWORD none = kDwmSystemBackdropNone;
                            DwmSetWindowAttribute(hwnd_, DWMWA_SYSTEMBACKDROP_TYPE, &none, sizeof(none));
                        }
                        RedrawWindow(hwnd_, nullptr, nullptr, RDW_FRAME);
                    }
                } else {
                    backdropApplied_ = false;
                    ++dwmOptOutFailureCount_;
                    needsBackdropFollowupRepaint_ = (dwmOptOutFailureCount_ < kMaxDwmOptOutRetries);
                }
            } else {
                needsBackdropFollowupRepaint_ = false;
            }
        }
        return true;
    };

    if (gdiSurfaceHidden_) {
        if (fullCoverage) {
            if (blitted != FALSE
                && flushed != FALSE
                && hwnd_ != nullptr
                && SetLayeredWindowAttributes(hwnd_, 0, kGdiOpaqueAlpha, LWA_ALPHA) != FALSE) {
                gdiSurfaceHidden_ = false;
                return finishFullGdiFrame();
            }
            hasPresentedFrame_ = false;
            return false;
        }
        hasPresentedFrame_ = false;
        if (fullSurfacePaint) {
            return false;
        }
        return blitted != FALSE;
    }

    if (fullSurfacePaint) {
        if (blitted != FALSE && flushed != FALSE && fullCoverage) {
            return finishFullGdiFrame();
        }
        hasPresentedFrame_ = false;
        return false;
    }

    return blitted != FALSE;
}

}
