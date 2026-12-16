#pragma once

#include "ports/i_audio_source.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace spectrae::adapters::audio_wasapi {

// Symbolic device name representing the default Windows playback device for WASAPI loopback.
inline constexpr std::string_view kDefaultLoopbackDevice = "wasapi:default-loopback";

struct WasapiAudioConfig {
  // Windows playback device name for loopback capture. Empty or kDefaultLoopbackDevice targets
  // the system default playback endpoint.
  std::string device{kDefaultLoopbackDevice};
  std::uint32_t sample_rate = 48000;
  std::uint32_t channels = 2;
  // Minimum ring buffer capacity in frames (rounded up to a power-of-two sample count).
  std::size_t ring_buffer_frames = 8192;
  // Maximum buffered frames retained before read() discards oldest stale frames
  // (0 = unlimited/lossless).
  std::size_t max_backlog_frames = 1024;
};

struct WasapiAudioStats {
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

struct WasapiCallbacks {
  // Called from the backend capture callback with interleaved float32 samples (whole frames).
  // Must remain lock-free and non-blocking.
  std::function<void(std::span<const float>)> on_samples;
  // Called if the backend encounters a device error or stops unexpectedly.
  std::function<void(std::string_view)> on_error;
  // Called if the backend starts or reroutes back into a running state (e.g. default-device
  // change).
  std::function<void()> on_resumed;
};

// Callback-driven WASAPI capture backend injected into WasapiAudioSource so lifecycle, SPSC
// ring-buffer behavior, and IAudioSource contracts can be tested deterministically on both
// Windows and Linux without physical audio hardware.
class IWasapiBackend {
public:
  virtual ~IWasapiBackend() = default;

  // Starts delivering captured frames to `callbacks`. Returns true on success; on failure writes a
  // diagnostic to `error_message` and returns false.
  virtual bool start(WasapiCallbacks callbacks, std::string& error_message) = 0;

  // Stops audio delivery and waits until any in-flight callback has completed before returning.
  virtual void stop() = 0;

  // Returns true while the backend stream remains in a started state.
  [[nodiscard]] virtual bool is_started() const noexcept {
    return true;
  }
};

class WasapiAudioSource;

struct WasapiOpenResult {
  std::unique_ptr<WasapiAudioSource> source;
  std::string error;

  [[nodiscard]] explicit operator bool() const noexcept {
    return source != nullptr;
  }
};

// Captures interleaved float32 PCM from a Windows WASAPI loopback endpoint via an audio callback
// and forwards frames into a lock-free SPSC core::AudioRingBuffer. read() on the render thread
// never blocks on capture I/O or mutexes.
class WasapiAudioSource final : public ports::IAudioSource {
public:
  // Opens a live miniaudio WASAPI loopback device on Windows (SPECTRAE_HAVE_WASAPI_MINIAUDIO == 1).
  // Returns an empty source and diagnostic message when unavailable or when opening fails.
  [[nodiscard]] static WasapiOpenResult create_live(WasapiAudioConfig config = {});

  // True when compiled with live miniaudio WASAPI support (SPECTRAE_HAVE_WASAPI_MINIAUDIO == 1).
  [[nodiscard]] static bool is_live_backend_available() noexcept;

  explicit WasapiAudioSource(std::unique_ptr<IWasapiBackend> backend, WasapiAudioConfig config = {},
                             bool auto_start = true);
  ~WasapiAudioSource() override;

  WasapiAudioSource(const WasapiAudioSource&) = delete;
  WasapiAudioSource& operator=(const WasapiAudioSource&) = delete;
  WasapiAudioSource(WasapiAudioSource&&) = delete;
  WasapiAudioSource& operator=(WasapiAudioSource&&) = delete;

  // Starts (or restarts) audio capture. Idempotent if already running.
  bool start();
  // Stops audio capture and waits for any in-flight callback to exit. Idempotent if not running.
  void stop();

  [[nodiscard]] bool is_running() const noexcept;
  [[nodiscard]] std::string last_error() const;
  [[nodiscard]] WasapiAudioStats stats() const noexcept;

  // ports::IAudioSource
  [[nodiscard]] ports::AudioSourceInfo info() const override;
  std::size_t read(std::span<float> out) override;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace spectrae::adapters::audio_wasapi
