#pragma once
#include <cstdint>

namespace clean {

// 16-byte aligned Constant Buffer shared between C++ (GlassRenderer) and HLSL PS 5.0 (LiquidGlassPS)
struct alignas(16) LiquidGlassCB {
    float windowMetrics[4];     // (winW_dip, winH_dip, dpiScale, timeSec)
    float backdropUV[4];        // (winOriginX_norm, winOriginY_norm, winScaleX_norm, winScaleY_norm)
    float slabRect[4];          // (left, top, right, bottom) in DIP
    float slabParams[4];        // (radius, thickness, isDark, hasBackdropTex)
    float orbGeom[4];           // (cx, cy, outerR, innerR) in DIP (outerR <= 0 when not locked/preparing)
    float orbState[4];          // (waterY_dip, remainingQ, urgencyMix, holdFrac)
    float holdRect[4];          // (left, top, right, bottom) in DIP (right <= left when hidden)
    float ctaRect[4];           // (left, top, right, bottom) in DIP (right <= left when hidden)
    float ctaState[4];          // (enabled, hovered, pressed, reducedMotion)
    float glassCards[4][4];     // Up to 4 thick-glass cards/pills (left, top, right, bottom)
    float glassCardMeta[4][4];  // (radius, hovered, pressed, accentFlag)
    float roundBtns[3][4];      // Up to 3 convex crystal waterdrop round buttons (cx, cy, r, hoverPressBits)
    float extraPills[6][4];     // Up to 6 small glass pills/keycaps (left, top, right, bottom)
    float extraPillMeta[6][4];  // (radius, hovered, pressed, glowing)
    float switches[3][4];       // Up to 3 carved neumorphic toggle switches (left, top, right, bottom)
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
    float4 slabParams;         // radius, thickness, isDark, hasBackdropTex
    float4 orbGeom;            // cx, cy, outerR, innerR
    float4 orbState;           // waterY, q, urgencyMix, holdFrac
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

// --- Smooth analytical noise & gradient field for organic molten-glass & liquid perturbation ---
float hash21(float2 p) {
    p = frac(p * float2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return frac(p.x * p.y);
}

// Returns float3(value, dValue/dx, dValue/dy) — C2 smooth quintic interpolation (zero grid artifacts!)
float3 vnoiseGrad(float2 x) {
    float2 i = floor(x);
    float2 f = frac(x);
    float2 u  = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    float2 du = 30.0 * f * f * (f * (f - 2.0) + 1.0);

    float a = hash21(i + float2(0.0, 0.0));
    float b = hash21(i + float2(1.0, 0.0));
    float c = hash21(i + float2(0.0, 1.0));
    float d = hash21(i + float2(1.0, 1.0));

    float k0 = a;
    float k1 = b - a;
    float k2 = c - a;
    float k3 = a - b - c + d;

    float val = k0 + k1 * u.x + k2 * u.y + k3 * u.x * u.y;
    float2 grad = du * float2(k1 + k3 * u.y, k2 + k3 * u.x);
    return float3(val, grad.x, grad.y);
}

// Smooth low-frequency 2-octave liquid-glass wave field (silky hand-blown crystal, ZERO gritty static!)
float3 smoothFluidGrad(float2 p) {
    float3 n1 = vnoiseGrad(p);
    float2x2 rot = float2x2(0.80, -0.60, 0.60, 0.80);
    float2 p2 = mul(rot, p * 1.72 + float2(11.3, 5.7));
    float3 n2 = vnoiseGrad(p2);
    float2 g2 = mul(transpose(rot), n2.yz) * 1.72;
    float val = n1.x * 0.74 + n2.x * 0.26;
    float2 g  = n1.yz * 0.74 + g2 * 0.26;
    return float3(val, g.x, g.y);
}

// --- Exact Signed Distance Fields ---
float sdRoundedBox(float2 p, float4 rect, float r) {
    float2 c = 0.5 * (rect.xy + rect.zw);
    float2 b = max(float2(0.5, 0.5), 0.5 * (rect.zw - rect.xy));
    float rr = min(r, min(b.x, b.y));
    float2 q = abs(p - c) - (b - rr);
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - rr;
}

// Analytical outward unit normal of rounded box SDF
float2 normRoundedBox(float2 p, float4 rect, float r) {
    const float eps = 0.65;
    float gx = sdRoundedBox(p + float2(eps, 0.0), rect, r) - sdRoundedBox(p - float2(eps, 0.0), rect, r);
    float gy = sdRoundedBox(p + float2(0.0, eps), rect, r) - sdRoundedBox(p - float2(0.0, eps), rect, r);
    float len = length(float2(gx, gy));
    return (len > 1e-4) ? float2(gx, gy) / len : float2(0.0, -1.0);
}

float3 adjustSaturation(float3 col, float sat) {
    float luma = dot(col, float3(0.2126, 0.7152, 0.0722));
    return saturate(lerp(luma.xxx, col, sat));
}

// 9-tap silky circular Gaussian optical filter
float sampleSoftChannel(float2 uv, float2 bUv, int ch) {
    float c = gBackdrop.SampleLevel(gLinearClamp, uv, 0)[ch] * 0.26;
    float s1 = (gBackdrop.SampleLevel(gLinearClamp, saturate(uv + float2( bUv.x, 0.0)), 0)[ch]
              + gBackdrop.SampleLevel(gLinearClamp, saturate(uv + float2(-bUv.x, 0.0)), 0)[ch]
              + gBackdrop.SampleLevel(gLinearClamp, saturate(uv + float2(0.0,  bUv.y)), 0)[ch]
              + gBackdrop.SampleLevel(gLinearClamp, saturate(uv + float2(0.0, -bUv.y)), 0)[ch]) * 0.115;
    float2 dUv = bUv * 0.72;
    float s2 = (gBackdrop.SampleLevel(gLinearClamp, saturate(uv + float2( dUv.x,  dUv.y)), 0)[ch]
              + gBackdrop.SampleLevel(gLinearClamp, saturate(uv + float2(-dUv.x,  dUv.y)), 0)[ch]
              + gBackdrop.SampleLevel(gLinearClamp, saturate(uv + float2( dUv.x, -dUv.y)), 0)[ch]
              + gBackdrop.SampleLevel(gLinearClamp, saturate(uv + float2(-dUv.x, -dUv.y)), 0)[ch]) * 0.070;
    return c + s1 + s2;
}

// Sample real desktop backdrop with physical crown-glass Abbe RGB dispersion (clamped 0..3.2 DIP — refined prism fringe, zero glitch!)
float3 sampleChromaticBackdrop(float2 pDip, float2 refractOffsetDip, float dispersion, float blurDip, float sat) {
    float2 winSize = max(windowMetrics.xy, float2(1.0, 1.0));
    float2 baseUv = backdropUV.xy + (pDip / winSize) * backdropUV.zw;
    float2 bUv    = (blurDip / winSize) * backdropUV.zw;

    float offLen = length(refractOffsetDip);
    float2 dispDir = (offLen > 0.05) ? (refractOffsetDip / offLen) : float2(1.0, 0.0);
    float dispPx = clamp(offLen * 0.072 * dispersion, 0.0, 3.2);

    float2 uvR = saturate(baseUv + ((refractOffsetDip - dispDir * dispPx) / winSize) * backdropUV.zw);
    float2 uvG = saturate(baseUv + (refractOffsetDip / winSize) * backdropUV.zw);
    float2 uvB = saturate(baseUv + ((refractOffsetDip + dispDir * dispPx) / winSize) * backdropUV.zw);

    float r = sampleSoftChannel(uvR, bUv, 0);
    float g = sampleSoftChannel(uvG, bUv, 1);
    float b = sampleSoftChannel(uvB, bUv, 2);

    return adjustSaturation(float3(r, g, b), sat);
}

// Blend straight-alpha foreground color over straight-alpha destination
float4 alphaOver(float4 dst, float4 src) {
    float outA = src.a + dst.a * (1.0 - src.a);
    float3 outRgb = (outA > 1e-5)
        ? (src.rgb * src.a + dst.rgb * dst.a * (1.0 - src.a)) / outA
        : float3(0.0, 0.0, 0.0);
    return float4(outRgb, outA);
}

// Compute curved pillowed dome bevel slope for any rounded box of bevel width W
float bevelSlope(float dInside, float W) {
    float x = saturate(1.0 - dInside / max(1.0, W)); // 1 at rim, 0 inside flat area
    return x * x * (3.0 - 2.0 * x);
}

// Apply thick glass neumorphic card/pill optics (Ref 1 + Ref 2 + Ref 3!)
void applyThickGlassWidget(
    float2 p, float4 rect, float radius, float bevelW,
    bool hovered, bool pressed, bool accent, bool isDark, bool hasBg,
    float2 lightDir, float time, inout float4 col, inout float2 totalRefract)
{
    if (rect.z <= rect.x + 1.0 || rect.w <= rect.y + 1.0) return;
    float travel = pressed ? 1.2 : 0.0;
    float4 rr = rect + float4(0.0, travel, 0.0, travel);
    float sd = sdRoundedBox(p, rr, radius);

    // 1. Soft neumorphic elevation shadow + optional colored caustic bounce outside widget
    if (sd > -1.0 && sd < 24.0) {
        float sdSh = sdRoundedBox(p - float2(pressed ? 2.0 : 5.5, pressed ? 3.0 : 9.0), rr, radius + 2.0);
        float shMask = exp(-max(0.0, sdSh) * 0.16) * smoothstep(-0.8, 1.2, sd);
        float shAlpha = shMask * (pressed ? 0.14 : (isDark ? 0.36 : 0.22));
        col = alphaOver(col, float4(isDark ? float3(0.005, 0.015, 0.04) : float3(0.03, 0.10, 0.22), shAlpha));

        if (accent && !pressed) {
            float sdCa = sdRoundedBox(p - float2(7.0, 10.5), rr, radius + 4.0);
            float caMask = exp(-max(0.0, sdCa) * 0.13) * smoothstep(-0.5, 1.5, sd);
            float3 caCol = float3(0.24, 0.88, 1.00);
            col = alphaOver(col, float4(caCol, caMask * (isDark ? 0.17 : 0.19)));
        }
    }

    // 2. Inside thick glass widget: independent per-pixel bevel refraction + silky perturbation + TIR rim!
    float mask = smoothstep(0.85, -0.75, sd);
    if (mask > 0.001) {
        float dIn = max(0.0, -sd);
        float2 n2 = normRoundedBox(p, rr, radius);
        float slope = bevelSlope(dIn, bevelW);
        float3 micro = vnoiseGrad(p * 0.014 + float2(3.1, 1.7));
        float2 widgetOff = -n2 * (slope * (bevelW * 0.72)) + micro.yz * (0.75 + slope * 1.8);

        if (hasBg) {
            float3 refr = sampleChromaticBackdrop(p, totalRefract * 0.35 + widgetOff,
                                                  0.75 + slope * 1.15,
                                                  lerp(1.9, 0.9, slope),
                                                  1.14 + slope * 0.24);
            col.rgb = lerp(col.rgb, refr, mask);
            col.a   = max(col.a, mask);
        }

        // Subtle translucent crystal body tint + upper-left diagonal glossy reflection
        float2 rel = (p - rr.xy) / max(float2(1.0, 1.0), rr.zw - rr.xy);
        float gloss = saturate(1.0 - (rel.x * 0.65 + rel.y * 0.95));
        float3 tint = isDark ? (accent ? float3(0.09, 0.22, 0.40) : float3(0.07, 0.15, 0.28))
                             : (accent ? float3(0.92, 0.98, 1.00) : float3(0.96, 0.99, 1.00));
        float tintA = (hovered ? 0.15 : (accent ? 0.10 : 0.085)) + gloss * (isDark ? 0.07 : 0.13);
        col = alphaOver(col, float4(tint, tintA * mask));

        // Ref 3 Broad soft pillowed inner frost bevel bloom
        float pillow = exp(-dIn / max(2.2, bevelW * 0.58));
        float dirLit = dot(-n2, lightDir); // +1 top-left, -1 bottom-right
        float topLit = saturate(dirLit * 0.65 + 0.45);
        float botPipe = saturate(-dirLit * 0.70 + 0.20);
        float3 pillowCol = lerp(float3(1.0, 1.0, 1.0), accent ? float3(0.48, 0.96, 1.0) : float3(0.84, 0.96, 1.0), botPipe * 0.65);
        float pillowA = pillow * (isDark ? 0.22 : 0.36) * (0.42 + 0.58 * max(topLit, botPipe * 0.85));
        col = alphaOver(col, float4(pillowCol, pillowA * mask));

        // Ref 2 Dark TIR outer refraction band + razor crisp double-lit outer specular rim
        float tirBand = exp(-pow((dIn - 1.55) / 1.15, 2.0));
        col = alphaOver(col, float4(isDark ? float3(0.01, 0.04, 0.10) : float3(0.05, 0.18, 0.34),
                                    tirBand * (isDark ? 0.58 : 0.28) * mask));

        float outerRim = exp(-pow((dIn - 0.55) / 0.62, 2.0));
        float rimStrength = 0.26 + 0.74 * max(pow(saturate(dirLit), 1.3), pow(saturate(-dirLit), 1.6) * 0.82);
        float3 rimCol = lerp(float3(1.0, 1.0, 1.0), accent ? float3(0.54, 0.96, 1.0) : float3(0.88, 0.98, 1.0),
                             saturate(-dirLit));
        col = alphaOver(col, float4(rimCol, outerRim * rimStrength * (isDark ? 0.86 : 0.96) * mask));
    }
}

float4 PSMain(float4 svPos : SV_POSITION, float2 uv : TEXCOORD0) : SV_TARGET {
    float2 winSize = windowMetrics.xy;
    float2 p = uv * winSize;
    float time = (ctaState.w > 0.5) ? 0.0 : windowMetrics.w;
    bool isDark = (slabParams.z > 0.5);
    bool hasBg  = (slabParams.w > 0.5);

    // Studio key light from top-left (-0.64, -0.77)
    float2 lightDir = normalize(float2(-0.64, -0.77));

    float4 col = float4(0.0, 0.0, 0.0, 0.0);
    float2 slabRefract = float2(0.0, 0.0);

    // =========================================================================
    // 1. OUTER 14-DIP THICK OPTICAL CRYSTAL SLAB (Refs 1, 2, 3, 4 + Perturbed Refraction!)
    // =========================================================================
    float slabR = slabParams.x;
    float slabTh = slabParams.y;
    float sdSlab = sdRoundedBox(p, slabRect, slabR);

    // 1A. Grounded soft multi-tier elevation shadow + prismatic lower-right caustic spill (outside slab)
    if (sdSlab > -1.0) {
        float sdShNear = sdRoundedBox(p - float2(4.0, 8.0), slabRect, slabR + 2.0);
        float sdShFar  = sdRoundedBox(p - float2(9.0, 17.0), slabRect, slabR + 6.0);
        float shA = exp(-max(0.0, sdShNear) * 0.14) * (isDark ? 0.40 : 0.24)
                  + exp(-max(0.0, sdShFar)  * 0.068) * (isDark ? 0.28 : 0.16);
        float outMask = smoothstep(-0.7, 0.9, sdSlab);
        col = alphaOver(col, float4(isDark ? float3(0.002, 0.008, 0.025) : float3(0.03, 0.09, 0.20), shA * outMask));

        // Ref 1 prismatic cyan-lavender caustic light transmitted outside lower-right glass corner!
        float2 slabRel = (p - slabRect.xy) / max(float2(1.0, 1.0), slabRect.zw - slabRect.xy);
        float brWeight = smoothstep(0.42, 1.02, slabRel.x) * smoothstep(0.45, 1.02, slabRel.y);
        float caGlow = exp(-max(0.0, sdShNear - 1.0) * 0.11) * brWeight * outMask;
        float3 prismCaustic = lerp(float3(0.28, 0.92, 1.00), float3(0.74, 0.56, 1.00),
                                   saturate((slabRel.x - slabRel.y) * 0.8 + 0.5));
        col = alphaOver(col, float4(prismCaustic, caGlow * (isDark ? 0.28 : 0.30)));

        // Extruded physical thick glass side-wall skirt (5.5 DIP lower-right optical edge wall!)
        float sdSkirt = sdRoundedBox(p - float2(slabTh * 0.82, slabTh), slabRect, slabR);
        float skirtMask = smoothstep(0.8, -0.7, sdSkirt) * outMask;
        if (skirtMask > 0.001) {
            float3 wallCol = lerp(float3(0.26, 0.74, 0.98), float3(0.76, 0.62, 1.00),
                                  saturate(slabRel.x * 0.55 + slabRel.y * 0.55 - 0.15));
            col = alphaOver(col, float4(wallCol, (isDark ? 0.48 : 0.52) * skirtMask));
            float skirtRim = exp(-pow(abs(sdSkirt + 0.6) / 0.75, 2.0));
            col = alphaOver(col, float4(0.86, 0.97, 1.00, skirtRim * 0.62 * skirtMask));
        }
    }

    // 1B. Inside Crystal Slab: Continuous Analytical Dome Bevel Refraction + Silky Liquid-Glass Undulation!
    float slabMask = smoothstep(0.85, -0.75, sdSlab);
    if (slabMask > 0.001) {
        float dIn = max(0.0, -sdSlab);
        float bevelW = min(24.0, min(slabRect.z - slabRect.x, slabRect.w - slabRect.y) * 0.22);
        float2 nSlab = normRoundedBox(p, slabRect, slabR);
        float slope = bevelSlope(dIn, bevelW);

        // Long-wavelength silky hand-poured liquid glass undulation (refined organic shimmer, zero jagged wobble!)
        float3 gNoise1 = vnoiseGrad(p * 0.0085 + float2(time * 0.03, -time * 0.02));
        float3 gNoise2 = vnoiseGrad(p * 0.019 + float2(7.3 - time * 0.02, 2.9 + time * 0.015));
        float2 organicPerturb = gNoise1.yz * (1.25 + slope * 4.2) + gNoise2.yz * (0.45 + slope * 1.6);

        // Curved thick-edge lens bending + silky organic liquid-glass ripple
        slabRefract = -nSlab * (slope * 18.0) + organicPerturb;

        if (hasBg) {
            float disp = 0.65 + slope * 1.35; // Delicate optical prism fringe in curved thick bevel!
            float blur = lerp(2.05, 0.95, slope);
            float sat  = 1.12 + slope * 0.28;
            float3 refr = sampleChromaticBackdrop(p, slabRefract, disp, blur, sat);
            col = float4(lerp(col.rgb, refr, slabMask), max(col.a, slabMask));
        }

        // Ultra-clear optical crystal wash (~95% transparent!) + gentle diagonal studio gloss
        float2 rel = (p - slabRect.xy) / max(float2(1.0, 1.0), slabRect.zw - slabRect.xy);
        float3 washCol = isDark ? lerp(float3(0.11, 0.23, 0.39), float3(0.03, 0.07, 0.14), (rel.x + rel.y) * 0.5)
                                : lerp(float3(1.00, 1.00, 1.00), float3(0.86, 0.95, 1.00), (rel.x + rel.y) * 0.5);
        float washA = isDark ? 0.055 : 0.048;
        col = alphaOver(col, float4(washCol, washA * slabMask));

        float faceSheen = pow(saturate(1.0 - (rel.x * 0.75 + rel.y * 0.85)), 2.2) * (0.85 + 0.30 * gNoise1.x);
        col = alphaOver(col, float4(1.0, 1.0, 1.0, faceSheen * (isDark ? 0.08 : 0.13) * slabMask));

        // Ref 3 Broad luminous pillowed inner glass chamfer (15 DIP thick beveled edge!)
        float pillow = exp(-dIn / 9.2);
        float dirLit = dot(-nSlab, lightDir);
        float topLit = saturate(dirLit * 0.65 + 0.45);
        float botPipe = saturate(-dirLit * 0.75 + 0.22);
        float3 chCol = lerp(float3(1.0, 1.0, 1.0), float3(0.68, 0.94, 1.0), botPipe * 0.70);
        col = alphaOver(col, float4(chCol, pillow * (isDark ? 0.22 : 0.34) * (0.38 + 0.62 * max(topLit, botPipe * 0.85)) * slabMask));

        // Ref 1 delicate prismatic cyan/violet/rose edge dispersion band hugging high-curvature rim
        float prismBand = exp(-pow((dIn - 4.2) / 3.2, 2.0));
        float3 prismTint = lerp(float3(0.32, 0.95, 1.00),
                                lerp(float3(0.72, 0.56, 1.00), float3(1.00, 0.58, 0.86), saturate(rel.x * 0.9)),
                                saturate(rel.x * 0.5 + rel.y * 0.6));
        float cornerBoost = saturate(abs(dirLit) * 0.6 + 0.35);
        col = alphaOver(col, float4(prismTint, prismBand * cornerBoost * (isDark ? 0.22 : 0.20) * slabMask));

        // Machined inner chamfer facet highlight at dIn = 6.2 DIP
        float innerFacet = exp(-pow((dIn - 6.2) / 0.85, 2.0));
        col = alphaOver(col, float4(1.0, 1.0, 1.0, innerFacet * (0.18 + 0.55 * max(topLit, botPipe * 0.7))
                                    * (isDark ? 0.38 : 0.64) * slabMask));

        // Ref 2 & Ref 4 Dark TIR outer refraction band + razor-bright outer specular lip
        float tirBand = exp(-pow((dIn - 1.75) / 1.25, 2.0));
        col = alphaOver(col, float4(isDark ? float3(0.01, 0.03, 0.09) : float3(0.04, 0.16, 0.32),
                                    tirBand * (isDark ? 0.66 : 0.34) * slabMask));

        float outerRim = exp(-pow((dIn - 0.55) / 0.68, 2.0));
        float rimBoost = 0.28 + 0.72 * max(pow(saturate(dirLit), 1.2), pow(saturate(-dirLit), 1.5) * 0.86);
        float3 outerCol = lerp(float3(1.0, 1.0, 1.0), float3(0.76, 0.97, 1.0), saturate(-dirLit));
        col = alphaOver(col, float4(outerCol, outerRim * rimBoost * (isDark ? 0.88 : 0.98) * slabMask));
    }

    // =========================================================================
    // 2. HOME / SETTINGS REFRACTIVE NEUMORPHIC CARDS, PILLS, SWITCHES & WATERDROP BUTTONS
    // =========================================================================
    [unroll]
    for (int i = 0; i < 4; ++i) {
        applyThickGlassWidget(p, glassCards[i], glassCardMeta[i].x, 12.0,
                              glassCardMeta[i].y > 0.5, glassCardMeta[i].z > 0.5,
                              glassCardMeta[i].w > 0.5, isDark, hasBg, lightDir, time, col, slabRefract);
    }

    [unroll]
    for (int k = 0; k < 6; ++k) {
        applyThickGlassWidget(p, extraPills[k], extraPillMeta[k].x, 6.0,
                              extraPillMeta[k].y > 0.5, extraPillMeta[k].z > 0.5,
                              extraPillMeta[k].w > 0.5, isDark, hasBg, lightDir, time, col, slabRefract);
    }

    // Carved Neumorphic Toggle Switches (Ref 3 recessed crystal groove + glowing liquid track!)
    [unroll]
    for (int sw = 0; sw < 3; ++sw) {
        float4 swR = switches[sw];
        if (swR.z > swR.x + 2.0 && swR.w > swR.y + 2.0) {
            float rad = 0.5 * (swR.w - swR.y);
            bool isOn = switchMeta[sw].y > 0.5;
            bool hov  = switchMeta[sw].z > 0.5;
            applyThickGlassWidget(p, swR, rad, 5.0, hov, false, isOn, isDark, hasBg, lightDir, time, col, slabRefract);
            float sdSw = sdRoundedBox(p, swR, rad);
            float swMask = smoothstep(0.6, -0.6, sdSw);
            if (swMask > 0.001) {
                if (isOn) {
                    float tX = saturate((p.x - swR.x) / max(1.0, swR.z - swR.x));
                    float3 onCol = lerp(float3(0.14, 0.88, 0.96), float3(0.10, 0.50, 0.96), tX);
                    col = alphaOver(col, float4(onCol, 0.58 * swMask));
                }
                // Deeply debossed top-left inner recessed shadow + bottom-right bright catchlight lip
                float sdSh = sdRoundedBox(p - float2(1.4, 2.0), swR, rad);
                float inSh = smoothstep(-2.8, 0.6, sdSh) * swMask;
                col = alphaOver(col, float4(isDark ? float3(0.0, 0.02, 0.06) : float3(0.04, 0.14, 0.28),
                                            inSh * (isDark ? 0.52 : 0.30)));
                float sdHi = sdRoundedBox(p + float2(1.0, 1.3), swR, rad);
                float inHi = smoothstep(-1.8, 0.5, sdHi) * swMask;
                col = alphaOver(col, float4(1.0, 1.0, 1.0, inHi * (isDark ? 0.38 : 0.72)));
            }
        }
    }

    // =========================================================================
    // 3. 336-DIP CONVEX BLOWN-CRYSTAL SPHERE + LIVING PERTURBED LIQUID REFRACTION!
    // =========================================================================
    if (orbGeom.z > 8.0) {
        float2 oc = orbGeom.xy;
        float R = orbGeom.z;
        float rInner = orbGeom.w;
        float2 d = p - oc;
        float dist = length(d);
        float2 dir = (dist > 1e-4) ? (d / dist) : float2(0.0, -1.0);

        // 3A. Concentric Raised Pillowed Crystal Dial Housing Ring + Concave Cradle (Ref 3!)
        if (R >= 72.0) {
            float ringOutR = R + (R > 140.0 ? 17.5 : 11.5);
            float cradleR  = R + 3.2;
            float sdRingOut = dist - ringOutR;

            // Soft elevation shadow cast by the concentric raised housing ring
            if (sdRingOut > -1.0 && sdRingOut < 28.0) {
                float sdSh = length(d - float2(5.5, 9.5)) - (ringOutR + 2.0);
                float shA = exp(-max(0.0, sdSh) * 0.14) * smoothstep(-0.8, 1.0, sdRingOut) * (isDark ? 0.38 : 0.24);
                col = alphaOver(col, float4(isDark ? float3(0.004, 0.012, 0.035) : float3(0.03, 0.10, 0.22), shA));
            }

            // Torus glass ring refraction + pillowed frost bevel between cradleR and ringOutR
            float ringMask = smoothstep(0.85, -0.75, sdRingOut) * smoothstep(-0.75, 0.85, dist - cradleR);
            if (ringMask > 0.001) {
                float uRing = saturate((dist - cradleR) / max(1.0, ringOutR - cradleR)); // 0 inner -> 1 outer
                float torusSlope = sin(uRing * PI);
                float torusNormalSign = cos(uRing * PI); // +1 inner slope, -1 outer slope
                if (hasBg) {
                    float2 ringRef = dir * (torusNormalSign * 8.0) + vnoiseGrad(p * 0.016).yz * 1.4;
                    float3 rBg = sampleChromaticBackdrop(p, ringRef, 1.0, 1.2, 1.22);
                    col.rgb = lerp(col.rgb, rBg, ringMask);
                    col.a   = max(col.a, ringMask);
                }
                float dLit = dot(-dir, lightDir);
                float3 ringTint = lerp(float3(1.0, 1.0, 1.0), float3(0.70, 0.95, 1.0), saturate(-dLit));
                float ringFrost = (0.12 + 0.24 * torusSlope) * (0.45 + 0.55 * max(saturate(dLit), saturate(-dLit) * 0.8));
                col = alphaOver(col, float4(ringTint, ringFrost * (isDark ? 0.72 : 1.0) * ringMask));

                // Outer TIR contour + bright specular rim of concentric dial housing
                float oTir = exp(-pow((ringOutR - dist - 1.2) / 1.0, 2.0));
                col = alphaOver(col, float4(isDark ? float3(0.01, 0.04, 0.10) : float3(0.05, 0.18, 0.34),
                                            oTir * (isDark ? 0.58 : 0.28) * ringMask));
                float oRim = exp(-pow((ringOutR - dist - 0.3) / 0.65, 2.0));
                col = alphaOver(col, float4(1.0, 1.0, 1.0, oRim * (0.30 + 0.70 * max(saturate(dLit), saturate(-dLit) * 0.8))
                                            * (isDark ? 0.76 : 0.94) * ringMask));
            }

            // Deeply debossed concave circular cradle wall right around the crystal sphere!
            float cradleRim = exp(-pow((dist - cradleR) / 2.2, 2.0));
            if (cradleRim > 0.01) {
                float dLit = dot(-dir, lightDir);
                float3 crCol = (dLit > 0.0)
                    ? (isDark ? float3(0.005, 0.015, 0.04) : float3(0.03, 0.13, 0.28))
                    : float3(0.88, 0.98, 1.00);
                float crA = cradleRim * (dLit > 0.0 ? (isDark ? 0.66 : 0.38) : (isDark ? 0.58 : 0.84)) * abs(dLit);
                col = alphaOver(col, float4(crCol, crA));
            }
        }

        // 3B. Strong Offset Contact Shadow + Focused Aqua/Amber Caustic Light Pool cast below-right of sphere!
        if (dist > R - 1.5 && dist < R + 42.0) {
            float outOrb = smoothstep(R - 0.8, R + 1.0, dist);
            float shDist = length(d - float2(0.055 * R, 0.095 * R)) - (R + 1.5);
            float shA = exp(-max(0.0, shDist) * 0.115) * (isDark ? 0.46 : 0.30) * outOrb;
            col = alphaOver(col, float4(isDark ? float3(0.002, 0.008, 0.025) : float3(0.03, 0.10, 0.24), shA));

            // Focused colored caustic light transmitted THROUGH the liquid sphere onto cradle & slab!
            float2 caCenter = oc + float2(0.16 * R, R + 7.0);
            float2 caRel = (p - caCenter) / float2(0.56 * R, max(6.0, 0.13 * R));
            float caPool = exp(-dot(caRel, caRel) * 1.45) * outOrb * saturate(orbState.y * 1.4 + 0.25);
            float3 caCol = lerp(float3(0.24, 0.92, 1.00), float3(1.00, 0.68, 0.34), orbState.z);
            float3 caCore = lerp(caCol, float3(1.0, 1.0, 1.0), caPool * 0.55);
            col = alphaOver(col, float4(caCore, caPool * (isDark ? 0.42 : 0.46)));
        }

        // 3C. INSIDE THE 336-DIP CONVEX LIQUID-FILLED CRYSTAL SPHERE!
        float orbMask = smoothstep(R + 0.85, R - 0.75, dist);
        if (orbMask > 0.001) {
            float rho = saturate(dist / max(1.0, R));
            float nz = sqrt(max(0.04, 1.0 - rho * rho));
            float3 Nsph = float3(dir.x * rho, dir.y * rho, nz);

            // Silky hand-blown crystal glass wall micro-undulation (smooth long-wave curvature!)
            float3 orbNoise = vnoiseGrad(d * 0.011 + float2(time * 0.04, -time * 0.03));

            // Nonlinear spherical Snell's law refraction (silky continuous fisheye crystal lens — ZERO steps!)
            float rimBend = pow(rho, 2.55) * (R * 0.22) + rho * (R * 0.035);
            float2 glassRefract = -dir * rimBend + orbNoise.yz * (1.2 + rho * 2.4);

            // Exact animated dual-harmonic liquid surface wave matching sphericalCapHeightFraction(q)!
            float q = orbState.y;
            float y0 = orbState.x;
            float scaleR = rInner / 164.0;
            float poleDist = min(max(0.0, y0 - (oc.y - rInner)), max(0.0, (oc.y + rInner) - y0));
            float halfChord = max(1.0, sqrt(max(0.0, rInner * rInner - (y0 - oc.y) * (y0 - oc.y))));
            float uChord = clamp((p.x - oc.x) / halfChord, -1.0, 1.0);
            float env = max(0.0, 1.0 - uChord * uChord);
            bool still = (ctaState.w > 0.5) || (q >= 0.999) || (q <= 0.001);
            float amp = still ? 0.0 : min(4.2 * scaleR, poleDist * 0.16);
            float depthOval = (q >= 0.999 || q <= 0.001) ? 0.0 : min(7.5 * scaleR, poleDist * 0.22);
            float omegaT = time * (2.0 * PI / 6.0);

            float waveF = amp * sin(3.4 * uChord + omegaT) + 0.35 * amp * cos(6.2 * uChord - 1.3 * omegaT);
            float waveB = 0.65 * amp * sin(2.8 * uChord - omegaT * 0.9);
            float yFront = y0 + env * (0.45 * depthOval + waveF);
            float yBack  = y0 - env * (0.55 * depthOval - waveB);

            float innerMask = smoothstep(rInner + 0.9, rInner - 0.9, dist);
            float inFrontLiquid = (q >= 0.999) ? innerMask : ((q <= 0.001) ? 0.0 : smoothstep(yFront - 1.1, yFront + 1.1, p.y) * innerMask);
            float inSurfOval    = (q >= 0.999 || q <= 0.001) ? 0.0
                                : smoothstep(yBack - 1.0, yBack + 1.0, p.y) * smoothstep(yFront + 1.1, yFront - 1.1, p.y) * innerMask;

            // SILKY ORGANIC UNDERWATER FLUID WAVE PERTURBATION ("折射要加一些扰乱啊" — real liquid waves, ZERO gritty static!)
            float2 totalOrbRefract = glassRefract;
            float orbDispersion = 0.85 + pow(rho, 2.0) * 1.15;
            float orbBlur = lerp(0.85, 1.20, 1.0 - rho);
            float orbSat  = 1.15 + rho * 0.24;
            float causticRibbon = 0.0;

            if (inFrontLiquid > 0.001 || inSurfOval > 0.001) {
                // Smooth large-scale swirling liquid waves + gentle harmonic surface ripples
                float2 wp1 = d * 0.015 + float2(time * 0.36, -time * 0.24);
                float2 wp2 = d * 0.028 + float2(-time * 0.28, time * 0.42);
                float3 fw1 = smoothFluidGrad(wp1);
                float3 fw2 = vnoiseGrad(wp2);

                // Smooth organic sinusoidal underwater swell + fluid gradient perturbation
                float2 swell = float2(
                    sin(d.y * 0.048 + time * 1.6 + fw1.x * 2.4) * 3.4,
                    cos(d.x * 0.042 - time * 1.2 + fw2.x * 2.2) * 2.6
                );
                float2 fluidGrad = fw1.yz * 4.8 + fw2.yz * 2.4 + swell;

                // Extra fluid ripple shimmer right below the undulating meniscus!
                float surfProx = exp(-max(0.0, p.y - yFront) / max(10.0, 32.0 * scaleR));
                float2 waterPerturb = fluidGrad * (1.0 + 0.65 * surfProx) * scaleR;

                // Snell's law aquatic refraction break (water n=1.333 cleanly offsets + warps background lines!)
                float2 snellWater = float2(7.0 * scaleR, 2.5 * scaleR) - dir * (rho * R * 0.055);
                float wWeight = max(inFrontLiquid, inSurfOval * 0.55);
                totalOrbRefract += (snellWater + waterPerturb) * wWeight;
                orbDispersion   += (0.45 + 0.35 * surfProx) * wWeight;
                orbBlur         = lerp(orbBlur, 1.35, wWeight);
                orbSat          = lerp(orbSat, 1.34, wWeight);

                // Smooth silky shimmering underwater caustic light ribbons dancing inside the crystal liquid!
                float ridge1 = 1.0 - abs(fw1.x - 0.5) * 3.2;
                float ridge2 = 1.0 - abs(fw2.x - 0.5) * 3.4;
                float bowlFocus = smoothstep(0.10, 0.90, (p.y - oc.y) / max(1.0, rInner));
                causticRibbon = (pow(saturate(ridge1), 3.0) * 0.62 + pow(saturate(ridge2), 2.8) * 0.42)
                              * (0.40 + 0.80 * bowlFocus) * inFrontLiquid;
            }

            if (hasBg) {
                float3 orbBg = sampleChromaticBackdrop(p, totalOrbRefract, orbDispersion, orbBlur, orbSat);
                col.rgb = lerp(col.rgb, orbBg, orbMask);
                col.a   = max(col.a, orbMask);
            }

            // Ultra-clear crystal cavity hint
            float3 cavCol = isDark ? float3(0.06, 0.14, 0.26) : float3(1.0, 1.0, 1.0);
            col = alphaOver(col, float4(cavCol, 0.025 * orbMask));

            // Translucent 3D back-to-front liquid surface oval (sunlit water plane)
            if (inSurfOval > 0.001) {
                float3 surfCol = lerp(float3(0.64, 1.00, 1.00), float3(1.00, 0.82, 0.48), orbState.z);
                col = alphaOver(col, float4(surfCol, (isDark ? 0.24 : 0.30) * inSurfOval));
            }

            // Translucent jewel-crystal liquid body + dancing underwater caustics + bottom bowl refraction glow!
            if (inFrontLiquid > 0.001) {
                float vy = saturate((p.y - (oc.y - rInner)) / max(1.0, 2.0 * rInner));
                float3 aqCol = lerp(float3(0.32, 0.98, 0.95), lerp(float3(0.10, 0.68, 0.98), float3(0.07, 0.34, 0.88), vy), vy);
                float3 urCol = lerp(float3(1.00, 0.72, 0.22), float3(0.92, 0.18, 0.34), vy);
                float3 liqCol = lerp(aqCol, urCol, orbState.z);
                float liqAlpha = lerp(0.24, 0.44, vy) * inFrontLiquid;
                col = alphaOver(col, float4(liqCol, liqAlpha));

                // Shimmering underwater caustic light filaments!
                float3 causCol = lerp(float3(0.64, 1.00, 1.00), float3(1.00, 0.92, 0.64), orbState.z);
                col = alphaOver(col, float4(causCol, causticRibbon * (isDark ? 0.30 : 0.28)));

                // Luminous internal bottom caustic bounce pool inside lower glass curve!
                float2 bcRel = (d - float2(0.08 * rInner, 0.84 * rInner)) / float2(0.58 * rInner, 0.28 * rInner);
                float bcGlow = exp(-dot(bcRel, bcRel) * 1.6) * inFrontLiquid;
                col = alphaOver(col, float4(causCol, bcGlow * (isDark ? 0.32 : 0.34)));
            }

            // Crisp tapered meniscus surface-tension specular highlight right along front wave!
            if (q > 0.002 && q < 0.998 && innerMask > 0.01) {
                float menDist = abs(p.y - yFront);
                float menLine = exp(-pow(menDist / 1.15, 2.0)) * smoothstep(1.0, 0.82, abs(uChord)) * innerMask;
                float3 menCol = lerp(float3(1.0, 1.0, 1.0), float3(1.0, 0.95, 0.82), orbState.z);
                col = alphaOver(col, float4(menCol, menLine * 0.94));
            }

            // --- Ref 2 & Ref 3 Thick Blown-Glass Perimeter Wall Cross-Section & Studio Speculars ---
            float fresnel = pow(1.0 - nz, 3.2);
            float3 frCol = isDark ? float3(0.84, 0.99, 1.00) : float3(1.00, 1.00, 1.00);
            col = alphaOver(col, float4(frCol, fresnel * (isDark ? 0.44 : 0.64) * orbMask));

            // Double-wall thick blown glass inner facet ring at R - 7.5 DIP!
            float dLit = dot(-dir, lightDir);
            float innerWall = exp(-pow((R - dist - 7.5) / 2.2, 2.0));
            float topWallW = pow(saturate(dLit), 1.4);
            float botWallW = pow(saturate(-dLit), 1.3);
            float3 pipeCol = lerp(float3(0.46, 0.96, 1.00), float3(1.00, 0.82, 0.46), orbState.z);
            col = alphaOver(col, float4(1.0, 1.0, 1.0, innerWall * topWallW * (isDark ? 0.56 : 0.82) * orbMask));
            col = alphaOver(col, float4(pipeCol, innerWall * botWallW * (isDark ? 0.72 : 0.78) * orbMask));

            // Prismatic chromatic dispersion shimmer inside curved grazing glass wall (Ref 1!)
            float grazBand = exp(-pow((R - dist - 3.6) / 2.4, 2.0));
            float3 grazPrism = lerp(float3(0.32, 0.96, 1.00), float3(0.82, 0.56, 1.00), saturate(dir.x * 0.5 + 0.5));
            col = alphaOver(col, float4(grazPrism, grazBand * max(topWallW, botWallW) * 0.34 * orbMask));

            // Bold curved studio softbox specular reflection + crystal sparkle on upper-left glass dome (Ref 2!)
            float2 hCenter = float2(-0.34 * R, -0.49 * R);
            float2 hd = d - hCenter;
            float cs = cos(0.58), sn = sin(0.58);
            float2 hRot = float2(hd.x * cs - hd.y * sn, hd.x * sn + hd.y * cs) / float2(0.27 * R, 0.105 * R);
            float softbox = exp(-dot(hRot, hRot) * 1.85);
            col = alphaOver(col, float4(1.0, 1.0, 1.0, softbox * (isDark ? 0.52 : 0.78) * orbMask));

            // Crisp curved tubular specular highlight along top-left rim + pinpoint glint
            float tubeArc = exp(-pow((R - dist - 4.0) / 1.45, 2.0)) * pow(saturate(dLit - 0.25) / 0.75, 1.6);
            col = alphaOver(col, float4(1.0, 1.0, 1.0, tubeArc * 0.92 * orbMask));
            float2 glintPos = float2(-0.50 * R, -0.57 * R);
            float glint = exp(-dot((d - glintPos) / max(2.2, 0.026 * R), (d - glintPos) / max(1.6, 0.018 * R)));
            col = alphaOver(col, float4(1.0, 1.0, 1.0, glint * (isDark ? 0.85 : 0.96) * orbMask));

            // Ref 2 Crisp Dark TIR Outer Refraction Contour + Intense Bright Specular Outer Rim!
            float tirOrb = exp(-pow((R - dist - 1.45) / 1.15, 2.0));
            col = alphaOver(col, float4(isDark ? float3(0.006, 0.025, 0.07) : float3(0.04, 0.15, 0.30),
                                        tirOrb * (isDark ? 0.78 : 0.46) * orbMask));

            float rimOrb = exp(-pow((R - dist - 0.35) / 0.65, 2.0));
            float rimStr = 0.26 + 0.74 * max(topWallW, botWallW * 0.90);
            float3 rimOrbCol = lerp(float3(1.0, 1.0, 1.0), float3(0.84, 0.98, 1.0), botWallW);
            col = alphaOver(col, float4(rimOrbCol, rimOrb * rimStr * (isDark ? 0.90 : 0.98) * orbMask));
        }
    }

    // =========================================================================
    // 4. DEEPLY RECESSED NEUMORPHIC HOLD-TO-UNLOCK GROOVE (Ref 3 slider groove!)
    // =========================================================================
    if (holdRect.z > holdRect.x + 2.0 && holdRect.w > holdRect.y + 2.0) {
        float hr = 0.5 * (holdRect.w - holdRect.y);
        float sdH = sdRoundedBox(p, holdRect, hr);
        float hMask = smoothstep(0.7, -0.7, sdH);
        if (hMask > 0.001) {
            col = alphaOver(col, float4(isDark ? float3(0.01, 0.04, 0.10) : float3(0.04, 0.15, 0.30),
                                        (isDark ? 0.44 : 0.16) * hMask));
            float sdSh = sdRoundedBox(p - float2(0.8, 1.4), holdRect, hr);
            col = alphaOver(col, float4(isDark ? float3(0.0, 0.01, 0.04) : float3(0.03, 0.12, 0.24),
                                        smoothstep(-2.4, 0.6, sdSh) * (isDark ? 0.62 : 0.36) * hMask));
            float sdHi = sdRoundedBox(p + float2(0.5, 0.9), holdRect, hr);
            col = alphaOver(col, float4(1.0, 1.0, 1.0, smoothstep(-1.6, 0.5, sdHi) * (isDark ? 0.42 : 0.78) * hMask));

            float hFrac = saturate(orbState.w);
            if (hFrac > 0.001) {
                float fillRight = lerp(holdRect.x + holdRect.w - holdRect.y, holdRect.z - 1.0, hFrac);
                float4 fRect = float4(holdRect.x + 1.0, holdRect.y + 1.0, min(holdRect.z - 1.0, fillRight), holdRect.w - 1.0);
                float sdF = sdRoundedBox(p, fRect, max(1.0, hr - 1.0));
                float fMask = smoothstep(0.6, -0.6, sdF) * hMask;
                float tX = saturate((p.x - fRect.x) / max(1.0, fRect.z - fRect.x));
                float3 barCol = lerp(float3(0.08, 0.84, 0.64), float3(0.36, 0.98, 0.96), tX);
                col = alphaOver(col, float4(barCol, 0.94 * fMask));
            }
        }
    }

    // =========================================================================
    // 5. TRANSLUCENT JELLY-CRYSTAL PRIMARY CTA CAPSULE (Ref 1 glowing colored glass!)
    // =========================================================================
    if (ctaRect.z > ctaRect.x + 2.0 && ctaRect.w > ctaRect.y + 2.0) {
        bool enabled = ctaState.x > 0.5;
        bool hovered = ctaState.y > 0.5;
        bool pressed = ctaState.z > 0.5;
        float travel = (enabled && pressed) ? 1.3 : 0.0;
        float4 cr = ctaRect + float4(0.0, travel, 0.0, travel);
        float pillR = 0.5 * (cr.w - cr.y);
        float sdC = sdRoundedBox(p, cr, pillR);

        // Ref 1 vibrant colored turquoise-sapphire caustic light shadow OUTSIDE bottom-right!
        if (enabled && sdC > -1.0 && sdC < 30.0) {
            float outC = smoothstep(-0.7, 1.0, sdC);
            float sdSh = sdRoundedBox(p - float2(3.5, 7.5), cr, pillR + 2.0);
            float shA = exp(-max(0.0, sdSh) * 0.16) * (pressed ? 0.16 : 0.34) * outC;
            col = alphaOver(col, float4(0.01, 0.05, 0.14, shA));

            if (!pressed) {
                float sdCa = sdRoundedBox(p - float2(5.5, 9.5), cr, pillR + 4.0);
                float caA = exp(-max(0.0, sdCa) * 0.125) * (hovered ? 0.44 : 0.36) * outC;
                float tX = saturate((p.x - cr.x) / max(1.0, cr.z - cr.x));
                float3 caCol = lerp(float3(0.16, 0.92, 1.00), float3(0.22, 0.54, 1.00), tX);
                col = alphaOver(col, float4(caCol, caA));
            }
        }

        float cMask = smoothstep(0.85, -0.75, sdC);
        if (cMask > 0.001) {
            float dIn = max(0.0, -sdC);
            float2 nC = normRoundedBox(p, cr, pillR);
            float slope = bevelSlope(dIn, 12.0);
            float3 cNoise = vnoiseGrad(p * 0.016);
            if (hasBg) {
                float2 cOff = -nC * (slope * 11.0) + cNoise.yz * (1.0 + slope * 1.8);
                float3 bgC = sampleChromaticBackdrop(p, cOff, 0.85 + slope * 0.95, 1.35, 1.28);
                col.rgb = lerp(col.rgb, bgC, cMask);
                col.a   = max(col.a, cMask);
            }
            if (enabled) {
                float2 rel = (p - cr.xy) / max(float2(1.0, 1.0), cr.zw - cr.xy);
                float3 jellyCol = lerp(float3(0.10, 0.68, 0.98), float3(0.09, 0.36, 0.88), rel.x * 0.55 + rel.y * 0.55);
                float jellyA = (hovered ? 0.74 : 0.68) + slope * 0.12;
                col = alphaOver(col, float4(jellyCol, jellyA * cMask));

                // Capsule-shaped optical deep-sapphire contrast cushion covering 100% of the 2D label glyph footprint
                // (preserves glowing translucent edges, upper gloss & lower turquoise caustic while guaranteeing >= 7.5:1
                // white text contrast at both 680x588 and compact 520x430 across normal, hover, and press!)
                float insetX = min(5.5, (cr.z - cr.x) * 0.055);
                float insetY = min(4.0, (cr.w - cr.y) * 0.095);
                float4 coreR = float4(cr.x + insetX, cr.y + insetY, cr.z - insetX, cr.w - insetY);
                float coreRad = 0.5 * max(1.0, coreR.w - coreR.y);
                float coreW = smoothstep(2.2, -2.6, sdRoundedBox(p, coreR, coreRad));
                float3 coreCol = lerp(float3(0.030, 0.195, 0.505), float3(0.018, 0.125, 0.380), rel.y);
                col = alphaOver(col, float4(coreCol, coreW * (hovered ? 0.92 : 0.94) * cMask));

                // Ref 1 Bold upper curved jelly-glass highlight + glowing lower turquoise internal caustic bounce!
                float4 glRect = float4(cr.x + 6.0, cr.y + 2.0, cr.z - 6.0, cr.y + (cr.w - cr.y) * 0.23);
                float glMask = smoothstep(1.4, -1.4, sdRoundedBox(p, glRect, 0.5 * (glRect.w - glRect.y)));
                float glFade = saturate(1.0 - (p.y - glRect.y) / max(1.0, glRect.w - glRect.y));
                col = alphaOver(col, float4(1.0, 1.0, 1.0, glMask * pow(glFade, 1.35) * (hovered ? 0.48 : 0.40) * cMask));

                float2 botRel = (p - float2(0.5 * (cr.x + cr.z) + 10.0, cr.w + 1.5)) / float2(0.46 * (cr.z - cr.x), 0.22 * (cr.w - cr.y));
                float botCaustic = exp(-dot(botRel, botRel) * 2.1);
                col = alphaOver(col, float4(0.46, 0.99, 1.00, botCaustic * (hovered ? 0.52 : 0.42) * cMask));

                // Ref 3 pillowed luminous rim + Ref 2 dark TIR contour + razor bright outer specular!
                float pil = exp(-dIn / 5.5);
                col = alphaOver(col, float4(0.68, 0.98, 1.00, pil * 0.28 * cMask));
                float tir = exp(-pow((dIn - 1.4) / 1.0, 2.0));
                col = alphaOver(col, float4(0.02, 0.12, 0.34, tir * 0.48 * cMask));
                float oRim = exp(-pow((dIn - 0.5) / 0.6, 2.0));
                float dLit = dot(-nC, lightDir);
                col = alphaOver(col, float4(lerp(float3(1.0, 1.0, 1.0), float3(0.58, 0.99, 1.0), saturate(-dLit)),
                                            oRim * (0.42 + 0.58 * max(saturate(dLit), saturate(-dLit) * 0.9)) * cMask));
            } else {
                col = alphaOver(col, float4(isDark ? float3(0.10, 0.18, 0.30) : float3(0.90, 0.95, 1.0), 0.24 * cMask));
            }
        }
    }

    // =========================================================================
    // 6. CONVEX CRYSTAL WATERDROP ROUND BUTTONS (Settings, Back, Close — Refs 1 & 2!)
    // =========================================================================
    [unroll]
    for (int b = 0; b < 3; ++b) {
        float rb = roundBtns[b].z;
        if (rb > 2.0) {
            int bits = (int)(roundBtns[b].w + 0.5);
            bool hov = (bits & 1) != 0;
            bool prs = (bits & 2) != 0;
            float2 bc = roundBtns[b].xy + float2(0.0, prs ? 1.0 : 0.0);
            float2 bd = p - bc;
            float bDist = length(bd);
            float2 bDir = (bDist > 1e-4) ? (bd / bDist) : float2(0.0, -1.0);

            // Offset soft shadow + focused bright caustic dot inside the shadow (Ref 1!)
            if (bDist > rb - 1.0 && bDist < rb + 18.0) {
                float outB = smoothstep(rb - 0.6, rb + 0.9, bDist);
                float shD = length(bd - float2(prs ? 1.5 : 3.6, prs ? 2.0 : 5.4)) - (rb + 0.6);
                col = alphaOver(col, float4(isDark ? float3(0.004, 0.014, 0.04) : float3(0.03, 0.10, 0.22),
                                            exp(-max(0.0, shD) * 0.24) * (prs ? 0.20 : 0.42) * outB));
                if (!prs) {
                    float caD = length(bd - float2(rb * 0.48, rb * 0.68)) / (rb * 0.52);
                    col = alphaOver(col, float4(0.84, 0.99, 1.0, exp(-caD * caD * 2.2) * (isDark ? 0.38 : 0.62) * outB));
                }
            }

            float bMask = smoothstep(rb + 0.75, rb - 0.75, bDist);
            if (bMask > 0.001) {
                float rho = saturate(bDist / rb);
                float nz = sqrt(max(0.06, 1.0 - rho * rho));
                if (hasBg) {
                    float2 bRef = -bDir * (pow(rho, 1.9) * rb * 0.36 + rho * rb * 0.08);
                    float3 bgB = sampleChromaticBackdrop(p, bRef, 0.95 + rho * 0.85, 0.85, 1.24);
                    col.rgb = lerp(col.rgb, bgB, bMask);
                    col.a   = max(col.a, bMask);
                }
                float3 bTint = isDark ? float3(0.10, 0.22, 0.38) : float3(0.96, 0.99, 1.0);
                col = alphaOver(col, float4(bTint, (hov ? 0.24 : 0.12) * bMask));

                // Fresnel pillow + bold studio specular crescent + Ref 2 dark TIR rim!
                float fr = pow(1.0 - nz, 2.6);
                col = alphaOver(col, float4(1.0, 1.0, 1.0, fr * (isDark ? 0.48 : 0.72) * bMask));
                float2 gl = (bd - float2(-0.30 * rb, -0.36 * rb)) / float2(0.34 * rb, 0.18 * rb);
                col = alphaOver(col, float4(1.0, 1.0, 1.0, exp(-dot(gl, gl) * 2.2) * (isDark ? 0.55 : 0.84) * bMask));
                float tir = exp(-pow((rb - bDist - 1.0) / 0.85, 2.0));
                col = alphaOver(col, float4(isDark ? float3(0.01, 0.04, 0.10) : float3(0.04, 0.16, 0.32),
                                            tir * (isDark ? 0.74 : 0.40) * bMask));
                float rim = exp(-pow((rb - bDist - 0.25) / 0.55, 2.0));
                float dLit = dot(-bDir, lightDir);
                col = alphaOver(col, float4(1.0, 1.0, 1.0, rim * (0.34 + 0.66 * max(saturate(dLit), saturate(-dLit) * 0.85)) * bMask));
            }
        }
    }

    // Output DXGI_ALPHA_MODE_PREMULTIPLIED!
    return float4(saturate(col.rgb) * saturate(col.a), saturate(col.a));
}
)HLSL";

} // namespace clean
