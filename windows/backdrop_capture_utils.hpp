#pragma once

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

} // namespace clean
