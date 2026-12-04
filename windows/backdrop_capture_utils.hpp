#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>
#include <vector>

namespace clean {

struct DxgiFrameMetadata {
    std::int64_t lastPresentTime = 0;
    std::uint32_t accumulatedFrames = 0;
    std::uint32_t totalMetadataBufferSize = 0;
};

[[nodiscard]] constexpr bool shouldSkipDxgiMouseOnlyFrame(bool hasPublishedOnTargetMonitor,
                                                          bool forced,
                                                          const DxgiFrameMetadata& meta) noexcept {
    return hasPublishedOnTargetMonitor
        && !forced
        && meta.lastPresentTime == 0
        && meta.accumulatedFrames == 0
        && meta.totalMetadataBufferSize == 0;
}

struct FrameScanResult {
    bool hasNonZero = false;
    std::uint64_t rgbHash = 0;
};

// Single-pass full-frame BGRA/BGRX RGB scanner:
// - Reads strictly [0, width * 4) bytes per row using rowPitch (ignores row padding bytes).
// - Masks out the alpha byte of every pixel so alpha-only changes do not affect hasNonZero or rgbHash.
// - Computes both non-black admission and a full-frame RGB hash in one pass.
[[nodiscard]] inline FrameScanResult scanBgraFrameRgb(const std::uint8_t* pixels,
                                                      int width,
                                                      int height,
                                                      std::size_t rowPitch) noexcept {
    FrameScanResult out{};
    if (!pixels || width <= 0 || height <= 0) {
        return out;
    }

    const std::size_t w = static_cast<std::size_t>(width);
    const std::size_t h = static_cast<std::size_t>(height);
    if (w > (std::numeric_limits<std::size_t>::max)() / 4u) {
        return out;
    }
    const std::size_t rowBytes = w * 4u;
    if (rowPitch < rowBytes) {
        return out;
    }
    if (rowPitch > 0u && (h - 1u) > ((std::numeric_limits<std::size_t>::max)() - rowBytes) / rowPitch) {
        return out;
    }

    constexpr std::uint64_t kFnvPrime = 1099511628211ULL;
    constexpr std::uint64_t kRgbMask64 = 0x00FFFFFF00FFFFFFULL;
    constexpr std::uint32_t kRgbMask32 = 0x00FFFFFFu;

    std::uint64_t h0 = 14695981039346656037ULL;
    std::uint64_t h1 = kFnvPrime ^ 0x9E3779B97F4A7C15ULL;
    h0 = (h0 ^ static_cast<std::uint64_t>(w)) * kFnvPrime;
    h1 = (h1 ^ static_cast<std::uint64_t>(h)) * kFnvPrime;

    std::uint64_t nonZeroBits = 0;

    for (std::size_t y = 0; y < h; ++y) {
        const std::uint8_t* row = pixels + y * rowPitch;
        std::size_t i = 0;
        for (; i + 16u <= rowBytes; i += 16u) {
            std::uint64_t v0 = 0;
            std::uint64_t v1 = 0;
            std::memcpy(&v0, row + i, 8);
            std::memcpy(&v1, row + i + 8u, 8);
            v0 &= kRgbMask64;
            v1 &= kRgbMask64;
            nonZeroBits |= (v0 | v1);
            h0 = (h0 ^ v0) * kFnvPrime;
            h1 = (h1 ^ v1) * kFnvPrime;
        }
        for (; i + 4u <= rowBytes; i += 4u) {
            std::uint32_t v = 0;
            std::memcpy(&v, row + i, 4);
            v &= kRgbMask32;
            nonZeroBits |= v;
            h0 = (h0 ^ v) * kFnvPrime;
        }
    }

    out.hasNonZero = (nonZeroBits != 0);
    out.rgbHash = h0 ^ (h1 + 0x9E3779B97F4A7C15ULL + (h0 << 6) + (h0 >> 2));
    return out;
}

enum class CaptureFrameDisposition {
    rejectBlack,
    unavailable,
    unchangedReuse,
    copyAndPublish
};

[[nodiscard]] constexpr CaptureFrameDisposition classifyCapturedFrame(const FrameScanResult& scan,
                                                                      bool hasPublishedOnTargetMonitor,
                                                                      bool forced,
                                                                      std::uint64_t lastPublishedHash) noexcept {
    if (!scan.hasNonZero) {
        return CaptureFrameDisposition::rejectBlack;
    }
    if (hasPublishedOnTargetMonitor && !forced && scan.rgbHash == lastPublishedHash) {
        return CaptureFrameDisposition::unchangedReuse;
    }
    return CaptureFrameDisposition::copyAndPublish;
}

struct CapturedFrameEval {
    CaptureFrameDisposition disposition = CaptureFrameDisposition::rejectBlack;
    std::uint64_t rgbHash = 0;
};

// Production helper shared by DXGI mapped staging readback and GDI DIB readback:
// - Runs a single rowPitch-aware scan directly over the source buffer.
// - Never allocates or copies into outTightBgra for black frames or unchanged cached frames.
// - Copies tightly packed width * height * 4 BGRA bytes only when non-black and forced / new monitor / changed RGB.
[[nodiscard]] inline CapturedFrameEval evaluateAndCopyCapturedBgraFrame(
    const std::uint8_t* pixels,
    int width,
    int height,
    std::size_t rowPitch,
    bool hasPublishedOnTargetMonitor,
    bool forced,
    std::uint64_t lastPublishedHash,
    std::vector<std::uint8_t>& outTightBgra) {
    const FrameScanResult scan = scanBgraFrameRgb(pixels, width, height, rowPitch);
    const CaptureFrameDisposition disp =
        classifyCapturedFrame(scan, hasPublishedOnTargetMonitor, forced, lastPublishedHash);

    if (disp != CaptureFrameDisposition::copyAndPublish) {
        return CapturedFrameEval{disp, scan.rgbHash};
    }

    const std::size_t w = static_cast<std::size_t>(width);
    const std::size_t h = static_cast<std::size_t>(height);
    const std::size_t rowBytes = w * 4u;
    if (h > outTightBgra.max_size() / rowBytes) {
        return {CaptureFrameDisposition::unavailable, 0};
    }
    const std::size_t totalBytes = rowBytes * h;
    try {
        outTightBgra.resize(totalBytes);
    } catch (const std::bad_alloc&) {
        // The worker still needs to restore the window's display affinity.
        return {CaptureFrameDisposition::unavailable, 0};
    }
    if (rowPitch == rowBytes) {
        std::memcpy(outTightBgra.data(), pixels, totalBytes);
    } else {
        for (std::size_t y = 0; y < h; ++y) {
            std::memcpy(outTightBgra.data() + y * rowBytes, pixels + y * rowPitch, rowBytes);
        }
    }
    return CapturedFrameEval{disp, scan.rgbHash};
}

inline constexpr int kSingleMipDownsampleFactor = 8;
inline constexpr int kSingleMipBinomialPasses = 2;
inline constexpr std::size_t kBgraBytesPerPixel = 4u;
inline constexpr int kBgraRgbChannelCount = 3;
inline constexpr std::uint8_t kOpaqueAlphaByte = 255u;
inline constexpr unsigned int kBinomialCenterWeight = 2u;
inline constexpr unsigned int kBinomialRoundingBias = 2u;
inline constexpr unsigned int kBinomialKernelSum = 4u;

// Area-average desktop capture by ~8x + two separable [1, 2, 1] / 4 binomial-Gaussian passes
// for smooth, banding-free 1-mip frosted backdrop fallback.
inline void downsampleBackdropForSingleMip(const std::uint8_t* src, int srcW, int srcH,
                                           int& outW, int& outH, std::vector<std::uint8_t>& outBgra) {
    if (!src || srcW <= 0 || srcH <= 0) {
        outW = 0;
        outH = 0;
        outBgra.clear();
        return;
    }

    outW = 1 + (srcW - 1) / kSingleMipDownsampleFactor;
    outH = 1 + (srcH - 1) / kSingleMipDownsampleFactor;
    const std::size_t outWsz = static_cast<std::size_t>(outW);
    const std::size_t outHsz = static_cast<std::size_t>(outH);
    const std::size_t srcWsz = static_cast<std::size_t>(srcW);
    std::vector<std::uint8_t> coarse(outWsz * outHsz * kBgraBytesPerPixel, kOpaqueAlphaByte);

    for (int dy = 0; dy < outH; ++dy) {
        const int y0 = static_cast<int>((static_cast<std::int64_t>(dy) * srcH) / outH);
        const int y1 = (std::min)(
            srcH,
            (std::max)(y0 + 1, static_cast<int>((static_cast<std::int64_t>(dy + 1) * srcH) / outH)));
        for (int dx = 0; dx < outW; ++dx) {
            const int x0 = static_cast<int>((static_cast<std::int64_t>(dx) * srcW) / outW);
            const int x1 = (std::min)(
                srcW,
                (std::max)(x0 + 1, static_cast<int>((static_cast<std::int64_t>(dx + 1) * srcW) / outW)));
            std::uint32_t sumB = 0;
            std::uint32_t sumG = 0;
            std::uint32_t sumR = 0;
            std::uint32_t count = 0;
            for (int y = y0; y < y1; ++y) {
                const std::uint8_t* row = src + static_cast<std::size_t>(y) * srcWsz * kBgraBytesPerPixel;
                for (int x = x0; x < x1; ++x) {
                    const std::size_t si = static_cast<std::size_t>(x) * kBgraBytesPerPixel;
                    sumB += row[si + 0];
                    sumG += row[si + 1];
                    sumR += row[si + 2];
                    ++count;
                }
            }
            const std::size_t di =
                (static_cast<std::size_t>(dy) * outWsz + static_cast<std::size_t>(dx)) * kBgraBytesPerPixel;
            coarse[di + 0] = static_cast<std::uint8_t>(count ? (sumB + count / 2u) / count : 0u);
            coarse[di + 1] = static_cast<std::uint8_t>(count ? (sumG + count / 2u) / count : 0u);
            coarse[di + 2] = static_cast<std::uint8_t>(count ? (sumR + count / 2u) / count : 0u);
            coarse[di + 3] = kOpaqueAlphaByte;
        }
    }

    // Two separable [1, 2, 1] / 4 binomial-Gaussian passes (exact Nyquist zero kills 16px stripe aliasing).
    std::vector<std::uint8_t> tmp(coarse.size(), kOpaqueAlphaByte);
    outBgra = std::move(coarse);
    for (int pass = 0; pass < kSingleMipBinomialPasses; ++pass) {
        // Horizontal [1, 2, 1] / 4
        for (int y = 0; y < outH; ++y) {
            const std::size_t rowOffset = static_cast<std::size_t>(y) * outWsz;
            for (int x = 0; x < outW; ++x) {
                const std::size_t xm = static_cast<std::size_t>((std::max)(0, x - 1));
                const std::size_t xc = static_cast<std::size_t>(x);
                const std::size_t xp = static_cast<std::size_t>((std::min)(outW - 1, x + 1));
                const std::size_t im = (rowOffset + xm) * kBgraBytesPerPixel;
                const std::size_t ic = (rowOffset + xc) * kBgraBytesPerPixel;
                const std::size_t ip = (rowOffset + xp) * kBgraBytesPerPixel;
                for (int c = 0; c < kBgraRgbChannelCount; ++c) {
                    tmp[ic + c] = static_cast<std::uint8_t>(
                        (outBgra[im + c] + kBinomialCenterWeight * outBgra[ic + c] + outBgra[ip + c]
                         + kBinomialRoundingBias)
                        / kBinomialKernelSum);
                }
                tmp[ic + kBgraRgbChannelCount] = kOpaqueAlphaByte;
            }
        }
        // Vertical [1, 2, 1] / 4
        for (int y = 0; y < outH; ++y) {
            const std::size_t ymRow = static_cast<std::size_t>((std::max)(0, y - 1)) * outWsz;
            const std::size_t ycRow = static_cast<std::size_t>(y) * outWsz;
            const std::size_t ypRow = static_cast<std::size_t>((std::min)(outH - 1, y + 1)) * outWsz;
            for (int x = 0; x < outW; ++x) {
                const std::size_t xc = static_cast<std::size_t>(x);
                const std::size_t im = (ymRow + xc) * kBgraBytesPerPixel;
                const std::size_t ic = (ycRow + xc) * kBgraBytesPerPixel;
                const std::size_t ip = (ypRow + xc) * kBgraBytesPerPixel;
                for (int c = 0; c < kBgraRgbChannelCount; ++c) {
                    outBgra[ic + c] = static_cast<std::uint8_t>(
                        (tmp[im + c] + kBinomialCenterWeight * tmp[ic + c] + tmp[ip + c]
                         + kBinomialRoundingBias)
                        / kBinomialKernelSum);
                }
                outBgra[ic + kBgraRgbChannelCount] = kOpaqueAlphaByte;
            }
        }
    }
}

} // namespace clean
