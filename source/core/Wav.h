#pragma once
#include <atomic>
#include <cstdint>
#include <fstream>
#include <span>
#include <string>
#include <vector>
namespace aion {
// Worker/message thread only. PCM16 matches the original AudioEngine.bufferToWAV
// encoder byte-for-byte. Float32 is canonical little-endian format-3 RIFF/WAVE
// with a fact chunk and preserves finite sample bits, including signed zero,
// subnormals, stereo asymmetry and headroom above 1.0 without normalization.
// A nonfinite sample rejects the whole request instead of writing partial bytes.
enum class WavEncoding : std::uint8_t {pcm16, float32};
// Canonical float32 RIFF/WAVE stores 8 bytes per stereo frame and a 32-bit RIFF
// size including the 48-byte header, so this is the exact writer/take ceiling.
inline constexpr std::uint64_t wavFloat32MaxFrames = (std::uint64_t{0xffffffffu} - 48u) / 8u;
std::vector<std::uint8_t> encodeWav(std::span<const float> left, std::span<const float> right, double sampleRate,
                                     unsigned channels=2, WavEncoding encoding=WavEncoding::pcm16);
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
// WAV export defaults to the unchanged 16-bit PCM encoder; the optional float32
// encoder above is an explicit export format.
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
// Project-archive reader: canonical format-3 32-bit IEEE float only, at the
// exact stored project rate (no resampling). Unlike the external import decoder
// above, this preserves every finite sample bit, including signed zero,
// subnormals and headroom above 1.0; nonfinite samples reject the entry whole.
WavDecodeStatus decodeWavProjectFloat32(std::span<const std::uint8_t> bytes, double requiredSampleRate,
                                        std::uint32_t maxFrames, WavData& output,
                                        const std::atomic<bool>* cancel = nullptr) noexcept;
// Preparation-time import for the current engine rate. Same-rate content keeps
// the exact decoder bits and bypasses conversion. Only 44100 -> 48000 and
// 48000 -> 44100 are converted; every other mismatch returns sampleRateMismatch.
// The converter is an offline 161-tap (80 input samples each side) Kaiser-windowed
// sinc: beta 8.0, cutoff 0.94 of the lower Nyquist, passband through 0.90 of that
// Nyquist and stopband from 0.98. It zero-pads beyond each end, uses a centred
// kernel with no pre-roll, and does not normalize or clip. Output frames follow
// the nearest-frame duration rule round(inputFrames * target / source), half up.
// The unfiltered input is decoded first; the output pool/overflow checks and
// allocation happen only after that exact converted length is known.
WavDecodeStatus decodeWavPcmForRate(std::span<const std::uint8_t> bytes, double requiredSampleRate,
                                    std::uint32_t maxFrames, WavData& output,
                                    const std::atomic<bool>* cancel = nullptr) noexcept;
// Streaming float32 RIFF/WAVE writer for bounded recordings that must not hold
// the complete take in memory. Message/worker thread only (never the audio
// callback): open() writes a placeholder header, append() writes interleaved
// format-3 IEEE float frames, and finalize() patches the RIFF/fact/data sizes.
// Samples must be finite; any write/finalize failure leaves failed() true and
// the caller must discard the temporary output rather than publish it. The
// byte layout is the same canonical format produced by encodeWav(float32).
class WavFloat32StreamWriter final {
public:
    WavFloat32StreamWriter() = default;
    ~WavFloat32StreamWriter();
    WavFloat32StreamWriter(const WavFloat32StreamWriter&) = delete;
    WavFloat32StreamWriter& operator=(const WavFloat32StreamWriter&) = delete;
    bool open(const std::string& utf8Path, double sampleRate) noexcept;
    bool append(const float* left, const float* right, unsigned frames) noexcept;
    bool finalize() noexcept;
    void close() noexcept;
    bool isOpen() const noexcept { return stream.is_open(); }
    bool failed() const noexcept { return failure; }
    std::uint64_t framesWritten() const noexcept { return frames; }
    double sampleRate() const noexcept { return rate; }
private:
    bool write32(std::uint32_t value) noexcept;
    bool writePlaceholderHeader() noexcept;
    bool patchHeader() noexcept;
    std::ofstream stream;
    std::vector<std::uint8_t> scratch;
    double rate = 0;
    std::uint64_t frames = 0;
    bool failure = false;
};
}
