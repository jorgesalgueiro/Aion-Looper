#pragma once
#include <cstdint>
#include <span>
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
}
