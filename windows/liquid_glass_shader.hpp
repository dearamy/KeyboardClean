#pragma once
#include <cstdint>

namespace clean {

// 16-byte aligned Constant Buffer shared between C++ (GlassRenderer) and HLSL PS 5.0 (LiquidGlassPS)
struct alignas(16) LiquidGlassCB {
    float windowMetrics[4];     // (winW_dip, winH_dip, dpiScale, timeSec)
    float backdropUV[4];        // (winOriginX_norm, winOriginY_norm, winScaleX_norm, winScaleY_norm)
    float slabRect[4];          // (left, top, right, bottom) in DIP
    float slabParams[4];        // (radius, isDark, hasBackdropTex, reserved0)
    float orbGeom[4];           // (cx, cy, outerR, ringStrokeW) in DIP (outerR <= 0 when not locked/preparing)
    float orbState[4];          // (isPreparing, remainingQ, urgencyMix, holdFrac)
    float holdRect[4];          // (left, top, right, bottom) in DIP (right <= left when hidden)
    float ctaRect[4];           // (left, top, right, bottom) in DIP (right <= left when hidden)
    float ctaState[4];          // (enabled, hovered, pressed, reducedMotion)
    float glassCards[4][4];     // Up to 4 translucent frosted cards (left, top, right, bottom)
    float glassCardMeta[4][4];  // (radius, hovered, pressed, accentFlag)
    float roundBtns[3][4];      // Up to 3 circular toolbar buttons (cx, cy, r, hoverPressBits)
    float extraPills[6][4];     // Up to 6 small frosted pills/buttons (left, top, right, bottom)
    float extraPillMeta[6][4];  // (radius, hovered, pressed, glowing)
    float switches[3][4];       // Up to 3 macOS-style toggle switches (left, top, right, bottom)
    float switchMeta[3][4];     // (pos01, isOn, hovered, indeterminate)
};

inline constexpr const char* kLiquidGlassVertexShader = R"HLSL(
struct VSOut {
    float4 pos : SV_POSITION;
    float2 uv  : TEXCOORD0;
};

VSOut VSMain(uint vid : SV_VertexID) {
    VSOut o;
    float2 uv = float2((vid << 1) & 2, vid & 2);
    o.uv = uv;
    o.pos = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
    return o;
}
)HLSL";

inline constexpr const char* kLiquidGlassPixelShader = R"HLSL(
Texture2D<float4> gBackdrop : register(t0);
SamplerState gLinearClamp   : register(s0);

cbuffer LiquidCB : register(b0) {
    float4 windowMetrics;      // winW, winH, dpiScale, timeSec
    float4 backdropUV;         // originX, originY, scaleX, scaleY
    float4 slabRect;           // l, t, r, b
    float4 slabParams;         // radius, isDark, hasBackdropTex, reserved0
    float4 orbGeom;            // cx, cy, outerR, ringStrokeW
    float4 orbState;           // isPreparing, q, urgencyMix, holdFrac
    float4 holdRect;           // l, t, r, b
    float4 ctaRect;            // l, t, r, b
    float4 ctaState;           // enabled, hovered, pressed, reducedMotion
    float4 glassCards[4];
    float4 glassCardMeta[4];
    float4 roundBtns[3];
    float4 extraPills[6];
    float4 extraPillMeta[6];
    float4 switches[3];
    float4 switchMeta[3];
};

static const float PI = 3.14159265359;
static const float kPanelFrostedBlurDip = 18.5;
static const float kPanelFrostedSatDark = 1.26;
static const float kPanelFrostedSatLight = 1.20;
static const float ORB_STROKE_RADIUS_FACTOR = 0.064;
static const float ORB_STROKE_MIN = 5.0;
static const float ORB_STROKE_MAX = 10.5;
static const float ORB_RING_OUTER_MARGIN = 3.0;
static const float ORB_MIN_RING_RADIUS = 3.0;
static const float ORB_BEAD_MIN_FRAC = 0.008;
static const float ORB_BEAD_MAX_FRAC = 0.998;
static const float ORB_BEAD_CORE_RATIO = 0.72;
static const float ORB_BEAD_MIN_CORE_RADIUS = 1.8;
static const float ORB_BEAD_HALO_CUTOFF_SCALE = 3.2;
static const float ORB_BEAD_HALO_DECAY_SCALE = 0.95;
static const float ORB_BEAD_HALO_WHITE_MIX = 0.35;
static const float ORB_BEAD_HALO_DARK_ALPHA = 0.58;
static const float ORB_BEAD_HALO_LIGHT_ALPHA = 0.40;
static const float ORB_INNER_GLOW_DARK_ALPHA = 0.11;
static const float ORB_INNER_GLOW_LIGHT_ALPHA = 0.07;
static const float ORB_URGENCY_BLEND_END = 0.45;

