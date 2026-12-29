#pragma once

#include "core/clock.hpp"
#include "core/preset_catalog.hpp"
#include "core/wav.hpp"
#include "ports/i_audio_source.hpp"
#include "ports/i_clock.hpp"
#include "ports/i_preset_repository.hpp"
#include "ports/i_visualizer_engine.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace spectrae::shell {

// A fixed, read-only preset list (the built-in native presets or the MilkDrop fixtures).
class BuiltinPresetRepository final : public ports::IPresetRepository {
public:
  explicit BuiltinPresetRepository(std::vector<core::PresetMetadata> presets)
      : presets_(std::move(presets)) {}

  std::vector<core::PresetMetadata> list_presets() override {
    return presets_;
  }
  std::optional<std::string> read_preset_text(std::string_view id) override;

private:
  std::vector<core::PresetMetadata> presets_;
};

// Spectrum bars, the one visual the app draws itself next to the MilkDrop presets.
inline constexpr std::string_view kSpectrumBarsId = "native:spectrum_bars";

[[nodiscard]] core::PresetMetadata spectrum_bars_preset();

// NativeShaderEngine's presets, Spectrum bars first; the id doubles as the path.
[[nodiscard]] std::vector<core::PresetMetadata> native_builtin_presets();

// Every *.milk file directly in `dir`, sorted by file name, with absolute paths.
[[nodiscard]] std::vector<core::PresetMetadata> milk_presets_in(const std::filesystem::path& dir);

// `exe_dir`/presets/manifest.json when it exists: the pack a release archive ships.
[[nodiscard]] std::optional<std::filesystem::path>
bundled_manifest(const std::filesystem::path& exe_dir);

// Wraps a repository whose preset paths are relative (manifest.json) and resolves them against
// `base_dir`, so engines can open them. Absolute paths pass through.
class PathResolvingRepository final : public ports::IPresetRepository {
public:
  PathResolvingRepository(std::unique_ptr<ports::IPresetRepository> inner,
                          std::filesystem::path base_dir)
      : inner_(std::move(inner)), base_dir_(std::move(base_dir)) {}

  std::vector<core::PresetMetadata> list_presets() override;
  std::optional<std::string> read_preset_text(std::string_view id) override {
    return inner_->read_preset_text(id);
  }
  bool save_preference(std::string_view id, bool favorite, bool banned) override {
    return inner_->save_preference(id, favorite, banned);
  }
  bool save_preferences(std::span<const core::PresetMetadata> presets) override {
    return inner_->save_preferences(presets);
  }
  bool save_thumbnail(std::string_view id, std::string_view thumbnail) override {
    return inner_->save_thumbnail(id, thumbnail);
  }

private:
  std::unique_ptr<ports::IPresetRepository> inner_;
  std::filesystem::path base_dir_;
};

// Replays a finite clip forever (WAV files and synthetic audio in the live window and selftest).
class LoopingAudioSource final : public ports::IAudioSource {
public:
  explicit LoopingAudioSource(std::unique_ptr<ports::MemoryAudioSource> clip)
      : clip_(std::move(clip)) {}

  [[nodiscard]] ports::AudioSourceInfo info() const override {
    return clip_->info();
  }
  std::size_t read(std::span<float> out) override;

private:
  std::unique_ptr<ports::MemoryAudioSource> clip_;
};

// Passes reads through and counts what the render thread received (window telemetry).
class MeteredAudioSource final : public ports::IAudioSource {
public:
  explicit MeteredAudioSource(ports::IAudioSource& inner) : inner_(inner) {}

  [[nodiscard]] ports::AudioSourceInfo info() const override {
    return inner_.info();
  }
  std::size_t read(std::span<float> out) override;

  [[nodiscard]] std::uint64_t samples() const {
    return samples_;
  }
  [[nodiscard]] std::uint64_t nonzero_samples() const {
    return nonzero_samples_;
  }
  [[nodiscard]] float peak() const {
    return peak_;
  }

private:
  ports::IAudioSource& inner_;
  std::uint64_t samples_ = 0;
  std::uint64_t nonzero_samples_ = 0;
  float peak_ = 0.0F;
};

