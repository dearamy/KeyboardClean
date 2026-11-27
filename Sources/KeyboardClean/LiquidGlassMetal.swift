import AppKit
import CoreGraphics
import CoreMedia
import CoreVideo
import Metal
import MetalKit
import QuartzCore
import ScreenCaptureKit
import SwiftUI
import simd

/// 16-byte aligned uniform block shared identically between Swift and the MSL Liquid Glass optical shader.
struct LiquidGlassUniforms {
    var windowMetrics: SIMD4<Float> = .zero       // (winW, winH, backingScale, timeSec)
    var backdropUV: SIMD4<Float> = SIMD4(0, 0, 1, 1) // (originX_norm, originY_norm, scaleX_norm, scaleY_norm)
    var slabRect: SIMD4<Float> = .zero            // (l, t, r, b)
    var slabParams: SIMD4<Float> = .zero          // (radius, thickness, isDark, hasBackdropTex)
    var orbGeom: SIMD4<Float> = .zero             // (cx, cy, outerR, innerR)
    var orbState: SIMD4<Float> = .zero            // (waterY, remainingQ, urgencyMix, holdFrac)
    var holdRect: SIMD4<Float> = .zero            // (l, t, r, b)
    var ctaRect: SIMD4<Float> = .zero             // (l, t, r, b)
    var ctaState: SIMD4<Float> = .zero            // (enabled, hovered, pressed, reducedMotion)
    var glassCards: (SIMD4<Float>, SIMD4<Float>, SIMD4<Float>, SIMD4<Float>) = (.zero, .zero, .zero, .zero)
    var glassCardMeta: (SIMD4<Float>, SIMD4<Float>, SIMD4<Float>, SIMD4<Float>) = (.zero, .zero, .zero, .zero)
    var roundBtns: (SIMD4<Float>, SIMD4<Float>, SIMD4<Float>) = (.zero, .zero, .zero)
    var extraPills: (SIMD4<Float>, SIMD4<Float>, SIMD4<Float>, SIMD4<Float>, SIMD4<Float>, SIMD4<Float>) = (.zero, .zero, .zero, .zero, .zero, .zero)
    var extraPillMeta: (SIMD4<Float>, SIMD4<Float>, SIMD4<Float>, SIMD4<Float>, SIMD4<Float>, SIMD4<Float>) = (.zero, .zero, .zero, .zero, .zero, .zero)
    var switches: (SIMD4<Float>, SIMD4<Float>, SIMD4<Float>) = (.zero, .zero, .zero)
    var switchMeta: (SIMD4<Float>, SIMD4<Float>, SIMD4<Float>) = (.zero, .zero, .zero)

    static func rectVec(_ r: CGRect) -> SIMD4<Float> {
        guard r.width > 0.5 && r.height > 0.5 else { return .zero }
        return SIMD4(Float(r.minX), Float(r.minY), Float(r.maxX), Float(r.maxY))
    }
}

/// Complete MSL 2.4 port of the Windows v6 HLSL 5.0 Per-Pixel Liquid Glass Optical Shader:
/// continuous curved SDF bevel refraction, silky C2 fluid-glass & animated underwater wave perturbation,
/// clamped physical crown-glass Abbe RGB chromatic dispersion (0..3.2 pt), concentric pillowed dial housing,
/// 336pt liquid-filled crystal sphere with dancing caustics, carved grooves, jelly-crystal CTA & waterdrop buttons.
private let kLiquidGlassMetalShaderSource = #"""
#include <metal_stdlib>
using namespace metal;

struct LiquidGlassUniforms {
    float4 windowMetrics;
    float4 backdropUV;
    float4 slabRect;
    float4 slabParams;
    float4 orbGeom;
    float4 orbState;
    float4 holdRect;
    float4 ctaRect;
    float4 ctaState;
    float4 glassCards[4];
    float4 glassCardMeta[4];
    float4 roundBtns[3];
    float4 extraPills[6];
    float4 extraPillMeta[6];
    float4 switches[3];
    float4 switchMeta[3];
};

struct VSOut {
    float4 pos [[position]];
    float2 uv;
};

constant float PI = 3.14159265359;

vertex VSOut liquidGlassVS(uint vid [[vertex_id]]) {
    VSOut o;
    float2 uv = float2(float((vid << 1) & 2), float(vid & 2));
    o.uv = uv;
    o.pos = float4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
    return o;
}

static inline float sq(float x) {
    return x * x;
}

static inline float smStep(float e0, float e1, float x) {
    float t = saturate((x - e0) / (e1 - e0));
    return t * t * (3.0 - 2.0 * t);
}

