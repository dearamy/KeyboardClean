#include "glass_uia.hpp"
#include <algorithm>
#include <atomic>
#include <vector>

namespace clean {
namespace {

constexpr ProviderOptions kProviderOptions =
    static_cast<ProviderOptions>(ProviderOptions_ServerSideProvider | ProviderOptions_UseComThreading);

UiaRect toUiaRect(const RECT& r) {
    return UiaRect{
        static_cast<double>(r.left),
        static_cast<double>(r.top),
        static_cast<double>(std::max(0L, r.right - r.left)),
        static_cast<double>(std::max(0L, r.bottom - r.top))
    };
}

SAFEARRAY* makeRuntimeId(HWND hwnd, UiaNodeId id) {
    int rid[3] = {
        UiaAppendRuntimeId,
        static_cast<int>(reinterpret_cast<std::intptr_t>(hwnd) & 0x7fffffff),
        static_cast<int>(id)
    };
    SAFEARRAY* arr = SafeArrayCreateVector(VT_I4, 0, 3);
    if (!arr) return nullptr;
    for (LONG i = 0; i < 3; ++i) {
        SafeArrayPutElement(arr, &i, &rid[i]);
    }
    return arr;
}

bool hasActualWin32Focus(const UiaHostState& st) {
    if (!st.alive || !st.hwnd || !st.callback || !st.callback->uiaIsWindowVisible()) return false;
    const HWND fg = GetForegroundWindow();
    if (fg != st.hwnd && !IsChild(st.hwnd, fg)) return false;
    GUITHREADINFO gti{sizeof(gti)};
    const DWORD tid = GetWindowThreadProcessId(st.hwnd, nullptr);
    if (GetGUIThreadInfo(tid, &gti) && gti.hwndFocus) {
        return gti.hwndFocus == st.hwnd || IsChild(st.hwnd, gti.hwndFocus);
    }
    const HWND focused = GetFocus();
    return focused == st.hwnd || IsChild(st.hwnd, focused);
}

class GlassRootProvider final
    : public IRawElementProviderSimple,
      public IRawElementProviderFragment,
      public IRawElementProviderFragmentRoot {
public:
    explicit GlassRootProvider(std::shared_ptr<UiaHostState> state) : state_(std::move(state)) {}

    void setChildLookup(IRawElementProviderSimple* (*lookup)(void*, UiaNodeId), void* ctx) {
        lookup_ = lookup;
        ctx_ = ctx;
    }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IRawElementProviderSimple)) {
            *ppv = static_cast<IRawElementProviderSimple*>(this);
        } else if (riid == __uuidof(IRawElementProviderFragment)) {
            *ppv = static_cast<IRawElementProviderFragment*>(this);
        } else if (riid == __uuidof(IRawElementProviderFragmentRoot)) {
            *ppv = static_cast<IRawElementProviderFragmentRoot*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    IFACEMETHODIMP_(ULONG) Release() override {
        const ULONG n = --refs_;
        if (n == 0) delete this;
        return n;
    }

    IFACEMETHODIMP get_ProviderOptions(ProviderOptions* ret) override {
        if (!ret) return E_POINTER;
        *ret = kProviderOptions;
        return S_OK;
    }
    IFACEMETHODIMP GetPatternProvider(PATTERNID, IUnknown** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        return S_OK;
    }
    IFACEMETHODIMP GetPropertyValue(PROPERTYID propId, VARIANT* ret) override {
        if (!ret) return E_POINTER;
        VariantInit(ret);
        if (!state_->alive || !state_->callback) return UIA_E_ELEMENTNOTAVAILABLE;
        switch (propId) {
        case UIA_ControlTypePropertyId:
            ret->vt = VT_I4;
            ret->lVal = UIA_WindowControlTypeId;
            return S_OK;
        case UIA_NamePropertyId:
            ret->vt = VT_BSTR;
            ret->bstrVal = SysAllocString(L"KeyboardClean");
            return S_OK;
        case UIA_AutomationIdPropertyId:
            ret->vt = VT_BSTR;
            ret->bstrVal = SysAllocString(L"KeyboardCleanWindow");
            return S_OK;
        case UIA_IsControlElementPropertyId:
        case UIA_IsContentElementPropertyId:
        case UIA_IsEnabledPropertyId:
            ret->vt = VT_BOOL;
            ret->boolVal = VARIANT_TRUE;
            return S_OK;
        case UIA_HasKeyboardFocusPropertyId:
            ret->vt = VT_BOOL;
            ret->boolVal = (hasActualWin32Focus(*state_)
                            && state_->callback->uiaFocusedNode() == UiaNodeId::root)
                ? VARIANT_TRUE : VARIANT_FALSE;
            return S_OK;
        default:
            return S_OK;
        }
    }
    IFACEMETHODIMP get_HostRawElementProvider(IRawElementProviderSimple** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        if (!state_->alive || !state_->hwnd) return S_OK;
        return UiaHostProviderFromHwnd(state_->hwnd, ret);
    }

    IFACEMETHODIMP Navigate(NavigateDirection dir, IRawElementProviderFragment** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        if (!state_->alive || !state_->callback) return UIA_E_ELEMENTNOTAVAILABLE;
        const auto children = visibleTopLevelChildren();
        if (children.empty()) return S_OK;
        UiaNodeId target = UiaNodeId::root;
        if (dir == NavigateDirection_FirstChild) target = children.front();
        else if (dir == NavigateDirection_LastChild) target = children.back();
        else return S_OK;
        return queryFragment(target, ret);
    }
    IFACEMETHODIMP GetRuntimeId(SAFEARRAY** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        return S_OK;
    }
    IFACEMETHODIMP get_BoundingRectangle(UiaRect* ret) override {
        if (!ret) return E_POINTER;
        if (!state_->alive || !state_->callback) return UIA_E_ELEMENTNOTAVAILABLE;
        *ret = toUiaRect(state_->callback->uiaScreenRect(UiaNodeId::root));
        return S_OK;
    }
    IFACEMETHODIMP GetEmbeddedFragmentRoots(SAFEARRAY** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        return S_OK;
    }
    IFACEMETHODIMP SetFocus() override {
        if (!state_->alive || !state_->hwnd || !state_->callback) return UIA_E_ELEMENTNOTAVAILABLE;
        state_->callback->uiaSetFocus(UiaNodeId::root);
        return S_OK;
    }
    IFACEMETHODIMP get_FragmentRoot(IRawElementProviderFragmentRoot** ret) override {
        if (!ret) return E_POINTER;
        *ret = this;
        AddRef();
        return S_OK;
    }

    IFACEMETHODIMP ElementProviderFromPoint(double x, double y, IRawElementProviderFragment** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        if (!state_->alive || !state_->callback) return UIA_E_ELEMENTNOTAVAILABLE;
        const UiaNodeId id = state_->callback->uiaHitTestScreenPoint(static_cast<int>(x), static_cast<int>(y));
        if (id == UiaNodeId::root) {
            *ret = this;
            AddRef();
            return S_OK;
        }
        return queryFragment(id, ret);
    }
    IFACEMETHODIMP GetFocus(IRawElementProviderFragment** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        if (!state_->alive || !state_->callback) return UIA_E_ELEMENTNOTAVAILABLE;
        if (!hasActualWin32Focus(*state_)) return S_OK;
        const UiaNodeId focused = state_->callback->uiaFocusedNode();
        if (focused == UiaNodeId::root || !state_->callback->uiaIsVisible(focused)) {
            *ret = this;
            AddRef();
            return S_OK;
        }
        return queryFragment(focused, ret);
    }

    std::vector<UiaNodeId> visibleTopLevelChildren() const {
        std::vector<UiaNodeId> out;
        if (!state_->alive || !state_->callback) return out;
        const UiaNodeId order[] = {
            UiaNodeId::backButton,
            UiaNodeId::lockSummary,
            UiaNodeId::countdownText,
            UiaNodeId::statusText,
            UiaNodeId::primaryAction,
            UiaNodeId::lockKeyboardToggle,
            UiaNodeId::lockPointerToggle,
            UiaNodeId::shortcutRecordButton,
            UiaNodeId::shortcutResetButton,
            UiaNodeId::autoStartToggle,
            UiaNodeId::startupSettings,
            UiaNodeId::viewLog,
            UiaNodeId::settingsButton,
            UiaNodeId::closeButton
        };
        for (auto id : order) {
            if (state_->callback->uiaIsVisible(id)) out.push_back(id);
        }
        return out;
    }

    HRESULT queryFragment(UiaNodeId id, IRawElementProviderFragment** ret) const {
        if (!lookup_) return S_OK;
        IRawElementProviderSimple* raw = lookup_(ctx_, id);
        if (!raw) return S_OK;
        return raw->QueryInterface(__uuidof(IRawElementProviderFragment), reinterpret_cast<void**>(ret));
    }

private:
    std::atomic<ULONG> refs_{1};
    std::shared_ptr<UiaHostState> state_;
    IRawElementProviderSimple* (*lookup_)(void*, UiaNodeId) = nullptr;
    void* ctx_ = nullptr;
};

class GlassChildProvider final
    : public IRawElementProviderSimple,
      public IRawElementProviderFragment,
      public IInvokeProvider,
      public IToggleProvider {
public:
    GlassChildProvider(std::shared_ptr<UiaHostState> state, GlassRootProvider* root, UiaNodeId id)
        : state_(std::move(state)), root_(root), id_(id) {
        if (root_) root_->AddRef();
    }
    ~GlassChildProvider() {
        if (root_) root_->Release();
    }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IRawElementProviderSimple)) {
            *ppv = static_cast<IRawElementProviderSimple*>(this);
        } else if (riid == __uuidof(IRawElementProviderFragment)) {
            *ppv = static_cast<IRawElementProviderFragment*>(this);
        } else if (riid == __uuidof(IInvokeProvider) && supportsInvoke()) {
            *ppv = static_cast<IInvokeProvider*>(this);
        } else if (riid == __uuidof(IToggleProvider) && supportsToggle()) {
            *ppv = static_cast<IToggleProvider*>(this);
        } else {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return ++refs_; }
    IFACEMETHODIMP_(ULONG) Release() override {
        const ULONG n = --refs_;
        if (n == 0) delete this;
        return n;
    }

    IFACEMETHODIMP get_ProviderOptions(ProviderOptions* ret) override {
        if (!ret) return E_POINTER;
        *ret = kProviderOptions;
        return S_OK;
    }
    IFACEMETHODIMP GetPatternProvider(PATTERNID patternId, IUnknown** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        if (!state_->alive || !state_->callback) return UIA_E_ELEMENTNOTAVAILABLE;
        if (patternId == UIA_InvokePatternId && supportsInvoke()) {
            *ret = static_cast<IInvokeProvider*>(this);
            AddRef();
        } else if (patternId == UIA_TogglePatternId && supportsToggle()) {
            *ret = static_cast<IToggleProvider*>(this);
            AddRef();
        }
        return S_OK;
    }
    IFACEMETHODIMP GetPropertyValue(PROPERTYID propId, VARIANT* ret) override {
        if (!ret) return E_POINTER;
        VariantInit(ret);
        if (!state_->alive || !state_->callback) return UIA_E_ELEMENTNOTAVAILABLE;
        switch (propId) {
        case UIA_ControlTypePropertyId:
            ret->vt = VT_I4;
            ret->lVal = controlTypeId();
            return S_OK;
        case UIA_NamePropertyId: {
            const auto name = state_->callback->uiaName(id_);
            ret->vt = VT_BSTR;
            ret->bstrVal = SysAllocString(name.c_str());
            return S_OK;
        }
        case UIA_AutomationIdPropertyId:
            ret->vt = VT_BSTR;
            ret->bstrVal = SysAllocString(automationId());
            return S_OK;
        case UIA_IsControlElementPropertyId:
        case UIA_IsContentElementPropertyId:
            ret->vt = VT_BOOL;
            ret->boolVal = VARIANT_TRUE;
            return S_OK;
        case UIA_IsEnabledPropertyId:
            ret->vt = VT_BOOL;
            ret->boolVal = (state_->callback->uiaIsWindowVisible() && state_->callback->uiaIsVisible(id_)
                            && state_->callback->uiaIsEnabled(id_)) ? VARIANT_TRUE : VARIANT_FALSE;
            return S_OK;
        case UIA_IsOffscreenPropertyId:
            ret->vt = VT_BOOL;
            ret->boolVal = state_->callback->uiaIsOffscreen(id_) ? VARIANT_TRUE : VARIANT_FALSE;
            return S_OK;
        case UIA_IsKeyboardFocusablePropertyId:
            ret->vt = VT_BOOL;
            ret->boolVal = (isFocusable() && state_->callback->uiaIsVisible(id_)
                            && state_->callback->uiaIsEnabled(id_)) ? VARIANT_TRUE : VARIANT_FALSE;
            return S_OK;
        case UIA_HasKeyboardFocusPropertyId:
            ret->vt = VT_BOOL;
            ret->boolVal = (hasActualWin32Focus(*state_) && state_->callback->uiaFocusedNode() == id_)
                ? VARIANT_TRUE : VARIANT_FALSE;
            return S_OK;
        case UIA_LiveSettingPropertyId:
            if (id_ == UiaNodeId::statusText) {
                ret->vt = VT_I4;
                ret->lVal = Polite;
            }
            return S_OK;
        default:
            return S_OK;
        }
    }
    IFACEMETHODIMP get_HostRawElementProvider(IRawElementProviderSimple** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        return S_OK;
    }

    IFACEMETHODIMP Navigate(NavigateDirection dir, IRawElementProviderFragment** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        if (!state_->alive || !state_->callback || !root_) return UIA_E_ELEMENTNOTAVAILABLE;
        switch (dir) {
        case NavigateDirection_Parent:
            *ret = static_cast<IRawElementProviderFragment*>(root_);
            root_->AddRef();
            return S_OK;
        case NavigateDirection_NextSibling:
        case NavigateDirection_PreviousSibling: {
            const auto siblings = root_->visibleTopLevelChildren();
            for (std::size_t i = 0; i < siblings.size(); ++i) {
                if (siblings[i] != id_) continue;
                if (dir == NavigateDirection_NextSibling && i + 1 < siblings.size())
                    return root_->queryFragment(siblings[i + 1], ret);
                if (dir == NavigateDirection_PreviousSibling && i > 0)
                    return root_->queryFragment(siblings[i - 1], ret);
            }
            return S_OK;
        }
        default:
            return S_OK;
        }
    }
    IFACEMETHODIMP GetRuntimeId(SAFEARRAY** ret) override {
        if (!ret) return E_POINTER;
        *ret = makeRuntimeId(state_->hwnd, id_);
        return *ret ? S_OK : E_OUTOFMEMORY;
    }
    IFACEMETHODIMP get_BoundingRectangle(UiaRect* ret) override {
        if (!ret) return E_POINTER;
        if (!state_->alive || !state_->callback) return UIA_E_ELEMENTNOTAVAILABLE;
        *ret = toUiaRect(state_->callback->uiaScreenRect(id_));
        return S_OK;
    }
    IFACEMETHODIMP GetEmbeddedFragmentRoots(SAFEARRAY** ret) override {
        if (!ret) return E_POINTER;
        *ret = nullptr;
        return S_OK;
    }
    IFACEMETHODIMP SetFocus() override {
        if (!state_->alive || !state_->callback) return UIA_E_ELEMENTNOTAVAILABLE;
        if (!state_->callback->uiaIsWindowVisible() || !state_->callback->uiaIsVisible(id_))
            return UIA_E_ELEMENTNOTAVAILABLE;
        if (!state_->callback->uiaIsEnabled(id_) || !isFocusable())
            return UIA_E_ELEMENTNOTENABLED;
        state_->callback->uiaSetFocus(id_);
        return S_OK;
    }
    IFACEMETHODIMP get_FragmentRoot(IRawElementProviderFragmentRoot** ret) override {
        if (!ret) return E_POINTER;
        if (!state_->alive || !root_) return UIA_E_ELEMENTNOTAVAILABLE;
        *ret = static_cast<IRawElementProviderFragmentRoot*>(root_);
        root_->AddRef();
        return S_OK;
    }

    IFACEMETHODIMP Invoke() override {
        if (!supportsInvoke()) return E_NOTIMPL;
        if (!state_->alive || !state_->callback) return UIA_E_ELEMENTNOTAVAILABLE;
        if (!state_->callback->uiaIsWindowVisible() || !state_->callback->uiaIsVisible(id_))
            return UIA_E_ELEMENTNOTAVAILABLE;
        if (!state_->callback->uiaIsEnabled(id_)) return UIA_E_ELEMENTNOTENABLED;
        return state_->callback->uiaInvoke(id_) ? S_OK : UIA_E_ELEMENTNOTENABLED;
    }

    IFACEMETHODIMP Toggle() override {
        if (!supportsToggle()) return E_NOTIMPL;
        if (!state_->alive || !state_->callback) return UIA_E_ELEMENTNOTAVAILABLE;
        if (!state_->callback->uiaIsWindowVisible() || !state_->callback->uiaIsVisible(id_))
            return UIA_E_ELEMENTNOTAVAILABLE;
        if (!state_->callback->uiaIsEnabled(id_)) return UIA_E_ELEMENTNOTENABLED;
        return state_->callback->uiaToggle(id_) ? S_OK : UIA_E_ELEMENTNOTENABLED;
    }
    IFACEMETHODIMP get_ToggleState(ToggleState* ret) override {
        if (!ret) return E_POINTER;
        if (!supportsToggle()) return E_NOTIMPL;
        if (!state_->alive || !state_->callback) return UIA_E_ELEMENTNOTAVAILABLE;
        *ret = state_->callback->uiaToggleState(id_);
        return S_OK;
    }