// Time spent inside an engine, summed over every MeteredEngine that shares it.
struct EngineWork {
  std::uint64_t preset_loads = 0; // Failed ones included.
  double load_ms = 0.0;
  double render_ms = 0.0; // CPU time only.
};

// Passes every call through and times the preset loads and frames, so the phone selftest can tell
// which slow frames they caused. `work` must outlive the engine.
class MeteredEngine final : public ports::IVisualizerEngine {
public:
  MeteredEngine(std::unique_ptr<ports::IVisualizerEngine> inner, EngineWork& work)
      : inner_(std::move(inner)), work_(work) {}

  [[nodiscard]] ports::EngineCapabilities capabilities() const override {
    return inner_->capabilities();
  }
  void submit_audio(const core::AudioFrame& frame) override {
    inner_->submit_audio(frame);
  }
  bool load_preset(const ports::PresetRef& preset, const ports::Transition& transition) override;
  void prepare_preset(const ports::PresetRef& preset) override {
    inner_->prepare_preset(preset);
  }
  void render_frame(const core::FrameTime& time, const ports::RenderTarget& target) override;
  void set_mesh_size(std::uint32_t width, std::uint32_t height) override {
    inner_->set_mesh_size(width, height);
  }
  void set_bass_reaction_percent(int percent) override {
    inner_->set_bass_reaction_percent(percent);
  }
  void set_catch_up(bool allowed) override {
    inner_->set_catch_up(allowed);
  }

private:
  std::unique_ptr<ports::IVisualizerEngine> inner_;
  EngineWork& work_;
};

// A deterministic 120 BPM click track over a 55 Hz bass line, so beats and low bands both move.
[[nodiscard]] core::WavData make_synthetic_audio(double duration_seconds);

// Switches between a live audio source and a looping 120 BPM demo beat without rebuilding sessions
// or modifying stored settings. Render-thread only.
class DemoAudioSource final : public ports::IAudioSource {
public:
  explicit DemoAudioSource(ports::IAudioSource* live, double clip_seconds = 8.0);

  void set_live(ports::IAudioSource* live);
  void set_demo(bool enabled);
  [[nodiscard]] bool demo() const noexcept {
    return demo_;
  }

  [[nodiscard]] ports::AudioSourceInfo info() const override;
  std::size_t read(std::span<float> out) override;

private:
  ports::IAudioSource* live_ = nullptr;
  bool demo_ = false;
  LoopingAudioSource clip_;
};

// Wall milliseconds since `start`.
[[nodiscard]] double elapsed_ms(std::chrono::steady_clock::time_point start);

// Real frame time for the interactive window. Deltas are clamped to [0, 0.25] s so a stalled
// frame (window drag, breakpoint) produces a single clamped step instead of a catch-up burst.
class SteadyClock final : public ports::IClock {
public:
  using TimePoint = std::chrono::steady_clock::time_point;
  static constexpr double kMaxDeltaSeconds = 0.25;

  SteadyClock();
  explicit SteadyClock(TimePoint start);
  core::FrameTime tick() override;
  // Deterministic entry point for tests: advances from the previous tick time to `now`.
  core::FrameTime tick_at(TimePoint now);

private:
  TimePoint last_tick_;
  core::FrameTime current_{};
};

// The frame cost fed to the adaptive resolution governor without stalling the GPU: the larger of
// the CPU time of the engine tick (projectM evaluates its equations on the CPU) and the GPU time of
// the newest measured frame (GpuFrameTimer). GPU results arrive a few frames late, so the newest
// one is held until the next replaces it.
class FrameCostTracker {
public:
  void add_gpu_sample(std::optional<double> gpu_ms);
  [[nodiscard]] double cost_ms(double cpu_ms) const;
  // Forgets the held GPU time. Pair it with GpuFrameTimer::discard_in_flight() whenever the GPU
  // work changes (render scale, engine), so results measured before it never count.
  void reset();

private:
  double gpu_ms_ = 0.0;
};

// The frame rate of the performance readout after a frame that took `delta_seconds`; 0 (a pause)
// changes nothing.
[[nodiscard]] double smoothed_fps(double fps, double delta_seconds);

// GpuFrameTimer's ring of timer queries without the GL calls, so the bookkeeping is testable:
// which slot the next frame uses, which slot to read next, and whether its result still counts.
class GpuQueryRing {
public:
  explicit GpuQueryRing(std::size_t slots) : slots_(slots) {}

