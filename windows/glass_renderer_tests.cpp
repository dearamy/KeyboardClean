#include "backdrop_capture_utils.hpp"
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace clean;

namespace {

void expect(bool condition, const char* message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::vector<std::uint8_t> makePaddedFrame(int width,
                                          int height,
                                          std::size_t rowPitch,
                                          std::uint8_t padByte) {
    const std::size_t h = static_cast<std::size_t>(height);
    std::vector<std::uint8_t> buf(rowPitch * h, padByte);
    const std::size_t rowBytes = static_cast<std::size_t>(width) * 4u;
    for (int y = 0; y < height; ++y) {
        std::uint8_t* row = buf.data() + static_cast<std::size_t>(y) * rowPitch;
        for (std::size_t i = 0; i < rowBytes; ++i) {
            row[i] = 0;
        }
    }
    return buf;
}

void setPixel(std::vector<std::uint8_t>& buf,
              std::size_t rowPitch,
              int x,
              int y,
              std::uint8_t b,
              std::uint8_t g,
              std::uint8_t r,
              std::uint8_t a) {
    const std::size_t idx = static_cast<std::size_t>(y) * rowPitch + static_cast<std::size_t>(x) * 4u;
    buf[idx + 0] = b;
    buf[idx + 1] = g;
    buf[idx + 2] = r;
    buf[idx + 3] = a;
}

std::vector<std::uint8_t> makePatternedFrame(int width,
                                             int height,
                                             std::size_t rowPitch,
                                             std::uint8_t alphaBase,
                                             std::uint8_t padByte) {
    auto buf = makePaddedFrame(width, height, rowPitch, padByte);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const auto b = static_cast<std::uint8_t>((x * 7 + y * 13 + 17) & 0xFF);
            const auto g = static_cast<std::uint8_t>((x * 11 + y * 5 + 41) & 0xFF);
            const auto r = static_cast<std::uint8_t>((x * 3 + y * 19 + 83) & 0xFF);
            const auto a = static_cast<std::uint8_t>((alphaBase + x * 29 + y * 31) & 0xFF);
            setPixel(buf, rowPitch, x, y, b, g, r, a);
        }
    }
    return buf;
}

void testDxgiMouseOnlyMetadata() {
    const DxgiFrameMetadata mouseOnly{0, 0, 0};

    // First frame / no valid history on target monitor must NEVER skip.
    expect(!shouldSkipDxgiMouseOnlyFrame(false, false, mouseOnly),
           "First frame with mouse-only metadata must not skip");
    expect(!shouldSkipDxgiMouseOnlyFrame(false, true, mouseOnly),
           "Forced first frame with mouse-only metadata must not skip");

    // Forced refresh with valid history must NEVER skip.
    expect(!shouldSkipDxgiMouseOnlyFrame(true, true, mouseOnly),
           "Forced refresh must not skip mouse-only metadata");

    // Valid history on same monitor + !forced + all-zero metadata MUST skip.
    expect(shouldSkipDxgiMouseOnlyFrame(true, false, mouseOnly),
           "Cached same-monitor non-forced mouse-only frame must skip");

    // Any non-zero present time, accumulated frame count, or metadata size must NOT skip.
    expect(!shouldSkipDxgiMouseOnlyFrame(true, false, DxgiFrameMetadata{1, 0, 0}),
           "Non-zero LastPresentTime must not skip");
    expect(!shouldSkipDxgiMouseOnlyFrame(true, false, DxgiFrameMetadata{-1, 0, 0}),
           "Negative/non-zero LastPresentTime must not skip");
    expect(!shouldSkipDxgiMouseOnlyFrame(true, false, DxgiFrameMetadata{0x123456789LL, 0, 0}),
           "Large 64-bit LastPresentTime must not skip");
    expect(!shouldSkipDxgiMouseOnlyFrame(true, false, DxgiFrameMetadata{0, 1, 0}),
           "Non-zero AccumulatedFrames must not skip");
    expect(!shouldSkipDxgiMouseOnlyFrame(true, false, DxgiFrameMetadata{0, 0, 64}),
           "Non-zero TotalMetadataBufferSize must not skip");
    expect(!shouldSkipDxgiMouseOnlyFrame(true, false, DxgiFrameMetadata{42, 2, 128}),
           "Desktop present with metadata must not skip");
}

