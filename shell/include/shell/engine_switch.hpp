#pragma once

#include "core/audio_features.hpp"
#include "ports/i_visualizer_engine.hpp"

#include <cstdint>
#include <memory>
#include <vector>

namespace spectrae::shell {

// Plays the app's own visuals (ids starting with "native:") next to the MilkDrop presets as one
// engine, so the director and the UI treat them all alike. Loading a preset shows the engine that
// draws it. The other engine keeps its state, and the time of the MilkDrop one stands still
// meanwhile.
class EngineSwitch final : public ports::IVisualizerEngine {
public:
  EngineSwitch(std::unique_ptr<ports::IVisualizerEngine> milkdrop,
               std::unique_ptr<ports::IVisualizerEngine> native);

  // Of the MilkDrop engine, so the director always knows about the mesh size.
  [[nodiscard]] ports::EngineCapabilities capabilities() const override {
    return milkdrop_->capabilities();
  }
  void submit_audio(const core::AudioFrame& frame) override;
  // A change between the engines is a cut: neither can blend with the other.
  bool load_preset(const ports::PresetRef& preset, const ports::Transition& transition) override;
  void prepare_preset(const ports::PresetRef& preset) override;
  void render_frame(const core::FrameTime& time, const ports::RenderTarget& target) override;
  void set_mesh_size(std::uint32_t width, std::uint32_t height) override;
  void set_bass_reaction_percent(int percent) override;
  void set_catch_up(bool allowed) override;

  [[nodiscard]] bool native_shown() const {
    return shown_ == native_.get();
  }
  // How often the engine on screen changed. Frame costs measured before a change say nothing about
  // the engine after it.
  [[nodiscard]] std::uint64_t switches() const {
    return switches_;
  }

private:
  [[nodiscard]] ports::IVisualizerEngine& engine_for(const ports::PresetRef& preset) const;

  std::unique_ptr<ports::IVisualizerEngine> milkdrop_;
  std::unique_ptr<ports::IVisualizerEngine> native_;
  ports::IVisualizerEngine* shown_;
  ports::IVisualizerEngine* prepared_ = nullptr;
  std::uint64_t switches_ = 0;
  bool loaded_ = false;
  // The newest audio, for the engine a switch brings back: its first frame would be silent.
  std::vector<float> pcm_;
  std::uint32_t sample_rate_ = 0;
  std::uint32_t channels_ = 0;
  // The MilkDrop engine's time is the director's minus the time it was away.
  double milkdrop_seconds_ = 0.0;
  double away_seconds_ = 0.0;
  bool returning_ = false;
};

} // namespace spectrae::shell