  // The slot for the next frame's query, or nullopt when every slot is still in flight (that frame
  // goes unmeasured) or a query is already open.
  [[nodiscard]] std::optional<std::size_t> begin();
  // Closes the open query, if any.
  void end();
  [[nodiscard]] bool active() const {
    return active_;
  }
  // The oldest slot whose result has not been read yet.
  [[nodiscard]] std::optional<std::size_t> next_to_collect() const;
  // Marks that slot read; returns false when its result was discarded and must be ignored.
  bool collect();
  // Every query issued so far, the open one included, measured work that no longer counts: their
  // results are still drained but ignored. Queries begun later are unaffected.
  void discard_in_flight();

private:
  std::size_t slots_;
  std::uint64_t issued_ = 0;         // Queries begun so far.
  std::uint64_t collected_ = 0;      // Queries whose result was read.
  std::uint64_t discard_before_ = 0; // Results of queries issued before this are ignored.
  bool active_ = false;
};

// JSON value helpers shared by the host selftest reports: a quoted, escaped string, and a number
// with three decimals (null when not finite).
[[nodiscard]] std::string json_string(std::string_view text);
[[nodiscard]] std::string json_number(double value);

struct FramePercentiles {
  double p50_ms = 0.0;
  double p95_ms = 0.0;
  double p99_ms = 0.0;
};

// Nearest-rank percentiles; all zero for an empty sample.
[[nodiscard]] FramePercentiles frame_percentiles(std::vector<double> frame_ms);

struct SelftestReport {
  std::string version;
  std::string engine;
  std::string audio_source;
  std::string renderer;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint32_t frames_requested = 0;
  std::uint64_t frames_rendered = 0;
  std::uint64_t presets_loaded = 0;
  FramePercentiles timing;
  double final_scale = 1.0;
  std::uint64_t overlay_hidden_frames = 0;
  std::uint64_t overlay_visible_frames = 0;
  std::uint64_t overlay_drawn_frames = 0;
  std::uint64_t non_black_frames = 0;
  bool gl = false;
  bool starts_pure_fullscreen = false;
  bool escape_quits_when_hidden = false;
  std::uint32_t engine_switches = 0;
  std::vector<std::string> failures; // Filled by evaluate_selftest().
  std::string error;                 // An exception that aborted the run.
};

// Applies the pass/fail rules and fills `report.failures`; returns true when it passed.
bool evaluate_selftest(SelftestReport& report);

[[nodiscard]] std::string selftest_json(const SelftestReport& report);

// What a window run with --out measured on a real display. Purely informational: no pass or fail.
struct WindowReport {
  // Frames left out of the timings while shaders compile and capture starts.
  static constexpr std::uint64_t kWarmupFrames = 30;

  std::string engine; // The engine on screen at the end.
  std::string renderer;
  std::string gl_version;
  std::string audio_source;
  std::string audio_banner;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  double display_hz = 0.0;
  std::uint64_t frames_rendered = 0;
  std::uint64_t presets_loaded = 0;
  std::uint32_t engine_switches = 0;
  double min_scale = 1.0;
  double final_scale = 1.0;
  std::uint64_t overlay_visible_frames = 0;

  std::vector<double> frame_ms; // Present to present.
  std::vector<double> tick_ms;  // CPU time of the engine tick.
  std::vector<double> gpu_ms;   // GpuFrameTimer results; empty without timer queries.

  std::uint64_t audio_samples = 0;
  std::uint64_t audio_nonzero_samples = 0;
  double audio_peak = 0.0;
  double max_spectrum_rms = 0.0;
  std::uint64_t beats = 0;

  // Small readbacks of the visualization, without the overlay.
  std::uint32_t video_samples = 0;
  std::uint32_t non_black_samples = 0;
  double max_motion = 0.0; // Largest mean absolute difference between two samples, in [0, 1].

  // Call once per presented frame; the first kWarmupFrames only count as rendered.
  void add_frame(double interval_ms, double cpu_ms, std::optional<double> gpu);
};

[[nodiscard]] std::string window_json(const WindowReport& report);

} // namespace spectrae::shell