void testRowPitchPaddingIgnored() {
    constexpr int w = 17;
    constexpr int h = 9;
    const std::size_t tightPitch = static_cast<std::size_t>(w) * 4u;
    const std::size_t paddedPitchA = tightPitch + 28u;
    const std::size_t paddedPitchB = ((tightPitch + 255u) / 256u) * 256u;

    // All-black visible pixels with non-zero padding bytes must still be rejected as black.
    const auto blackPadded = makePaddedFrame(w, h, paddedPitchB, 0xFF);
    const FrameScanResult blackScan = scanBgraFrameRgb(blackPadded.data(), w, h, paddedPitchB);
    expect(!blackScan.hasNonZero, "Padding bytes must not count as non-zero visible pixels");

    std::vector<std::uint8_t> outBlack;
    const auto blackEval = evaluateAndCopyCapturedBgraFrame(
        blackPadded.data(), w, h, paddedPitchB, false, true, 0, outBlack);
    expect(blackEval.disposition == CaptureFrameDisposition::rejectBlack,
           "Padded black frame must be rejected");
    expect(outBlack.empty() && outBlack.capacity() == 0,
           "Rejected padded black frame must not allocate");

    // Non-black patterned frames with different rowPitch & padding garbage must hash identically.
    const auto tight = makePatternedFrame(w, h, tightPitch, 0xFF, 0x00);
    const auto padA = makePatternedFrame(w, h, paddedPitchA, 0xFF, 0xA5);
    const auto padB = makePatternedFrame(w, h, paddedPitchB, 0xFF, 0x5A);

    const FrameScanResult sTight = scanBgraFrameRgb(tight.data(), w, h, tightPitch);
    const FrameScanResult sPadA = scanBgraFrameRgb(padA.data(), w, h, paddedPitchA);
    const FrameScanResult sPadB = scanBgraFrameRgb(padB.data(), w, h, paddedPitchB);
    expect(sTight.hasNonZero && sPadA.hasNonZero && sPadB.hasNonZero,
           "Patterned frames must report hasNonZero");
    expect(sTight.rgbHash == sPadA.rgbHash && sTight.rgbHash == sPadB.rgbHash,
           "Row padding bytes must not alter rgbHash");

    // Tight BGRA copy from padded buffer must match tightly packed visible pixels byte-for-byte.
    std::vector<std::uint8_t> copied;
    const auto copyEval = evaluateAndCopyCapturedBgraFrame(
        padB.data(), w, h, paddedPitchB, false, false, 0, copied);
    expect(copyEval.disposition == CaptureFrameDisposition::copyAndPublish,
           "First padded frame must copy and publish");
    expect(copyEval.rgbHash == sTight.rgbHash, "Copied hash must match tight scan hash");
    expect(copied == tight, "Copied tight BGRA from padded source must strip all row padding");
}

