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
// First native import slice: canonical RIFF/WAVE PCM16, mono or stereo, at the
// admission sample rate. Decoding runs on the owned preparation worker before
// any audio admission; the engine never reads a file from its callback. A
// non-null cancellation flag makes long decodes abandon promptly.
enum class WavDecodeStatus : std::uint8_t {
    ok, empty, truncated, notRiff, notWave, malformedChunk, missingFormat, missingData,
    unsupportedFormat, unsupportedBitDepth, unsupportedChannels, invalidSampleRate,
    sampleRateMismatch, emptyData, dataMisaligned, tooManyFrames, allocationFailure,
    cancelled
};
const char* wavDecodeStatusName(WavDecodeStatus) noexcept;
struct WavData {
    std::vector<float> left, right;
    unsigned channels = 0;
    double sampleRate = 0;
    std::uint32_t length() const noexcept {return static_cast<std::uint32_t>(left.size());}
};
WavDecodeStatus decodeWavPcm16(std::span<const std::uint8_t> bytes, double requiredSampleRate,
                               std::uint32_t maxFrames, WavData& output,
                               const std::atomic<bool>* cancel = nullptr) noexcept;
}
