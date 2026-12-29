#pragma once

#include "app/adaptive_resolution_governor.hpp"
#include "core/audio_features.hpp"
#include "core/bass_shelf.hpp"
#include "core/clock.hpp"
#include "core/preset_catalog.hpp"
#include "core/scheduler.hpp"
#include "ports/i_audio_source.hpp"
#include "ports/i_frame_sink.hpp"
#include "ports/i_rng.hpp"
#include "ports/i_visualizer_engine.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::app {

struct DirectorConfig {
  core::SchedulerConfig scheduler{};
  GovernorConfig governor{};
  std::size_t fft_size = 1024;
  std::size_t audio_chunk_frames = 1024;
  std::uint64_t seed = 0;
  // Plays, even if it is hidden, while the user hid or skips every preset that works. Empty: the
  // engine then keeps drawing what it last had, and no preset is current.
  std::string last_resort_id{};
};

struct StepResult {
  std::size_t audio_samples_consumed = 0;
  bool preset_loaded = false;
  bool mesh_updated = false;
  ResolutionDecision resolution{};
};

// Orchestrates audio analysis, Auto-DJ preset scheduling, adaptive resolution governing, and
// per-frame engine rendering. What the user likes, hides, and imports is up to UserLibrary.
class Director {
public:
  // `catalog` must outlive the director, which only marks presets broken in it.
  Director(core::PresetCatalog& catalog, ports::IAudioSource* audio_source,
           ports::IVisualizerEngine* engine, ports::IFrameSink* frame_sink = nullptr,
           ports::IRng* rng = nullptr, DirectorConfig config = {});

  Director(const Director&) = delete;
  Director& operator=(const Director&) = delete;
  Director(Director&&) = delete;
  Director& operator=(Director&&) = delete;

  // Refreshes cached audio source info and engine capabilities outside the per-frame render path.
  void refresh_device_info();

  // Executes one deterministic frame step. app/ performs no GL readback itself; callers may pass
  // rendered_rgba (tightly packed RGBA8 matching internal target dimensions) to forward to
  // IFrameSink, otherwise IFrameSink::consume is not called.
  StepResult step(const core::FrameTime& time, const ports::RenderTarget& output_target,
                  double observed_gpu_ms = 0.0, std::span<const std::uint8_t> rendered_rgba = {});

  // One frame while an opaque screen covers the visual: reads and analyzes sound and keeps the
  // schedule's time, but draws nothing and tells the governor nothing. The first preset is not
  // picked before the visual shows. Returns the audio samples consumed.
  std::size_t step_covered(const core::FrameTime& time);

  bool next_preset();
  bool previous_preset();
  bool select_preset(std::string_view preset_id);
  // Changes away from the current preset if the user hid it. With nothing left to pick, the last
  // resort plays, or no preset is current.
  void leave_hidden_preset();
  // Optional callback invoked when a preset fails to load or render (marked broken in memory, never
  // deleted).
  void set_on_preset_broken(std::function<void(const core::PresetMetadata&)> callback);
  // Marks the current preset broken in memory for this session only and cuts to the next playable
  // preset.
  bool skip_broken_current();
  bool toggle_lock();

  // Chooses what automatic changes and next_preset() pick from, and switches at once when the
  // current preset is outside the pool, even while locked. Returns false and changes nothing if
  // the pool has no eligible preset.
  bool set_pool(core::PlaybackPool pool);
  [[nodiscard]] core::PlaybackPool pool() const;

  // Leaves flashing presets (core::is_flashing) out of automatic changes, next_preset(), and
  // previous_preset(). Turning it on replaces a flashing current preset at once, without a blend
  // and even while locked. select_preset() still plays them.
  void set_skip_flashing(bool skip);
  [[nodiscard]] bool skip_flashing() const;

