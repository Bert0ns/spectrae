#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <vector>

namespace spectrae::core {

struct WavData {
  std::uint32_t sample_rate = 48000;
  std::uint32_t channels = 2;
  std::vector<float> samples; // Interleaved, nominally in [-1, 1].

  [[nodiscard]] std::size_t frame_count() const {
    return channels == 0 ? 0 : samples.size() / channels;
  }
};

enum class WavSampleFormat : std::uint8_t { Pcm16, Float32 };

// Reads PCM16 and IEEE float32 WAV (including WAVE_FORMAT_EXTENSIBLE). Returns nullopt for any
// other encoding or a malformed file.
[[nodiscard]] std::optional<WavData> parse_wav_bytes(std::span<const std::byte> bytes);
[[nodiscard]] std::optional<WavData> read_wav_file(const std::filesystem::path& path);

[[nodiscard]] std::vector<std::byte> encode_wav(const WavData& wav, WavSampleFormat format);

// Deterministic test signals. Every channel carries the same mono signal.
struct SignalFormat {
  std::uint32_t sample_rate = 48000;
  std::uint32_t channels = 2;
  double duration_seconds = 1.0;
};

[[nodiscard]] WavData generate_silence(const SignalFormat& format);
[[nodiscard]] WavData generate_sine(const SignalFormat& format, double frequency_hz,
                                    float amplitude = 0.5F);
// A 10 ms decaying 1 kHz click at the start of every beat, the first at t = 0.
[[nodiscard]] WavData generate_click_track(const SignalFormat& format, double bpm,
                                           float amplitude = 0.9F);
// Silence for the first half, then a sustained 50 Hz sine.
[[nodiscard]] WavData generate_bass_drop(const SignalFormat& format, float amplitude = 0.8F);
// Paul Kellet's filtered white noise, normalized to the given peak amplitude.
[[nodiscard]] WavData generate_pink_noise(const SignalFormat& format, std::uint64_t seed,
                                          float amplitude = 0.5F);
// Exponential sine sweep from start_hz to end_hz over the whole duration.
[[nodiscard]] WavData generate_sweep(const SignalFormat& format, double start_hz, double end_hz,
                                     float amplitude = 0.5F);

} // namespace spectrae::core