private:
    bool supportsToggle() const {
        return id_ == UiaNodeId::lockKeyboardToggle
            || id_ == UiaNodeId::lockPointerToggle
            || id_ == UiaNodeId::autoStartToggle;
    }
    bool supportsInvoke() const {
        return id_ == UiaNodeId::settingsButton
            || id_ == UiaNodeId::backButton
            || id_ == UiaNodeId::lockSummary
            || id_ == UiaNodeId::primaryAction
            || id_ == UiaNodeId::shortcutRecordButton
            || id_ == UiaNodeId::shortcutResetButton
            || id_ == UiaNodeId::startupSettings
            || id_ == UiaNodeId::viewLog
            || id_ == UiaNodeId::closeButton;
    }
    bool isFocusable() const {
        return supportsInvoke() || supportsToggle();
    }
    CONTROLTYPEID controlTypeId() const {
        switch (id_) {
        case UiaNodeId::lockKeyboardToggle:
        case UiaNodeId::lockPointerToggle:
        case UiaNodeId::autoStartToggle:
            return UIA_CheckBoxControlTypeId;
        case UiaNodeId::startupSettings:
            return UIA_HyperlinkControlTypeId;
        case UiaNodeId::settingsButton:
        case UiaNodeId::backButton:
        case UiaNodeId::lockSummary:
        case UiaNodeId::primaryAction:
        case UiaNodeId::shortcutRecordButton:
        case UiaNodeId::shortcutResetButton:
        case UiaNodeId::viewLog:
        case UiaNodeId::closeButton:
            return UIA_ButtonControlTypeId;
        default:
            return UIA_TextControlTypeId;
        }
    }
    const wchar_t* automationId() const {
        switch (id_) {
        case UiaNodeId::settingsButton: return L"SettingsButton";
        case UiaNodeId::backButton: return L"SettingsBackButton";
        case UiaNodeId::lockSummary: return L"LockSummaryButton";
        case UiaNodeId::statusText: return L"StatusText";
        case UiaNodeId::countdownText: return L"CountdownText";
        case UiaNodeId::primaryAction: return L"PrimaryActionButton";
        case UiaNodeId::viewLog: return L"ViewLastLogButton";
        case UiaNodeId::closeButton: return L"CloseToTrayButton";
        case UiaNodeId::lockKeyboardToggle: return L"LockKeyboardToggle";
        case UiaNodeId::lockPointerToggle: return L"LockPointerToggle";
        case UiaNodeId::shortcutRecordButton: return L"ShortcutRecordButton";
        case UiaNodeId::shortcutResetButton: return L"ShortcutResetButton";
        case UiaNodeId::autoStartToggle: return L"LaunchAtLoginToggle";
        case UiaNodeId::startupSettings: return L"StartupSettingsLink";
        default: return L"";
        }
    }

    std::atomic<ULONG> refs_{1};
    std::shared_ptr<UiaHostState> state_;
    GlassRootProvider* root_ = nullptr;
    UiaNodeId id_;
};

}

