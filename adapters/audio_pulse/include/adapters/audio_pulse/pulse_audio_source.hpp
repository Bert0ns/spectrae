#pragma once

#include "ports/i_audio_source.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace spectrae::adapters::audio_pulse {

// Symbolic PulseAudio / PipeWire device name for the default output sink's monitor source.
inline constexpr std::string_view kDefaultMonitorDevice = "@DEFAULT_MONITOR@";

struct PulseAudioConfig {
  // PulseAudio/PipeWire source name. Empty defaults to kDefaultMonitorDevice ("@DEFAULT_MONITOR@").
  std::string device{kDefaultMonitorDevice};
  std::string app_name = "Spectrae";
  std::string stream_name = "Audio Monitor";
  std::uint32_t sample_rate = 48000;
  std::uint32_t channels = 2;
  // Frames requested from the underlying stream per capture iteration.
  std::size_t chunk_frames = 512;
  // Minimum ring buffer capacity in frames (rounded up to a power-of-two sample count).
  std::size_t ring_buffer_frames = 8192;
  // Maximum buffered frames retained before read() discards oldest stale frames
  // (0 = unlimited/lossless).
  std::size_t max_backlog_frames = 1024;
};

struct PulseAudioStats {
  std::uint64_t frames_captured = 0;
  std::uint64_t samples_captured = 0;
  std::uint64_t samples_read = 0;
  std::uint64_t underruns = 0;
  std::uint64_t overruns = 0;
  std::uint64_t dropped_samples = 0;
  std::uint64_t dropped_frames = 0;
  std::uint64_t stale_dropped_frames = 0;
  std::uint64_t sanitized_samples = 0;
};

// Blocking capture stream backend injected into PulseAudioSource so lifecycle, ring-buffer
// behavior, and IAudioSource contracts can be tested without a live PulseAudio/PipeWire daemon.
class IPulseStream {
public:
  virtual ~IPulseStream() = default;

  // Reads interleaved float32 samples into `out` (whole frames). Returns the sample count read,
  // 0 on clean EOF/stop, or std::nullopt on stream error (writing a diagnostic to `error_message`).
  virtual std::optional<std::size_t> read(std::span<float> out, std::string& error_message) = 0;

  // Thread-safe signal to stop capture. Custom/test streams may unblock an in-flight read()
  // immediately; libpulse-simple's blocking pa_simple_read() completes its current chunk (or
  // errors) before noticing the stop flag.
  virtual void request_stop() {}

  // Called before spawning the capture thread on start()/restart().
  virtual void prepare_start() {}
};

class PulseAudioSource;

struct PulseOpenResult {
  std::unique_ptr<PulseAudioSource> source;
  std::string error;

  [[nodiscard]] explicit operator bool() const noexcept {
    return source != nullptr;
  }
};

// Captures interleaved float32 PCM from a PulseAudio/PipeWire .monitor source on a background
// thread and forwards frames into a lock-free SPSC core::AudioRingBuffer. read() on the render
// thread never blocks on capture I/O or mutexes.
class PulseAudioSource final : public ports::IAudioSource {
public:
  // Opens a live libpulse-simple capture stream when compiled with libpulse-simple support.
  // Returns an empty source and diagnostic message when unavailable or when opening fails.
  [[nodiscard]] static PulseOpenResult create_live(PulseAudioConfig config = {});

  // True when compiled with libpulse-simple support (SPECTRAE_HAVE_PULSE_SIMPLE == 1).
  [[nodiscard]] static bool is_live_backend_available() noexcept;

  explicit PulseAudioSource(std::unique_ptr<IPulseStream> stream, PulseAudioConfig config = {},
                            bool auto_start = true);
  ~PulseAudioSource() override;

  PulseAudioSource(const PulseAudioSource&) = delete;
  PulseAudioSource& operator=(const PulseAudioSource&) = delete;
  PulseAudioSource(PulseAudioSource&&) = delete;
  PulseAudioSource& operator=(PulseAudioSource&&) = delete;

  // Starts (or restarts) the capture thread. Idempotent if already running.
  bool start();
  // Signals the stream to stop and joins the capture thread. Idempotent if not running.
  // Note: with libpulse-simple, an in-flight pa_simple_read() completes its current chunk (or
  // errors) before the capture thread notices the stop flag and exits.
  void stop();

  [[nodiscard]] bool is_running() const noexcept;
  [[nodiscard]] std::string last_error() const;
  [[nodiscard]] PulseAudioStats stats() const noexcept;

  // ports::IAudioSource
  [[nodiscard]] ports::AudioSourceInfo info() const override;
  std::size_t read(std::span<float> out) override;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace spectrae::adapters::audio_pulse