void testAlphaExcluded() {
    constexpr int w = 19; // 4*4 + 3 tail pixels to cover both 16-byte and 4-byte loops
    constexpr int h = 5;
    const std::size_t pitch = static_cast<std::size_t>(w) * 4u + 12u;

    // All-black RGB with non-zero alpha everywhere must be treated as black.
    auto alphaOnly = makePaddedFrame(w, h, pitch, 0xCC);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            setPixel(alphaOnly, pitch, x, y, 0, 0, 0, static_cast<std::uint8_t>(1 + ((x + y) & 0xFE)));
        }
    }
    const FrameScanResult alphaOnlyScan = scanBgraFrameRgb(alphaOnly.data(), w, h, pitch);
    expect(!alphaOnlyScan.hasNonZero, "Alpha-only non-zero pixels must not mark frame non-black");

    // Same RGB with completely different alpha values must hash identically.
    const auto frameAlpha0 = makePatternedFrame(w, h, pitch, 0x00, 0x11);
    auto frameAlphaVar = makePatternedFrame(w, h, pitch, 0x77, 0xEE);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const std::size_t idx = static_cast<std::size_t>(y) * pitch + static_cast<std::size_t>(x) * 4u;
            frameAlphaVar[idx + 3] = static_cast<std::uint8_t>((frameAlpha0[idx + 3] ^ 0xFF) + x);
        }
    }
    const FrameScanResult s0 = scanBgraFrameRgb(frameAlpha0.data(), w, h, pitch);
    const FrameScanResult s1 = scanBgraFrameRgb(frameAlphaVar.data(), w, h, pitch);
    expect(s0.hasNonZero && s1.hasNonZero, "Patterned frames must be non-zero");
    expect(s0.rgbHash == s1.rgbHash, "Alpha differences must not change rgbHash");

    // Production branch: alpha-only change on cached same-monitor non-forced frame must reuse with zero copy.
    std::vector<std::uint8_t> out;
    const auto eval = evaluateAndCopyCapturedBgraFrame(
        frameAlphaVar.data(), w, h, pitch, true, false, s0.rgbHash, out);
    expect(eval.disposition == CaptureFrameDisposition::unchangedReuse,
           "Alpha-only delta on cached frame must be classified unchangedReuse");
    expect(out.empty() && out.capacity() == 0 && out.data() == nullptr,
           "Alpha-only unchangedReuse must perform zero allocation and zero copy");
}

void testBlackFramePolicy() {
    constexpr int w = 32;
    constexpr int h = 8;
    const std::size_t pitch = static_cast<std::size_t>(w) * 4u;
    const std::vector<std::uint8_t> black(pitch * h, 0);

    const FrameScanResult blackScan = scanBgraFrameRgb(black.data(), w, h, pitch);
    expect(!blackScan.hasNonZero, "All-zero frame must report hasNonZero == false");

    // Black frame must NEVER be misclassified as unchangedReuse even if lastPublishedHash matches its hash!
    std::vector<std::uint8_t> out;
    const auto evalCached = evaluateAndCopyCapturedBgraFrame(
        black.data(), w, h, pitch, true, false, blackScan.rgbHash, out);
    expect(evalCached.disposition == CaptureFrameDisposition::rejectBlack,
           "All-black frame must always be rejected even if hash matches lastPublishedHash");
    expect(out.empty() && out.capacity() == 0,
           "Rejected black frame must not allocate");

    const auto evalForced = evaluateAndCopyCapturedBgraFrame(
        black.data(), w, h, pitch, false, true, 0, out);
    expect(evalForced.disposition == CaptureFrameDisposition::rejectBlack,
           "Forced all-black frame must still be rejected");
    expect(out.empty() && out.capacity() == 0,
           "Forced rejected black frame must not allocate");
}

