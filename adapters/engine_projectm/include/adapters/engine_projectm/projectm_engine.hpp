#pragma once

#include "ports/i_visualizer_engine.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace spectrae::adapters::engine_projectm {

struct ProjectMConfig {
  // Seeds every random value libprojectM draws (hue offsets, noise textures, shader rand, the
  // expression rand()). Reapplied before each preset load, so a preset looks the same no matter
  // what played before it.
  std::uint32_t rng_seed = 1;
  // Per-vertex mesh resolution; projectM clamps it to [8, 300] and rounds odd values up.
  std::uint32_t mesh_width = 48;
  std::uint32_t mesh_height = 32;
  // Directories searched for the textures presets sample by name.
  std::vector<std::string> texture_search_paths;
  // Optional diagnostic hook called when a preset fails to load or compile.
  std::function<void(std::string_view preset, std::string_view reason)> on_preset_error;
  // Optional hooks called on the background preparation worker (for deterministic tests).
  // `on_prepare_start` runs just before reading/translating `path`; `on_prepare_done` runs after
  // publishing or discarding the result (`ready` is true if stored for the engine).
  std::function<void(std::string_view path)> on_prepare_start;
  std::function<void(std::string_view path, bool ready)> on_prepare_done;
};

// Renders MilkDrop .milk presets through libprojectM v4 (patched for FBO targets, injected frame
// time, seedable randomness, bass scaling, and loading in two parts; see third_party/patches).
// projectM's own preset rotation is locked: presets change only through load_preset().
//
// libprojectM is created on the first load_preset() or render_frame(), so the render thread's
// GLES 3.0 context must be current for every call except capabilities(), submit_audio(),
// set_mesh_size(), and set_bass_reaction_percent(), and for destruction. Output depends only on the
// submitted PCM, the FrameTime sequence, the presets, the seed, the target size, and the bass
// reaction.
//
// MilkDrop feeds each picture into the next, so how fast a preset moves and fades depends on how
// many steps it runs. The engine runs 60 per second at any frame rate: frames above 60 fps that
// fall between two steps show a mix of both.
//
// libprojectM draws its randomness from the C library rand(), so this engine calls std::srand().
// Do not drive two engines on interleaved threads.
class ProjectMEngine final : public ports::IVisualizerEngine {
public:
  explicit ProjectMEngine(ProjectMConfig config = {});
  ~ProjectMEngine() override;
  ProjectMEngine(const ProjectMEngine&) = delete;
  ProjectMEngine& operator=(const ProjectMEngine&) = delete;

  [[nodiscard]] ports::EngineCapabilities capabilities() const override;
  // Mono and stereo pass through; extra channels are dropped. Non-finite samples become 0. The next
  // step hears it; of what comes before one, only the newest 4096 samples per channel are kept.
  void submit_audio(const core::AudioFrame& frame) override;
  // Returns false if the path is empty or missing, or projectM fails to parse the preset. A
  // positive, finite transition duration cross-fades; anything else is a hard cut.
  bool load_preset(const ports::PresetRef& preset, const ports::Transition& transition) override;
  // Reads the file and translates its enabled shaders on a background worker. Has no effect before
  // libprojectM is created. An empty path clears any queued or ready work. Unchanged hints (same
  // path and file version) keep existing work; destroying the engine cancels and discards results
  // immediately without blocking the render thread.
  void prepare_preset(const ports::PresetRef& preset) override;
  // Runs as many steps as core::StepPacer asks for, which can be none, and draws the picture for
  // this moment. Negative or non-finite time.seconds renders as 0. A non-finite or non-positive
  // delta_seconds counts as another frame at the same rate; others are clamped to [1 ms, 1 s].
  // Throws std::runtime_error if libprojectM cannot be created or a GL call fails.
  void render_frame(const core::FrameTime& time, const ports::RenderTarget& target) override;
  void set_mesh_size(std::uint32_t width, std::uint32_t height) override;
  // Scales how far the bass and bass_att values that presets read swing around 1: not at all at 0%,
  // twice as far at 200%. Clamped to the range of UserSettings::bass_reaction_percent.
  void set_bass_reaction_percent(int percent) override;
  // While allowed, which is the default, a frame below 60 fps may run two steps.
  void set_catch_up(bool allowed) override;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace spectrae::adapters::engine_projectm
