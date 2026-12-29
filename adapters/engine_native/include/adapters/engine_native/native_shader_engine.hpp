#pragma once

#include "ports/i_visualizer_engine.hpp"

#include <memory>
#include <string_view>

namespace spectrae::adapters::engine_native {

// A spectrum visualizer drawn as one fullscreen triangle, in GLSL that builds on both OpenGL ES 3.0
// and OpenGL 3.3 Core. It draws into whatever framebuffer the host passes, so the same code runs on
// headless EGL, SDL3 desktop, and Android.
//
// Output depends only on the submitted PCM, the FrameTime, the preset, and the target size.
// render_frame() does not change engine state, so rendering the same frame twice gives the same
// pixels. GL objects are created on the first render_frame(); the engine must be destroyed while
// that context is still current.
class NativeShaderEngine final : public ports::IVisualizerEngine {
public:
  static constexpr std::string_view kSpectrumBars = "native:spectrum_bars";
  static constexpr std::string_view kRadialWave = "native:radial_wave";

  NativeShaderEngine();
  ~NativeShaderEngine() override;
  NativeShaderEngine(const NativeShaderEngine&) = delete;
  NativeShaderEngine& operator=(const NativeShaderEngine&) = delete;

  [[nodiscard]] ports::EngineCapabilities capabilities() const override;
  void submit_audio(const core::AudioFrame& frame) override;
  // Accepts kSpectrumBars and kRadialWave; any other id returns false. Transitions are hard cuts.
  bool load_preset(const ports::PresetRef& preset, const ports::Transition& transition) override;
  void prepare_preset(const ports::PresetRef& /*preset*/) override {} // Loading one is quick.
  // Throws std::runtime_error if the shader fails to compile or a GL call fails.
  void render_frame(const core::FrameTime& time, const ports::RenderTarget& target) override;
  // A fullscreen fragment shader has no mesh, so this is ignored.
  void set_mesh_size(std::uint32_t width, std::uint32_t height) override;
  // The submitted audio already carries the setting, so this is ignored.
  void set_bass_reaction_percent(int percent) override;
  // Does nothing: every frame is drawn from the time and the sound alone.
  void set_catch_up(bool allowed) override;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace spectrae::adapters::engine_native
