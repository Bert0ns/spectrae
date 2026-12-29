#pragma once

#include "app/director.hpp"
#include "app/user_library.hpp"
#include "core/preset_catalog.hpp"
#include "ports/i_clock.hpp"
#include "ports/i_preset_repository.hpp"

#include <cstdint>
#include <span>

namespace spectrae::app {

struct SessionStats {
  std::uint64_t frames_rendered = 0;
  std::uint64_t presets_loaded = 0;
  std::uint64_t audio_samples_consumed = 0;
  float current_scale = 1.0F;
  float p95_frame_ms = 0.0F;
};

// Owns the visualizer session lifecycle and drives Director from an injected IClock. Loads the
// catalog from the repository and shares it between Director and UserLibrary.
class Session {
public:
  Session(ports::IClock& clock, ports::IAudioSource* audio_source, ports::IVisualizerEngine* engine,
          ports::IPresetRepository* repository = nullptr, ports::IFrameSink* frame_sink = nullptr,
          ports::IRng* rng = nullptr, DirectorConfig config = {});

  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;
  Session(Session&&) = delete;
  Session& operator=(Session&&) = delete;

  bool start();
  void stop();
  [[nodiscard]] bool is_running() const;

  // Advances the injected clock once and steps the director. app/ performs no GL readback itself;
  // callers may pass rendered_rgba (tightly packed RGBA8 matching internal target dimensions) to
  // forward to IFrameSink.
  bool tick(const ports::RenderTarget& output_target, double observed_gpu_ms = 0.0,
            std::span<const std::uint8_t> rendered_rgba = {});
  // The same for a frame in which an opaque screen covers the visual (Director::step_covered). It
  // does not count as rendered.
  bool tick_covered();

  [[nodiscard]] SessionStats stats() const;
  [[nodiscard]] Director& director();
  [[nodiscard]] const Director& director() const;
  [[nodiscard]] UserLibrary& library();
  [[nodiscard]] const UserLibrary& library() const;

private:
  ports::IClock& clock_;
  core::PresetCatalog catalog_; // Before the two that refer to it.
  Director director_;
  UserLibrary library_;
  bool running_ = false;
  std::uint64_t frames_rendered_ = 0;
  std::uint64_t audio_samples_consumed_ = 0;
};

} // namespace spectrae::app
