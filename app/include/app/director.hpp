#pragma once

#include "app/adaptive_resolution_governor.hpp"
#include "core/audio_features.hpp"
#include "core/clock.hpp"
#include "core/preset_catalog.hpp"
#include "core/scheduler.hpp"
#include "ports/i_audio_source.hpp"
#include "ports/i_frame_sink.hpp"
#include "ports/i_preset_repository.hpp"
#include "ports/i_rng.hpp"
#include "ports/i_visualizer_engine.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace spectrae::app {

struct DirectorConfig {
  core::SchedulerConfig scheduler{};
  GovernorConfig governor{};
  std::size_t fft_size = 1024;
  std::size_t audio_chunk_frames = 1024;
  std::uint64_t seed = 0;
};

struct StepResult {
  std::size_t audio_samples_consumed = 0;
  bool preset_loaded = false;
  bool mesh_updated = false;
  ResolutionDecision resolution{};
};

// Orchestrates audio analysis, Auto-DJ preset scheduling, preference persistence,
// adaptive resolution governing, and per-frame engine rendering.
class Director {
public:
  Director(ports::IAudioSource* audio_source, ports::IVisualizerEngine* engine,
           ports::IPresetRepository* repository = nullptr, ports::IFrameSink* frame_sink = nullptr,
           ports::IRng* rng = nullptr, DirectorConfig config = {});

  StepResult step(const core::FrameTime& time, const ports::RenderTarget& output_target,
                  double observed_gpu_ms = 0.0);

  bool next_preset();
  bool previous_preset();
  bool toggle_favorite();
  bool ban_current();
  bool toggle_lock();

  [[nodiscard]] bool is_locked() const;
  [[nodiscard]] const core::PresetMetadata* current_preset() const;
  [[nodiscard]] const core::SpectrumSnapshot& latest_spectrum() const;
  [[nodiscard]] ResolutionDecision latest_resolution() const;
  [[nodiscard]] const core::PresetCatalog& catalog() const;
  [[nodiscard]] std::uint64_t presets_loaded() const;

private:
  bool apply_preset_change(const core::PresetChange& change);
  bool sync_mesh_size(const ResolutionDecision& decision);

  ports::IAudioSource* audio_source_ = nullptr;
  ports::IVisualizerEngine* engine_ = nullptr;
  ports::IPresetRepository* repository_ = nullptr;
  ports::IFrameSink* frame_sink_ = nullptr;

  core::PresetCatalog catalog_;
  core::Scheduler scheduler_;
  core::AudioAnalyzer analyzer_;
  AdaptiveResolutionGovernor governor_;

  std::size_t audio_chunk_frames_ = 1024;
  std::vector<float> audio_scratch_;
  std::uint32_t last_mesh_w_ = 0;
  std::uint32_t last_mesh_h_ = 0;
  std::uint64_t presets_loaded_ = 0;
};

} // namespace spectrae::app