GlassUiaController::GlassUiaController() = default;
GlassUiaController::~GlassUiaController() { detachAndDestroy(); }

void GlassUiaController::attach(HWND hwnd, UiaHostCallback* callback) {
    detachAndDestroy();
    state_ = std::make_shared<UiaHostState>();
    state_->hwnd = hwnd;
    state_->callback = callback;
    state_->alive = true;

    auto* root = new GlassRootProvider(state_);
    root->setChildLookup([](void* ctx, UiaNodeId id) -> IRawElementProviderSimple* {
        return static_cast<GlassUiaController*>(ctx)->providerFor(id);
    }, this);
    root_ = root;
    children_[static_cast<int>(UiaNodeId::root)] = root_;

    const UiaNodeId leafIds[] = {
        UiaNodeId::settingsButton, UiaNodeId::backButton, UiaNodeId::lockSummary,
        UiaNodeId::statusText, UiaNodeId::countdownText, UiaNodeId::primaryAction,
        UiaNodeId::viewLog, UiaNodeId::closeButton,
        UiaNodeId::lockKeyboardToggle, UiaNodeId::lockPointerToggle,
        UiaNodeId::shortcutRecordButton, UiaNodeId::shortcutResetButton,
        UiaNodeId::autoStartToggle, UiaNodeId::startupSettings
    };
    for (auto id : leafIds) {
        children_[static_cast<int>(id)] = new GlassChildProvider(state_, root, id);
    }
}