float hash21(float2 p) {
    p = frac(p * float2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return frac(p.x * p.y);
}

// Delicate 1px screen-grid frosted satin micro-grain (restrained macOS HUD / Acrylic texture)
float frostedGrain(float2 svXY) {
    float n1 = hash21(floor(svXY) + float2(17.13, 31.71));
    float n2 = hash21(floor(svXY * 0.5) + float2(73.41, 11.29));
    return (n1 * 0.72 + n2 * 0.28) - 0.5;
}

float sdRoundedBox(float2 p, float4 rect, float r) {
    float2 c = 0.5 * (rect.xy + rect.zw);
    float2 b = max(float2(0.5, 0.5), 0.5 * (rect.zw - rect.xy));
    float rr = min(r, min(b.x, b.y));
    float2 q = abs(p - c) - (b - rr);
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - rr;
}

float3 adjustSaturation(float3 col, float sat) {
    float luma = dot(col, float3(0.2126, 0.7152, 0.0722));
    return saturate(lerp(luma.xxx, col, sat));
}

// 13-tap staggered 2-ring mip-aware Gaussian frosted blur (uniform, distortion-free, zero banding).
// Calibrated so blurDip matches the Gaussian standard deviation (sigma) of WinRT D2D1GaussianBlur.
float3 sampleFrostedBackdrop(float2 pDip, float blurDip, float sat) {
    float2 winSize = max(windowMetrics.xy, float2(1.0, 1.0));
    float2 uv      = saturate(backdropUV.xy + (pDip / winSize) * backdropUV.zw);
    float2 bUv     = (blurDip / winSize) * backdropUV.zw;
    float blurPx   = blurDip * max(1.0, windowMetrics.z);
    float lod      = clamp(log2(max(1.0, blurPx * 0.85)), 0.0, 5.8);
    float lodInner = max(0.0, lod - 0.45);

    float3 sum = gBackdrop.SampleLevel(gLinearClamp, uv, lodInner).rgb * 0.12;

    float2 r1 = bUv * 0.88;
    float2 iA = float2(0.9238795, 0.3826834) * r1;
    float2 iB = float2(-0.3826834, 0.9238795) * r1;
    sum += (gBackdrop.SampleLevel(gLinearClamp, saturate(uv + iA), lodInner).rgb
          + gBackdrop.SampleLevel(gLinearClamp, saturate(uv - iA), lodInner).rgb
          + gBackdrop.SampleLevel(gLinearClamp, saturate(uv + iB), lodInner).rgb
          + gBackdrop.SampleLevel(gLinearClamp, saturate(uv - iB), lodInner).rgb) * 0.10;

    float2 r2 = bUv * 1.90;
    float2 oA = float2(0.9807853, 0.1950903) * r2;
    float2 oB = float2(0.5555702, 0.8314696) * r2;
    float2 oC = float2(-0.1950903, 0.9807853) * r2;
    float2 oD = float2(-0.8314696, 0.5555702) * r2;
    sum += (gBackdrop.SampleLevel(gLinearClamp, saturate(uv + oA), lod).rgb
          + gBackdrop.SampleLevel(gLinearClamp, saturate(uv - oA), lod).rgb
          + gBackdrop.SampleLevel(gLinearClamp, saturate(uv + oB), lod).rgb
          + gBackdrop.SampleLevel(gLinearClamp, saturate(uv - oB), lod).rgb
          + gBackdrop.SampleLevel(gLinearClamp, saturate(uv + oC), lod).rgb
          + gBackdrop.SampleLevel(gLinearClamp, saturate(uv - oC), lod).rgb
          + gBackdrop.SampleLevel(gLinearClamp, saturate(uv + oD), lod).rgb
          + gBackdrop.SampleLevel(gLinearClamp, saturate(uv - oD), lod).rgb) * 0.06;

    return adjustSaturation(sum, sat);
}

// Blend straight-alpha foreground color over straight-alpha destination
float4 alphaOver(float4 dst, float4 src) {
    float outA = src.a + dst.a * (1.0 - src.a);
    float3 outRgb = (outA > 1e-5)
        ? (src.rgb * src.a + dst.rgb * dst.a * (1.0 - src.a)) / outA
        : float3(0.0, 0.0, 0.0);
    return float4(outRgb, outA);
}

// Clean restrained macOS translucent card / secondary pill surface
void applyFrostedCard(
    float2 p, float4 rect, float radius,
    bool hovered, bool pressed, bool accent, bool isDark,
    inout float4 col)
{
    if (rect.z <= rect.x + 1.0 || rect.w <= rect.y + 1.0) return;
    float travel = pressed ? 0.8 : 0.0;
    float4 rr = rect + float4(0.0, travel, 0.0, travel);
    float sd = sdRoundedBox(p, rr, radius);

    // Subtle neutral ambient lift shadow outside card (zero colored glow)
    if (sd > -0.5 && sd < 12.0) {
        float sdSh = sdRoundedBox(p - float2(0.0, pressed ? 1.0 : 2.5), rr, radius + 0.5);
        float shMask = exp(-max(0.0, sdSh) * 0.34) * smoothstep(-0.5, 0.9, sd);
        float shAlpha = shMask * (pressed ? 0.05 : (isDark ? 0.18 : 0.065));
        col = alphaOver(col, float4(0.0, 0.0, 0.0, shAlpha));
    }

    float mask = smoothstep(0.75, -0.75, sd);
    if (mask > 0.001) {
        float dIn = max(0.0, -sd);
        // Airy macOS translucent card layers (~28-30% combined backdrop pass-through while keeping >= 5.5:1 text)
        float3 fillCol = isDark
            ? (pressed ? float3(0.085, 0.098, 0.130)
                       : (hovered ? float3(0.145, 0.165, 0.212) : float3(0.098, 0.114, 0.149)))
            : float3(1.0, 1.0, 1.0);
        float fillA = isDark
            ? (pressed ? 0.22 : (hovered ? 0.30 : (accent ? 0.24 : 0.22)))
            : (pressed ? 0.22 : (hovered ? 0.42 : (accent ? 0.26 : 0.24)));
        col = alphaOver(col, float4(fillCol, fillA * mask));

        // Crisp 1px macOS hairline border
        float border = smoothstep(1.35, 0.35, dIn);
        float3 borderCol = isDark ? float3(1.0, 1.0, 1.0) : float3(0.0, 0.0, 0.0);
        float borderA = isDark
            ? (hovered ? 0.18 : (accent ? 0.13 : 0.10))
            : (hovered ? 0.12 : 0.075);
        col = alphaOver(col, float4(borderCol, border * borderA * mask));

        // Subtle inner top catchlight in light mode for crisp card separation
        if (!isDark) {
            float topEdge = smoothstep(rr.y + 18.0, rr.y, p.y);
            float topRim = smoothstep(1.6, 0.6, dIn) * topEdge;
            col = alphaOver(col, float4(1.0, 1.0, 1.0, topRim * 0.42 * mask));
        }
    }
}

float4 PSMain(float4 svPos : SV_POSITION, float2 uv : TEXCOORD0) : SV_TARGET {
    float2 winSize = windowMetrics.xy;
    float2 p = uv * winSize;
    bool isDark = (slabParams.y > 0.5);
    bool hasBg  = (slabParams.z > 0.5);
    float grain = frostedGrain(svPos.xy);

    float4 col = float4(0.0, 0.0, 0.0, 0.0);

    // =========================================================================
    // 1. CLEAN MACOS FROSTED HUD PANEL (zero distortion, zero neon skirt/prism)
    // =========================================================================
    float slabR = slabParams.x;
    float sdSlab = sdRoundedBox(p, slabRect, slabR);

    // 1A. Soft realistic neutral macOS window shadow outside slab (scaled to gutter, tapered to 0 at window border)
    if (sdSlab > -0.75) {
        float availB = max(1.0, winSize.y - slabRect.w);
        float gScale = saturate(availB / 24.0);
        float decayBoost = 1.0 / max(0.32, gScale);
        float sdNear = sdRoundedBox(p - float2(0.0, 3.5 * gScale), slabRect, slabR + 0.8 * gScale);
        float sdFar  = sdRoundedBox(p - float2(0.0, 8.5 * gScale), slabRect, slabR + 2.2 * gScale);
        float shA = exp(-max(0.0, sdNear) * (0.28 * decayBoost)) * (isDark ? 0.34 : 0.14)
                  + exp(-max(0.0, sdFar)  * (0.14 * decayBoost)) * (isDark ? 0.18 : 0.08);
        float minEdge = min(min(p.x, winSize.x - p.x), min(p.y, winSize.y - p.y));
        float edgeFade = smoothstep(0.6, min(6.0, max(2.0, availB * 0.65)), minEdge);
        float outMask = smoothstep(-0.6, 0.8, sdSlab) * edgeFade;
        col = alphaOver(col, float4(0.0, 0.0, 0.0, shA * outMask));
    }

    // 1B. Uniform frosted glass panel body + crisp 1px macOS border
    float slabMask = smoothstep(0.75, -0.75, sdSlab);
    if (slabMask > 0.001) {
        float dIn = max(0.0, -sdSlab);

        if (hasBg) {
            // Crisp macOS .hudWindow frosted blur + gentle Vibrancy saturation so wallpaper colors glow through
            float3 blurred = sampleFrostedBackdrop(p, kPanelFrostedBlurDip,
                                                   isDark ? kPanelFrostedSatDark : kPanelFrostedSatLight);
            col = float4(lerp(col.rgb, blurred, slabMask), max(col.a, slabMask));
        }

        // Airy native macOS HUD frosted tint (~38-39% blurred desktop pass-through) + delicate 1px satin micro-grain
        float ty = saturate((p.y - slabRect.y) / max(1.0, slabRect.w - slabRect.y));
        float3 washCol = isDark
            ? lerp(float3(0.055, 0.063, 0.082), float3(0.043, 0.051, 0.070), ty)
            : lerp(float3(0.992, 0.994, 1.000), float3(0.968, 0.974, 0.986), ty);
        washCol = saturate(washCol + grain * (isDark ? 0.015 : 0.011));
        float washA = isDark ? 0.61 : 0.62;
        col = alphaOver(col, float4(washCol, washA * slabMask));

        // Crisp 1px outer separator + subtle luminous inner hairline rim
        float outerEdge = smoothstep(1.15, 0.15, dIn);
        col = alphaOver(col, float4(0.0, 0.0, 0.0, outerEdge * (isDark ? 0.42 : 0.11) * slabMask));

        float innerRim = exp(-pow((dIn - 1.05) / 0.55, 2.0));
        float topCatch = smoothstep(slabRect.y + 48.0, slabRect.y, p.y);
        float rimA = isDark ? (0.12 + 0.12 * topCatch) : (0.52 + 0.34 * topCatch);
        col = alphaOver(col, float4(1.0, 1.0, 1.0, innerRim * rimA * slabMask));
    }

    // =========================================================================
    // 2. TRANSLUCENT CARDS, SECONDARY PILLS & MACOS TOGGLE SWITCHES
    // =========================================================================
    [unroll]
    for (int i = 0; i < 4; ++i) {
        applyFrostedCard(p, glassCards[i], glassCardMeta[i].x,
                         glassCardMeta[i].y > 0.5, glassCardMeta[i].z > 0.5,
                         glassCardMeta[i].w > 0.5, isDark, col);
    }

    [unroll]
    for (int k = 0; k < 6; ++k) {
        applyFrostedCard(p, extraPills[k], extraPillMeta[k].x,
                         extraPillMeta[k].y > 0.5, extraPillMeta[k].z > 0.5,
                         extraPillMeta[k].w > 0.5, isDark, col);
    }

    [unroll]
    for (int sw = 0; sw < 3; ++sw) {
        float4 swR = switches[sw];
        if (swR.z > swR.x + 2.0 && swR.w > swR.y + 2.0) {
            float rad = 0.5 * (swR.w - swR.y);
            bool isOn = switchMeta[sw].y > 0.5;
            bool hov  = switchMeta[sw].z > 0.5;
            float sdSw = sdRoundedBox(p, swR, rad);
            float swMask = smoothstep(0.7, -0.7, sdSw);
            if (swMask > 0.001) {
                float dIn = max(0.0, -sdSw);
                if (isOn) {
                    float tY = saturate((p.y - swR.y) / max(1.0, swR.w - swR.y));
                    float3 onCol = lerp(float3(0.055, 0.535, 1.000), float3(0.000, 0.445, 0.920), tY);
                    if (hov) onCol = saturate(onCol + 0.04);
                    col = alphaOver(col, float4(onCol, 0.95 * swMask));
                } else {
                    float3 offCol = isDark ? float3(1.0, 1.0, 1.0) : float3(0.0, 0.0, 0.0);
                    float offA = isDark ? (hov ? 0.22 : 0.16) : (hov ? 0.16 : 0.11);
                    col = alphaOver(col, float4(offCol, offA * swMask));
                }
                float rim = smoothstep(1.2, 0.3, dIn);
                col = alphaOver(col, float4(isDark ? float3(1.0, 1.0, 1.0) : float3(0.0, 0.0, 0.0),
                                            rim * (isDark ? 0.12 : 0.08) * swMask));
            }
        }
    }

    // =========================================================================
    // 3. CLEAN MACOS CIRCULAR PROGRESS RING COUNTDOWN DIAL
    // =========================================================================
    if (orbGeom.z > 8.0) {
        float2 oc = orbGeom.xy;
        float R = orbGeom.z;
        float2 d = p - oc;
        float dist = length(d);

        // Synchronized ring geometry (strokeWidth supplied by clean::computeOrbRingMetrics in orbGeom.w)
        float strokeW = (orbGeom.w > 0.0)
            ? orbGeom.w
            : clamp(R * ORB_STROKE_RADIUS_FACTOR, ORB_STROKE_MIN, ORB_STROKE_MAX);
        float halfW = strokeW * 0.5;
        float ringR = max(ORB_MIN_RING_RADIUS, R - halfW - ORB_RING_OUTER_MARGIN);
        float cavityR = max(1.0, ringR - halfW);

        float urg = saturate(orbState.z);
        float urgMix = smoothstep(0.0, ORB_URGENCY_BLEND_END, urg);

        // Subtle frosted dial face inside the ring (~30% combined pass-through, crisp readability)
        float faceMask = smoothstep(R + 0.75, R - 0.75, dist);
        if (faceMask > 0.001) {
            float3 faceCol = isDark ? float3(0.047, 0.055, 0.078) : float3(1.0, 1.0, 1.0);
            float faceA = isDark ? 0.22 : 0.18;
            col = alphaOver(col, float4(faceCol, faceA * faceMask));

            // macOS-aligned subtle ambient inner radial orb glow (cool cyan/blue -> warm amber/red on urgency)
            if (dist < cavityR) {
                float rNorm = saturate(dist / cavityR);
                float radialFalloff = smoothstep(1.0, 0.0, rNorm);
                radialFalloff *= radialFalloff;
                float3 glowNorm = isDark ? float3(0.08, 0.38, 0.72) : float3(0.45, 0.80, 1.00);
                float3 glowUrg  = isDark ? float3(0.68, 0.26, 0.12) : float3(1.00, 0.74, 0.42);
                float3 glowCol  = lerp(glowNorm, glowUrg, urgMix);
                float glowA     = (isDark ? ORB_INNER_GLOW_DARK_ALPHA : ORB_INNER_GLOW_LIGHT_ALPHA) * radialFalloff;
                col = alphaOver(col, float4(glowCol, glowA * faceMask));
            }

            float faceRim = smoothstep(1.3, 0.3, max(0.0, R - dist));
            col = alphaOver(col, float4(isDark ? float3(1.0, 1.0, 1.0) : float3(0.0, 0.0, 0.0),
                                        faceRim * (isDark ? 0.08 : 0.06) * faceMask));
        }

        // Circular progress track + clockwise rounded-cap accent arc starting at 12 o'clock
        float trackSd = abs(dist - ringR) - halfW;
        float trackMask = smoothstep(0.85, -0.85, trackSd);
        if (trackMask > 0.001) {
            float3 trCol = isDark ? float3(1.0, 1.0, 1.0) : float3(0.0, 0.0, 0.0);
            float trA = isDark ? 0.10 : 0.075;
            col = alphaOver(col, float4(trCol, trA * trackMask));
        }

        float q = saturate(orbState.y);
        if (q > 1e-6) {
            float sweep = q * 2.0 * PI;
            float ang = atan2(d.x, -d.y);
            if (ang < 0.0) ang += 2.0 * PI;

            float arcSd = 1e6;
            if (q >= 0.999) {
                arcSd = trackSd;
            } else {
                float2 p0 = float2(0.0, -ringR);
                float2 p1 = float2(sin(sweep), -cos(sweep)) * ringR;
                float capSd = min(length(d - p0), length(d - p1)) - halfW;
                arcSd = (ang <= sweep) ? min(trackSd, capSd) : capSd;
            }

            // Smooth diagonal cool accent; urgency progresses monotonically amber -> urgent red as urgencyMix rises
            float gradT = saturate((d.x * 0.5 + d.y * 0.866 + ringR) / max(1.0, 2.0 * ringR));
            float3 normCol = isDark
                ? lerp(float3(0.06, 0.54, 1.00), float3(0.24, 0.78, 0.98), gradT)
                : lerp(float3(0.00, 0.48, 1.00), float3(0.14, 0.66, 0.98), gradT);
            float3 urgBase = lerp(float3(1.00, 0.62, 0.04), float3(1.00, 0.25, 0.20), smoothstep(0.20, 1.0, urg));
            float3 urgCol = saturate(urgBase * (0.95 + 0.07 * (1.0 - gradT)));
            float3 arcCol = lerp(normCol, urgCol, urgMix);

            // Ultra-subtle ambient glow hugging the active arc
            if (arcSd > -1.0 && arcSd < 14.0) {
                float glow = exp(-max(0.0, arcSd) * 0.28) * smoothstep(-0.8, 0.8, arcSd);
                col = alphaOver(col, float4(arcCol, glow * (isDark ? 0.16 : 0.10)));
            }

            float arcMask = smoothstep(0.85, -0.85, arcSd);
            if (arcMask > 0.001) {
                col = alphaOver(col, float4(arcCol, 0.96 * arcMask));
            }

            // macOS-aligned leading-edge white luminous droplet bead at active arc tip
            if (orbState.x < 0.5 && q > ORB_BEAD_MIN_FRAC && q < ORB_BEAD_MAX_FRAC) {
                float2 tipPos = float2(sin(sweep), -cos(sweep)) * ringR;
                float tipDist = length(d - tipPos);
                float haloCut = halfW * ORB_BEAD_HALO_CUTOFF_SCALE;
                if (tipDist < haloCut) {
                    float haloFade = smoothstep(haloCut, 0.0, tipDist);
                    float halo = exp(-tipDist / max(1.0, halfW * ORB_BEAD_HALO_DECAY_SCALE)) * haloFade;
                    float3 haloCol = lerp(arcCol, float3(1.0, 1.0, 1.0), ORB_BEAD_HALO_WHITE_MIX);
                    float haloA = isDark ? ORB_BEAD_HALO_DARK_ALPHA : ORB_BEAD_HALO_LIGHT_ALPHA;
                    col = alphaOver(col, float4(haloCol, halo * haloA));
                }
                float beadR = max(ORB_BEAD_MIN_CORE_RADIUS, halfW * ORB_BEAD_CORE_RATIO);
                float beadMask = smoothstep(beadR + 0.65, beadR - 0.65, tipDist);
                if (beadMask > 0.001) {
                    col = alphaOver(col, float4(1.0, 1.0, 1.0, 0.98 * beadMask));
                }
            }
        }
    }

    // =========================================================================
    // 4. CLEAN SLIM HOLD-TO-UNLOCK PROGRESS BAR
    // =========================================================================
    if (holdRect.z > holdRect.x + 2.0 && holdRect.w > holdRect.y + 2.0) {
        float hr = 0.5 * (holdRect.w - holdRect.y);
        float sdH = sdRoundedBox(p, holdRect, hr);
        float hMask = smoothstep(0.7, -0.7, sdH);
        if (hMask > 0.001) {
            col = alphaOver(col, float4(isDark ? float3(1.0, 1.0, 1.0) : float3(0.0, 0.0, 0.0),
                                        (isDark ? 0.12 : 0.09) * hMask));
            float hFrac = saturate(orbState.w);
            if (hFrac > 0.001) {
                float fillRight = lerp(holdRect.x + holdRect.w - holdRect.y, holdRect.z, hFrac);
                float4 fRect = float4(holdRect.x, holdRect.y, min(holdRect.z, fillRight), holdRect.w);
                float sdF = sdRoundedBox(p, fRect, hr);
                float fMask = smoothstep(0.7, -0.7, sdF) * hMask;
                float tX = saturate((p.x - fRect.x) / max(1.0, fRect.z - fRect.x));
                float3 barCol = lerp(float3(0.06, 0.54, 1.00), float3(0.22, 0.78, 0.96), tX);
                col = alphaOver(col, float4(barCol, 0.96 * fMask));
            }
        }
    }

    // =========================================================================
    // 5. CLEAN MACOS ACCENT PILL CTA BUTTON (verified >= 7.5:1 white text contrast)
    // =========================================================================
    if (ctaRect.z > ctaRect.x + 2.0 && ctaRect.w > ctaRect.y + 2.0) {
        bool enabled = ctaState.x > 0.5;
        bool hovered = ctaState.y > 0.5;
        bool pressed = ctaState.z > 0.5;
        float travel = (enabled && pressed) ? 1.0 : 0.0;
        float4 cr = ctaRect + float4(0.0, travel, 0.0, travel);
        float pillR = 0.5 * (cr.w - cr.y);
        float sdC = sdRoundedBox(p, cr, pillR);

        // Restrained neutral shadow (no colored caustic spill)
        if (enabled && sdC > -0.6 && sdC < 16.0) {
            float outC = smoothstep(-0.6, 0.9, sdC);
            float sdSh = sdRoundedBox(p - float2(0.0, pressed ? 1.5 : 3.5), cr, pillR + 0.5);
            float shA = exp(-max(0.0, sdSh) * 0.26) * (pressed ? 0.12 : (isDark ? 0.28 : 0.16)) * outC;
            col = alphaOver(col, float4(0.0, 0.0, 0.0, shA));
        }

        float cMask = smoothstep(0.75, -0.75, sdC);
        if (cMask > 0.001) {
            if (enabled) {
                float dIn = max(0.0, -sdC);
                float ty = saturate((p.y - cr.y) / max(1.0, cr.w - cr.y));
                float3 topC = pressed ? float3(0.024, 0.190, 0.505)
                            : (hovered ? float3(0.050, 0.295, 0.680) : float3(0.036, 0.260, 0.625));
                float3 botC = pressed ? float3(0.018, 0.155, 0.440)
                            : (hovered ? float3(0.034, 0.235, 0.585) : float3(0.024, 0.200, 0.535));
                float3 btnCol = lerp(topC, botC, ty);
                col = alphaOver(col, float4(btnCol, 0.96 * cMask));

                // Subtle 1px top highlight edge
                float topEdge = smoothstep(cr.y + 14.0, cr.y, p.y);
                float rim = smoothstep(1.3, 0.3, dIn);
                col = alphaOver(col, float4(1.0, 1.0, 1.0, rim * (0.08 + 0.18 * topEdge) * cMask));
            } else {
                col = alphaOver(col, float4(isDark ? float3(1.0, 1.0, 1.0) : float3(0.0, 0.0, 0.0),
                                            (isDark ? 0.10 : 0.08) * cMask));
            }
        }
    }

    // =========================================================================
    // 6. CLEAN MACOS CIRCULAR TOOLBAR BUTTONS (Settings, Back, Close)
    // =========================================================================
    [unroll]
    for (int b = 0; b < 3; ++b) {
        float rb = roundBtns[b].z;
        if (rb > 2.0) {
            int bits = (int)(roundBtns[b].w + 0.5);
            bool hov = (bits & 1) != 0;
            bool prs = (bits & 2) != 0;
            float2 bc = roundBtns[b].xy + float2(0.0, prs ? 0.8 : 0.0);
            float bDist = length(p - bc);

            float bMask = smoothstep(rb + 0.7, rb - 0.7, bDist);
            if (bMask > 0.001) {
                float dIn = max(0.0, rb - bDist);
                float3 bCol = isDark ? float3(1.0, 1.0, 1.0) : float3(0.0, 0.0, 0.0);
                float bA = isDark
                    ? (prs ? 0.18 : (hov ? 0.14 : 0.07))
                    : (prs ? 0.12 : (hov ? 0.085 : 0.045));
                col = alphaOver(col, float4(bCol, bA * bMask));

                float rim = smoothstep(1.25, 0.25, dIn);
                col = alphaOver(col, float4(bCol, rim * (isDark ? 0.12 : 0.08) * bMask));
            }
        }
    }

    // Output DXGI_ALPHA_MODE_PREMULTIPLIED!
    return float4(saturate(col.rgb) * saturate(col.a), saturate(col.a));
}
)HLSL";

} // namespace clean
