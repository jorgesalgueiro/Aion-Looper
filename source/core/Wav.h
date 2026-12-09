#pragma once
#include <atomic>
#include <cstdint>
#include <span>
#include <string>
#include <vector>
namespace aion {
// Worker/message thread only. Matches the original AudioEngine.bufferToWAV encoder.
std::vector<std::uint8_t> encodeWav(std::span<const float> left, std::span<const float> right, double sampleRate, unsigned channels=2);
struct WavExport {
    std::vector<std::uint8_t> bytes;
    // Test-only exact committed float PCM reference (bounded worker copy). The
    // product WAV route leaves these empty and is unchanged.
    std::vector<float> floatLeft, floatRight;
    double sampleRate = 0;
    std::uint64_t waveformId = 0;
    std::uint32_t generation = 0;
};
// Native import: canonical RIFF/WAVE signed little-endian PCM16 or PCM24, or
// IEEE-754 binary32 format 3, mono or stereo, at the admission sample rate.
// Decoding runs on the owned preparation worker before any audio admission; the
// engine never reads a file from its callback. A non-null cancellation flag makes
// long decodes abandon promptly. Float samples are preserved exactly, but the
// first slice caps supported headroom at finite |sample| <= 16.0: nonfinite or
// larger values are rejected whole rather than normalized or clamped. Product
// WAV export remains the unchanged 16-bit PCM encoder.
enum class WavDecodeStatus : std::uint8_t {
    ok, empty, truncated, notRiff, notWave, malformedChunk, missingFormat, missingData,
    unsupportedFormat, unsupportedBitDepth, unsupportedChannels, invalidSampleRate,
    sampleRateMismatch, emptyData, dataMisaligned, floatOutOfRange, tooManyFrames,
    allocationFailure, cancelled
};
const char* wavDecodeStatusName(WavDecodeStatus) noexcept;
struct WavData {
    std::vector<float> left, right;
    unsigned channels = 0;
    double sampleRate = 0;
    std::uint32_t length() const noexcept {return static_cast<std::uint32_t>(left.size());}
};
// General decoder. PCM24 is normalized by 8388608 (exact signed sign-extension;
// no undefined signed shifts). Format 3 reads little-endian binary32 bits through
// std::bit_cast and preserves every finite value in [-16.0, 16.0] exactly.
WavDecodeStatus decodeWavPcm(std::span<const std::uint8_t> bytes, double requiredSampleRate,
                             std::uint32_t maxFrames, WavData& output,
                             const std::atomic<bool>* cancel = nullptr) noexcept;
// Strict PCM16-only wrapper retained for the original decoder contract.
WavDecodeStatus decodeWavPcm16(std::span<const std::uint8_t> bytes, double requiredSampleRate,
                               std::uint32_t maxFrames, WavData& output,
                               const std::atomic<bool>* cancel = nullptr) noexcept;
}
