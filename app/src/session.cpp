#include "app/session.hpp"

namespace spectrae::app {

Session::Session(ports::IClock& clock, ports::IAudioSource* audio_source,
                 ports::IVisualizerEngine* engine, ports::IPresetRepository* repository,
                 ports::IFrameSink* frame_sink, ports::IRng* rng, DirectorConfig config)
    : clock_(clock), director_(audio_source, engine, repository, frame_sink, rng, config) {}

bool Session::start() {
  running_ = true;
  return true;
}

void Session::stop() {
  running_ = false;
}

bool Session::is_running() const {
  return running_;
}

bool Session::tick(double dt_seconds, const ports::RenderTarget& output_target,
                   double observed_gpu_ms) {
  if (!running_) {
    return false;
  }
  core::FrameTime time = clock_.tick();
  if (dt_seconds > 0.0 && time.delta_seconds <= 0.0) {
    time.delta_seconds = dt_seconds;
  }
  return tick_with_time(time, output_target, observed_gpu_ms);
}

bool Session::tick(const ports::RenderTarget& output_target, double observed_gpu_ms) {
  if (!running_) {
    return false;
  }
  return tick_with_time(clock_.tick(), output_target, observed_gpu_ms);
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

bool Session::tick_with_time(core::FrameTime time, const ports::RenderTarget& output_target,
                             double observed_gpu_ms) {
  const StepResult step = director_.step(time, output_target, observed_gpu_ms);
  ++frames_rendered_;
  audio_samples_consumed_ += step.audio_samples_consumed;
  return true;
}

} // namespace spectrae::app
