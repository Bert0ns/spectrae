#include "app/director.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <span>
#include <utility>

namespace spectrae::app {
namespace {

constexpr std::size_t kMaxAudioFramesPerStep = 4096;
constexpr std::size_t kMaxPresetLoadAttempts = 8;
// Above 160 fps several frames share one audio block and one governor sample. The energy of a
// shorter block follows the bass wave itself, which the beat detector would take for beats, and the
// governor counts its hold times in samples.
constexpr double kMinBlockSeconds = 1.0 / 160.0;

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
          std::clamp<std::size_t>(config.audio_chunk_frames, 1U, kMaxAudioFramesPerStep)),
      last_resort_id_(std::move(config.last_resort_id)) {
  if (repository_ != nullptr) {
    for (core::PresetMetadata& preset : repository_->list_presets()) {
      catalog_.add(std::move(preset));
    }
  }
  refresh_device_info();
}

void Director::refresh_device_info() {
  if (audio_source_ != nullptr) {
    const ports::AudioSourceInfo info = audio_source_->info();
    audio_sample_rate_ = info.sample_rate;
    audio_channels_ = std::max<std::uint32_t>(info.channels, 1U);
    const std::size_t max_samples =
        kMaxAudioFramesPerStep * static_cast<std::size_t>(audio_channels_);
    if (audio_scratch_.size() < max_samples) {
      audio_scratch_.resize(max_samples);
    }
    bass_shelf_.set_format(audio_sample_rate_, audio_channels_);
  }
  if (engine_ != nullptr) {
    supports_mesh_size_ = engine_->capabilities().supports_mesh_size;
  }
}

std::optional<double> Director::block_seconds(const core::FrameTime& time) {
  if (!(time.delta_seconds > 0.0)) {
    return 0.0;
  }
  pending_block_seconds_ += time.delta_seconds;
  if (pending_block_seconds_ < kMinBlockSeconds) {
    return std::nullopt;
  }
  return std::exchange(pending_block_seconds_, 0.0);
}

std::size_t Director::consume_audio(double seconds) {
  if (audio_source_ == nullptr) {
    return 0;
  }
  const std::size_t channels = static_cast<std::size_t>(audio_channels_);
  std::size_t desired_frames = audio_chunk_frames_;
  if (seconds > 0.0 && audio_sample_rate_ > 0U) {
    const double exact = static_cast<double>(audio_sample_rate_) * seconds;
    desired_frames =
        std::clamp<std::size_t>(static_cast<std::size_t>(std::max(1.0, std::floor(exact + 0.5))),
                                1U, kMaxAudioFramesPerStep);
  }
  const std::size_t desired_samples = desired_frames * channels;
  const std::size_t read_samples =
      audio_source_->read(std::span<float>(audio_scratch_.data(), desired_samples));
  if (read_samples > 0) {
    bass_shelf_.process(std::span<float>(audio_scratch_.data(), read_samples));
    const core::AudioFrame frame{std::span<const float>(audio_scratch_.data(), read_samples),
                                 audio_sample_rate_, audio_channels_};
    analyzer_.process(frame);
    if (engine_ != nullptr) {
      engine_->submit_audio(frame);
    }
  }
  return read_samples;
}

std::size_t Director::step_covered(const core::FrameTime& time) {
  const std::optional<double> block = block_seconds(time);
  const std::size_t samples = block ? consume_audio(*block) : 0U;
  // Not the first pick, which waits until a visual can be seen. Later, the schedule can be empty
  // because everything was hidden, and it picks again once visuals are back.
  if (presets_loaded_ > 0) {
    adopt_last_resort();
    if (const std::optional<core::PresetChange> change = scheduler_.update(time)) {
      apply_preset_change(*change);
    }
    leave_stopped_preset();
  }
  return samples;
}

StepResult Director::step(const core::FrameTime& time, const ports::RenderTarget& output_target,
                          double observed_gpu_ms, std::span<const std::uint8_t> rendered_rgba) {
  StepResult result{};
  const std::optional<double> block = block_seconds(time);
  result.audio_samples_consumed = block ? consume_audio(*block) : 0U;

  adopt_last_resort();
  if (const std::optional<core::PresetChange> change = scheduler_.update(time)) {
    result.preset_loaded = apply_preset_change(*change);
  }
  leave_stopped_preset();

  // Above 60 fps only some frames run an animation step, so of the frames that share a sample the
  // dearest counts. A cost of 0 means that the ones before it no longer do.
  pending_cost_ms_ = observed_gpu_ms > 0.0 ? std::max(pending_cost_ms_, observed_gpu_ms) : 0.0;
  const ResolutionDecision decision =
      (block && pending_cost_ms_ > 0.0)
          ? governor_.observe(static_cast<float>(std::exchange(pending_cost_ms_, 0.0)))
          : governor_.current();
  if (engine_ != nullptr && catch_up_ != governor_.catch_up()) {
    catch_up_ = governor_.catch_up();
    engine_->set_catch_up(catch_up_);
  }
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
  if (frame_sink_ != nullptr && internal_target.width > 0U && internal_target.height > 0U) {
    const std::size_t expected_bytes = static_cast<std::size_t>(internal_target.width) *
                                       static_cast<std::size_t>(internal_target.height) * 4U;
    if (rendered_rgba.size() == expected_bytes) {
      frame_sink_->consume(
          time, ports::FrameImage{internal_target.width, internal_target.height, rendered_rgba});
    }
  }

  return result;
}

bool Director::next_preset() {
  const std::optional<core::PresetChange> change = scheduler_.next();
  if (change && apply_preset_change(*change)) {
    return true;
  }
  leave_stopped_preset();
  return false;
}

bool Director::cut_to_next() {
  std::optional<core::PresetChange> change = scheduler_.next();
  if (change) {
    change->transition_seconds = 0.0;
    if (apply_preset_change(*change)) {
      return true;
    }
  }
  leave_stopped_preset();
  return false;
}

bool Director::previous_preset() {
  const std::optional<core::PresetChange> change = scheduler_.previous();
  if (!change) {
    return false;
  }
  return apply_preset_change(*change, /*fallback_to_previous=*/true);
}

bool Director::select_preset(std::string_view preset_id) {
  const std::optional<core::PresetChange> change = scheduler_.select_preset(preset_id);
  if (!change) {
    return false;
  }
  return apply_preset_change(*change);
}

bool Director::toggle_favorite() {
  const core::PresetMetadata* preset = current_preset();
  return preset != nullptr && set_favorite(preset->id, !preset->favorite);
}

bool Director::set_favorite(std::string_view id, bool favorite) {
  return catalog_.set_favorite(id, favorite) && save_preference(id);
}

bool Director::ban_current() {
  const core::PresetMetadata* preset = current_preset();
  if (preset == nullptr) {
    return false;
  }
  const std::string id = preset->id;
  return hide({&id, 1});
}

bool Director::hide(std::span<const std::string> ids) {
  bool saved = true;
  std::vector<core::PresetMetadata> changed;
  for (const std::string& id : ids) {
    catalog_.set_banned(id, true);
    if (const auto* preset = catalog_.find(id)) {
      changed.push_back(*preset);
    } else {
      saved = false;
    }
  }
  if (!changed.empty() && repository_ != nullptr) {
    saved = repository_->save_preferences(changed) && saved;
  }
  const core::PresetMetadata* current = current_preset();
  // With nothing to pick, next_preset() already left the hidden preset.
  if (current != nullptr && current->banned && !next_preset() && !scheduler_.current().empty()) {
    active_preset_id_.clear();
  }
  return saved;
}

bool Director::like(std::span<const std::string> ids) {
  bool saved = true;
  std::vector<core::PresetMetadata> changed;
  for (const std::string& id : ids) {
    if (catalog_.set_favorite(id, true)) {
      changed.push_back(*catalog_.find(id));
    } else {
      saved = false;
    }
  }
  if (!changed.empty() && repository_ != nullptr) {
    saved = repository_->save_preferences(changed) && saved;
  }
  return saved;
}

bool Director::unhide(std::string_view id) {
  const core::PresetMetadata* preset = catalog_.find(id);
  if (preset == nullptr || !preset->banned) {
    return false;
  }
  catalog_.set_banned(id, false);
  return save_preference(id);
}

bool Director::unhide_all() {
  std::vector<core::PresetMetadata> changed;
  for (const core::PresetMetadata& preset : catalog_.presets()) {
    if (preset.banned) {
      catalog_.set_banned(preset.id, false);
      changed.push_back(preset);
    }
  }
  return changed.empty() || repository_ == nullptr || repository_->save_preferences(changed);
}

std::size_t Director::hidden_count() const {
  const std::vector<core::PresetMetadata>& presets = catalog_.presets();
  return static_cast<std::size_t>(
      std::count_if(presets.begin(), presets.end(),
                    [](const core::PresetMetadata& preset) { return preset.banned; }));
}

std::size_t Director::liked_count() const {
  const std::vector<core::PresetMetadata>& presets = catalog_.presets();
  return static_cast<std::size_t>(
      std::count_if(presets.begin(), presets.end(), [](const core::PresetMetadata& preset) {
        return preset.favorite && !preset.banned && preset.tier != core::PresetTier::Blocked;
      }));
}

std::size_t Director::exportable_count() const {
  const std::vector<core::PresetMetadata>& presets = catalog_.presets();
  return static_cast<std::size_t>(
      std::count_if(presets.begin(), presets.end(), [](const core::PresetMetadata& preset) {
        return preset.favorite && !preset.banned && !preset.built_in &&
               preset.tier != core::PresetTier::Blocked;
      }));
}

void Director::add_imported(std::vector<core::PresetMetadata> presets) {
  if (engine_ != nullptr && !engine_->capabilities().supports_milkdrop_presets) {
    return;
  }
  for (core::PresetMetadata& preset : presets) {
    catalog_.add(std::move(preset));
  }
}

bool Director::set_preset_thumbnail(std::string_view id, std::string thumbnail) {
  if (!catalog_.set_thumbnail(id, thumbnail)) {
    return false;
  }
  if (repository_ != nullptr) {
    repository_->save_thumbnail(id, thumbnail);
  }
  return true;
}

void Director::set_on_preset_broken(std::function<void(const core::PresetMetadata&)> callback) {
  on_preset_broken_ = std::move(callback);
}

bool Director::skip_broken_current() {
  const core::PresetMetadata* preset = current_preset();
  if (preset == nullptr) {
    return false;
  }
  catalog_.set_broken(preset->id, true);
  if (on_preset_broken_) {
    on_preset_broken_(*preset);
  }
  if (!cut_to_next() && !scheduler_.current().empty()) {
    active_preset_id_.clear();
  }
  return current_preset() != nullptr; // True for the last resort too.
}

bool Director::set_pool(core::PlaybackPool pool) {
  if (!scheduler_.has_eligible_in(pool)) {
    return false;
  }
  scheduler_.set_pool(pool);
  // Before the first pick there is nothing to replace: the first step() picks inside the pool.
  if (!scheduler_.current().empty()) {
    const core::PresetMetadata* preset = current_preset();
    if (preset == nullptr || !scheduler_.may_pick(*preset, pool)) {
      next_preset();
    }
  }
  return true;
}

core::PlaybackPool Director::pool() const {
  return scheduler_.pool();
}

void Director::set_skip_flashing(bool skip) {
  if (skip == scheduler_.skip_flashing()) {
    return;
  }
  scheduler_.set_skip_flashing(skip);
  const core::PresetMetadata* preset = current_preset();
  if (!skip || preset == nullptr || !core::is_flashing(*preset)) {
    return;
  }
  cut_to_next();
}

bool Director::skip_flashing() const {
  return scheduler_.skip_flashing();
}

void Director::set_auto_advance_seconds(double seconds) {
  scheduler_.set_auto_advance_seconds(seconds);
}

double Director::auto_advance_seconds() const {
  return scheduler_.auto_advance_seconds();
}

std::optional<double> Director::seconds_until_next() const {
  return scheduler_.seconds_until_next();
}

void Director::set_paused(bool paused) {
  scheduler_.set_paused(paused);
}

bool Director::is_paused() const {
  return scheduler_.paused();
}

void Director::set_bass_reaction_percent(int percent) {
  bass_shelf_.set_percent(percent);
  if (engine_ != nullptr) {
    engine_->set_bass_reaction_percent(bass_shelf_.percent());
  }
}

void Director::set_frame_limit_fps(int fps) {
  governor_.set_frame_limit_fps(fps);
}

int Director::bass_reaction_percent() const {
  return bass_shelf_.percent();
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
  if (active_preset_id_.empty()) {
    return nullptr;
  }
  return catalog_.find(active_preset_id_);
}

const core::SpectrumSnapshot& Director::latest_spectrum() const {
  return analyzer_.snapshot();
}

ResolutionDecision Director::latest_resolution() const {
  return governor_.current();
}

Dimensions Director::internal_dimensions(std::uint32_t output_w, std::uint32_t output_h) const {
  return governor_.compute_internal_dimensions(output_w, output_h);
}

const core::PresetCatalog& Director::catalog() const {
  return catalog_;
}

std::uint64_t Director::presets_loaded() const {
  return presets_loaded_;
}

bool Director::save_preference(std::string_view id) {
  const core::PresetMetadata* preset = catalog_.find(id);
  return preset != nullptr &&
         (repository_ == nullptr ||
          repository_->save_preference(preset->id, preset->favorite, preset->banned));
}

void Director::leave_stopped_preset() {
  if (!scheduler_.current().empty()) {
    return;
  }
  const core::PresetMetadata* last_resort = catalog_.find(last_resort_id_);
  const bool playable =
      last_resort != nullptr && !last_resort->broken && scheduler_.emptied_by_user();
  if (playable && (active_preset_id_ == last_resort_id_ ||
                   try_load_single(core::PresetChange{last_resort_id_, 0.0}))) {
    return;
  }
  active_preset_id_.clear();
}

void Director::adopt_last_resort() {
  const core::PresetMetadata* preset = current_preset();
  if (preset != nullptr && preset->id == last_resort_id_ && !preset->banned &&
      scheduler_.current().empty()) {
    (void)scheduler_.select_preset(last_resort_id_); // Loaded already.
  }
}

bool Director::try_load_single(const core::PresetChange& change) {
  const core::PresetMetadata* preset = catalog_.find(change.preset_id);
  if (preset == nullptr) {
    return false;
  }
  if (engine_ != nullptr) {
    const ports::PresetRef ref{preset->id, preset->path};
    // After a stop the engine still holds the preset that may not play: cut instead of blending.
    const bool stopped = active_preset_id_.empty() && presets_loaded_ > 0;
    const ports::Transition transition{stopped ? 0.0 : change.transition_seconds};
    if (!engine_->load_preset(ref, transition)) {
      return false;
    }
  }
  active_preset_id_ = preset->id;
  ++presets_loaded_;
  return true;
}

bool Director::apply_preset_change(const core::PresetChange& initial_change,
                                   bool fallback_to_previous) {
  std::optional<core::PresetChange> current_change = initial_change;
  for (std::size_t attempt = 0; attempt < kMaxPresetLoadAttempts && current_change; ++attempt) {
    if (try_load_single(*current_change)) {
      return true;
    }
    // Exclude broken presets in memory so the scheduler advances rather than getting stuck.
    catalog_.set_broken(current_change->preset_id, true);
    if (on_preset_broken_) {
      if (const core::PresetMetadata* broken = catalog_.find(current_change->preset_id)) {
        on_preset_broken_(*broken);
      }
    }
    current_change = fallback_to_previous ? scheduler_.previous() : scheduler_.next();
    if (current_change) {
      current_change->transition_seconds = initial_change.transition_seconds;
    }
  }
  return false;
}

bool Director::sync_mesh_size(const ResolutionDecision& decision) {
  if (engine_ == nullptr || !supports_mesh_size_) {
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