  // See the core::Scheduler methods of the same names.
  void set_auto_advance_seconds(double seconds);
  [[nodiscard]] double auto_advance_seconds() const;
  [[nodiscard]] std::optional<double> seconds_until_next() const;
  void set_paused(bool paused);
  [[nodiscard]] bool is_paused() const;

  // How strongly bass drives the visuals, see core::BassShelf and
  // ports::IVisualizerEngine::set_bass_reaction_percent().
  void set_bass_reaction_percent(int percent);
  [[nodiscard]] int bass_reaction_percent() const;

  // See AdaptiveResolutionGovernor. The host does the limiting (FramePacer).
  void set_frame_limit_fps(int fps);

  [[nodiscard]] bool is_locked() const;
  [[nodiscard]] const core::PresetMetadata* current_preset() const;
  [[nodiscard]] const core::SpectrumSnapshot& latest_spectrum() const;
  [[nodiscard]] ResolutionDecision latest_resolution() const;
  // When the last rendered step crossed a blend boundary, discard any frame timings still
  // held by the host or in flight on the GPU. Call on the render thread after step().
  [[nodiscard]] bool frame_cost_invalidated() const {
    return frame_cost_invalidated_;
  }
  // The sub-rectangle (from the bottom-left corner) of an output target that step() rendered into
  // at the current scale, so the host can upscale it to the swapchain.
  [[nodiscard]] Dimensions internal_dimensions(std::uint32_t output_w,
                                               std::uint32_t output_h) const;
  [[nodiscard]] const core::PresetCatalog& catalog() const;
  [[nodiscard]] std::uint64_t presets_loaded() const;

private:
  // The time since audio was last read, once it is worth a block; empty for the frames in between.
  std::optional<double> block_seconds(const core::FrameTime& time);
  std::size_t consume_audio(double seconds);
  // next_preset() without the blend, which would keep the current preset on screen for its length.
  bool cut_to_next();
  // When the scheduler has nothing left to play, switches to the last resort, or to no preset.
  // step() picks again as soon as a preset may play.
  void leave_stopped_preset();
  // Hands the last resort back to the scheduler once it is not hidden, so its time and Stay count.
  void adopt_last_resort();
  bool try_load_single(const core::PresetChange& change);
  bool apply_preset_change(const core::PresetChange& initial_change,
                           bool fallback_to_previous = false);
  // Tells the engine which preset comes next if nobody chooses another one.
  void prepare_next_preset();
  bool sync_mesh_size(const ResolutionDecision& decision);

  ports::IAudioSource* audio_source_ = nullptr;
  ports::IVisualizerEngine* engine_ = nullptr;
  ports::IFrameSink* frame_sink_ = nullptr;

  core::PresetCatalog& catalog_;
  core::Scheduler scheduler_;
  core::BassShelf bass_shelf_;
  core::AudioAnalyzer analyzer_;
  AdaptiveResolutionGovernor governor_;

  std::size_t audio_chunk_frames_ = 1024;
  double last_render_seconds_ = 0.0;
  double crossfade_end_seconds_ = 0.0;
  double pending_block_seconds_ = 0.0;
  double pending_cost_ms_ = 0.0; // The highest since the last governor sample.
  bool frame_cost_invalidated_ = false;
  bool catch_up_ = true; // As the engine knows it.
  std::uint32_t audio_sample_rate_ = 48000U;
  std::uint32_t audio_channels_ = 2U;
  bool supports_mesh_size_ = false;
  std::vector<float> audio_scratch_;
  std::string last_resort_id_;
  std::string active_preset_id_;
  std::uint32_t last_mesh_w_ = 0;
  std::uint32_t last_mesh_h_ = 0;
  std::uint64_t presets_loaded_ = 0;
  bool next_changed_ = false; // The next pick can be another one than the engine was told.
  std::uint64_t next_catalog_revision_ = 0;
  std::optional<ports::PresetRef> last_prepared_preset_;
  std::function<void(const core::PresetMetadata&)> on_preset_broken_;
};

} // namespace spectrae::app
