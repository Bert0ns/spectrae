#pragma once

#include "app/director.hpp"
#include "ports/i_clock.hpp"

#include <cstdint>

namespace spectrae::app {

struct SessionStats {
  std::uint64_t frames_rendered = 0;
  std::uint64_t presets_loaded = 0;
  std::uint64_t audio_samples_consumed = 0;
  float current_scale = 1.0F;
  float p95_frame_ms = 0.0F;
};

// Owns the visualizer session lifecycle and drives Director from an injected IClock.
class Session {
public:
  Session(ports::IClock& clock, ports::IAudioSource* audio_source, ports::IVisualizerEngine* engine,
          ports::IPresetRepository* repository = nullptr, ports::IFrameSink* frame_sink = nullptr,
          ports::IRng* rng = nullptr, DirectorConfig config = {});

  bool start();
  void stop();
  [[nodiscard]] bool is_running() const;

  bool tick(double dt_seconds, const ports::RenderTarget& output_target,
            double observed_gpu_ms = 0.0);
  bool tick(const ports::RenderTarget& output_target, double observed_gpu_ms = 0.0);

  [[nodiscard]] SessionStats stats() const;
  [[nodiscard]] Director& director();
  [[nodiscard]] const Director& director() const;

private:
  bool tick_with_time(core::FrameTime time, const ports::RenderTarget& output_target,
                      double observed_gpu_ms);

  ports::IClock& clock_;
  Director director_;
  bool running_ = false;
  std::uint64_t frames_rendered_ = 0;
  std::uint64_t audio_samples_consumed_ = 0;
};

} // namespace spectrae::app