void testSinglePixelAndOddWidths() {
    const int widths[] = {1, 2, 3, 5, 1365, 1366, 1367};
    for (int w : widths) {
        const int h = (w >= 1365) ? 4 : 3;
        const std::size_t tightPitch = static_cast<std::size_t>(w) * 4u;
        const std::size_t paddedPitch = ((tightPitch + 63u) / 64u) * 64u + 16u;

        // 1. Single lit pixel in B, G, or R on black frame (including tail pixels for odd widths).
        const int probeXs[] = {0, w / 2, (w > 2) ? (w - 2) : 0, w - 1};
        const int probeYs[] = {0, h - 1};
        for (int py : probeYs) {
            for (int px : probeXs) {
                for (int channel = 0; channel < 3; ++channel) {
                    auto frame = makePaddedFrame(w, h, paddedPitch, 0xFF);
                    const std::uint8_t b = (channel == 0) ? 1 : 0;
                    const std::uint8_t g = (channel == 1) ? 1 : 0;
                    const std::uint8_t r = (channel == 2) ? 1 : 0;
                    setPixel(frame, paddedPitch, px, py, b, g, r, 0);
                    const FrameScanResult scan = scanBgraFrameRgb(frame.data(), w, h, paddedPitch);
                    expect(scan.hasNonZero, "Single lit RGB pixel must be detected on all widths");
                }
            }
        }

        // 2. Tight vs padded hash equivalence + exact tight copy on odd widths (including 1366).
        const auto tight = makePatternedFrame(w, h, tightPitch, 0x10, 0x00);
        const auto padded = makePatternedFrame(w, h, paddedPitch, 0x90, 0xFE);
        const FrameScanResult sTight = scanBgraFrameRgb(tight.data(), w, h, tightPitch);
        const FrameScanResult sPadded = scanBgraFrameRgb(padded.data(), w, h, paddedPitch);
        expect(sTight.hasNonZero && sPadded.hasNonZero, "Patterned odd-width frame must be non-zero");
        expect(sTight.rgbHash == sPadded.rgbHash,
               "Tight and padded odd-width frames must produce identical rgbHash");

        // 3. Single-pixel +1 LSB mutation at start, middle, and tail pixels must change hash and trigger copy.
        for (int px : probeXs) {
            for (int channel = 0; channel < 3; ++channel) {
                auto mutated = padded;
                const std::size_t idx =
                    static_cast<std::size_t>(h - 1) * paddedPitch + static_cast<std::size_t>(px) * 4u + channel;
                mutated[idx] = static_cast<std::uint8_t>(mutated[idx] ^ 0x01u);

                std::vector<std::uint8_t> out;
                const auto eval = evaluateAndCopyCapturedBgraFrame(
                    mutated.data(), w, h, paddedPitch, true, false, sTight.rgbHash, out);
                expect(eval.disposition == CaptureFrameDisposition::copyAndPublish,
                       "1-pixel RGB change must trigger copyAndPublish");
                expect(eval.rgbHash != sTight.rgbHash,
                       "1-pixel RGB change must alter rgbHash");
                expect(out.size() == tightPitch * static_cast<std::size_t>(h),
                       "Copied odd-width buffer must have exact tightly packed byte size");
                const std::size_t outIdx =
                    static_cast<std::size_t>(h - 1) * tightPitch + static_cast<std::size_t>(px) * 4u + channel;
                expect(out[outIdx] == mutated[idx], "Copied odd-width buffer must preserve mutated pixel");
            }
        }
    }

    // Dimension distinction: 2x6 vs 6x2 with identical byte content should not collide.
    const auto f2x6 = makePatternedFrame(2, 6, 8, 0xFF, 0x00);
    const FrameScanResult s2x6 = scanBgraFrameRgb(f2x6.data(), 2, 6, 8);
    const FrameScanResult s6x2 = scanBgraFrameRgb(f2x6.data(), 6, 2, 24);
    expect(s2x6.rgbHash != s6x2.rgbHash, "Different dimensions with same bytes must hash differently");
}

