#pragma once
#include "session.hpp"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace clean {

struct ColorRgba {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;

    static constexpr ColorRgba fromHex(std::uint32_t rgb, float alpha = 1.0f) {
        return {
            static_cast<float>((rgb >> 16) & 0xff) / 255.0f,
            static_cast<float>((rgb >> 8) & 0xff) / 255.0f,
            static_cast<float>(rgb & 0xff) / 255.0f,
            alpha
        };
    }

    static ColorRgba fromColorRef(COLORREF ref, float alpha = 1.0f) {
        return {
            static_cast<float>(GetRValue(ref)) / 255.0f,
            static_cast<float>(GetGValue(ref)) / 255.0f,
            static_cast<float>(GetBValue(ref)) / 255.0f,
            alpha
        };
    }

    static constexpr ColorRgba lerp(ColorRgba a, ColorRgba b, float t) {
        const float k = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
        return {
            a.r + (b.r - a.r) * k,
            a.g + (b.g - a.g) * k,
            a.b + (b.b - a.b) * k,
            a.a + (b.a - a.a) * k
        };
    }

    COLORREF toColorRef() const {
        const auto clampByte = [](float v) -> BYTE {
            const float c = std::clamp(v, 0.0f, 1.0f);
            return static_cast<BYTE>(std::lround(c * 255.0f));
        };
        return RGB(clampByte(r), clampByte(g), clampByte(b));
    }
};

inline ColorRgba compositeOver(ColorRgba fg, ColorRgba bg) {
    const float invA = 1.0f - fg.a;
    return {
        fg.r * fg.a + bg.r * invA,
        fg.g * fg.a + bg.g * invA,
        fg.b * fg.a + bg.b * invA,
        1.0f
    };
}

