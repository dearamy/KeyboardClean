#pragma once
#include "glass_theme.hpp"
#include "session.hpp"
#include <dwrite.h>
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>

namespace clean {

inline constexpr float kMinCountdownFontDip = 4.5f;
inline constexpr float kMinLabelFontDip = 4.5f;
inline constexpr int kMaxTextFitAttempts = 8;
inline constexpr int kMinGdiFontPx = 6;
inline constexpr float kTextFitWidthSafetyFactor = 0.97f;
inline constexpr float kTextFitHeightSafetyFactor = 0.95f;
inline constexpr float kTextFitCircleSafetyFactor = 0.98f;
inline constexpr float kTextFitScaleConvergence = 0.995f;
inline constexpr float kTextFitSizeDeltaEpsilon = 0.01f;

namespace detail {

template<class T>
class ScopedCom {
public:
    ScopedCom() = default;
    ~ScopedCom() { reset(); }
    ScopedCom(const ScopedCom&) = delete;
    ScopedCom& operator=(const ScopedCom&) = delete;
    ScopedCom(ScopedCom&& other) noexcept : ptr_(other.ptr_) { other.ptr_ = nullptr; }
    ScopedCom& operator=(ScopedCom&& other) noexcept {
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
    [[nodiscard]] T* get() const { return ptr_; }
    [[nodiscard]] T* detach() {
        T* out = ptr_;
        ptr_ = nullptr;
        return out;
    }
    T* operator->() const { return ptr_; }
    explicit operator bool() const { return ptr_ != nullptr; }

private:
    T* ptr_ = nullptr;
};

} // namespace detail

struct CountdownFitMetrics {
    float fontSizeDip = 0.0f;
    float inkOffsetX = 0.0f;
    float inkOffsetY = 0.0f;
    float usedWidthDip = 0.0f;
    float inkWidthDip = 0.0f;
    float inkHeightDip = 0.0f;
    DipRect inkRectDip{};
    bool fitsBox = false;
    bool fitsCircle = false;
};

struct SingleLineFitMetrics {
    float fontSizeDip = 0.0f;
    float measuredWidthDip = 0.0f;
    float measuredHeightDip = 0.0f;
    bool fitsBox = false;
    bool trimmed = false;
};

[[nodiscard]] inline bool circleContainsRectCorners(float cx, float cy, float radius,
                                                    float left, float top, float right, float bottom) {
    if (radius <= 0.0f) return false;
    const float maxDx = std::max(std::fabs(left - cx), std::fabs(right - cx));
    const float maxDy = std::max(std::fabs(top - cy), std::fabs(bottom - cy));
    return std::hypot(maxDx, maxDy) <= radius;
}

[[nodiscard]] inline const wchar_t* orbSubtitleForState(Phase phase, LockTargets targets) {
    if (phase == Phase::preparing) {
        return L"Preparing lock...";
    }
    if (targets.keyboard && targets.pointer) {
        return L"Keyboard & Pointer";
    }
    if (targets.keyboard) {
        return L"Keyboard Locked";
    }
    return L"Pointer Only";
}

[[nodiscard]] inline std::wstring microHoldLabelText(std::wstring_view shortcutLabel, bool holding) {
    std::wstring text = holding ? L"Keep holding " : L"Hold ";
    text.append(shortcutLabel);
    return text;
}

inline bool fitCountdownFormatDWrite(
    IDWriteFactory* factory,
    IDWriteTypography* tabularTypo,
    const wchar_t* family,
    float boxWidthDip,
    float boxHeightDip,
    float targetFontSizeDip,
    float dialCenterX,
    float dialCenterY,
    const DipRect& targetRect,
    float innerClearRadius,
    IDWriteTextFormat** outFormat,
    CountdownFitMetrics& outMetrics,
    std::wstring_view sampleText = L"10:00") {
    if (outFormat) *outFormat = nullptr;
    outMetrics = {};
    if (!factory || !family || boxWidthDip <= 0.0f || boxHeightDip <= 0.0f || targetRect.empty() || sampleText.empty()) {
        return false;
    }

    const float layoutW = std::max(1.0f, targetRect.width());
    const float layoutH = std::max(1.0f, targetRect.height());
    const float limitW = std::max(1.0f, std::min(boxWidthDip, layoutW));
    const float limitH = std::max(1.0f, std::min(boxHeightDip, layoutH));
    const UINT32 sampleLen = static_cast<UINT32>(sampleText.size());

    float size = std::max(kMinCountdownFontDip, targetFontSizeDip);
    detail::ScopedCom<IDWriteTextFormat> bestFormat;
    CountdownFitMetrics bestMetrics{};

    for (int attempt = 0; attempt < kMaxTextFitAttempts; ++attempt) {
        detail::ScopedCom<IDWriteTextFormat> candidate;
        if (FAILED(factory->CreateTextFormat(family, nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                             size, L"en-us", candidate.put())) || !candidate) {
            break;
        }
        candidate->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        candidate->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        candidate->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

        CountdownFitMetrics cur{};
        cur.fontSizeDip = size;

        detail::ScopedCom<IDWriteTextLayout> layout;
        if (SUCCEEDED(factory->CreateTextLayout(sampleText.data(), sampleLen, candidate.get(),
                                                layoutW, layoutH, layout.put())) && layout) {
            if (tabularTypo) {
                layout->SetTypography(tabularTypo, DWRITE_TEXT_RANGE{0, sampleLen});
            }
            DWRITE_TEXT_METRICS tm{};
            DWRITE_OVERHANG_METRICS ov{};
            if (SUCCEEDED(layout->GetMetrics(&tm)) && SUCCEEDED(layout->GetOverhangMetrics(&ov))) {
                const float inkLeftInLayout = -ov.left;
                const float inkRightInLayout = layoutW + ov.right;
                const float inkTopInLayout = -ov.top;
                const float inkBottomInLayout = layoutH + ov.bottom;
                const float inkW = std::max(1.0f, inkRightInLayout - inkLeftInLayout);
                const float inkH = std::max(1.0f, inkBottomInLayout - inkTopInLayout);
                const float usedW = std::max(tm.widthIncludingTrailingWhitespace, inkW);

                const float inkCenterX = (inkLeftInLayout + inkRightInLayout) * 0.5f;
                const float inkCenterY = (inkTopInLayout + inkBottomInLayout) * 0.5f;
                const float inkOffsetX = (layoutW * 0.5f) - inkCenterX;
                const float inkOffsetY = (layoutH * 0.5f) - inkCenterY;

                const DipRect drawnInk{
                    targetRect.left + inkOffsetX + inkLeftInLayout,
                    targetRect.top + inkOffsetY + inkTopInLayout,
                    targetRect.left + inkOffsetX + inkRightInLayout,
                    targetRect.top + inkOffsetY + inkBottomInLayout
                };

                const bool fitsBox = (usedW <= limitW) && (inkH <= limitH);
                const bool fitsCircle = circleContainsRectCorners(
                    dialCenterX, dialCenterY, innerClearRadius,
                    drawnInk.left, drawnInk.top, drawnInk.right, drawnInk.bottom);

                cur.inkOffsetX = inkOffsetX;
                cur.inkOffsetY = inkOffsetY;
                cur.usedWidthDip = usedW;
                cur.inkWidthDip = inkW;
                cur.inkHeightDip = inkH;
                cur.inkRectDip = drawnInk;
                cur.fitsBox = fitsBox;
                cur.fitsCircle = fitsCircle;

                bestFormat = std::move(candidate);
                bestMetrics = cur;

                if (fitsBox && fitsCircle) {
                    break;
                }

                float scale = 1.0f;
                if (usedW > limitW) {
                    scale = std::min(scale, (limitW / usedW) * kTextFitWidthSafetyFactor);
                }
                if (inkH > limitH) {
                    scale = std::min(scale, (limitH / inkH) * kTextFitHeightSafetyFactor);
                }
                if (!fitsCircle && innerClearRadius > 0.0f) {
                    const float ox = std::fabs(targetRect.centerX() - dialCenterX);
                    const float oy = std::fabs(targetRect.centerY() - dialCenterY);
                    const float hw = inkW * 0.5f;
                    const float hh = inkH * 0.5f;
                    const float safeR = innerClearRadius * kTextFitCircleSafetyFactor;
                    const float a = hw * hw + hh * hh;
                    const float c = ox * ox + oy * oy - safeR * safeR;
                    if (a > 0.0f && c < 0.0f) {
                        const float b = ox * hw + oy * hh;
                        const float k = (-b + std::sqrt(std::max(0.0f, b * b - a * c))) / a;
                        scale = std::min(scale, k);
                    } else {
                        const float maxDx = std::max(std::fabs(drawnInk.left - dialCenterX),
                                                     std::fabs(drawnInk.right - dialCenterX));
                        const float maxDy = std::max(std::fabs(drawnInk.top - dialCenterY),
                                                     std::fabs(drawnInk.bottom - dialCenterY));
                        const float dist = std::hypot(maxDx, maxDy);
                        if (dist > 0.0f) {
                            scale = std::min(scale, (safeR / dist) * kTextFitCircleSafetyFactor);
                        }
                    }
                }

                if (scale < kTextFitScaleConvergence && size > kMinCountdownFontDip) {
                    const float nextSize = std::max(kMinCountdownFontDip, size * scale);
                    if (std::fabs(nextSize - size) >= kTextFitSizeDeltaEpsilon) {
                        size = nextSize;
                        continue;
                    }
                }
                break;
            }
        }

        bestFormat = std::move(candidate);
        bestMetrics = cur;
        break;
    }

    if (!bestFormat) {
        return false;
    }
    if (outFormat) {
        *outFormat = bestFormat.detach();
    }
    outMetrics = bestMetrics;
    return true;
}

inline bool fitSingleLineFormatDWrite(
    IDWriteFactory* factory,
    const wchar_t* family,
    DWRITE_FONT_WEIGHT weight,
    std::wstring_view text,
    float maxWidthDip,
    float maxHeightDip,
    float startFontDip,
    IDWriteTextFormat** outFormat,
    IDWriteTextLayout** outLayout,
    SingleLineFitMetrics& outMetrics,
    bool applyEllipsisOnFloor = true) {
    if (outFormat) *outFormat = nullptr;
    if (outLayout) *outLayout = nullptr;
    outMetrics = {};
    if (!factory || !family || maxWidthDip <= 0.0f || maxHeightDip <= 0.0f) {
        return false;
    }

    const UINT32 textLen = static_cast<UINT32>(text.size());
    float size = std::max(kMinLabelFontDip, startFontDip);
    detail::ScopedCom<IDWriteTextFormat> bestFormat;
    detail::ScopedCom<IDWriteTextLayout> bestLayout;
    SingleLineFitMetrics bestMetrics{};

    for (int attempt = 0; attempt < kMaxTextFitAttempts; ++attempt) {
        detail::ScopedCom<IDWriteTextFormat> candFmt;
        if (FAILED(factory->CreateTextFormat(family, nullptr, weight,
                                             DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                             size, L"en-us", candFmt.put())) || !candFmt) {
            break;
        }
        candFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        candFmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        candFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

        detail::ScopedCom<IDWriteTextLayout> candLayout;
        if (FAILED(factory->CreateTextLayout(text.data(), textLen, candFmt.get(),
                                             maxWidthDip, maxHeightDip, candLayout.put())) || !candLayout) {
            break;
        }

        DWRITE_TEXT_METRICS tm{};
        DWRITE_OVERHANG_METRICS ov{};
        float usedW = 0.0f;
        float usedH = 0.0f;
        bool fits = true;
        if (SUCCEEDED(candLayout->GetMetrics(&tm)) && SUCCEEDED(candLayout->GetOverhangMetrics(&ov))) {
            const float inkW = text.empty() ? 0.0f : std::max(0.0f, maxWidthDip + ov.left + ov.right);
            const float inkH = text.empty() ? 0.0f : std::max(0.0f, maxHeightDip + ov.top + ov.bottom);
            usedW = std::max(tm.widthIncludingTrailingWhitespace, inkW);
            usedH = std::max(tm.height, inkH);
            fits = (usedW <= maxWidthDip) && (usedH <= maxHeightDip);
        }

        bestFormat = std::move(candFmt);
        bestLayout = std::move(candLayout);
        bestMetrics = {size, usedW, usedH, fits, false};

        if (fits || size <= kMinLabelFontDip) {
            break;
        }

        float scale = 1.0f;
        if (usedW > maxWidthDip && usedW > 0.0f) {
            scale = std::min(scale, (maxWidthDip / usedW) * kTextFitWidthSafetyFactor);
        }
        if (usedH > maxHeightDip && usedH > 0.0f) {
            scale = std::min(scale, (maxHeightDip / usedH) * kTextFitHeightSafetyFactor);
        }

        const float nextSize = std::max(kMinLabelFontDip, size * scale);
        if (std::fabs(nextSize - size) < kTextFitSizeDeltaEpsilon) {
            break;
        }
        size = nextSize;
    }

    if (!bestFormat || !bestLayout) {
        return false;
    }

    if (!bestMetrics.fitsBox && applyEllipsisOnFloor) {
        const DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        detail::ScopedCom<IDWriteInlineObject> ellipsis;
        factory->CreateEllipsisTrimmingSign(bestFormat.get(), ellipsis.put());
        bestFormat->SetTrimming(&trim, ellipsis.get());
        bestLayout->SetTrimming(&trim, ellipsis.get());
        bestMetrics.trimmed = true;
    }

    if (outFormat) {
        *outFormat = bestFormat.detach();
    }
    if (outLayout) {
        *outLayout = bestLayout.detach();
    }
    outMetrics = bestMetrics;
    return true;
}

[[nodiscard]] inline HFONT fitSingleLineFontGdi(
    HDC dc,
    int dpi,
    const wchar_t* family,
    int weight,
    std::wstring_view text,
    int maxWidthPx,
    int maxHeightPx,
    float startFontDip,
    int& outFontPx,
    SIZE& outMeasuredPx) {
    outFontPx = 0;
    outMeasuredPx = {0, 0};
    if (!dc || !family || maxWidthPx <= 0 || maxHeightPx <= 0) {
        return nullptr;
    }

    int fontPx = std::max(kMinGdiFontPx, dipToPx(std::max(kMinLabelFontDip, startFontDip), dpi));
    HFONT bestFont = nullptr;
    int bestFontPx = 0;
    SIZE bestMeasured{0, 0};

    const auto tryCreateAndMeasure = [&](int pxHeight, int avgCharWidth, HFONT& outCand, int& outW, int& outH) -> bool {
        outCand = CreateFontW(
            -pxHeight, avgCharWidth, 0, 0, weight, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_SWISS, family);
        if (!outCand) return false;
        outW = 0;
        outH = 0;
        if (!text.empty()) {
            HGDIOBJ oldObj = SelectObject(dc, outCand);
            RECT calc{0, 0, maxWidthPx, maxHeightPx};
            DrawTextW(dc, text.data(), static_cast<int>(text.size()), &calc,
                      DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
            SelectObject(dc, oldObj);
            outW = std::max(0, static_cast<int>(calc.right - calc.left));
            outH = std::max(0, static_cast<int>(calc.bottom - calc.top));
        }
        return true;
    };

    for (int attempt = 0; attempt < kMaxTextFitAttempts; ++attempt) {
        HFONT cand = nullptr;
        int mw = 0;
        int mh = 0;
        if (!tryCreateAndMeasure(fontPx, 0, cand, mw, mh)) {
            break;
        }

        if (bestFont) {
            DeleteObject(bestFont);
        }
        bestFont = cand;
        bestFontPx = fontPx;
        bestMeasured = {mw, mh};

        if (mw <= maxWidthPx && mh <= maxHeightPx) {
            break;
        }
        if (fontPx <= kMinGdiFontPx) {
            if (mw > maxWidthPx && !text.empty()) {
                TEXTMETRICW tm{};
                HGDIOBJ oldObj = SelectObject(dc, bestFont);
                const BOOL gotTm = GetTextMetricsW(dc, &tm);
                SelectObject(dc, oldObj);
                const int baseAveW = (gotTm != FALSE && tm.tmAveCharWidth > 0)
                    ? static_cast<int>(tm.tmAveCharWidth)
                    : std::max(1, mw / static_cast<int>(text.size()));
                int narrowW = std::max(
                    1, static_cast<int>(std::floor(static_cast<float>(baseAveW)
                                                   * (static_cast<float>(maxWidthPx) / static_cast<float>(mw)))));
                for (int cw = narrowW; cw >= 1; --cw) {
                    HFONT narrowCand = nullptr;
                    int nw = 0;
                    int nh = 0;
                    if (!tryCreateAndMeasure(fontPx, cw, narrowCand, nw, nh)) {
                        break;
                    }
                    if (nw < bestMeasured.cx) {
                        DeleteObject(bestFont);
                        bestFont = narrowCand;
                        bestMeasured = {nw, nh};
                    } else {
                        DeleteObject(narrowCand);
                    }
                    if (bestMeasured.cx <= maxWidthPx && bestMeasured.cy <= maxHeightPx) {
                        break;
                    }
                }
            }
            break;
        }

        float scale = 1.0f;
        if (mw > maxWidthPx && mw > 0) {
            scale = std::min(scale, (static_cast<float>(maxWidthPx) / static_cast<float>(mw)) * kTextFitWidthSafetyFactor);
        }
        if (mh > maxHeightPx && mh > 0) {
            scale = std::min(scale, (static_cast<float>(maxHeightPx) / static_cast<float>(mh)) * kTextFitHeightSafetyFactor);
        }

        int nextPx = std::max(kMinGdiFontPx, static_cast<int>(std::floor(static_cast<float>(fontPx) * scale)));
        if (nextPx >= fontPx) {
            nextPx = std::max(kMinGdiFontPx, fontPx - 1);
        }
        fontPx = nextPx;
    }

    outFontPx = bestFontPx;
    outMeasuredPx = bestMeasured;
    return bestFont;
}

} // namespace clean