void testUnchangedZeroCopyProductionBranch() {
    constexpr int w = 1366;
    constexpr int h = 8;
    const std::size_t tightPitch = static_cast<std::size_t>(w) * 4u;
    const std::size_t dxgiPitch = ((tightPitch + 255u) / 256u) * 256u;

    const auto gdiFrame = makePatternedFrame(w, h, tightPitch, 0x00, 0x00);
    const auto dxgiSameRgb = makePatternedFrame(w, h, dxgiPitch, 0xFF, 0xAB);

    // First frame (no published history): must copy even if lastPublishedHash happens to match.
    const FrameScanResult preScan = scanBgraFrameRgb(gdiFrame.data(), w, h, tightPitch);
    {
        std::vector<std::uint8_t> capturedBytes;
        const auto eval = evaluateAndCopyCapturedBgraFrame(
            dxgiSameRgb.data(), w, h, dxgiPitch, false, false, preScan.rgbHash, capturedBytes);
        expect(eval.disposition == CaptureFrameDisposition::copyAndPublish,
               "First frame / new monitor must never be skipped by hash match");
        expect(eval.rgbHash == preScan.rgbHash, "Hash must match pre-scan");
        expect(capturedBytes.size() == tightPitch * static_cast<std::size_t>(h),
               "First frame must copy tightly packed BGRA");
    }

    // Forced refresh with valid history & identical RGB: must still copy and publish.
    {
        std::vector<std::uint8_t> capturedBytes;
        const auto eval = evaluateAndCopyCapturedBgraFrame(
            dxgiSameRgb.data(), w, h, dxgiPitch, true, true, preScan.rgbHash, capturedBytes);
        expect(eval.disposition == CaptureFrameDisposition::copyAndPublish,
               "Forced refresh must never be skipped by hash match");
        expect(capturedBytes.size() == tightPitch * static_cast<std::size_t>(h),
               "Forced refresh must copy tightly packed BGRA");
    }

    // Cached same-monitor non-forced DXGI frame with identical RGB (different alpha & padding):
    // MUST return unchangedReuse with ZERO allocation and ZERO copy.
    {
        std::vector<std::uint8_t> capturedBytes;
        const auto eval = evaluateAndCopyCapturedBgraFrame(
            dxgiSameRgb.data(), w, h, dxgiPitch, true, false, preScan.rgbHash, capturedBytes);
        expect(eval.disposition == CaptureFrameDisposition::unchangedReuse,
               "Cached same-monitor identical RGB DXGI frame must return unchangedReuse");
        expect(eval.rgbHash == preScan.rgbHash, "Unchanged eval must report matching rgbHash");
        expect(capturedBytes.empty() && capturedBytes.capacity() == 0 && capturedBytes.data() == nullptr,
               "Unchanged DXGI frame must not allocate or copy");
    }

    // Cached same-monitor non-forced GDI frame with identical RGB:
    // MUST return unchangedReuse with ZERO allocation and ZERO copy.
    {
        std::vector<std::uint8_t> capturedBytes;
        const auto eval = evaluateAndCopyCapturedBgraFrame(
            gdiFrame.data(), w, h, tightPitch, true, false, preScan.rgbHash, capturedBytes);
        expect(eval.disposition == CaptureFrameDisposition::unchangedReuse,
               "Cached same-monitor identical RGB GDI frame must return unchangedReuse");
        expect(capturedBytes.empty() && capturedBytes.capacity() == 0 && capturedBytes.data() == nullptr,
               "Unchanged GDI frame must not allocate or copy");
    }

    // Invalid / defensive arguments must safely reject with zero allocation.
    {
        std::vector<std::uint8_t> capturedBytes;
        expect(evaluateAndCopyCapturedBgraFrame(nullptr, w, h, tightPitch, true, false, 0, capturedBytes).disposition
                   == CaptureFrameDisposition::rejectBlack,
               "Null pixel pointer must safely reject");
        expect(evaluateAndCopyCapturedBgraFrame(gdiFrame.data(), 0, h, tightPitch, true, false, 0, capturedBytes)
                   .disposition == CaptureFrameDisposition::rejectBlack,
               "Zero width must safely reject");
        expect(evaluateAndCopyCapturedBgraFrame(gdiFrame.data(), w, -1, tightPitch, true, false, 0, capturedBytes)
                   .disposition == CaptureFrameDisposition::rejectBlack,
               "Negative height must safely reject");
        expect(evaluateAndCopyCapturedBgraFrame(gdiFrame.data(), w, h, tightPitch - 4u, true, false, 0, capturedBytes)
                   .disposition == CaptureFrameDisposition::rejectBlack,
               "RowPitch smaller than width*4 must safely reject");
        expect(capturedBytes.empty() && capturedBytes.capacity() == 0,
               "Invalid inputs must not allocate");
    }
}

} // namespace

int main() {
    try {
        testDxgiMouseOnlyMetadata();
        testRowPitchPaddingIgnored();
        testAlphaExcluded();
        testBlackFramePolicy();
        testSinglePixelAndOddWidths();
        testUnchangedZeroCopyProductionBranch();
        std::cout << "All glass_renderer capture tests passed.\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "Test failed: " << ex.what() << "\n";
        return 1;
    }
}