inline double srgbLuminance(ColorRgba c) {
    const auto lin = [](double ch) {
        return ch <= 0.03928 ? ch / 12.92 : std::pow((ch + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * lin(c.r) + 0.7152 * lin(c.g) + 0.0722 * lin(c.b);
}

inline double contrastRatio(ColorRgba a, ColorRgba b) {
    const double l1 = srgbLuminance(a);
    const double l2 = srgbLuminance(b);
    const double hi = std::max(l1, l2);
    const double lo = std::min(l1, l2);
    return (hi + 0.05) / (lo + 0.05);
}

// Bounded polling budget for pending WinRT HostBackdropBrush readiness rechecks
// (shared by GlassRenderer, app timer scheduling, and unit tests).
inline constexpr ULONGLONG kMaxPendingHostBackdropRecheckMs = 2000;

struct PendingBackdropPollBudget {
    bool active = false;
    bool expired = false;
    ULONGLONG startTick = 0;

    void reset() noexcept {
        active = false;
        expired = false;
        startTick = 0;
    }

    [[nodiscard]] bool isArmed() const noexcept {
        return active || expired;
    }

    [[nodiscard]] bool shouldPoll(
        bool hasPendingEffect,
        ULONGLONG nowTick,
        ULONGLONG maxDurationMs = kMaxPendingHostBackdropRecheckMs) noexcept {
        if (!hasPendingEffect) {
            reset();
            return false;
        }
        if (expired) {
            return false;
        }
        if (!active) {
            active = true;
            startTick = nowTick;
            if (maxDurationMs == 0) {
                expired = true;
                return false;
            }
            return true;
        }
        const ULONGLONG elapsed = (nowTick >= startTick) ? (nowTick - startTick) : 0;
        if (elapsed >= maxDurationMs) {
            expired = true;
            return false;
        }
        return true;
    }
};

// Optical frosted-glass material constants shared across WinRT HostBackdropBrush,
// HLSL LiquidGlassPS, D2D/GDI fallback, and contrast verification tests.
inline constexpr float kRec709LumaR = 0.2126f;
inline constexpr float kRec709LumaG = 0.7152f;
inline constexpr float kRec709LumaB = 0.0722f;

// Blur calibration (DIP), empirically verified on Windows 11 Build 26300 (2560x1440 @ 1x):
// D2D OpticsFxNode vs WARP HLSL Capture matches within 0.43-2.77 DIP at 96 DPI (30.75 vs 32.49 Dark, 25.08 vs 27.07 Light) and 144 DPI (30.57 vs 31.00 Dark, 24.97 vs 27.73 Light).
// Bare HostBackdropBrush pre-blurs ~75.5 px (sigma ~29.5 px) on Build 26300; +10.2 DIP adds in quadrature (+2.6 px / +3.5% Light 96 DPI), keeps frosted blur on non-pre-blurring builds, and yields 0.35-0.70/255 live DWM plateau parity vs LiveCaptureHlsl.
inline constexpr float kHostBackdropBlurDip = 10.2f;

// Dark luminosity-guarded backdrop transfer & frosted wash/layer alphas
inline constexpr float kDarkTransferAmplitude = 0.395f;
inline constexpr float kDarkTransferExponent = 0.58f;
inline constexpr float kDarkTransferOffset = 0.025f;
inline constexpr float kDarkBackdropSaturation = 1.28f;
inline constexpr float kDarkSlabGuardedWashAlpha = 0.26f;
inline constexpr float kDarkSlabFallbackWashAlpha = 0.63f;
inline constexpr float kDarkCardPressedAlpha = 0.040f;
inline constexpr float kDarkCardIdleAlpha = 0.050f;
inline constexpr float kDarkCardAccentAlpha = 0.060f;
inline constexpr float kDarkCardHoverAlpha = 0.072f;
inline constexpr float kDarkCardFallbackPressedAlpha = 0.16f;
inline constexpr float kDarkCardFallbackIdleAlpha = 0.18f;
inline constexpr float kDarkCardFallbackAccentAlpha = 0.20f;
inline constexpr float kDarkCardFallbackHoverAlpha = 0.24f;
inline constexpr float kDarkKeycapFillAlpha = 0.30f;
inline constexpr float kDarkOrbGuardedCavityAlpha = 0.18f;
inline constexpr float kDarkOrbFallbackCavityAlpha = 0.22f;
inline constexpr float kDarkTransparentVeilAlpha = 0.10f;
inline constexpr float kDarkOpaqueVeilAlpha = 0.16f;
inline constexpr float kDarkOpaqueCardIdleAlpha = 0.92f;
inline constexpr float kDarkOpaqueCardAccentAlpha = 0.94f;
inline constexpr float kDarkOpaqueCardHoverAlpha = 0.96f;
inline constexpr float kDarkOpaqueKeycapFillAlpha = 0.92f;
inline constexpr float kDarkOpaqueOrbCavityAlpha = 0.92f;

// Light luminosity-guarded backdrop transfer & frosted wash/layer alphas
inline constexpr float kLightTransferAmplitude = 0.50f;
inline constexpr float kLightTransferExponent = 1.15f;
inline constexpr float kLightTransferOffset = 0.50f;
inline constexpr float kLightBackdropSaturation = 1.24f;
inline constexpr float kLightSlabGuardedWashAlpha = 0.26f;
inline constexpr float kLightSlabFallbackWashAlpha = 0.64f;
inline constexpr float kLightCardPressedAlpha = 0.14f;
inline constexpr float kLightCardIdleAlpha = 0.16f;
inline constexpr float kLightCardAccentAlpha = 0.18f;
inline constexpr float kLightCardHoverAlpha = 0.30f;
inline constexpr float kLightCardFallbackPressedAlpha = 0.18f;
inline constexpr float kLightCardFallbackIdleAlpha = 0.20f;
inline constexpr float kLightCardFallbackAccentAlpha = 0.22f;
inline constexpr float kLightCardFallbackHoverAlpha = 0.34f;
inline constexpr float kLightKeycapFillAlpha = 0.56f;
inline constexpr float kLightOrbGuardedCavityAlpha = 0.16f;
inline constexpr float kLightOrbFallbackCavityAlpha = 0.18f;
inline constexpr float kLightVeilAlpha = 0.06f;
inline constexpr float kLightOpaqueCardIdleAlpha = 0.88f;
inline constexpr float kLightOpaqueCardAccentAlpha = 0.92f;
inline constexpr float kLightOpaqueCardHoverAlpha = 0.96f;
inline constexpr float kLightOpaqueKeycapFillAlpha = 0.90f;
inline constexpr float kLightOpaqueOrbCavityAlpha = 0.92f;

inline constexpr float kOpaqueSlabWashAlpha = 1.0f;

// Exact Rec.709 saturation + GammaTransfer with [0, 1] clamping matching both WinRT
// (CLSID_D2D1ColorMatrix + CLSID_D2D1GammaTransfer, ClampOutput=TRUE) and HLSL.
[[nodiscard]] inline ColorRgba applyFrostedBackdropTransfer(ColorRgba bg, bool isDark) noexcept {
    const float sat = isDark ? kDarkBackdropSaturation : kLightBackdropSaturation;
    const float luma = kRec709LumaR * bg.r + kRec709LumaG * bg.g + kRec709LumaB * bg.b;
    const float sr = std::clamp(luma + (bg.r - luma) * sat, 0.0f, 1.0f);
    const float sg = std::clamp(luma + (bg.g - luma) * sat, 0.0f, 1.0f);
    const float sb = std::clamp(luma + (bg.b - luma) * sat, 0.0f, 1.0f);

    const float amp = isDark ? kDarkTransferAmplitude : kLightTransferAmplitude;
    const float exp = isDark ? kDarkTransferExponent : kLightTransferExponent;
    const float off = isDark ? kDarkTransferOffset : kLightTransferOffset;
    return {
        std::clamp(amp * std::pow(sr, exp) + off, 0.0f, 1.0f),
        std::clamp(amp * std::pow(sg, exp) + off, 0.0f, 1.0f),
        std::clamp(amp * std::pow(sb, exp) + off, 0.0f, 1.0f),
        1.0f
    };
}

// Single-layer Optical Liquid-Crystal Palette matching the live HostBackdropBrush crystal slab & liquid countdown sphere.
struct GlassPalette {
    bool isDark = false;
    bool transparent = true;
    bool highContrast = false;
    bool luminosityGuarded = false;

    // Single-layer satin frosted glass slab wash (guarded translucent wash or fail-closed fallback)
    ColorRgba slabWashTopLeft;
    ColorRgba slabWashMid;
    ColorRgba slabWashBottomRight;
    ColorRgba slabShadow;
    ColorRgba litEdge;
    ColorRgba backBevel;

    // Hairline borders & recessed surfaces
    ColorRgba hairlineBorder;

    // Translucent glass cards, pills & summary/settings panels
    ColorRgba modeIdleFill;
    ColorRgba modeSelectedFill;
    ColorRgba modeHoverFill;
    ColorRgba innerSelectedRim;
    ColorRgba controlFill;
    ColorRgba controlHoverFill;
    ColorRgba keycapFill;

    // Translucent primary CTA with localized high-contrast text scrim
    ColorRgba ctaGlassFill;
    ColorRgba ctaGlassHoverFill;
    ColorRgba ctaTextScrimStart;
    ColorRgba ctaTextScrimEnd;

    // Typography & localized optical edge backing
    ColorRgba textPrimary;
    ColorRgba textSecondary;
    ColorRgba textOnControl;
    ColorRgba textSecondaryOnControl;
    ColorRgba textMuted;
    ColorRgba textOnAccent;
    ColorRgba textBackplate;

    // Hero Liquid-Crystal Countdown Orb
    ColorRgba sphereCavity;
    ColorRgba sphereFresnelEdge;
    ColorRgba progressArcNormal;
    ColorRgba progressArcUrgent;

    // Accents, hold bar, focus & ambient veil
    ColorRgba holdStart;
    ColorRgba holdEnd;
    ColorRgba accentIcon;
    ColorRgba warningAccent;
    ColorRgba focusRing;
    ColorRgba veilTint;

    static GlassPalette make(bool dark, bool transparent, bool highContrast,
                             bool winRtLuminosityGuarded = false) {
        GlassPalette p{};
        p.isDark = dark;
        p.transparent = transparent && !highContrast;
        p.highContrast = highContrast;
        p.luminosityGuarded = p.transparent && winRtLuminosityGuarded;

        if (highContrast) {
            const auto winBg = ColorRgba::fromColorRef(GetSysColor(COLOR_WINDOW));
            const auto winFg = ColorRgba::fromColorRef(GetSysColor(COLOR_WINDOWTEXT));
            const auto btnBg = ColorRgba::fromColorRef(GetSysColor(COLOR_BTNFACE));
            const auto btnFg = ColorRgba::fromColorRef(GetSysColor(COLOR_BTNTEXT));
            const auto hiBg = ColorRgba::fromColorRef(GetSysColor(COLOR_HIGHLIGHT));
            const auto hiFg = ColorRgba::fromColorRef(GetSysColor(COLOR_HIGHLIGHTTEXT));
            const auto grayFg = ColorRgba::fromColorRef(GetSysColor(COLOR_GRAYTEXT));

            p.slabWashTopLeft = p.slabWashMid = p.slabWashBottomRight = winBg;
            p.slabShadow = ColorRgba{0, 0, 0, 0};
            p.litEdge = p.backBevel = p.hairlineBorder = winFg;

            p.modeIdleFill = p.controlFill = p.controlHoverFill = p.keycapFill = btnBg;
            p.modeSelectedFill = p.modeHoverFill = hiBg;
            p.innerSelectedRim = winFg;

            p.ctaGlassFill = p.ctaGlassHoverFill = hiBg;
            p.ctaTextScrimStart = p.ctaTextScrimEnd = hiBg;

            p.textPrimary = winFg;
            p.textSecondary = winFg;
            p.textOnControl = btnFg;
            p.textSecondaryOnControl = btnFg;
            p.textMuted = grayFg;
            p.textOnAccent = hiFg;
            p.textBackplate = winBg;

            p.sphereCavity = winBg;
            p.sphereFresnelEdge = winFg;
            p.progressArcNormal = hiBg;
            p.progressArcUrgent = hiBg;

            p.holdStart = p.holdEnd = hiBg;
            p.accentIcon = hiBg;
            p.warningAccent = hiBg;
            p.focusRing = hiBg;
            p.veilTint = ColorRgba{0, 0, 0, 0.25f};
            return p;
        }

        if (!dark) {
            // Luminosity-guarded pearl-white frosted HUD (or fail-closed fallback wash when unguarded)
            const float slabAlpha = !p.transparent
                ? kOpaqueSlabWashAlpha
                : (p.luminosityGuarded ? kLightSlabGuardedWashAlpha : kLightSlabFallbackWashAlpha);
            p.slabWashTopLeft = ColorRgba::fromHex(0xFAFCFF, slabAlpha);
            p.slabWashMid = ColorRgba::fromHex(0xF7FAFF, slabAlpha);
            p.slabWashBottomRight = ColorRgba::fromHex(0xF2F6FC, slabAlpha);
            p.slabShadow = ColorRgba::fromHex(0x000000, 0.16f);
            p.litEdge = ColorRgba::fromHex(0xFFFFFF, 0.85f);
            p.backBevel = ColorRgba::fromHex(0x000000, 0.10f);

            p.hairlineBorder = ColorRgba::fromHex(0x000000, p.transparent ? 0.11f : 0.16f);

            p.modeIdleFill = ColorRgba::fromHex(
                0xFFFFFF,
                !p.transparent ? kLightOpaqueCardIdleAlpha
                               : (p.luminosityGuarded ? kLightCardIdleAlpha : kLightCardFallbackIdleAlpha));
            p.modeSelectedFill = ColorRgba::fromHex(
                0xFFFFFF,
                !p.transparent ? kLightOpaqueCardAccentAlpha
                               : (p.luminosityGuarded ? kLightCardAccentAlpha : kLightCardFallbackAccentAlpha));
            p.modeHoverFill = ColorRgba::fromHex(
                0xFFFFFF,
                !p.transparent ? kLightOpaqueCardHoverAlpha
                               : (p.luminosityGuarded ? kLightCardHoverAlpha : kLightCardFallbackHoverAlpha));
            p.innerSelectedRim = ColorRgba::fromHex(0x007AFF, 0.45f);

            p.controlFill = p.modeIdleFill;
            p.controlHoverFill = p.modeHoverFill;
            p.keycapFill = ColorRgba::fromHex(
                0xFFFFFF, p.transparent ? kLightKeycapFillAlpha : kLightOpaqueKeycapFillAlpha);

            // Clean macOS accent pill button + verified contrast tokens
            p.ctaGlassFill = ColorRgba::fromHex(0x0942A0, p.transparent ? 0.96f : 0.98f);
            p.ctaGlassHoverFill = ColorRgba::fromHex(0x0D4BAE, p.transparent ? 0.96f : 0.98f);
            p.ctaTextScrimStart = ColorRgba::fromHex(0x093A8E, p.transparent ? 0.94f : 0.98f);
            p.ctaTextScrimEnd = ColorRgba::fromHex(0x06286E, p.transparent ? 0.96f : 1.00f);

            p.textPrimary = ColorRgba::fromHex(0x090D16, 1.0f);
            p.textSecondary = ColorRgba::fromHex(0x263042, 1.0f);
            p.textOnControl = p.textPrimary;
            p.textSecondaryOnControl = p.textSecondary;
            p.textMuted = ColorRgba::fromHex(0x525E70, 1.0f);
            p.textOnAccent = ColorRgba::fromHex(0xFFFFFF, 1.0f);
            p.textBackplate = ColorRgba::fromHex(0xF8FAFC, 0.88f);

            p.sphereCavity = ColorRgba::fromHex(
                0xFFFFFF,
                !p.transparent ? kLightOpaqueOrbCavityAlpha
                               : (p.luminosityGuarded ? kLightOrbGuardedCavityAlpha : kLightOrbFallbackCavityAlpha));
            p.sphereFresnelEdge = ColorRgba::fromHex(0x000000, 0.08f);
            p.progressArcNormal = ColorRgba::fromHex(0x007AFF, p.transparent ? 0.94f : 0.96f);
            p.progressArcUrgent = ColorRgba::fromHex(0xFF9500, p.transparent ? 0.94f : 0.96f);

            p.holdStart = ColorRgba::fromHex(0x007AFF, 1.0f);
            p.holdEnd = ColorRgba::fromHex(0x32ADE6, 1.0f);
            p.accentIcon = ColorRgba::fromHex(0x007AFF, 1.0f);
            p.warningAccent = ColorRgba::fromHex(0xB45309, 1.0f);
            p.focusRing = ColorRgba::fromHex(0x007AFF, 0.92f);
            p.veilTint = ColorRgba::fromHex(0x000000, kLightVeilAlpha);
        } else {
            // Luminosity-guarded smoked dark-glass HUD (with fail-closed unguarded fallback & opaque mode)
            if (p.luminosityGuarded) {
                p.slabWashTopLeft = ColorRgba::fromHex(0x161C28, kDarkSlabGuardedWashAlpha);
                p.slabWashMid = ColorRgba::fromHex(0x121722, kDarkSlabGuardedWashAlpha);
                p.slabWashBottomRight = ColorRgba::fromHex(0x101520, kDarkSlabGuardedWashAlpha);

                p.modeIdleFill = ColorRgba::fromHex(0xFFFFFF, kDarkCardIdleAlpha);
                p.modeSelectedFill = ColorRgba::fromHex(0xFFFFFF, kDarkCardAccentAlpha);
                p.modeHoverFill = ColorRgba::fromHex(0xFFFFFF, kDarkCardHoverAlpha);
                p.controlFill = p.modeIdleFill;
                p.controlHoverFill = p.modeHoverFill;
                p.sphereCavity = ColorRgba::fromHex(0x0C1019, kDarkOrbGuardedCavityAlpha);
            } else if (p.transparent) {
                p.slabWashTopLeft = ColorRgba::fromHex(0x0E1015, kDarkSlabFallbackWashAlpha);
                p.slabWashMid = ColorRgba::fromHex(0x0C0E13, kDarkSlabFallbackWashAlpha);
                p.slabWashBottomRight = ColorRgba::fromHex(0x0B0D12, kDarkSlabFallbackWashAlpha);

                p.modeIdleFill = ColorRgba::fromHex(0x191D26, kDarkCardFallbackIdleAlpha);
                p.modeSelectedFill = ColorRgba::fromHex(0x191D26, kDarkCardFallbackAccentAlpha);
                p.modeHoverFill = ColorRgba::fromHex(0x252A36, kDarkCardFallbackHoverAlpha);
                p.controlFill = p.modeIdleFill;
                p.controlHoverFill = p.modeHoverFill;
                p.sphereCavity = ColorRgba::fromHex(0x0C0E14, kDarkOrbFallbackCavityAlpha);
            } else {
                p.slabWashTopLeft = ColorRgba::fromHex(0x0E1015, kOpaqueSlabWashAlpha);
                p.slabWashMid = ColorRgba::fromHex(0x0C0E13, kOpaqueSlabWashAlpha);
                p.slabWashBottomRight = ColorRgba::fromHex(0x0B0D12, kOpaqueSlabWashAlpha);

                p.modeIdleFill = ColorRgba::fromHex(0x191D26, kDarkOpaqueCardIdleAlpha);
                p.modeSelectedFill = ColorRgba::fromHex(0x191D26, kDarkOpaqueCardAccentAlpha);
                p.modeHoverFill = ColorRgba::fromHex(0x252A36, kDarkOpaqueCardHoverAlpha);
                p.controlFill = ColorRgba::fromHex(0x191D26, kDarkOpaqueCardIdleAlpha);
                p.controlHoverFill = ColorRgba::fromHex(0x252A36, kDarkOpaqueCardHoverAlpha);
                p.sphereCavity = ColorRgba::fromHex(0x0C0E14, kDarkOpaqueOrbCavityAlpha);
            }

            p.slabShadow = ColorRgba::fromHex(0x000000, 0.42f);
            p.litEdge = ColorRgba::fromHex(0xFFFFFF, 0.24f);
            p.backBevel = ColorRgba::fromHex(0xFFFFFF, 0.10f);

            p.hairlineBorder = ColorRgba::fromHex(0xFFFFFF, p.transparent ? 0.14f : 0.18f);
            p.innerSelectedRim = ColorRgba::fromHex(0x0A84FF, 0.55f);

            p.keycapFill = ColorRgba::fromHex(
                0x101520, p.transparent ? kDarkKeycapFillAlpha : kDarkOpaqueKeycapFillAlpha);

            p.ctaGlassFill = ColorRgba::fromHex(0x0942A0, p.transparent ? 0.96f : 0.96f);
            p.ctaGlassHoverFill = ColorRgba::fromHex(0x0D4BAE, p.transparent ? 0.96f : 0.98f);
            p.ctaTextScrimStart = ColorRgba::fromHex(0x093A8E, p.transparent ? 0.94f : 0.96f);
            p.ctaTextScrimEnd = ColorRgba::fromHex(0x06286E, p.transparent ? 0.96f : 1.00f);

            p.textPrimary = ColorRgba::fromHex(0xFAFCFF, 1.0f);
            p.textSecondary = ColorRgba::fromHex(0xEAF0F8, 1.0f);
            p.textOnControl = p.textPrimary;
            p.textSecondaryOnControl = p.textSecondary;
            p.textMuted = ColorRgba::fromHex(0xA8B3C4, 1.0f);
            p.textOnAccent = ColorRgba::fromHex(0xFFFFFF, 1.0f);
            p.textBackplate = ColorRgba::fromHex(0x0E1016, 0.88f);

            p.sphereFresnelEdge = ColorRgba::fromHex(0xFFFFFF, 0.12f);
            p.progressArcNormal = ColorRgba::fromHex(0x0A84FF, p.transparent ? 0.94f : 0.96f);
            p.progressArcUrgent = ColorRgba::fromHex(0xFF9F0A, p.transparent ? 0.94f : 0.96f);

            p.holdStart = ColorRgba::fromHex(0x0A84FF, 1.0f);
            p.holdEnd = ColorRgba::fromHex(0x38BDF8, 1.0f);
            p.accentIcon = ColorRgba::fromHex(0x389BFF, 1.0f);
            p.warningAccent = ColorRgba::fromHex(0xFBBF24, 1.0f);
            p.focusRing = ColorRgba::fromHex(0x389BFF, 0.92f);
            p.veilTint = ColorRgba::fromHex(
                0x000000, p.transparent ? kDarkTransparentVeilAlpha : kDarkOpaqueVeilAlpha);
        }

        return p;
    }
};

[[nodiscard]] inline ColorRgba controlForegroundColor(const GlassPalette& p, bool secondary = false) noexcept {
    return secondary ? p.textSecondaryOnControl : p.textOnControl;
}

[[nodiscard]] inline ColorRgba keycapForegroundColor(const GlassPalette& p, bool glowing) noexcept {
    return (p.highContrast && glowing) ? p.textOnAccent : p.textOnControl;
}

[[nodiscard]] inline ColorRgba selectedCardForegroundColor(const GlassPalette& p, bool secondary = false) noexcept {
    return p.highContrast ? p.textOnAccent : (secondary ? p.textSecondary : p.textPrimary);
}

[[nodiscard]] inline ColorRgba cardFillForState(
    const GlassPalette& p, bool hovered, bool pressed, bool accent) noexcept {
    if (p.highContrast) {
        return hovered ? p.modeHoverFill : (accent ? p.modeSelectedFill : p.controlFill);
    }
    if (pressed) {
        ColorRgba base = accent ? p.modeSelectedFill : p.controlFill;
        if (p.transparent) {
            if (p.isDark) {
                base.a = p.luminosityGuarded ? kDarkCardPressedAlpha : kDarkCardFallbackPressedAlpha;
            } else {
                base.a = p.luminosityGuarded ? kLightCardPressedAlpha : kLightCardFallbackPressedAlpha;
            }
        }
        return base;
    }
    if (hovered) {
        return accent ? p.modeHoverFill : p.controlHoverFill;
    }
    return accent ? p.modeSelectedFill : p.controlFill;
}

struct DipSize {
    float width = 680.0f;
    float height = 588.0f;
};

struct DipRect {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;

    [[nodiscard]] float width() const { return right - left; }
    [[nodiscard]] float height() const { return bottom - top; }
    [[nodiscard]] bool empty() const { return width() <= 0.0f || height() <= 0.0f; }
    [[nodiscard]] float centerX() const { return (left + right) * 0.5f; }
    [[nodiscard]] float centerY() const { return (top + bottom) * 0.5f; }
    [[nodiscard]] bool contains(float x, float y) const {
        return !empty() && x >= left && x <= right && y >= top && y <= bottom;
    }
    [[nodiscard]] bool overlaps(const DipRect& other) const {
        if (empty() || other.empty()) return false;
        return left < other.right && right > other.left && top < other.bottom && bottom > other.top;
    }
    [[nodiscard]] bool inside(float w, float h) const {
        if (empty()) return true;
        return left >= -0.01f && top >= -0.01f && right <= w + 0.01f && bottom <= h + 0.01f;
    }
};

enum class AppPage {
    main = 0,
    settings = 1
};

enum class HitTarget {
    none = 0,
    closeButton,
    settingsButton,
    backButton,
    lockSummaryCard,
    primaryAction,
    viewLog,
    lockKeyboardSwitch,
    lockPointerSwitch,
    shortcutRecordButton,
    shortcutResetButton,
    autoStartSwitch,
    startupSettings
};

inline float pxToDip(int px, int dpi) {
    return static_cast<float>(px) * 96.0f / static_cast<float>(std::max(1, dpi));
}

inline int dipToPx(float dip, int dpi) {
    return static_cast<int>(std::lround(dip * static_cast<float>(std::max(1, dpi)) / 96.0f));
}

inline RECT dipToPxRect(const DipRect& r, int dpi) {
    return {
        dipToPx(r.left, dpi),
        dipToPx(r.top, dpi),
        dipToPx(r.right, dpi),
        dipToPx(r.bottom, dpi)
    };
}

// Shared Countdown Orb Ring & Inscribed-Chord Geometry Constants (synchronized across layout, D2D, GDI, HLSL & tests)
inline constexpr float kOrbStrokeRadiusFactor = 0.064f;
inline constexpr float kOrbStrokeMinDip = 5.0f;
inline constexpr float kOrbStrokeMaxDip = 10.5f;
inline constexpr float kOrbMicroStrokeRadiusFactor = 0.10f;
inline constexpr float kOrbMicroStrokeMinDip = 2.0f;
inline constexpr float kOrbMicroStrokeMaxDip = 3.0f;
inline constexpr float kOrbRingOuterMarginDip = 3.0f;
inline constexpr float kOrbMicroRingOuterMarginDip = 1.0f;
inline constexpr float kOrbRingInnerClearMarginDip = 3.0f;
inline constexpr float kOrbMicroRingInnerClearMarginDip = 1.5f;
inline constexpr float kOrbMinRingRadiusDip = 3.0f;
inline constexpr float kOrbMinInnerClearRadiusDip = 4.0f;
inline constexpr float kOrbMinChordWidthDip = 4.0f;

// Shifted Orb Numerals + Subtitle Vertical Band Ratios (relative to dialInnerClearRadius, matching macOS FluidCountdownOrb)
inline constexpr float kOrbCountdownTopFactor = -0.42f;
inline constexpr float kOrbCountdownBottomFactor = 0.18f;
inline constexpr float kOrbSubtitleTopFactor = 0.22f;
inline constexpr float kOrbSubtitleBottomFactor = 0.44f;
inline constexpr float kOrbMicroCountdownHalfHeightFactor = 0.48f;
inline constexpr float kOrbTextHorizontalPadMinDip = 3.0f;
inline constexpr float kOrbTextHorizontalPadFactor = 0.055f;
inline constexpr float kOrbMicroTextHorizontalPadMinDip = 0.5f;
inline constexpr float kOrbMicroTextHorizontalPadFactor = 0.04f;
inline constexpr float kOrbTargetFontMinDip = 4.5f;
inline constexpr float kOrbTargetFontMaxDip = 98.0f;
inline constexpr float kOrbTargetFontFactor = 0.29f;
inline constexpr float kOrbMicroTargetFontFactor = 0.34f;
inline constexpr float kOrbMicroTargetFontMaxDip = 24.0f;

// Locked-View Hold Bar & Micro Bluetooth Notice Geometry Constants
inline constexpr float kHoldBarMaxWidthDip = 260.0f;
inline constexpr float kHoldBarMicroHeightDip = 4.0f;
inline constexpr float kHoldBarCompactHeightDip = 5.0f;
inline constexpr float kHoldBarNominalHeightDip = 6.0f;
inline constexpr float kHoldBarMicroGapDip = 2.0f;
inline constexpr float kHoldBarGapDip = 4.0f;
inline constexpr float kMicroSphereDiamDip = 64.0f;
inline constexpr float kMicroNoticeSphereDiamDip = 28.0f;
inline constexpr float kMicroNoticeGapDip = 2.0f;
inline constexpr float kMicroNoticeBottomActionHeightDip = 18.0f;
inline constexpr float kMicroNoticeBottomFooterHeightDip = 12.0f;
inline constexpr float kMicroNoticeHeightDip = 30.0f;
inline constexpr float kMicroNoticeGuidanceHeightDip = 22.0f;

struct OrbRingMetrics {
    float strokeWidth = kOrbStrokeMinDip;
    float ringRadius = kOrbMinRingRadiusDip;
    float innerClearRadius = kOrbMinInnerClearRadiusDip;
};

[[nodiscard]] inline OrbRingMetrics computeOrbRingMetrics(float outerRadius, bool micro) {
    const float minStroke = micro
        ? std::clamp(outerRadius * kOrbMicroStrokeRadiusFactor, kOrbMicroStrokeMinDip, kOrbMicroStrokeMaxDip)
        : kOrbStrokeMinDip;
    const float strokeWidth = std::clamp(outerRadius * kOrbStrokeRadiusFactor, minStroke, kOrbStrokeMaxDip);
    const float outerMargin = micro ? kOrbMicroRingOuterMarginDip : kOrbRingOuterMarginDip;
    const float innerMargin = micro ? kOrbMicroRingInnerClearMarginDip : kOrbRingInnerClearMarginDip;
    const float ringRadius = std::max(kOrbMinRingRadiusDip, outerRadius - strokeWidth * 0.5f - outerMargin);
    const float innerClearRadius = std::max(kOrbMinInnerClearRadiusDip, ringRadius - strokeWidth * 0.5f - innerMargin);
    return {strokeWidth, ringRadius, innerClearRadius};
}

[[nodiscard]] inline float inscribedCircleChordWidth(float radius, float topOffsetFromCenter,
                                                     float bottomOffsetFromCenter, float horizontalPad) {
    const float maxAbsY = std::max(std::fabs(topOffsetFromCenter), std::fabs(bottomOffsetFromCenter));
    const float radicand = std::max(0.0f, radius * radius - maxAbsY * maxAbsY);
    const float fullChord = 2.0f * std::sqrt(radicand);
    return std::max(kOrbMinChordWidthDip, fullChord - 2.0f * horizontalPad);
}

struct GlassLayout {
    float width = 680.0f;
    float height = 588.0f;
    bool compact = false;
    bool micro = false;

    DipRect slabRect{};
    float slabRadius = 36.0f;

    DipRect headerRect{};
    DipRect iconBadgeRect{};
    DipRect backButtonRect{};
    DipRect titleRect{};
    DipRect settingsButtonRect{};
    DipRect closeButtonRect{};

    // Ready Main View
    DipRect lockSummaryRect{};
    DipRect statusStripRect{};
    DipRect primaryActionRect{};
    DipRect footerRect{};
    DipRect footerShortcutRect{};
    DipRect viewLogRect{};

    // Ready Settings View
    DipRect settingsViewportRect{};
    float settingsScrollOffset = 0.0f;
    float settingsMaxScroll = 0.0f;

    DipRect lockCardRect{};
    DipRect lockCardHeaderRect{};
    DipRect lockKeyboardTextRect{};
    DipRect lockKeyboardSwitchRect{};
    DipRect lockPointerTextRect{};
    DipRect lockPointerSwitchRect{};
    DipRect lockNoteRect{};

    DipRect shortcutCardRect{};
    DipRect shortcutHeaderRect{};
    DipRect shortcutWellRect{};
    DipRect shortcutRecordRect{};
    DipRect shortcutResetRect{};
    DipRect shortcutFeedbackRect{};

    DipRect autoStartCardRect{};
    DipRect autoStartTextRect{};
    DipRect autoStartSwitchRect{};
    DipRect startupSettingsRect{};

    // Locked / Preparing state (Hero Liquid-Crystal Countdown Orb)
    DipRect dialAreaRect{};
    float dialCenterX = 340.0f;
    float dialCenterY = 264.0f;
    float dialOuterRadius = 168.0f;
    float dialInnerClearRadius = 151.5f;
    float dialSafeChordWidth = 258.0f;
    float dialTargetFontSize = 98.0f;
    DipRect countdownTextRect{};
    DipRect dialSubtitleRect{};

    DipRect holdSectionRect{};
    DipRect bluetoothNoticeTitleRect{};
    DipRect bluetoothNoticeHintRect{};
    DipRect holdLabelRect{};
    DipRect holdBarRect{};
    DipRect lockedFooterRect{};

    static DipSize windowSizeForWorkArea(const RECT& rcWorkPx, int dpi) {
        const float workW = std::max(1.0f, pxToDip(rcWorkPx.right - rcWorkPx.left, dpi));
        const float workH = std::max(1.0f, pxToDip(rcWorkPx.bottom - rcWorkPx.top, dpi));
        const float margin = (workW >= 480.0f && workH >= 460.0f) ? 24.0f
                           : ((workW >= 240.0f && workH >= 240.0f) ? 12.0f : 0.0f);
        const float winW = std::min(workW, std::min(680.0f, std::max(1.0f, workW - 2.0f * margin)));
        const float winH = std::min(workH, std::min(588.0f, std::max(1.0f, workH - 2.0f * margin)));
        return {std::floor(winW), std::floor(winH)};
    }

    static GlassLayout compute(float winW, float winH, Phase phase, LockTargets targets,
                               AppPage page, bool showStartupLink, bool hasLog,
                               float requestedSettingsScroll = 0.0f, bool hasBluetoothNotice = false) {
        GlassLayout L{};
        L.width = std::max(1.0f, winW);
        L.height = std::max(1.0f, winH);
        L.micro = (L.height < 220.0f || L.width < 240.0f);
        L.compact = L.micro || (L.height < 460.0f || L.width < 520.0f);

        const float gutterX = L.micro ? 3.0f : (L.compact ? 8.0f : 22.0f);
        const float gutterTop = L.micro ? 3.0f : (L.compact ? 6.0f : 16.0f);
        const float gutterBottom = L.micro ? 4.0f : (L.compact ? 8.0f : 24.0f);
        L.slabRadius = L.micro ? 12.0f : (L.compact ? 24.0f : 38.0f);
        L.slabRect = {
            gutterX,
            gutterTop,
            std::max(gutterX + 1.0f, L.width - gutterX),
            std::max(gutterTop + 1.0f, L.height - gutterBottom)
        };

        const float padX = L.micro ? 8.0f : (L.compact ? 16.0f : 34.0f);
        const float padY = L.micro ? 6.0f : (L.compact ? 8.0f : 24.0f);
        const float left = L.slabRect.left + padX;
        const float right = L.slabRect.right - padX;
        const float contentW = std::max(1.0f, right - left);

        const bool isReady = (phase == Phase::ready || phase == Phase::draining);
        const bool isSettings = isReady && (page == AppPage::settings);

        const float headerH = L.micro ? 18.0f : (L.compact ? 28.0f : 44.0f);
        L.headerRect = {left, L.slabRect.top + padY, right, L.slabRect.top + padY + headerH};

        const float btnSize = L.micro ? 18.0f : (L.compact ? 26.0f : 36.0f);
        const float btnTop = L.headerRect.centerY() - btnSize * 0.5f;

        const bool showClose = !(phase == Phase::locked && targets.pointer);
        if (showClose) {
            L.closeButtonRect = {right - btnSize, btnTop, right, btnTop + btnSize};
        }

        float titleLeft = left;
        float titleRight = showClose ? (L.closeButtonRect.left - (L.micro ? 4.0f : 10.0f)) : right;

        if (isSettings) {
            L.backButtonRect = {left, btnTop, left + btnSize, btnTop + btnSize};
            titleLeft = L.backButtonRect.right + (L.micro ? 6.0f : 12.0f);
        } else {
            const float badgeSize = L.micro ? 18.0f : (L.compact ? 28.0f : 42.0f);
            const float badgeTop = L.headerRect.centerY() - badgeSize * 0.5f;
            L.iconBadgeRect = {left, badgeTop, left + badgeSize, badgeTop + badgeSize};
            titleLeft = L.iconBadgeRect.right + (L.micro ? 6.0f : 12.0f);
            if (isReady) {
                const float gearRight = showClose ? (L.closeButtonRect.left - (L.micro ? 4.0f : 10.0f)) : right;
                L.settingsButtonRect = {gearRight - btnSize, btnTop, gearRight, btnTop + btnSize};
                titleRight = L.settingsButtonRect.left - (L.micro ? 4.0f : 10.0f);
            }
        }
        L.titleRect = {titleLeft, L.headerRect.top, std::max(titleLeft + 1.0f, titleRight), L.headerRect.bottom};

        const float bodyTop = L.headerRect.bottom + (L.micro ? 5.0f : (L.compact ? 6.0f : 20.0f));
        const float bodyBottom = L.slabRect.bottom - padY;

        if (isReady && !isSettings) {
            const float gap = L.micro ? 4.0f : (L.compact ? 12.0f : 24.0f);
            const float footerH = L.micro ? 18.0f : (L.compact ? 26.0f : 34.0f);
            const float actionH = L.micro ? 26.0f : (L.compact ? 44.0f : 54.0f);

            // Pin footer utility row cleanly at bottom, and give the Summary Card + CTA hero cluster
            // balanced proportions centered in open crystal glass space (no giant 320-DIP empty void!)
            const float footerTop = std::max(bodyTop + 1.0f, bodyBottom - footerH);
            L.footerRect = {left, footerTop, right, bodyBottom};
            const float logW = L.micro ? std::min(56.0f, contentW * 0.42f) : (L.compact ? 116.0f : 138.0f);
            if (hasLog || !L.footerRect.empty()) {
                L.viewLogRect = {right - logW, L.footerRect.top, right, L.footerRect.bottom};
                L.footerShortcutRect = {left, L.footerRect.top,
                                        std::max(left, L.viewLogRect.left - (L.micro ? 4.0f : 12.0f)),
                                        L.footerRect.bottom};
            }

            const float heroBottom = std::max(bodyTop + 1.0f, footerTop - (L.micro ? 4.0f : 12.0f));
            const float heroAvail = std::max(1.0f, heroBottom - bodyTop);
            const float maxSummaryH = L.micro ? 46.0f : (L.compact ? 150.0f : 204.0f);
            const float minSummaryH = L.micro ? 32.0f : 92.0f;
            const float summaryH = std::min(maxSummaryH, std::max(minSummaryH, heroAvail - actionH - gap));
            const float clusterH = summaryH + gap + actionH;
            const float topAir = std::max(0.0f, (heroAvail - clusterH) * 0.44f);

            float y = bodyTop + topAir;
            L.lockSummaryRect = {left, y, right, std::min(heroBottom, y + summaryH)};
            y = L.lockSummaryRect.bottom + gap;

            // Primary CTA on left + floating status/guidance on right (or full-width in micro)
            const float actionBottom = std::min(heroBottom, y + actionH);
            if (L.micro) {
                L.primaryActionRect = {left, y, right, actionBottom};
                L.statusStripRect = {};
            } else {
                const float ctaW = std::min(228.0f, std::max(150.0f, contentW * 0.40f));
                L.primaryActionRect = {left, y, left + ctaW, actionBottom};
                L.statusStripRect = {L.primaryActionRect.right + 18.0f, y, right, actionBottom};
            }
        } else if (isSettings) {
            L.settingsViewportRect = {left, bodyTop, right, bodyBottom};
            const float gap = L.micro ? 5.0f : (L.compact ? 8.0f : 14.0f);
            const float innerPad = L.micro ? 6.0f : (L.compact ? 12.0f : 18.0f);
            const float swW = L.micro ? 30.0f : (L.compact ? 42.0f : 50.0f);
            const float swH = L.micro ? 16.0f : (L.compact ? 22.0f : 26.0f);

            const float lockHeaderH = L.micro ? 14.0f : (L.compact ? 18.0f : 22.0f);
            const float lockRowH = L.micro ? 22.0f : (L.compact ? 30.0f : 42.0f);
            const float lockNoteH = L.micro ? 14.0f : (L.compact ? 16.0f : 20.0f);
            const float lockCardH = (L.micro ? 5.0f : (L.compact ? 8.0f : 12.0f)) + lockHeaderH + 4.0f
                                  + lockRowH * 2.0f + 4.0f + lockNoteH + (L.micro ? 4.0f : (L.compact ? 6.0f : 10.0f));

            const float scHeaderH = L.micro ? 14.0f : (L.compact ? 18.0f : 22.0f);
            const float scRowH = L.micro ? 24.0f : (L.compact ? 30.0f : 38.0f);
            const float scFeedbackH = L.micro ? 14.0f : (L.compact ? 18.0f : 22.0f);
            const float shortcutCardH = (L.micro ? 5.0f : (L.compact ? 8.0f : 12.0f)) + scHeaderH + 6.0f
                                      + scRowH + 6.0f + scFeedbackH + (L.micro ? 4.0f : (L.compact ? 6.0f : 10.0f));

            const float autoCardH = L.micro
                ? (showStartupLink ? 52.0f : 38.0f)
                : (L.compact ? (showStartupLink ? 68.0f : 52.0f) : (showStartupLink ? 86.0f : 68.0f));

            const float totalContentH = lockCardH + shortcutCardH + autoCardH + gap * 2.0f;
            L.settingsMaxScroll = std::max(0.0f, totalContentH - L.settingsViewportRect.height());
            L.settingsScrollOffset = std::clamp(requestedSettingsScroll, 0.0f, L.settingsMaxScroll);

            float y = bodyTop - L.settingsScrollOffset;

            // Card 1: What to Lock
            L.lockCardRect = {left, y, right, y + lockCardH};
            {
                float cy = L.lockCardRect.top + (L.micro ? 5.0f : (L.compact ? 8.0f : 12.0f));
                L.lockCardHeaderRect = {left + innerPad, cy, right - innerPad, cy + lockHeaderH};
                cy = L.lockCardHeaderRect.bottom + 4.0f;

                const auto placeToggleRow = [&](DipRect& textR, DipRect& swR) {
                    const float rowTop = cy;
                    const float rowBot = cy + lockRowH;
                    const float swTop = rowTop + (lockRowH - swH) * 0.5f;
                    swR = {right - innerPad - swW, swTop, right - innerPad, swTop + swH};
                    textR = {left + innerPad, rowTop, std::max(left + innerPad + 1.0f, swR.left - 8.0f), rowBot};
                    cy = rowBot;
                };
                placeToggleRow(L.lockKeyboardTextRect, L.lockKeyboardSwitchRect);
                placeToggleRow(L.lockPointerTextRect, L.lockPointerSwitchRect);
                cy += 4.0f;
                L.lockNoteRect = {left + innerPad, cy, right - innerPad, std::min(L.lockCardRect.bottom - 4.0f, cy + lockNoteH)};
            }
            y = L.lockCardRect.bottom + gap;

            // Card 2: Lock & Unlock Shortcut
            L.shortcutCardRect = {left, y, right, y + shortcutCardH};
            {
                float cy = L.shortcutCardRect.top + (L.micro ? 5.0f : (L.compact ? 8.0f : 12.0f));
                L.shortcutHeaderRect = {left + innerPad, cy, right - innerPad, cy + scHeaderH};
                cy = L.shortcutHeaderRect.bottom + 6.0f;

                const float resetW = L.micro ? 38.0f : (L.compact ? 64.0f : 78.0f);
                const float recordW = L.micro ? 44.0f : (L.compact ? 84.0f : 104.0f);
                const float btnGap = L.micro ? 4.0f : 8.0f;
                L.shortcutResetRect = {right - innerPad - resetW, cy, right - innerPad, cy + scRowH};
                L.shortcutRecordRect = {L.shortcutResetRect.left - btnGap - recordW, cy,
                                        L.shortcutResetRect.left - btnGap, cy + scRowH};
                L.shortcutWellRect = {left + innerPad, cy,
                                      std::max(left + innerPad + 1.0f, L.shortcutRecordRect.left - (L.micro ? 4.0f : 10.0f)),
                                      cy + scRowH};
                cy += scRowH + 6.0f;
                L.shortcutFeedbackRect = {left + innerPad, cy, right - innerPad,
                                          std::min(L.shortcutCardRect.bottom - 4.0f, cy + scFeedbackH)};
            }
            y = L.shortcutCardRect.bottom + gap;

            // Card 3: Launch at Login
            L.autoStartCardRect = {left, y, right, y + autoCardH};
            {
                const float swTop = L.autoStartCardRect.top
                    + (showStartupLink ? (L.compact ? 8.0f : 12.0f) : (L.autoStartCardRect.height() - swH) * 0.5f);
                L.autoStartSwitchRect = {
                    L.autoStartCardRect.right - innerPad - swW,
                    std::clamp(swTop, L.autoStartCardRect.top + 3.0f,
                               std::max(L.autoStartCardRect.top + 3.0f, L.autoStartCardRect.bottom - swH - 3.0f)),
                    L.autoStartCardRect.right - innerPad,
                    std::min(L.autoStartCardRect.bottom - 3.0f, swTop + swH)
                };
                if (showStartupLink) {
                    const float linkH = L.micro ? 16.0f : (L.compact ? 20.0f : 24.0f);
                    const float linkW = std::min(176.0f, std::max(72.0f, L.autoStartCardRect.width() * 0.44f));
                    L.startupSettingsRect = {
                        L.autoStartCardRect.left + innerPad,
                        std::max(L.autoStartCardRect.top + 2.0f, L.autoStartCardRect.bottom - linkH - 6.0f),
                        L.autoStartCardRect.left + innerPad + linkW,
                        L.autoStartCardRect.bottom - 6.0f
                    };
                    L.autoStartTextRect = {
                        L.autoStartCardRect.left + innerPad,
                        L.autoStartCardRect.top + 5.0f,
                        std::max(L.autoStartCardRect.left + innerPad + 1.0f, L.autoStartSwitchRect.left - 8.0f),
                        std::max(L.autoStartCardRect.top + 6.0f, L.startupSettingsRect.top - 2.0f)
                    };
                } else {
                    L.autoStartTextRect = {
                        L.autoStartCardRect.left + innerPad,
                        L.autoStartCardRect.top + 5.0f,
                        std::max(L.autoStartCardRect.left + innerPad + 1.0f, L.autoStartSwitchRect.left - 8.0f),
                        L.autoStartCardRect.bottom - 5.0f
                    };
                }
            }
        } else {
            // Locked / Preparing state — Hero Liquid-Crystal Countdown Orb
            const bool showActionBtn = (phase == Phase::preparing) || (phase == Phase::locked && allowsPointerUnlock(targets));
            const bool showBtNotice = (phase == Phase::locked && targets.keyboard && hasBluetoothNotice);
            const bool microBtNotice = L.micro && showBtNotice;

            const float gap = microBtNotice ? kMicroNoticeGapDip : (L.micro ? 4.0f : (L.compact ? 6.0f : 12.0f));
            const float bottomH = microBtNotice
                ? (showActionBtn ? kMicroNoticeBottomActionHeightDip : kMicroNoticeBottomFooterHeightDip)
                : (showActionBtn
                    ? (L.micro ? 20.0f : (L.compact ? 34.0f : 44.0f))
                    : (L.micro ? 14.0f : (L.compact ? 20.0f : 24.0f)));
            const float noticeH = showBtNotice
                ? (L.micro ? kMicroNoticeHeightDip : (L.compact ? 36.0f : 44.0f))
                : 0.0f;
            const float guidanceH = microBtNotice
                ? kMicroNoticeGuidanceHeightDip
                : (L.micro
                    ? (phase == Phase::locked ? 16.0f : 14.0f)
                    : (phase == Phase::locked ? (L.compact ? 26.0f : 34.0f) : 24.0f));
            const float holdH = guidanceH + noticeH;

            const float minStageH = microBtNotice ? kMicroNoticeSphereDiamDip : 32.0f;
            const float stageBottom = std::max(bodyTop + minStageH, bodyBottom - bottomH - holdH - gap * 2.0f);
            const float stageH = std::max(minStageH, stageBottom - bodyTop);
            const float stageW = contentW;

            float sphereDiam = std::min(stageW, stageH);
            if (L.micro) {
                sphereDiam = std::min(sphereDiam, microBtNotice ? kMicroNoticeSphereDiamDip : kMicroSphereDiamDip);
            } else if (L.height <= 350.0f) {
                sphereDiam = std::min(sphereDiam, 196.0f);
            } else if (L.height <= 450.0f) {
                sphereDiam = std::min(sphereDiam, 292.0f);
            } else {
                sphereDiam = std::min(sphereDiam, 336.0f);
            }
            sphereDiam = std::max(kMicroNoticeSphereDiamDip, std::floor(sphereDiam));

            L.dialOuterRadius = sphereDiam * 0.5f;
            const OrbRingMetrics ring = computeOrbRingMetrics(L.dialOuterRadius, L.micro);
            L.dialInnerClearRadius = ring.innerClearRadius;
            L.dialCenterX = left + contentW * 0.5f;
            L.dialCenterY = bodyTop + stageH * 0.5f;
            L.dialAreaRect = {
                L.dialCenterX - L.dialOuterRadius,
                L.dialCenterY - L.dialOuterRadius,
                L.dialCenterX + L.dialOuterRadius,
                L.dialCenterY + L.dialOuterRadius
            };

            if (L.micro) {
                const float halfH = L.dialInnerClearRadius * kOrbMicroCountdownHalfHeightFactor;
                const float hPad = std::max(kOrbMicroTextHorizontalPadMinDip,
                                            L.dialInnerClearRadius * kOrbMicroTextHorizontalPadFactor);
                const float chordW = inscribedCircleChordWidth(L.dialInnerClearRadius, -halfH, halfH, hPad);
                L.countdownTextRect = {
                    L.dialCenterX - chordW * 0.5f,
                    L.dialCenterY - halfH,
                    L.dialCenterX + chordW * 0.5f,
                    L.dialCenterY + halfH
                };
                L.dialSubtitleRect = {};
                L.dialSafeChordWidth = L.countdownTextRect.width();
                L.dialTargetFontSize = std::clamp(sphereDiam * kOrbMicroTargetFontFactor,
                                                  kOrbTargetFontMinDip, kOrbMicroTargetFontMaxDip);
            } else {
                const float hPad = std::max(kOrbTextHorizontalPadMinDip,
                                            L.dialInnerClearRadius * kOrbTextHorizontalPadFactor);
                const float cdTopOff = L.dialInnerClearRadius * kOrbCountdownTopFactor;
                const float cdBotOff = L.dialInnerClearRadius * kOrbCountdownBottomFactor;
                const float cdChordW = inscribedCircleChordWidth(L.dialInnerClearRadius, cdTopOff, cdBotOff, hPad);
                L.countdownTextRect = {
                    L.dialCenterX - cdChordW * 0.5f,
                    L.dialCenterY + cdTopOff,
                    L.dialCenterX + cdChordW * 0.5f,
                    L.dialCenterY + cdBotOff
                };

                const float subTopOff = L.dialInnerClearRadius * kOrbSubtitleTopFactor;
                const float subBotOff = L.dialInnerClearRadius * kOrbSubtitleBottomFactor;
                const float subChordW = inscribedCircleChordWidth(L.dialInnerClearRadius, subTopOff, subBotOff, hPad);
                L.dialSubtitleRect = {
                    L.dialCenterX - subChordW * 0.5f,
                    L.dialCenterY + subTopOff,
                    L.dialCenterX + subChordW * 0.5f,
                    L.dialCenterY + subBotOff
                };
                L.dialSafeChordWidth = L.countdownTextRect.width();
                L.dialTargetFontSize = std::clamp(sphereDiam * kOrbTargetFontFactor,
                                                  kOrbTargetFontMinDip, kOrbTargetFontMaxDip);
            }

            const float holdTop = stageBottom + gap;
            L.holdSectionRect = {left, holdTop, right, std::min(bodyBottom - bottomH - gap, holdTop + holdH)};
            L.statusStripRect = L.holdSectionRect;
            if (phase == Phase::locked) {
                const float barH = L.micro ? kHoldBarMicroHeightDip
                                 : (L.compact ? kHoldBarCompactHeightDip : kHoldBarNominalHeightDip);
                const float barGap = L.micro ? kHoldBarMicroGapDip : kHoldBarGapDip;
                const float labelBottom = std::max(holdTop, L.holdSectionRect.bottom - barH - barGap);
                const float labelTop = std::min(holdTop + noticeH, labelBottom);
                if (noticeH > 0.0f) {
                    const float mid = (holdTop + labelTop) * 0.5f;
                    L.bluetoothNoticeTitleRect = {left, holdTop, right, mid};
                    L.bluetoothNoticeHintRect = {left, mid, right, labelTop};
                }
                L.holdLabelRect = {left, labelTop, right, labelBottom};
                const float barW = L.micro ? contentW : std::min(contentW, kHoldBarMaxWidthDip);
                const float barLeft = left + (contentW - barW) * 0.5f;
                L.holdBarRect = {barLeft, std::max(L.holdSectionRect.top, L.holdSectionRect.bottom - barH),
                                 barLeft + barW, L.holdSectionRect.bottom};
            } else {
                L.holdLabelRect = L.holdSectionRect;
            }

            const float footerTop = L.holdSectionRect.bottom + gap;
            if (showActionBtn) {
                const float btnW = L.micro ? contentW : std::min(260.0f, contentW);
                const float bx = left + (contentW - btnW) * 0.5f;
                L.primaryActionRect = {bx, footerTop, bx + btnW, bodyBottom};
            } else {
                L.lockedFooterRect = {left, footerTop, right, bodyBottom};
            }
        }

        return L;
    }

    [[nodiscard]] HitTarget hitTest(float x, float y, Phase phase, LockTargets targets, AppPage page,
                                    bool showStartupLink, bool hasLog, bool canResetShortcut) const {
        if (!closeButtonRect.empty() && closeButtonRect.contains(x, y)) return HitTarget::closeButton;

        const bool isReady = (phase == Phase::ready || phase == Phase::draining);
        if (isReady && page == AppPage::settings) {
            if (!backButtonRect.empty() && backButtonRect.contains(x, y)) return HitTarget::backButton;
            if (phase == Phase::ready && settingsViewportRect.contains(x, y)) {
                if (lockKeyboardSwitchRect.contains(x, y)) return HitTarget::lockKeyboardSwitch;
                if (lockPointerSwitchRect.contains(x, y)) return HitTarget::lockPointerSwitch;
                if (shortcutRecordRect.contains(x, y) || shortcutWellRect.contains(x, y)) return HitTarget::shortcutRecordButton;
                if (canResetShortcut && shortcutResetRect.contains(x, y)) return HitTarget::shortcutResetButton;
                if (showStartupLink && startupSettingsRect.contains(x, y)) return HitTarget::startupSettings;
                if (autoStartSwitchRect.contains(x, y)) return HitTarget::autoStartSwitch;
            }
            return HitTarget::none;
        }

        if (isReady) {
            if (phase == Phase::ready && !settingsButtonRect.empty() && settingsButtonRect.contains(x, y)) {
                return HitTarget::settingsButton;
            }
            if (phase == Phase::ready && lockSummaryRect.contains(x, y)) return HitTarget::lockSummaryCard;
            if (phase == Phase::ready && primaryActionRect.contains(x, y)) return HitTarget::primaryAction;
            if (phase == Phase::ready && hasLog && viewLogRect.contains(x, y)) return HitTarget::viewLog;
            return HitTarget::none;
        }

        if ((phase == Phase::preparing || (phase == Phase::locked && allowsPointerUnlock(targets)))
            && primaryActionRect.contains(x, y)) {
            return HitTarget::primaryAction;
        }
        return HitTarget::none;
    }
};

}
