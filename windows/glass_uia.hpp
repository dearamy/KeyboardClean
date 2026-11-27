#pragma once
#include "autostart.hpp"
#include "glass_theme.hpp"
#include <windows.h>
#include <ole2.h>
#include <UIAutomation.h>
#include <memory>
#include <string>

namespace clean {

enum class UiaNodeId : int {
    root = 0,
    settingsButton = 1,
    backButton = 2,
    lockSummary = 3,
    statusText = 4,
    countdownText = 5,
    primaryAction = 6,
    viewLog = 7,
    closeButton = 8,
    lockKeyboardToggle = 9,
    lockPointerToggle = 10,
    shortcutRecordButton = 11,
    shortcutResetButton = 12,
    autoStartToggle = 13,
    startupSettings = 14,
    count = 15
};

struct UiaHostCallback {
    virtual ~UiaHostCallback() = default;
    virtual bool uiaIsVisible(UiaNodeId id) const = 0;
    virtual bool uiaIsEnabled(UiaNodeId id) const = 0;
    virtual bool uiaIsOffscreen(UiaNodeId id) const = 0;
    virtual bool uiaIsWindowVisible() const = 0;
    virtual RECT uiaScreenRect(UiaNodeId id) const = 0;
    virtual std::wstring uiaName(UiaNodeId id) const = 0;
    virtual ToggleState uiaToggleState(UiaNodeId id) const = 0;
    virtual UiaNodeId uiaFocusedNode() const = 0;
    virtual void uiaSetFocus(UiaNodeId id) = 0;
    virtual bool uiaInvoke(UiaNodeId id) = 0;
    virtual bool uiaToggle(UiaNodeId id) = 0;
    virtual UiaNodeId uiaHitTestScreenPoint(int xPx, int yPx) const = 0;
};

struct UiaHostState {
    HWND hwnd = nullptr;
    UiaHostCallback* callback = nullptr;
    bool alive = true;
};

class GlassUiaController {
public:
    GlassUiaController();
    ~GlassUiaController();

    void attach(HWND hwnd, UiaHostCallback* callback);
    void detachAndDestroy();

    LRESULT handleGetObject(WPARAM wParam, LPARAM lParam);
    void notifyFocusChanged(UiaNodeId id);
    void notifyPhaseOrStatusChanged();
    void notifyToggleChanged(UiaNodeId id, ToggleState oldState, ToggleState newState);

private:
    IRawElementProviderSimple* providerFor(UiaNodeId id);

    std::shared_ptr<UiaHostState> state_;
    IRawElementProviderSimple* root_ = nullptr;
    IRawElementProviderSimple* children_[static_cast<int>(UiaNodeId::count)]{};
};

}