void GlassUiaController::detachAndDestroy() {
    HWND hwnd = nullptr;
    if (state_) {
        hwnd = state_->hwnd;
        state_->alive = false;
        state_->callback = nullptr;
    }
    if (hwnd) {
        UiaReturnRawElementProvider(hwnd, 0, 0, nullptr);
    }
    for (int i = 0; i < static_cast<int>(UiaNodeId::count); ++i) {
        if (children_[i]) {
            children_[i]->Release();
            children_[i] = nullptr;
        }
    }
    root_ = nullptr;
    state_.reset();
}

IRawElementProviderSimple* GlassUiaController::providerFor(UiaNodeId id) {
    const int idx = static_cast<int>(id);
    if (idx < 0 || idx >= static_cast<int>(UiaNodeId::count)) return nullptr;
    return children_[idx];
}

LRESULT GlassUiaController::handleGetObject(WPARAM wParam, LPARAM lParam) {
    if (!state_ || !state_->alive || !root_) return 0;
    if (static_cast<long>(lParam) == UiaRootObjectId) {
        return UiaReturnRawElementProvider(state_->hwnd, wParam, lParam, root_);
    }
    return 0;
}

void GlassUiaController::notifyFocusChanged(UiaNodeId id) {
    if (!state_ || !state_->alive || !UiaClientsAreListening()) return;
    if (auto* p = providerFor(id)) {
        UiaRaiseAutomationEvent(p, UIA_AutomationFocusChangedEventId);
    }
}

void GlassUiaController::notifyPhaseOrStatusChanged() {
    if (!state_ || !state_->alive || !UiaClientsAreListening()) return;
    if (auto* st = providerFor(UiaNodeId::statusText)) {
        UiaRaiseAutomationEvent(st, UIA_LiveRegionChangedEventId);
    }
    if (root_) {
        UiaRaiseStructureChangedEvent(root_, StructureChangeType_ChildrenInvalidated, nullptr, 0);
    }
}

void GlassUiaController::notifyToggleChanged(UiaNodeId id, ToggleState oldState, ToggleState newState) {
    if (!state_ || !state_->alive || !UiaClientsAreListening() || oldState == newState) return;
    if (auto* p = providerFor(id)) {
        VARIANT oldV{}, newV{};
        oldV.vt = VT_I4;
        oldV.lVal = oldState;
        newV.vt = VT_I4;
        newV.lVal = newState;
        UiaRaiseAutomationPropertyChangedEvent(p, UIA_ToggleToggleStatePropertyId, oldV, newV);
    }
}

}