static inline float hash21(float2 p) {
    p = fract(p * float2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

static inline float3 vnoiseGrad(float2 x) {
    float2 i = floor(x);
    float2 f = fract(x);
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

static inline float3 smoothFluidGrad(float2 p) {
    float3 n1 = vnoiseGrad(p);
    float2x2 rot = float2x2(float2(0.80, 0.60), float2(-0.60, 0.80));
    float2 p2 = rot * (p * 1.72 + float2(11.3, 5.7));
    float3 n2 = vnoiseGrad(p2);
    float2 g2 = (transpose(rot) * n2.yz) * 1.72;
    float val = n1.x * 0.74 + n2.x * 0.26;
    float2 g  = n1.yz * 0.74 + g2 * 0.26;
    return float3(val, g.x, g.y);
}

static inline float sdRoundedBox(float2 p, float4 rect, float r) {
    float2 c = 0.5 * (rect.xy + rect.zw);
    float2 b = max(float2(0.5, 0.5), 0.5 * (rect.zw - rect.xy));
    float rr = min(r, min(b.x, b.y));
    float2 q = abs(p - c) - (b - rr);
    return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - rr;
}

static inline float2 normRoundedBox(float2 p, float4 rect, float r) {
    const float eps = 0.65;
    float gx = sdRoundedBox(p + float2(eps, 0.0), rect, r) - sdRoundedBox(p - float2(eps, 0.0), rect, r);
    float gy = sdRoundedBox(p + float2(0.0, eps), rect, r) - sdRoundedBox(p - float2(0.0, eps), rect, r);
    float len = length(float2(gx, gy));
    return (len > 1e-4) ? float2(gx, gy) / len : float2(0.0, -1.0);
}

static inline float3 adjustSaturation(float3 col, float sat) {
    float luma = dot(col, float3(0.2126, 0.7152, 0.0722));
    return saturate(mix(float3(luma), col, sat));
}

static inline float sampleSoftChannel(texture2d<float> bg, sampler s, float2 uv, float2 bUv, int ch) {
    float c = bg.sample(s, uv, level(0.0))[ch] * 0.26;
    float s1 = (bg.sample(s, saturate(uv + float2( bUv.x, 0.0)), level(0.0))[ch]
              + bg.sample(s, saturate(uv + float2(-bUv.x, 0.0)), level(0.0))[ch]
              + bg.sample(s, saturate(uv + float2(0.0,  bUv.y)), level(0.0))[ch]
              + bg.sample(s, saturate(uv + float2(0.0, -bUv.y)), level(0.0))[ch]) * 0.115;
    float2 dUv = bUv * 0.72;
    float s2 = (bg.sample(s, saturate(uv + float2( dUv.x,  dUv.y)), level(0.0))[ch]
              + bg.sample(s, saturate(uv + float2(-dUv.x,  dUv.y)), level(0.0))[ch]
              + bg.sample(s, saturate(uv + float2( dUv.x, -dUv.y)), level(0.0))[ch]
              + bg.sample(s, saturate(uv + float2(-dUv.x, -dUv.y)), level(0.0))[ch]) * 0.070;
    return c + s1 + s2;
}

static inline float3 sampleChromaticBackdrop(
    texture2d<float> bg, sampler s, constant LiquidGlassUniforms& u,
    float2 pDip, float2 refractOffsetDip, float dispersion, float blurDip, float sat)
{
    float2 winSize = max(u.windowMetrics.xy, float2(1.0, 1.0));
    float2 baseUv = u.backdropUV.xy + (pDip / winSize) * u.backdropUV.zw;
    float2 bUv    = (blurDip / winSize) * u.backdropUV.zw;

    float offLen = length(refractOffsetDip);
    float2 dispDir = (offLen > 0.05) ? (refractOffsetDip / offLen) : float2(1.0, 0.0);
    float dispPx = clamp(offLen * 0.072 * dispersion, 0.0, 3.2);

    float2 uvR = saturate(baseUv + ((refractOffsetDip - dispDir * dispPx) / winSize) * u.backdropUV.zw);
    float2 uvG = saturate(baseUv + (refractOffsetDip / winSize) * u.backdropUV.zw);
    float2 uvB = saturate(baseUv + ((refractOffsetDip + dispDir * dispPx) / winSize) * u.backdropUV.zw);

    float r = sampleSoftChannel(bg, s, uvR, bUv, 0);
    float g = sampleSoftChannel(bg, s, uvG, bUv, 1);
    float b = sampleSoftChannel(bg, s, uvB, bUv, 2);
    return adjustSaturation(float3(r, g, b), sat);
}

static inline float4 alphaOver(float4 dst, float4 src) {
    float outA = src.a + dst.a * (1.0 - src.a);
    float3 outRgb = (outA > 1e-5)
        ? (src.rgb * src.a + dst.rgb * dst.a * (1.0 - src.a)) / outA
        : float3(0.0, 0.0, 0.0);
    return float4(outRgb, outA);
}

static inline float bevelSlope(float dInside, float W) {
    float x = saturate(1.0 - dInside / max(1.0, W));
    return x * x * (3.0 - 2.0 * x);
}

static inline void applyThickGlassWidget(
    texture2d<float> bg, sampler s, constant LiquidGlassUniforms& u,
    float2 p, float4 rect, float radius, float bevelW,
    bool hovered, bool pressed, bool accent, bool isDark, bool hasBg,
    float2 lightDir, thread float4& col, float2 totalRefract)
{
    if (rect.z <= rect.x + 1.0 || rect.w <= rect.y + 1.0) return;
    float travel = pressed ? 1.2 : 0.0;
    float4 rr = rect + float4(0.0, travel, 0.0, travel);
    float sd = sdRoundedBox(p, rr, radius);

    if (sd > -1.0 && sd < 24.0) {
        float sdSh = sdRoundedBox(p - float2(pressed ? 2.0 : 5.5, pressed ? 3.0 : 9.0), rr, radius + 2.0);
        float shMask = exp(-max(0.0, sdSh) * 0.16) * smStep(-0.8, 1.2, sd);
        float shAlpha = shMask * (pressed ? 0.14 : (isDark ? 0.36 : 0.22));
        col = alphaOver(col, float4(isDark ? float3(0.005, 0.015, 0.04) : float3(0.03, 0.10, 0.22), shAlpha));

        if (accent && !pressed) {
            float sdCa = sdRoundedBox(p - float2(7.0, 10.5), rr, radius + 4.0);
            float caMask = exp(-max(0.0, sdCa) * 0.13) * smStep(-0.5, 1.5, sd);
            col = alphaOver(col, float4(float3(0.24, 0.88, 1.00), caMask * (isDark ? 0.17 : 0.19)));
        }
    }

    float mask = smStep(0.85, -0.75, sd);
    if (mask > 0.001) {
        float dIn = max(0.0, -sd);
        float2 n2 = normRoundedBox(p, rr, radius);
        float slope = bevelSlope(dIn, bevelW);
        float3 micro = vnoiseGrad(p * 0.014 + float2(3.1, 1.7));
        float2 widgetOff = -n2 * (slope * (bevelW * 0.72)) + micro.yz * (0.75 + slope * 1.8);

        if (hasBg) {
            float3 refr = sampleChromaticBackdrop(bg, s, u, p, totalRefract * 0.35 + widgetOff,
                                                  0.75 + slope * 1.15,
                                                  mix(1.9, 0.9, slope),
                                                  1.14 + slope * 0.24);
            col.rgb = mix(col.rgb, refr, mask);
            col.a   = max(col.a, mask);
        }

        float2 rel = (p - rr.xy) / max(float2(1.0, 1.0), rr.zw - rr.xy);
        float gloss = saturate(1.0 - (rel.x * 0.65 + rel.y * 0.95));
        float3 tint = isDark ? (accent ? float3(0.09, 0.22, 0.40) : float3(0.07, 0.15, 0.28))
                             : (accent ? float3(0.92, 0.98, 1.00) : float3(0.96, 0.99, 1.00));
        float tintA = (hovered ? 0.15 : (accent ? 0.10 : 0.085)) + gloss * (isDark ? 0.07 : 0.13);
        col = alphaOver(col, float4(tint, tintA * mask));

        float pillow = exp(-dIn / max(2.2, bevelW * 0.58));
        float dirLit = dot(-n2, lightDir);
        float topLit = saturate(dirLit * 0.65 + 0.45);
        float botPipe = saturate(-dirLit * 0.70 + 0.20);
        float3 pillowCol = mix(float3(1.0, 1.0, 1.0), accent ? float3(0.48, 0.96, 1.0) : float3(0.84, 0.96, 1.0), botPipe * 0.65);
        float pillowA = pillow * (isDark ? 0.22 : 0.36) * (0.42 + 0.58 * max(topLit, botPipe * 0.85));
        col = alphaOver(col, float4(pillowCol, pillowA * mask));

        float tirBand = exp(-sq((dIn - 1.55) / 1.15));
        col = alphaOver(col, float4(isDark ? float3(0.01, 0.04, 0.10) : float3(0.05, 0.18, 0.34),
                                    tirBand * (isDark ? 0.58 : 0.28) * mask));

        float outerRim = exp(-sq((dIn - 0.55) / 0.62));
        float rimStrength = 0.26 + 0.74 * max(pow(saturate(dirLit), 1.3), pow(saturate(-dirLit), 1.6) * 0.82);
        float3 rimCol = mix(float3(1.0, 1.0, 1.0), accent ? float3(0.54, 0.96, 1.0) : float3(0.88, 0.98, 1.0),
                            saturate(-dirLit));
        col = alphaOver(col, float4(rimCol, outerRim * rimStrength * (isDark ? 0.86 : 0.96) * mask));
    }
}

fragment float4 liquidGlassFS(
    VSOut in [[stage_in]],
    constant LiquidGlassUniforms& u [[buffer(0)]],
    texture2d<float> gBackdrop [[texture(0)]])
{
    constexpr sampler gLinearClamp(coord::normalized, address::clamp_to_edge, filter::linear);

    float2 winSize = u.windowMetrics.xy;
    float2 p = in.uv * winSize;
    float time = (u.ctaState.w > 0.5) ? 0.0 : u.windowMetrics.w;
    bool isDark = (u.slabParams.z > 0.5);
    bool hasBg  = (u.slabParams.w > 0.5);

    float2 lightDir = normalize(float2(-0.64, -0.77));
    float4 col = float4(0.0, 0.0, 0.0, 0.0);
    float2 slabRefract = float2(0.0, 0.0);
    bool opaqueFallback = (u.slabParams.w < -0.5);

    // 1. OUTER 14-PT THICK OPTICAL CRYSTAL SLAB
    float slabR = u.slabParams.x;
    float slabTh = u.slabParams.y;
    float sdSlab = sdRoundedBox(p, u.slabRect, slabR);

    if (sdSlab > -1.0) {
        float sdShNear = sdRoundedBox(p - float2(4.0, 8.0), u.slabRect, slabR + 2.0);
        float sdShFar  = sdRoundedBox(p - float2(9.0, 17.0), u.slabRect, slabR + 6.0);
        float shA = exp(-max(0.0, sdShNear) * 0.14) * (isDark ? 0.40 : 0.24)
                  + exp(-max(0.0, sdShFar)  * 0.068) * (isDark ? 0.28 : 0.16);
        float outMask = smStep(-0.7, 0.9, sdSlab);
        col = alphaOver(col, float4(isDark ? float3(0.002, 0.008, 0.025) : float3(0.03, 0.09, 0.20), shA * outMask));

        float2 slabRel = (p - u.slabRect.xy) / max(float2(1.0, 1.0), u.slabRect.zw - u.slabRect.xy);
        float brWeight = smStep(0.42, 1.02, slabRel.x) * smStep(0.45, 1.02, slabRel.y);
        float caGlow = exp(-max(0.0, sdShNear - 1.0) * 0.11) * brWeight * outMask;
        float3 prismCaustic = mix(float3(0.28, 0.92, 1.00), float3(0.74, 0.56, 1.00),
                                  saturate((slabRel.x - slabRel.y) * 0.8 + 0.5));
        col = alphaOver(col, float4(prismCaustic, caGlow * (isDark ? 0.28 : 0.30)));

        float sdSkirt = sdRoundedBox(p - float2(slabTh * 0.82, slabTh), u.slabRect, slabR);
        float skirtMask = smStep(0.8, -0.7, sdSkirt) * outMask;
        if (skirtMask > 0.001) {
            float3 wallCol = mix(float3(0.26, 0.74, 0.98), float3(0.76, 0.62, 1.00),
                                 saturate(slabRel.x * 0.55 + slabRel.y * 0.55 - 0.15));
            col = alphaOver(col, float4(wallCol, (isDark ? 0.48 : 0.52) * skirtMask));
            float skirtRim = exp(-sq((sdSkirt + 0.6) / 0.75));
            col = alphaOver(col, float4(float3(0.86, 0.97, 1.00), skirtRim * 0.62 * skirtMask));
        }
    }

    float slabMask = smStep(0.85, -0.75, sdSlab);
    if (slabMask > 0.001) {
        float dIn = max(0.0, -sdSlab);
        float bevelW = min(24.0, min(u.slabRect.z - u.slabRect.x, u.slabRect.w - u.slabRect.y) * 0.22);
        float2 nSlab = normRoundedBox(p, u.slabRect, slabR);
        float slope = bevelSlope(dIn, bevelW);

        float3 gNoise1 = vnoiseGrad(p * 0.0085 + float2(time * 0.03, -time * 0.02));
        float3 gNoise2 = vnoiseGrad(p * 0.019 + float2(7.3 - time * 0.02, 2.9 + time * 0.015));
        float2 organicPerturb = gNoise1.yz * (1.25 + slope * 4.2) + gNoise2.yz * (0.45 + slope * 1.6);
        slabRefract = -nSlab * (slope * 18.0) + organicPerturb;

        if (hasBg) {
            float disp = 0.65 + slope * 1.35;
            float blur = mix(2.05, 0.95, slope);
            float sat  = 1.12 + slope * 0.28;
            float3 refr = sampleChromaticBackdrop(gBackdrop, gLinearClamp, u, p, slabRefract, disp, blur, sat);
            col = float4(mix(col.rgb, refr, slabMask), max(col.a, slabMask));
        }

        float2 rel = (p - u.slabRect.xy) / max(float2(1.0, 1.0), u.slabRect.zw - u.slabRect.xy);
        float3 washCol = isDark ? mix(float3(0.11, 0.23, 0.39), float3(0.03, 0.07, 0.14), (rel.x + rel.y) * 0.5)
                                : mix(float3(1.00, 1.00, 1.00), float3(0.86, 0.95, 1.00), (rel.x + rel.y) * 0.5);
        float washA = opaqueFallback ? 0.96 : (isDark ? (hasBg ? 0.055 : 0.12) : (hasBg ? 0.048 : 0.10));
        col = alphaOver(col, float4(washCol, washA * slabMask));

        float faceSheen = pow(saturate(1.0 - (rel.x * 0.75 + rel.y * 0.85)), 2.2) * (0.85 + 0.30 * gNoise1.x);
        col = alphaOver(col, float4(1.0, 1.0, 1.0, faceSheen * (isDark ? 0.08 : 0.13) * slabMask));

        float pillow = exp(-dIn / 9.2);
        float dirLit = dot(-nSlab, lightDir);
        float topLit = saturate(dirLit * 0.65 + 0.45);
        float botPipe = saturate(-dirLit * 0.75 + 0.22);
        float3 chCol = mix(float3(1.0, 1.0, 1.0), float3(0.68, 0.94, 1.0), botPipe * 0.70);
        col = alphaOver(col, float4(chCol, pillow * (isDark ? 0.22 : 0.34) * (0.38 + 0.62 * max(topLit, botPipe * 0.85)) * slabMask));

        float prismBand = exp(-sq((dIn - 4.2) / 3.2));
        float3 prismTint = mix(float3(0.32, 0.95, 1.00),
                               mix(float3(0.72, 0.56, 1.00), float3(1.00, 0.58, 0.86), saturate(rel.x * 0.9)),
                               saturate(rel.x * 0.5 + rel.y * 0.6));
        float cornerBoost = saturate(abs(dirLit) * 0.6 + 0.35);
        col = alphaOver(col, float4(prismTint, prismBand * cornerBoost * (isDark ? 0.22 : 0.20) * slabMask));

        float innerFacet = exp(-sq((dIn - 6.2) / 0.85));
        col = alphaOver(col, float4(1.0, 1.0, 1.0, innerFacet * (0.18 + 0.55 * max(topLit, botPipe * 0.7))
                                    * (isDark ? 0.38 : 0.64) * slabMask));

        float tirBand = exp(-sq((dIn - 1.75) / 1.25));
        col = alphaOver(col, float4(isDark ? float3(0.01, 0.03, 0.09) : float3(0.04, 0.16, 0.32),
                                    tirBand * (isDark ? 0.66 : 0.34) * slabMask));

        float outerRim = exp(-sq((dIn - 0.55) / 0.68));
        float rimBoost = 0.28 + 0.72 * max(pow(saturate(dirLit), 1.2), pow(saturate(-dirLit), 1.5) * 0.86);
        float3 outerCol = mix(float3(1.0, 1.0, 1.0), float3(0.76, 0.97, 1.0), saturate(-dirLit));
        col = alphaOver(col, float4(outerCol, outerRim * rimBoost * (isDark ? 0.88 : 0.98) * slabMask));
    }

    // 2. CARDS, PILLS & CARVED LIQUID TOGGLE SWITCHES
    for (int i = 0; i < 4; ++i) {
        applyThickGlassWidget(gBackdrop, gLinearClamp, u, p, u.glassCards[i], u.glassCardMeta[i].x, 12.0,
                              u.glassCardMeta[i].y > 0.5, u.glassCardMeta[i].z > 0.5,
                              u.glassCardMeta[i].w > 0.5, isDark, hasBg, lightDir, col, slabRefract);
    }

    for (int k = 0; k < 6; ++k) {
        applyThickGlassWidget(gBackdrop, gLinearClamp, u, p, u.extraPills[k], u.extraPillMeta[k].x, 6.0,
                              u.extraPillMeta[k].y > 0.5, u.extraPillMeta[k].z > 0.5,
                              u.extraPillMeta[k].w > 0.5, isDark, hasBg, lightDir, col, slabRefract);
    }

    for (int sw = 0; sw < 3; ++sw) {
        float4 swR = u.switches[sw];
        if (swR.z > swR.x + 2.0 && swR.w > swR.y + 2.0) {
            float rad = 0.5 * (swR.w - swR.y);
            bool isOn = u.switchMeta[sw].y > 0.5;
            bool hov  = u.switchMeta[sw].z > 0.5;
            applyThickGlassWidget(gBackdrop, gLinearClamp, u, p, swR, rad, 5.0, hov, false, isOn,
                                  isDark, hasBg, lightDir, col, slabRefract);
            float sdSw = sdRoundedBox(p, swR, rad);
            float swMask = smStep(0.6, -0.6, sdSw);
            if (swMask > 0.001) {
                if (isOn) {
                    float tX = saturate((p.x - swR.x) / max(1.0, swR.z - swR.x));
                    float3 onCol = mix(float3(0.14, 0.88, 0.96), float3(0.10, 0.50, 0.96), tX);
                    col = alphaOver(col, float4(onCol, 0.58 * swMask));
                }
                float sdSh = sdRoundedBox(p - float2(1.4, 2.0), swR, rad);
                float inSh = smStep(-2.8, 0.6, sdSh) * swMask;
                col = alphaOver(col, float4(isDark ? float3(0.0, 0.02, 0.06) : float3(0.04, 0.14, 0.28),
                                            inSh * (isDark ? 0.52 : 0.30)));
                float sdHi = sdRoundedBox(p + float2(1.0, 1.3), swR, rad);
                float inHi = smStep(-1.8, 0.5, sdHi) * swMask;
                col = alphaOver(col, float4(1.0, 1.0, 1.0, inHi * (isDark ? 0.38 : 0.72)));
            }
        }
    }

    // 3. 336-PT CONVEX BLOWN-CRYSTAL SPHERE + LIVING PERTURBED LIQUID REFRACTION
    if (u.orbGeom.z > 8.0) {
        float2 oc = u.orbGeom.xy;
        float R = u.orbGeom.z;
        float rInner = u.orbGeom.w;
        float2 d = p - oc;
        float dist = length(d);
        float2 dir = (dist > 1e-4) ? (d / dist) : float2(0.0, -1.0);

        if (R >= 72.0) {
            float ringOutR = R + (R > 140.0 ? 17.5 : 11.5);
            float cradleR  = R + 3.2;
            float sdRingOut = dist - ringOutR;

            if (sdRingOut > -1.0 && sdRingOut < 28.0) {
                float sdSh = length(d - float2(5.5, 9.5)) - (ringOutR + 2.0);
                float shA = exp(-max(0.0, sdSh) * 0.14) * smStep(-0.8, 1.0, sdRingOut) * (isDark ? 0.38 : 0.24);
                col = alphaOver(col, float4(isDark ? float3(0.004, 0.012, 0.035) : float3(0.03, 0.10, 0.22), shA));
            }

            float ringMask = smStep(0.85, -0.75, sdRingOut) * smStep(-0.75, 0.85, dist - cradleR);
            if (ringMask > 0.001) {
                float uRing = saturate((dist - cradleR) / max(1.0, ringOutR - cradleR));
                float torusSlope = sin(uRing * PI);
                float torusNormalSign = cos(uRing * PI);
                if (hasBg) {
                    float2 ringRef = dir * (torusNormalSign * 8.0) + vnoiseGrad(p * 0.016).yz * 1.4;
                    float3 rBg = sampleChromaticBackdrop(gBackdrop, gLinearClamp, u, p, ringRef, 1.0, 1.2, 1.22);
                    col.rgb = mix(col.rgb, rBg, ringMask);
                    col.a   = max(col.a, ringMask);
                }
                float dLit = dot(-dir, lightDir);
                float3 ringTint = mix(float3(1.0, 1.0, 1.0), float3(0.70, 0.95, 1.0), saturate(-dLit));
                float ringFrost = (0.12 + 0.24 * torusSlope) * (0.45 + 0.55 * max(saturate(dLit), saturate(-dLit) * 0.8));
                col = alphaOver(col, float4(ringTint, ringFrost * (isDark ? 0.72 : 1.0) * ringMask));

                float oTir = exp(-sq((ringOutR - dist - 1.2) / 1.0));
                col = alphaOver(col, float4(isDark ? float3(0.01, 0.04, 0.10) : float3(0.05, 0.18, 0.34),
                                            oTir * (isDark ? 0.58 : 0.28) * ringMask));
                float oRim = exp(-sq((ringOutR - dist - 0.3) / 0.65));
                col = alphaOver(col, float4(1.0, 1.0, 1.0, oRim * (0.30 + 0.70 * max(saturate(dLit), saturate(-dLit) * 0.8))
                                            * (isDark ? 0.76 : 0.94) * ringMask));
            }

            float cradleRim = exp(-sq((dist - cradleR) / 2.2));
            if (cradleRim > 0.01) {
                float dLit = dot(-dir, lightDir);
                float3 crCol = (dLit > 0.0)
                    ? (isDark ? float3(0.005, 0.015, 0.04) : float3(0.03, 0.13, 0.28))
                    : float3(0.88, 0.98, 1.00);
                float crA = cradleRim * (dLit > 0.0 ? (isDark ? 0.66 : 0.38) : (isDark ? 0.58 : 0.84)) * abs(dLit);
                col = alphaOver(col, float4(crCol, crA));
            }
        }

        if (dist > R - 1.5 && dist < R + 42.0) {
            float outOrb = smStep(R - 0.8, R + 1.0, dist);
            float shDist = length(d - float2(0.055 * R, 0.095 * R)) - (R + 1.5);
            float shA = exp(-max(0.0, shDist) * 0.115) * (isDark ? 0.46 : 0.30) * outOrb;
            col = alphaOver(col, float4(isDark ? float3(0.002, 0.008, 0.025) : float3(0.03, 0.10, 0.24), shA));

            float2 caCenter = oc + float2(0.16 * R, R + 7.0);
            float2 caRel = (p - caCenter) / float2(0.56 * R, max(6.0, 0.13 * R));
            float caPool = exp(-dot(caRel, caRel) * 1.45) * outOrb * saturate(u.orbState.y * 1.4 + 0.25);
            float3 caCol = mix(float3(0.24, 0.92, 1.00), float3(1.00, 0.68, 0.34), u.orbState.z);
            float3 caCore = mix(caCol, float3(1.0, 1.0, 1.0), caPool * 0.55);
            col = alphaOver(col, float4(caCore, caPool * (isDark ? 0.42 : 0.46)));
        }

        float orbMask = smStep(R + 0.85, R - 0.75, dist);
        if (orbMask > 0.001) {
            float rho = saturate(dist / max(1.0, R));
            float nz = sqrt(max(0.04, 1.0 - rho * rho));

            float3 orbNoise = vnoiseGrad(d * 0.011 + float2(time * 0.04, -time * 0.03));
            float rimBend = pow(rho, 2.55) * (R * 0.22) + rho * (R * 0.035);
            float2 glassRefract = -dir * rimBend + orbNoise.yz * (1.2 + rho * 2.4);

            float q = u.orbState.y;
            float y0 = u.orbState.x;
            float scaleR = rInner / 164.0;
            float poleDist = min(max(0.0, y0 - (oc.y - rInner)), max(0.0, (oc.y + rInner) - y0));
            float halfChord = max(1.0, sqrt(max(0.0, rInner * rInner - (y0 - oc.y) * (y0 - oc.y))));
            float uChord = clamp((p.x - oc.x) / halfChord, -1.0, 1.0);
            float env = max(0.0, 1.0 - uChord * uChord);
            bool still = (u.ctaState.w > 0.5) || (q >= 0.999) || (q <= 0.001);
            float amp = still ? 0.0 : min(4.2 * scaleR, poleDist * 0.16);
            float depthOval = (q >= 0.999 || q <= 0.001) ? 0.0 : min(7.5 * scaleR, poleDist * 0.22);
            float omegaT = time * (2.0 * PI / 6.0);

            float waveF = amp * sin(3.4 * uChord + omegaT) + 0.35 * amp * cos(6.2 * uChord - 1.3 * omegaT);
            float waveB = 0.65 * amp * sin(2.8 * uChord - omegaT * 0.9);
            float yFront = y0 + env * (0.45 * depthOval + waveF);
            float yBack  = y0 - env * (0.55 * depthOval - waveB);

            float innerMask = smStep(rInner + 0.9, rInner - 0.9, dist);
            float inFrontLiquid = (q >= 0.999) ? innerMask : ((q <= 0.001) ? 0.0 : smStep(yFront - 1.1, yFront + 1.1, p.y) * innerMask);
            float inSurfOval    = (q >= 0.999 || q <= 0.001) ? 0.0
                                : smStep(yBack - 1.0, yBack + 1.0, p.y) * smStep(yFront + 1.1, yFront - 1.1, p.y) * innerMask;

            float2 totalOrbRefract = glassRefract;
            float orbDispersion = 0.85 + sq(rho) * 1.15;
            float orbBlur = mix(0.85, 1.20, 1.0 - rho);
            float orbSat  = 1.15 + rho * 0.24;
            float causticRibbon = 0.0;

            if (inFrontLiquid > 0.001 || inSurfOval > 0.001) {
                float2 wp1 = d * 0.015 + float2(time * 0.36, -time * 0.24);
                float2 wp2 = d * 0.028 + float2(-time * 0.28, time * 0.42);
                float3 fw1 = smoothFluidGrad(wp1);
                float3 fw2 = vnoiseGrad(wp2);

                float2 swell = float2(
                    sin(d.y * 0.048 + time * 1.6 + fw1.x * 2.4) * 3.4,
                    cos(d.x * 0.042 - time * 1.2 + fw2.x * 2.2) * 2.6
                );
                float2 fluidGrad = fw1.yz * 4.8 + fw2.yz * 2.4 + swell;

                float surfProx = exp(-max(0.0, p.y - yFront) / max(10.0, 32.0 * scaleR));
                float2 waterPerturb = fluidGrad * (1.0 + 0.65 * surfProx) * scaleR;

                float2 snellWater = float2(7.0 * scaleR, 2.5 * scaleR) - dir * (rho * R * 0.055);
                float wWeight = max(inFrontLiquid, inSurfOval * 0.55);
                totalOrbRefract += (snellWater + waterPerturb) * wWeight;
                orbDispersion   += (0.45 + 0.35 * surfProx) * wWeight;
                orbBlur         = mix(orbBlur, 1.35, wWeight);
                orbSat          = mix(orbSat, 1.34, wWeight);

                float ridge1 = 1.0 - abs(fw1.x - 0.5) * 3.2;
                float ridge2 = 1.0 - abs(fw2.x - 0.5) * 3.4;
                float bowlFocus = smStep(0.10, 0.90, (p.y - oc.y) / max(1.0, rInner));
                causticRibbon = (pow(saturate(ridge1), 3.0) * 0.62 + pow(saturate(ridge2), 2.8) * 0.42)
                              * (0.40 + 0.80 * bowlFocus) * inFrontLiquid;
            }

            if (hasBg) {
                float3 orbBg = sampleChromaticBackdrop(gBackdrop, gLinearClamp, u, p, totalOrbRefract, orbDispersion, orbBlur, orbSat);
                col.rgb = mix(col.rgb, orbBg, orbMask);
                col.a   = max(col.a, orbMask);
            }

            float3 cavCol = isDark ? float3(0.06, 0.14, 0.26) : float3(1.0, 1.0, 1.0);
            col = alphaOver(col, float4(cavCol, 0.025 * orbMask));

            if (inSurfOval > 0.001) {
                float3 surfCol = mix(float3(0.64, 1.00, 1.00), float3(1.00, 0.82, 0.48), u.orbState.z);
                col = alphaOver(col, float4(surfCol, (isDark ? 0.24 : 0.30) * inSurfOval));
            }

            if (inFrontLiquid > 0.001) {
                float vy = saturate((p.y - (oc.y - rInner)) / max(1.0, 2.0 * rInner));
                float3 aqCol = mix(float3(0.32, 0.98, 0.95), mix(float3(0.10, 0.68, 0.98), float3(0.07, 0.34, 0.88), vy), vy);
                float3 urCol = mix(float3(1.00, 0.72, 0.22), float3(0.92, 0.18, 0.34), vy);
                float3 liqCol = mix(aqCol, urCol, u.orbState.z);
                float liqAlpha = mix(0.24, 0.44, vy) * inFrontLiquid;
                col = alphaOver(col, float4(liqCol, liqAlpha));

                float3 causCol = mix(float3(0.64, 1.00, 1.00), float3(1.00, 0.92, 0.64), u.orbState.z);
                col = alphaOver(col, float4(causCol, causticRibbon * (isDark ? 0.30 : 0.28)));

                float2 bcRel = (d - float2(0.08 * rInner, 0.84 * rInner)) / float2(0.58 * rInner, 0.28 * rInner);
                float bcGlow = exp(-dot(bcRel, bcRel) * 1.6) * inFrontLiquid;
                col = alphaOver(col, float4(causCol, bcGlow * (isDark ? 0.32 : 0.34)));
            }

            if (q > 0.002 && q < 0.998 && innerMask > 0.01) {
                float menDist = abs(p.y - yFront);
                float menLine = exp(-sq(menDist / 1.15)) * smStep(1.0, 0.82, abs(uChord)) * innerMask;
                float3 menCol = mix(float3(1.0, 1.0, 1.0), float3(1.0, 0.95, 0.82), u.orbState.z);
                col = alphaOver(col, float4(menCol, menLine * 0.94));
            }

            float fresnel = pow(saturate(1.0 - nz), 3.2);
            float3 frCol = isDark ? float3(0.84, 0.99, 1.00) : float3(1.00, 1.00, 1.00);
            col = alphaOver(col, float4(frCol, fresnel * (isDark ? 0.44 : 0.64) * orbMask));

            float dLit = dot(-dir, lightDir);
            float innerWall = exp(-sq((R - dist - 7.5) / 2.2));
            float topWallW = pow(saturate(dLit), 1.4);
            float botWallW = pow(saturate(-dLit), 1.3);
            float3 pipeCol = mix(float3(0.46, 0.96, 1.00), float3(1.00, 0.82, 0.46), u.orbState.z);
            col = alphaOver(col, float4(1.0, 1.0, 1.0, innerWall * topWallW * (isDark ? 0.56 : 0.82) * orbMask));
            col = alphaOver(col, float4(pipeCol, innerWall * botWallW * (isDark ? 0.72 : 0.78) * orbMask));

            float grazBand = exp(-sq((R - dist - 3.6) / 2.4));
            float3 grazPrism = mix(float3(0.32, 0.96, 1.00), float3(0.82, 0.56, 1.00), saturate(dir.x * 0.5 + 0.5));
            col = alphaOver(col, float4(grazPrism, grazBand * max(topWallW, botWallW) * 0.34 * orbMask));

            float2 hCenter = float2(-0.34 * R, -0.49 * R);
            float2 hd = d - hCenter;
            float cs = cos(0.58), sn = sin(0.58);
            float2 hRot = float2(hd.x * cs - hd.y * sn, hd.x * sn + hd.y * cs) / float2(0.27 * R, 0.105 * R);
            float softbox = exp(-dot(hRot, hRot) * 1.85);
            col = alphaOver(col, float4(1.0, 1.0, 1.0, softbox * (isDark ? 0.52 : 0.78) * orbMask));

            float tubeArc = exp(-sq((R - dist - 4.0) / 1.45)) * pow(saturate((dLit - 0.25) / 0.75), 1.6);
            col = alphaOver(col, float4(1.0, 1.0, 1.0, tubeArc * 0.92 * orbMask));
            float2 glintPos = float2(-0.50 * R, -0.57 * R);
            float2 glintD = (d - glintPos) / float2(max(2.2, 0.026 * R), max(1.6, 0.018 * R));
            float glint = exp(-dot(glintD, glintD));
            col = alphaOver(col, float4(1.0, 1.0, 1.0, glint * (isDark ? 0.85 : 0.96) * orbMask));

            float tirOrb = exp(-sq((R - dist - 1.45) / 1.15));
            col = alphaOver(col, float4(isDark ? float3(0.006, 0.025, 0.07) : float3(0.04, 0.15, 0.30),
                                        tirOrb * (isDark ? 0.78 : 0.46) * orbMask));

            float rimOrb = exp(-sq((R - dist - 0.35) / 0.65));
            float rimStr = 0.26 + 0.74 * max(topWallW, botWallW * 0.90);
            float3 rimOrbCol = mix(float3(1.0, 1.0, 1.0), float3(0.84, 0.98, 1.0), botWallW);
            col = alphaOver(col, float4(rimOrbCol, rimOrb * rimStr * (isDark ? 0.90 : 0.98) * orbMask));
        }
    }

    // 4. DEEPLY RECESSED NEUMORPHIC HOLD-TO-UNLOCK GROOVE
    if (u.holdRect.z > u.holdRect.x + 2.0 && u.holdRect.w > u.holdRect.y + 2.0) {
        float hr = 0.5 * (u.holdRect.w - u.holdRect.y);
        float sdH = sdRoundedBox(p, u.holdRect, hr);
        float hMask = smStep(0.7, -0.7, sdH);
        if (hMask > 0.001) {
            col = alphaOver(col, float4(isDark ? float3(0.01, 0.04, 0.10) : float3(0.04, 0.15, 0.30),
                                        (isDark ? 0.44 : 0.16) * hMask));
            float sdSh = sdRoundedBox(p - float2(0.8, 1.4), u.holdRect, hr);
            col = alphaOver(col, float4(isDark ? float3(0.0, 0.01, 0.04) : float3(0.03, 0.12, 0.24),
                                        smStep(-2.4, 0.6, sdSh) * (isDark ? 0.62 : 0.36) * hMask));
            float sdHi = sdRoundedBox(p + float2(0.5, 0.9), u.holdRect, hr);
            col = alphaOver(col, float4(1.0, 1.0, 1.0, smStep(-1.6, 0.5, sdHi) * (isDark ? 0.42 : 0.78) * hMask));

            float hFrac = saturate(u.orbState.w);
            if (hFrac > 0.001) {
                float fillRight = mix(u.holdRect.x + u.holdRect.w - u.holdRect.y, u.holdRect.z - 1.0, hFrac);
                float4 fRect = float4(u.holdRect.x + 1.0, u.holdRect.y + 1.0, min(u.holdRect.z - 1.0, fillRight), u.holdRect.w - 1.0);
                float sdF = sdRoundedBox(p, fRect, max(1.0, hr - 1.0));
                float fMask = smStep(0.6, -0.6, sdF) * hMask;
                float tX = saturate((p.x - fRect.x) / max(1.0, fRect.z - fRect.x));
                float3 barCol = mix(float3(0.08, 0.84, 0.64), float3(0.36, 0.98, 0.96), tX);
                col = alphaOver(col, float4(barCol, 0.94 * fMask));
            }
        }
    }

    // 5. TRANSLUCENT JELLY-CRYSTAL PRIMARY CTA CAPSULE
    if (u.ctaRect.z > u.ctaRect.x + 2.0 && u.ctaRect.w > u.ctaRect.y + 2.0) {
        bool enabled = u.ctaState.x > 0.5;
        bool hovered = u.ctaState.y > 0.5;
        bool pressed = u.ctaState.z > 0.5;
        float travel = (enabled && pressed) ? 1.3 : 0.0;
        float4 cr = u.ctaRect + float4(0.0, travel, 0.0, travel);
        float pillR = 0.5 * (cr.w - cr.y);
        float sdC = sdRoundedBox(p, cr, pillR);

        if (enabled && sdC > -1.0 && sdC < 30.0) {
            float outC = smStep(-0.7, 1.0, sdC);
            float sdSh = sdRoundedBox(p - float2(3.5, 7.5), cr, pillR + 2.0);
            float shA = exp(-max(0.0, sdSh) * 0.16) * (pressed ? 0.16 : 0.34) * outC;
            col = alphaOver(col, float4(0.01, 0.05, 0.14, shA));

            if (!pressed) {
                float sdCa = sdRoundedBox(p - float2(5.5, 9.5), cr, pillR + 4.0);
                float caA = exp(-max(0.0, sdCa) * 0.125) * (hovered ? 0.44 : 0.36) * outC;
                float tX = saturate((p.x - cr.x) / max(1.0, cr.z - cr.x));
                float3 caCol = mix(float3(0.16, 0.92, 1.00), float3(0.22, 0.54, 1.00), tX);
                col = alphaOver(col, float4(caCol, caA));
            }
        }

        float cMask = smStep(0.85, -0.75, sdC);
        if (cMask > 0.001) {
            float dIn = max(0.0, -sdC);
            float2 nC = normRoundedBox(p, cr, pillR);
            float slope = bevelSlope(dIn, 12.0);
            float3 cNoise = vnoiseGrad(p * 0.016);
            if (hasBg) {
                float2 cOff = -nC * (slope * 11.0) + cNoise.yz * (1.0 + slope * 1.8);
                float3 bgC = sampleChromaticBackdrop(gBackdrop, gLinearClamp, u, p, cOff, 0.85 + slope * 0.95, 1.35, 1.28);
                col.rgb = mix(col.rgb, bgC, cMask);
                col.a   = max(col.a, cMask);
            }
            if (enabled) {
                float2 rel = (p - cr.xy) / max(float2(1.0, 1.0), cr.zw - cr.xy);
                float3 jellyCol = mix(float3(0.10, 0.68, 0.98), float3(0.09, 0.36, 0.88), rel.x * 0.55 + rel.y * 0.55);
                float jellyA = (hovered ? 0.74 : 0.68) + slope * 0.12;
                col = alphaOver(col, float4(jellyCol, jellyA * cMask));

                // Capsule-shaped optical deep-sapphire contrast cushion covering 100% of the 2D label glyph footprint
                // (guarantees >= 7.5:1 white text contrast at both 680x588 and compact 520x430 across normal/hover/press!)
                float insetX = min(5.5, (cr.z - cr.x) * 0.055);
                float insetY = min(4.0, (cr.w - cr.y) * 0.095);
                float4 coreR = float4(cr.x + insetX, cr.y + insetY, cr.z - insetX, cr.w - insetY);
                float coreRad = 0.5 * max(1.0, coreR.w - coreR.y);
                float coreW = smStep(2.2, -2.6, sdRoundedBox(p, coreR, coreRad));
                float3 coreCol = mix(float3(0.030, 0.195, 0.505), float3(0.018, 0.125, 0.380), rel.y);
                col = alphaOver(col, float4(coreCol, coreW * (hovered ? 0.92 : 0.94) * cMask));

                float4 glRect = float4(cr.x + 6.0, cr.y + 2.0, cr.z - 6.0, cr.y + (cr.w - cr.y) * 0.23);
                float glMask = smStep(1.4, -1.4, sdRoundedBox(p, glRect, 0.5 * (glRect.w - glRect.y)));
                float glFade = saturate(1.0 - (p.y - glRect.y) / max(1.0, glRect.w - glRect.y));
                col = alphaOver(col, float4(1.0, 1.0, 1.0, glMask * pow(glFade, 1.35) * (hovered ? 0.48 : 0.40) * cMask));

                float2 botRel = (p - float2(0.5 * (cr.x + cr.z) + 10.0, cr.w + 1.5)) / float2(0.46 * (cr.z - cr.x), 0.22 * (cr.w - cr.y));
                float botCaustic = exp(-dot(botRel, botRel) * 2.1);
                col = alphaOver(col, float4(0.46, 0.99, 1.00, botCaustic * (hovered ? 0.52 : 0.42) * cMask));

                float pil = exp(-dIn / 5.5);
                col = alphaOver(col, float4(0.68, 0.98, 1.00, pil * 0.28 * cMask));
                float tir = exp(-sq((dIn - 1.4) / 1.0));
                col = alphaOver(col, float4(0.02, 0.12, 0.34, tir * 0.48 * cMask));
                float oRim = exp(-sq((dIn - 0.5) / 0.6));
                float dLit = dot(-nC, lightDir);
                col = alphaOver(col, float4(mix(float3(1.0, 1.0, 1.0), float3(0.58, 0.99, 1.0), saturate(-dLit)),
                                            oRim * (0.42 + 0.58 * max(saturate(dLit), saturate(-dLit) * 0.9)) * cMask));
            } else {
                col = alphaOver(col, float4(isDark ? float3(0.10, 0.18, 0.30) : float3(0.90, 0.95, 1.0), 0.24 * cMask));
            }
        }
    }

    // 6. CONVEX CRYSTAL WATERDROP ROUND BUTTONS
    for (int b = 0; b < 3; ++b) {
        float rb = u.roundBtns[b].z;
        if (rb > 2.0) {
            int bits = int(u.roundBtns[b].w + 0.5);
            bool hov = (bits & 1) != 0;
            bool prs = (bits & 2) != 0;
            float2 bc = u.roundBtns[b].xy + float2(0.0, prs ? 1.0 : 0.0);
            float2 bd = p - bc;
            float bDist = length(bd);
            float2 bDir = (bDist > 1e-4) ? (bd / bDist) : float2(0.0, -1.0);

            if (bDist > rb - 1.0 && bDist < rb + 18.0) {
                float outB = smStep(rb - 0.6, rb + 0.9, bDist);
                float shD = length(bd - float2(prs ? 1.5 : 3.6, prs ? 2.0 : 5.4)) - (rb + 0.6);
                col = alphaOver(col, float4(isDark ? float3(0.004, 0.014, 0.04) : float3(0.03, 0.10, 0.22),
                                            exp(-max(0.0, shD) * 0.24) * (prs ? 0.20 : 0.42) * outB));
                if (!prs) {
                    float caD = length(bd - float2(rb * 0.48, rb * 0.68)) / (rb * 0.52);
                    col = alphaOver(col, float4(0.84, 0.99, 1.0, exp(-caD * caD * 2.2) * (isDark ? 0.38 : 0.62) * outB));
                }
            }

            float bMask = smStep(rb + 0.75, rb - 0.75, bDist);
            if (bMask > 0.001) {
                float rho = saturate(bDist / rb);
                float nz = sqrt(max(0.06, 1.0 - rho * rho));
                if (hasBg) {
                    float2 bRef = -bDir * (pow(rho, 1.9) * rb * 0.36 + rho * rb * 0.08);
                    float3 bgB = sampleChromaticBackdrop(gBackdrop, gLinearClamp, u, p, bRef, 0.95 + rho * 0.85, 0.85, 1.24);
                    col.rgb = mix(col.rgb, bgB, bMask);
                    col.a   = max(col.a, bMask);
                }
                float3 bTint = isDark ? float3(0.10, 0.22, 0.38) : float3(0.96, 0.99, 1.0);
                col = alphaOver(col, float4(bTint, (hov ? 0.24 : 0.12) * bMask));

                float fr = pow(saturate(1.0 - nz), 2.6);
                col = alphaOver(col, float4(1.0, 1.0, 1.0, fr * (isDark ? 0.48 : 0.72) * bMask));
                float2 gl = (bd - float2(-0.30 * rb, -0.36 * rb)) / float2(0.34 * rb, 0.18 * rb);
                col = alphaOver(col, float4(1.0, 1.0, 1.0, exp(-dot(gl, gl) * 2.2) * (isDark ? 0.55 : 0.84) * bMask));
                float tir = exp(-sq((rb - bDist - 1.0) / 0.85));
                col = alphaOver(col, float4(isDark ? float3(0.01, 0.04, 0.10) : float3(0.04, 0.16, 0.32),
                                            tir * (isDark ? 0.74 : 0.40) * bMask));
                float rim = exp(-sq((rb - bDist - 0.25) / 0.55));
                float dLit = dot(-bDir, lightDir);
                col = alphaOver(col, float4(1.0, 1.0, 1.0, rim * (0.34 + 0.66 * max(saturate(dLit), saturate(-dLit) * 0.85)) * bMask));
            }
        }
    }

    return float4(saturate(col.rgb) * saturate(col.a), saturate(col.a));
}
"""#

/// Immutable frame box tying CVMetalTexture lifetime strictly to MTLTexture until GPU completion.
final class CapturedBackdropFrame: @unchecked Sendable {
    let cvTexture: CVMetalTexture
    let metalTexture: MTLTexture

    init(cvTexture: CVMetalTexture, metalTexture: MTLTexture) {
        self.cvTexture = cvTexture
        self.metalTexture = metalTexture
    }
}

/// Zero-copy live desktop backdrop capturer using ScreenCaptureKit (`SCStream` + `CVMetalTextureCache`).
/// Only activates silently when `CGPreflightScreenCaptureAccess()` is already granted (never prompts!),
/// excludes our entire application by PID (never capturing our own HUD; bails out safely if exclusion cannot be confirmed),
/// and isolates start/stop/frame races with a monotonic request generation counter.
final class DesktopBackdropCapturer: NSObject, SCStreamOutput, SCStreamDelegate {
    private let device: MTLDevice
    private let captureQueue = DispatchQueue(label: "local.keyboardclean.backdropCapture", qos: .userInteractive)
    private let lock = NSLock()
    private var textureCache: CVMetalTextureCache?
    private var currentFrame: CapturedBackdropFrame?
    private var currentDisplayID: CGDirectDisplayID = 0
    private var stream: SCStream?
    private var isStarting = false
    private var requestGeneration: UInt64 = 0

    var onStateChange: (@MainActor @Sendable () -> Void)?

    init(device: MTLDevice) {
        self.device = device
        super.init()
        CVMetalTextureCacheCreate(kCFAllocatorDefault, nil, device, nil, &textureCache)
    }

    func latestFrame() -> CapturedBackdropFrame? {
        lock.lock()
        defer { lock.unlock() }
        return currentFrame
    }

    func startIfNeeded(displayID: CGDirectDisplayID, screen: NSScreen) {
        lock.lock()
        let alreadyRunning = (stream != nil || isStarting) && currentDisplayID == displayID
        lock.unlock()
        if alreadyRunning { return }

        stop(notify: false)
        start(displayID: displayID, screen: screen)
    }

    func stop(notify: Bool = true) {
        lock.lock()
        requestGeneration &+= 1
        let activeStream = stream
        stream = nil
        isStarting = false
        currentDisplayID = 0
        let hadFrame = (currentFrame != nil)
        currentFrame = nil
        let cb = notify ? onStateChange : nil
        lock.unlock()

        if let activeStream {
            activeStream.stopCapture { _ in }
        }
        if let cb, (hadFrame || activeStream != nil) {
            DispatchQueue.main.async {
                MainActor.assumeIsolated { cb() }
            }
        }
    }

    private func start(displayID: CGDirectDisplayID, screen: NSScreen) {
        lock.lock()
        requestGeneration &+= 1
        let gen = requestGeneration
        isStarting = true
        currentDisplayID = displayID
        lock.unlock()

        let scale = max(1.0, screen.backingScaleFactor)
        let capW = max(1, Int((screen.frame.width * scale).rounded()))
        let capH = max(1, Int((screen.frame.height * scale).rounded()))
        let myPid = ProcessInfo.processInfo.processIdentifier

        SCShareableContent.getExcludingDesktopWindows(false, onScreenWindowsOnly: true) { [weak self] content, error in
            guard let self else { return }
            self.lock.lock()
            let stillCurrent = (self.requestGeneration == gen) && self.isStarting && (self.currentDisplayID == displayID)
            self.lock.unlock()
            guard stillCurrent, error == nil, let content,
                  let display = content.displays.first(where: { $0.displayID == displayID }),
                  let selfApp = content.applications.first(where: { $0.processID == myPid }) else {
                // If self-exclusion cannot be confirmed or request is stale, never capture our own HUD!
                self.lock.lock()
                if self.requestGeneration == gen {
                    self.isStarting = false
                    self.currentDisplayID = 0
                }
                let cb = self.onStateChange
                self.lock.unlock()
                if let cb {
                    DispatchQueue.main.async { MainActor.assumeIsolated { cb() } }
                }
                return
            }

            let filter = SCContentFilter(display: display, excludingApplications: [selfApp], exceptingWindows: [])
            let config = SCStreamConfiguration()
            config.width = capW
            config.height = capH
            config.pixelFormat = kCVPixelFormatType_32BGRA
            config.minimumFrameInterval = CMTime(value: 1, timescale: 30)
            config.showsCursor = false
            config.queueDepth = 3

            let newStream = SCStream(filter: filter, configuration: config, delegate: self)
            do {
                try newStream.addStreamOutput(self, type: .screen, sampleHandlerQueue: self.captureQueue)
            } catch {
                self.lock.lock()
                if self.requestGeneration == gen {
                    self.isStarting = false
                    self.currentDisplayID = 0
                }
                self.lock.unlock()
                return
            }

            newStream.startCapture { [weak self] startErr in
                guard let self else {
                    if startErr == nil { newStream.stopCapture { _ in } }
                    return
                }
                self.lock.lock()
                let valid = (startErr == nil) && (self.requestGeneration == gen) && self.isStarting && (self.currentDisplayID == displayID)
                if !valid {
                    if self.requestGeneration == gen {
                        self.isStarting = false
                        self.currentDisplayID = 0
                    }
                    let cb = self.onStateChange
                    self.lock.unlock()
                    if startErr == nil { newStream.stopCapture { _ in } }
                    if let cb {
                        DispatchQueue.main.async { MainActor.assumeIsolated { cb() } }
                    }
                    return
                }
                self.stream = newStream
                self.isStarting = false
                self.lock.unlock()
            }
        }
    }

    func stream(_ stream: SCStream, didOutputSampleBuffer sampleBuffer: CMSampleBuffer, of type: SCStreamOutputType) {
        guard type == .screen, CMSampleBufferIsValid(sampleBuffer) else { return }
        if let rawAttachments = CMSampleBufferGetSampleAttachmentsArray(sampleBuffer, createIfNecessary: false) as? [[SCStreamFrameInfo: Any]],
           let statusRaw = rawAttachments.first?[.status] as? Int,
           let status = SCFrameStatus(rawValue: statusRaw) {
            switch status {
            case .complete:
                break
            case .idle:
                // Desktop image unchanged — preserve the current valid frame.
                return
            case .blank, .suspended, .stopped:
                clearFrameIfMatching(stream)
                return
            case .started:
                return
            @unknown default:
                return
            }
        }
        guard let pixelBuffer = CMSampleBufferGetImageBuffer(sampleBuffer),
              let cache = textureCache else { return }

        let width = CVPixelBufferGetWidth(pixelBuffer)
        let height = CVPixelBufferGetHeight(pixelBuffer)
        var cvTex: CVMetalTexture?
        let res = CVMetalTextureCacheCreateTextureFromImage(
            kCFAllocatorDefault, cache, pixelBuffer, nil, .bgra8Unorm, width, height, 0, &cvTex
        )
        guard res == kCVReturnSuccess, let cvTex, let metalTex = CVMetalTextureGetTexture(cvTex) else { return }

        let frame = CapturedBackdropFrame(cvTexture: cvTex, metalTexture: metalTex)
        lock.lock()
        guard self.stream === stream else {
            lock.unlock()
            return
        }
        currentFrame = frame
        let cb = onStateChange
        lock.unlock()

        if let cb {
            DispatchQueue.main.async {
                MainActor.assumeIsolated { cb() }
            }
        }
    }

    private func clearFrameIfMatching(_ stream: SCStream) {
        lock.lock()
        var changed = false
        if self.stream === stream && currentFrame != nil {
            currentFrame = nil
            changed = true
        }
        let cb = changed ? onStateChange : nil
        lock.unlock()

        if let cb {
            DispatchQueue.main.async {
                MainActor.assumeIsolated { cb() }
            }
        }
    }

    func stream(_ stream: SCStream, didStopWithError error: Error) {
        lock.lock()
        var changed = false
        if self.stream === stream {
            requestGeneration &+= 1
            self.stream = nil
            self.isStarting = false
            self.currentDisplayID = 0
            self.currentFrame = nil
            changed = true
        }
        let cb = changed ? onStateChange : nil
        lock.unlock()

        if let cb {
            DispatchQueue.main.async {
                MainActor.assumeIsolated { cb() }
            }
        }
    }
}

/// Container NSView combining a guaranteed non-Metal readable solid fallback, a whisper-clear behind-window
/// NSVisualEffectView fallback, and the real-time Metal Optical Liquid Glass MTKView.
@MainActor
final class LiquidGlassContainerView: NSView, MTKViewDelegate {
    private let solidFallbackLayer = CALayer()
    private let effectView = NSVisualEffectView()
    private let mtkView = MTKView()
    private var device: MTLDevice?
    private var commandQueue: MTLCommandQueue?
    private var pipelineState: MTLRenderPipelineState?
    private var dummyTexture: MTLTexture?
    private nonisolated(unsafe) var capturer: DesktopBackdropCapturer?
    private nonisolated(unsafe) var windowObservers: [NSObjectProtocol] = []

    var uniforms = LiquidGlassUniforms()
    var animateContinuously = false
    var reduceTransparency = false
    var isMetalAvailable: Bool { pipelineState != nil }
    private let startMediaTime = CACurrentMediaTime()
    private var lastDrawTime = CACurrentMediaTime()
    private var smoothedUrgencyMix: Float = 0.0

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        wantsLayer = true
        layer?.backgroundColor = NSColor.clear.cgColor
        setupFallbackLayers()
        setupMetal()
    }

    required init?(coder: NSCoder) {
        fatalError("init(coder:) has not been implemented")
    }

    deinit {
        capturer?.stop(notify: false)
        windowObservers.forEach { NotificationCenter.default.removeObserver($0) }
    }

    private func setupFallbackLayers() {
        solidFallbackLayer.masksToBounds = true
        solidFallbackLayer.borderWidth = 1.5
        solidFallbackLayer.isHidden = true
        layer?.addSublayer(solidFallbackLayer)

        effectView.blendingMode = .behindWindow
        effectView.material = .hudWindow
        effectView.state = .active
        effectView.wantsLayer = true
        effectView.layer?.masksToBounds = true
        effectView.alphaValue = 0.24
        addSubview(effectView)
    }

    private func setupMetal() {
        guard let dev = MTLCreateSystemDefaultDevice(),
              let queue = dev.makeCommandQueue() else { return }
        device = dev
        commandQueue = queue

        mtkView.device = dev
        mtkView.wantsLayer = true
        mtkView.colorPixelFormat = .bgra8Unorm
        mtkView.clearColor = MTLClearColor(red: 0, green: 0, blue: 0, alpha: 0)
        (mtkView.layer as? CAMetalLayer)?.isOpaque = false
        mtkView.layer?.isOpaque = false
        mtkView.framebufferOnly = true
        mtkView.enableSetNeedsDisplay = true
        mtkView.isPaused = true
        mtkView.preferredFramesPerSecond = 60
        mtkView.delegate = self
        addSubview(mtkView)

        let td = MTLTextureDescriptor.texture2DDescriptor(pixelFormat: .bgra8Unorm, width: 1, height: 1, mipmapped: false)
        td.usage = [.shaderRead]
        if let dummy = dev.makeTexture(descriptor: td) {
            var zero: UInt32 = 0
            dummy.replace(region: MTLRegionMake2D(0, 0, 1, 1), mipmapLevel: 0, withBytes: &zero, bytesPerRow: 4)
            dummyTexture = dummy
        }

        do {
            let lib = try dev.makeLibrary(source: kLiquidGlassMetalShaderSource, options: nil)
            if let vs = lib.makeFunction(name: "liquidGlassVS"),
               let fs = lib.makeFunction(name: "liquidGlassFS") {
                let desc = MTLRenderPipelineDescriptor()
                desc.vertexFunction = vs
                desc.fragmentFunction = fs
                desc.colorAttachments[0].pixelFormat = .bgra8Unorm
                desc.colorAttachments[0].isBlendingEnabled = false
                pipelineState = try dev.makeRenderPipelineState(descriptor: desc)
            }
        } catch {
            pipelineState = nil
        }

        // Only attach live desktop capturer if Metal pipeline is actually ready!
        if pipelineState != nil {
            let cap = DesktopBackdropCapturer(device: dev)
            cap.onStateChange = { [weak self] in
                guard let self else { return }
                self.syncFallbackEffectVisibility()
                if self.mtkView.isPaused {
                    self.mtkView.needsDisplay = true
                }
            }
            capturer = cap
        }
    }

    override func hitTest(_ point: NSPoint) -> NSView? {
        nil
    }

    override func layout() {
        super.layout()
        mtkView.frame = bounds
        updateEffectFrame()
    }

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        windowObservers.forEach { NotificationCenter.default.removeObserver($0) }
        windowObservers.removeAll()

        guard let win = window else {
            capturer?.stop()
            syncFallbackEffectVisibility()
            return
        }

        let center = NotificationCenter.default
        for name in [NSWindow.didMoveNotification, NSWindow.didResizeNotification,
                     NSWindow.didChangeScreenNotification, NSWindow.didBecomeKeyNotification,
                     NSWindow.didChangeOcclusionStateNotification] {
            windowObservers.append(center.addObserver(forName: name, object: win, queue: .main) { [weak self] _ in
                MainActor.assumeIsolated {
                    guard let self else { return }
                    self.syncCaptureEligibility()
                    self.mtkView.needsDisplay = true
                }
            })
        }
        syncCaptureEligibility()
        mtkView.needsDisplay = true
    }

    func update(uniforms: LiquidGlassUniforms, animate: Bool, reduceTransparency: Bool) {
        self.uniforms = uniforms
        self.animateContinuously = animate
        self.reduceTransparency = reduceTransparency
        updateEffectFrame()
        syncCaptureEligibility()

        let shouldPause = !animate || (pipelineState == nil)
        if mtkView.isPaused != shouldPause {
            mtkView.isPaused = shouldPause
            mtkView.enableSetNeedsDisplay = shouldPause
        }
        if shouldPause {
            mtkView.needsDisplay = true
        }
    }

    private func syncCaptureEligibility() {
        let canCapture = (pipelineState != nil)
            && !reduceTransparency
            && CGPreflightScreenCaptureAccess()
            && (window?.isVisible == true)
            && (window?.occlusionState.contains(.visible) == true)

        if canCapture, let win = window, let screen = win.screen ?? NSScreen.main,
           let screenNum = screen.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? NSNumber {
            let displayID = CGDirectDisplayID(screenNum.uint32Value)
            capturer?.startIfNeeded(displayID: displayID, screen: screen)
        } else {
            capturer?.stop()
        }
        syncFallbackEffectVisibility()
    }

    private func updateEffectFrame() {
        let r = uniforms.slabRect
        let w = CGFloat(max(0, r.z - r.x))
        let h = CGFloat(max(0, r.w - r.y))
        guard w > 1 && h > 1 else {
            effectView.isHidden = true
            solidFallbackLayer.isHidden = true
            return
        }
        let yBottom = bounds.height - CGFloat(r.w)
        let slabFrame = CGRect(x: CGFloat(r.x), y: yBottom, width: w, height: h)
        let rad = CGFloat(uniforms.slabParams.x)

        CATransaction.begin()
        CATransaction.setDisableActions(true)
        solidFallbackLayer.frame = slabFrame
        solidFallbackLayer.cornerRadius = rad
        if #available(macOS 10.15, *) {
            solidFallbackLayer.cornerCurve = .continuous
        }
        let isDark = uniforms.slabParams.z > 0.5
        solidFallbackLayer.backgroundColor = isDark
            ? CGColor(red: 0.06, green: 0.11, blue: 0.20, alpha: 0.96)
            : CGColor(red: 0.94, green: 0.97, blue: 1.00, alpha: 0.96)
        solidFallbackLayer.borderColor = isDark
            ? CGColor(red: 0.72, green: 0.92, blue: 1.00, alpha: 0.45)
            : CGColor(red: 0.12, green: 0.34, blue: 0.56, alpha: 0.35)
        CATransaction.commit()

        effectView.frame = slabFrame
        effectView.layer?.cornerRadius = rad
        if #available(macOS 10.15, *) {
            effectView.layer?.cornerCurve = .continuous
        }
    }

    private func syncFallbackEffectVisibility() {
        let metalReady = (pipelineState != nil)
        let hasLiveTex = metalReady && !reduceTransparency && (capturer?.latestFrame() != nil)
        let needsSolid = !metalReady || reduceTransparency

        solidFallbackLayer.isHidden = !needsSolid
        mtkView.isHidden = !metalReady
        effectView.isHidden = needsSolid || hasLiveTex
        effectView.alphaValue = (needsSolid || hasLiveTex) ? 0.0 : (uniforms.slabParams.z > 0.5 ? 0.24 : 0.22)
    }

    func mtkView(_ view: MTKView, drawableSizeWillChange size: CGSize) {}

    func draw(in view: MTKView) {
        guard let pipelineState,
              let commandQueue,
              let passDesc = view.currentRenderPassDescriptor,
              let drawable = view.currentDrawable,
              let cmdBuf = commandQueue.makeCommandBuffer(),
              let enc = cmdBuf.makeRenderCommandEncoder(descriptor: passDesc) else {
            return
        }

        var u = uniforms
        let now = CACurrentMediaTime()
        let dt = Float(min(0.10, max(0.005, now - lastDrawTime)))
        lastDrawTime = now

        let targetUrgency = u.orbState.z
        if u.ctaState.w > 0.5 || !animateContinuously {
            smoothedUrgencyMix = targetUrgency
        } else {
            let step = dt / 0.35
            if smoothedUrgencyMix < targetUrgency {
                smoothedUrgencyMix = min(targetUrgency, smoothedUrgencyMix + step)
            } else if smoothedUrgencyMix > targetUrgency {
                smoothedUrgencyMix = max(targetUrgency, smoothedUrgencyMix - step)
            }
        }
        u.orbState.z = smoothedUrgencyMix
        u.windowMetrics.z = Float(window?.backingScaleFactor ?? 2.0)
        u.windowMetrics.w = Float(now - startMediaTime)

        // Retain CapturedBackdropFrame (both CVMetalTexture + MTLTexture) until GPU command buffer completes!
        let liveFrame = reduceTransparency ? nil : capturer?.latestFrame()
        let boundTex = liveFrame?.metalTexture ?? dummyTexture
        let hasBg = (liveFrame != nil)

        if hasBg, let win = window, let screen = win.screen ?? NSScreen.main {
            let wf = win.frame
            let sf = screen.frame
            let ox = Float((wf.minX - sf.minX) / max(1.0, sf.width))
            let oy = Float((sf.maxY - wf.maxY) / max(1.0, sf.height))
            let sx = Float(wf.width / max(1.0, sf.width))
            let sy = Float(wf.height / max(1.0, sf.height))
            u.backdropUV = SIMD4(ox, oy, sx, sy)
            u.slabParams.w = 1.0
        } else {
            u.backdropUV = SIMD4(0, 0, 1, 1)
            u.slabParams.w = reduceTransparency ? -1.0 : 0.0
        }

        enc.setRenderPipelineState(pipelineState)
        enc.setFragmentBytes(&u, length: MemoryLayout<LiquidGlassUniforms>.stride, index: 0)
        if let boundTex {
            enc.setFragmentTexture(boundTex, index: 0)
        }
        enc.drawPrimitives(type: .triangle, vertexStart: 0, vertexCount: 3)
        enc.endEncoding()

        if let liveFrame {
            cmdBuf.addCompletedHandler { _ in
                _ = liveFrame
            }
        }
        cmdBuf.present(drawable)
        cmdBuf.commit()
    }
}

struct LiquidGlassBackdropView: NSViewRepresentable {
    let uniforms: LiquidGlassUniforms
    let animate: Bool
    let reduceTransparency: Bool
    let onMetalAvailabilityChange: (Bool) -> Void

    func makeNSView(context: Context) -> LiquidGlassContainerView {
        let view = LiquidGlassContainerView(frame: .zero)
        view.update(uniforms: uniforms, animate: animate, reduceTransparency: reduceTransparency)
        let available = view.isMetalAvailable
        DispatchQueue.main.async { onMetalAvailabilityChange(available) }
        return view
    }

    func updateNSView(_ nsView: LiquidGlassContainerView, context: Context) {
        nsView.update(uniforms: uniforms, animate: animate, reduceTransparency: reduceTransparency)
        let available = nsView.isMetalAvailable
        DispatchQueue.main.async { onMetalAvailabilityChange(available) }
    }
}
