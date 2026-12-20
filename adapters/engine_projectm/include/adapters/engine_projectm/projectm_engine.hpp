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
};

// Renders MilkDrop .milk presets through libprojectM v4 (patched for FBO targets, injected frame
// time, and seedable randomness; see third_party/patches). projectM's own preset rotation is
// locked: presets change only through load_preset().
//
// libprojectM is created on the first load_preset() or render_frame(), so the render thread's
// GLES 3.0 context must be current for every call except capabilities(), submit_audio(), and
// set_mesh_size(), and for destruction. Output depends only on the submitted PCM, the FrameTime
// sequence, the presets, the seed, and the target size. Unlike NativeShaderEngine, every
// render_frame() advances the preset's feedback buffers.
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
  // Mono and stereo pass through; extra channels are dropped. Non-finite samples become 0. Of the
  // audio submitted before libprojectM exists (before the first load_preset or render_frame), only
  // the newest block is kept, for the first frame.
  void submit_audio(const core::AudioFrame& frame) override;
  // Returns false if the path is empty or missing, or projectM fails to parse the preset. A
  // positive, finite transition duration cross-fades; anything else is a hard cut.
  bool load_preset(const ports::PresetRef& preset, const ports::Transition& transition) override;
  // Negative or non-finite time.seconds renders as 0. A non-finite or non-positive delta_seconds
  // keeps the previous FPS; otherwise 1 / delta_seconds is clamped to [1, 1000] FPS.
  // Throws std::runtime_error if libprojectM cannot be created or a GL call fails.
  void render_frame(const core::FrameTime& time, const ports::RenderTarget& target) override;
  void set_mesh_size(std::uint32_t width, std::uint32_t height) override;
  // Scales the "bass" and "bass_att" values presets read to 1 + (value - 1) * percent / 100, after
  // libprojectM has normalized them: 0% pins them to 1 (no bass), 100% leaves them untouched
  // (identical frames), 200% doubles every swing. libprojectM divides bass by its own recent
  // average, which would cancel a filter on the audio, so this acts on the result instead.
  void set_bass_reaction_percent(int percent) override;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace spectrae::adapters::engine_projectm
