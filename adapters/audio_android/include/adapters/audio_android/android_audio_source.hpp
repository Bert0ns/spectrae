#pragma once

#include "ports/i_audio_source.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace spectrae::adapters::audio_android {

// Active backend of the ADR-0003 fallback chain. The values are part of the JNI bridge
// (nativeSetMode), so keep AudioCapture.kt in step when changing them.
enum class AndroidCaptureMode {
  None = 0,
  PlaybackCapture = 1,
  VisualizerSession0 = 2,
  Microphone = 3,
};

// Reason AudioCapture.kt passes with VisualizerSession0 when Visualizer(0) is the chosen default
// (ADR-0003), not a downgrade from playback capture.
inline constexpr std::string_view kDefaultModeReason = "default";

struct AndroidAudioConfig {
  std::uint32_t sample_rate = 48000;
  std::uint32_t channels = 2;
  // Minimum ring buffer capacity in frames (rounded up to a power-of-two sample count).
  std::size_t ring_capacity_frames = 8192;
  // Maximum buffered frames retained before read() discards the oldest stale frames
  // (0 = unlimited/lossless).
  std::size_t max_backlog_frames = 1024;
};

struct AndroidAudioStats {
  std::uint64_t pushed_frames = 0;
  std::uint64_t read_frames = 0;
  std::uint64_t overrun_dropped_frames = 0;
  std::uint64_t stale_dropped_frames = 0;
  std::uint64_t sanitized_samples = 0;
  std::uint64_t mode_switches = 0;
  std::uint64_t push_calls = 0; // Blocks the capture backend delivered.
};

// Native side of Android audio capture: the Kotlin capture thread pushes PCM, the render thread
// reads it through ports::IAudioSource. Portable C++, so it is tested on desktop.
//
// Threading: one producer at a time calls the push_* methods and one consumer calls read(); both
// are lock-free and never block each other. When switching capture backends, stop (join) the old
// capture thread before starting the next one. Mode and stats accessors are safe from any thread.
class AndroidAudioSource final : public ports::IAudioSource {
public:
  explicit AndroidAudioSource(AndroidAudioConfig config = {});
  ~AndroidAudioSource() override;

  AndroidAudioSource(const AndroidAudioSource&) = delete;
  AndroidAudioSource& operator=(const AndroidAudioSource&) = delete;
  AndroidAudioSource(AndroidAudioSource&&) = delete;
  AndroidAudioSource& operator=(AndroidAudioSource&&) = delete;

  // Producer only. Each push writes whole frames, drops what does not fit (counted as overrun),
  // ignores a trailing partial frame, and returns the number of samples written to the ring.
  std::size_t push_pcm_f32(std::span<const float> interleaved_samples);
  std::size_t push_pcm_i16(std::span<const std::int16_t> interleaved_samples);
  // Visualizer.getWaveForm(): mono unsigned 8-bit, centered on 128, copied to every channel.
  // These are roughly 20 Hz snapshots, not a gapless stream, so read() often runs dry.
  std::size_t push_visualizer_u8(std::span<const std::uint8_t> waveform_u8);

  // VisualizerSession0 counts as a fallback unless `reason` is empty or kDefaultModeReason.
  void set_capture_mode(AndroidCaptureMode mode, std::string reason = {});
  [[nodiscard]] AndroidCaptureMode capture_mode() const noexcept;
  // Why the current mode was selected, as passed to set_capture_mode().
  [[nodiscard]] std::string mode_reason() const;
  [[nodiscard]] std::string_view audio_source_label() const noexcept;
  // Empty unless a fallback is active: Visualizer(0) after a downgrade, or the microphone.
  [[nodiscard]] std::string_view status_banner() const noexcept;

  // End of stream: later pushes are ignored until reset_finished().
  void mark_finished() noexcept;
  void reset_finished() noexcept;
  // Consumer only. True once marked finished and no whole frame is left to read.
  [[nodiscard]] bool finished() const noexcept;

  [[nodiscard]] AndroidAudioStats stats() const noexcept;

  // ports::IAudioSource
  [[nodiscard]] ports::AudioSourceInfo info() const override;
  std::size_t read(std::span<float> out) override;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace spectrae::adapters::audio_android
