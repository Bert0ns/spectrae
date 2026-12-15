#include "app/director.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <utility>

namespace spectrae::app {
namespace {

constexpr std::size_t kMaxAudioFramesPerStep = 4096;

std::uint64_t resolve_seed(ports::IRng* rng, std::uint64_t fallback_seed) {
  return rng != nullptr ? rng->next_u64() : fallback_seed;
}

} // namespace

Director::Director(ports::IAudioSource* audio_source, ports::IVisualizerEngine* engine,
                   ports::IPresetRepository* repository, ports::IFrameSink* frame_sink,
                   ports::IRng* rng, DirectorConfig config)
    : audio_source_(audio_source), engine_(engine), repository_(repository),
      frame_sink_(frame_sink),
      scheduler_(catalog_, config.scheduler, resolve_seed(rng, config.seed)),
      analyzer_(config.fft_size), governor_(config.governor),
      audio_chunk_frames_(
          std::clamp<std::size_t>(config.audio_chunk_frames, 1U, kMaxAudioFramesPerStep)) {
  audio_scratch_.resize(audio_chunk_frames_ * 2U);
  if (repository_ != nullptr) {
    for (core::PresetMetadata& preset : repository_->list_presets()) {
      catalog_.add(std::move(preset));
    }
  }
}

StepResult Director::step(const core::FrameTime& time, const ports::RenderTarget& output_target,
                          double observed_gpu_ms) {
  StepResult result{};

  if (audio_source_ != nullptr) {
    const ports::AudioSourceInfo info = audio_source_->info();
    const std::size_t channels = std::max<std::uint32_t>(info.channels, 1U);
    std::size_t desired_frames = audio_chunk_frames_;
    if (time.delta_seconds > 0.0 && info.sample_rate > 0U) {
      const double exact = static_cast<double>(info.sample_rate) * time.delta_seconds;
      desired_frames =
          std::clamp<std::size_t>(static_cast<std::size_t>(std::max(1.0, std::floor(exact + 0.5))),
                                  1U, kMaxAudioFramesPerStep);
    }
    const std::size_t desired_samples = desired_frames * channels;
    if (audio_scratch_.size() < desired_samples) {
      audio_scratch_.resize(desired_samples);
    }
    const std::size_t read_samples =
        audio_source_->read(std::span<float>(audio_scratch_.data(), desired_samples));
    result.audio_samples_consumed = read_samples;
    if (read_samples > 0) {
      const core::AudioFrame frame{std::span<const float>(audio_scratch_.data(), read_samples),
                                   info.sample_rate, info.channels};
      analyzer_.process(frame);
      if (engine_ != nullptr) {
        engine_->submit_audio(frame);
      }
    }
  }

  if (const std::optional<core::PresetChange> change = scheduler_.update(time)) {
    result.preset_loaded = apply_preset_change(*change);
  }

  const ResolutionDecision decision = (observed_gpu_ms > 0.0)
                                          ? governor_.observe(static_cast<float>(observed_gpu_ms))
                                          : governor_.current();
  result.resolution = decision;
  result.mesh_updated = sync_mesh_size(decision);

  ports::RenderTarget internal_target = output_target;
  if (output_target.width > 0U && output_target.height > 0U) {
    const Dimensions dims =
        governor_.compute_internal_dimensions(output_target.width, output_target.height);
    internal_target.width = dims.width;
    internal_target.height = dims.height;
  }

  if (engine_ != nullptr) {
    engine_->render_frame(time, internal_target);
  }
  if (frame_sink_ != nullptr) {
    frame_sink_->consume(time,
                         ports::FrameImage{internal_target.width, internal_target.height, {}});
  }

  return result;
}

bool Director::next_preset() {
  const std::optional<core::PresetChange> change = scheduler_.next();
  if (!change) {
    return false;
  }
  return apply_preset_change(*change);
}

bool Director::previous_preset() {
  const std::optional<core::PresetChange> change = scheduler_.previous();
  if (!change) {
    return false;
  }
  return apply_preset_change(*change);
}

bool Director::toggle_favorite() {
  const core::PresetMetadata* preset = current_preset();
  if (preset == nullptr) {
    return false;
  }
  const std::string id = preset->id;
  const bool next_favorite = !preset->favorite;
  const bool banned = preset->banned;
  if (!catalog_.set_favorite(id, next_favorite)) {
    return false;
  }
  if (repository_ != nullptr) {
    repository_->save_preference(id, next_favorite, banned);
  }
  return true;
}

bool Director::ban_current() {
  const core::PresetMetadata* preset = current_preset();
  if (preset == nullptr) {
    return false;
  }
  const std::string id = preset->id;
  const bool favorite = preset->favorite;
  if (!catalog_.set_banned(id, true)) {
    return false;
  }
  if (repository_ != nullptr) {
    repository_->save_preference(id, favorite, true);
  }
  next_preset();
  return true;
}

bool Director::toggle_lock() {
  const bool next_locked = !scheduler_.locked();
  scheduler_.set_locked(next_locked);
  return next_locked;
}

bool Director::is_locked() const {
  return scheduler_.locked();
}

const core::PresetMetadata* Director::current_preset() const {
  if (scheduler_.current().empty()) {
    return nullptr;
  }
  return catalog_.find(scheduler_.current());
}

const core::SpectrumSnapshot& Director::latest_spectrum() const {
  return analyzer_.snapshot();
}

ResolutionDecision Director::latest_resolution() const {
  return governor_.current();
}

const core::PresetCatalog& Director::catalog() const {
  return catalog_;
}

std::uint64_t Director::presets_loaded() const {
  return presets_loaded_;
}

bool Director::apply_preset_change(const core::PresetChange& change) {
  const core::PresetMetadata* preset = catalog_.find(change.preset_id);
  if (preset == nullptr) {
    return false;
  }
  if (engine_ == nullptr) {
    ++presets_loaded_;
    return true;
  }
  const ports::PresetRef ref{preset->id, preset->path};
  const ports::Transition transition{change.transition_seconds};
  if (!engine_->load_preset(ref, transition)) {
    return false;
  }
  ++presets_loaded_;
  return true;
}

bool Director::sync_mesh_size(const ResolutionDecision& decision) {
  if (engine_ == nullptr || !engine_->capabilities().supports_mesh_size) {
    return false;
  }
  if (decision.mesh_w == last_mesh_w_ && decision.mesh_h == last_mesh_h_) {
    return false;
  }
  engine_->set_mesh_size(decision.mesh_w, decision.mesh_h);
  last_mesh_w_ = decision.mesh_w;
  last_mesh_h_ = decision.mesh_h;
  return true;
}

} // namespace spectrae::app
