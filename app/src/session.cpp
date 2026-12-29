#include "app/session.hpp"

#include <utility>

namespace spectrae::app {
namespace {

core::PresetCatalog load_catalog(ports::IPresetRepository* repository) {
  core::PresetCatalog catalog;
  if (repository != nullptr) {
    for (core::PresetMetadata& preset : repository->list_presets()) {
      catalog.add(std::move(preset));
    }
  }
  return catalog;
}

} // namespace

Session::Session(ports::IClock& clock, ports::IAudioSource* audio_source,
                 ports::IVisualizerEngine* engine, ports::IPresetRepository* repository,
                 ports::IFrameSink* frame_sink, ports::IRng* rng, DirectorConfig config)
    : clock_(clock), catalog_(load_catalog(repository)),
      director_(catalog_, audio_source, engine, frame_sink, rng, std::move(config)),
      library_(catalog_, director_, repository, engine) {}

bool Session::start() {
  if (!running_) {
    director_.refresh_device_info();
    running_ = true;
  }
  return true;
}

void Session::stop() {
  running_ = false;
}

bool Session::is_running() const {
  return running_;
}

bool Session::tick(const ports::RenderTarget& output_target, double observed_gpu_ms,
                   std::span<const std::uint8_t> rendered_rgba) {
  if (!running_) {
    return false;
  }
  const StepResult step =
      director_.step(clock_.tick(), output_target, observed_gpu_ms, rendered_rgba);
  ++frames_rendered_;
  audio_samples_consumed_ += step.audio_samples_consumed;
  return true;
}

bool Session::tick_covered() {
  if (!running_) {
    return false;
  }
  audio_samples_consumed_ += director_.step_covered(clock_.tick());
  return true;
}

SessionStats Session::stats() const {
  const ResolutionDecision decision = director_.latest_resolution();
  return SessionStats{frames_rendered_, director_.presets_loaded(), audio_samples_consumed_,
                      decision.scale, decision.p95_ms};
}

Director& Session::director() {
  return director_;
}

const Director& Session::director() const {
  return director_;
}

UserLibrary& Session::library() {
  return library_;
}

const UserLibrary& Session::library() const {
  return library_;
}

} // namespace spectrae::app
