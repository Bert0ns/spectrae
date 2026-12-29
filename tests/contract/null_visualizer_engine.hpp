#pragma once

#include "ports/i_visualizer_engine.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace spectrae::contract {

// Minimal headless reference engine used by unit and contract tests.
class NullVisualizerEngine final : public ports::IVisualizerEngine {
public:
  explicit NullVisualizerEngine(bool supports_mesh_size = true)
      : supports_mesh_size_(supports_mesh_size) {}

  [[nodiscard]] ports::EngineCapabilities capabilities() const override {
    return ports::EngineCapabilities{"null", false, supports_mesh_size_};
  }

  void submit_audio(const core::AudioFrame& frame) override {
    audio_submissions_ += 1;
    audio_samples_submitted_ += frame.interleaved_pcm.size();
    last_audio_.assign(frame.interleaved_pcm.begin(), frame.interleaved_pcm.end());
  }

  bool load_preset(const ports::PresetRef& preset, const ports::Transition& transition) override {
    if (preset.id.empty() || preset.path.empty() || preset.path == "invalid") {
      return false;
    }
    loaded_presets_.push_back(preset.id);
    last_transition_seconds_ = transition.duration_seconds;
    return true;
  }

  void prepare_preset(const ports::PresetRef& preset) override {
    prepared_presets_.push_back(preset.id);
  }

  void render_frame(const core::FrameTime& time, const ports::RenderTarget& target) override {
    ++frames_rendered_;
    last_frame_time_ = time;
    last_target_ = target;
  }

  void set_mesh_size(std::uint32_t width, std::uint32_t height) override {
    mesh_w_ = width;
    mesh_h_ = height;
    mesh_updates_.emplace_back(width, height);
  }

  void set_bass_reaction_percent(int percent) override {
    bass_reaction_percent_ = percent;
  }

  void set_catch_up(bool allowed) override {
    catch_up_ = allowed;
  }

  [[nodiscard]] bool catch_up() const {
    return catch_up_;
  }

  [[nodiscard]] int bass_reaction_percent() const {
    return bass_reaction_percent_;
  }

  [[nodiscard]] std::uint64_t audio_submissions() const {
    return audio_submissions_;
  }

  [[nodiscard]] std::uint64_t audio_samples_submitted() const {
    return audio_samples_submitted_;
  }

  [[nodiscard]] const std::vector<float>& last_audio() const {
    return last_audio_;
  }

  [[nodiscard]] std::uint64_t frames_rendered() const {
    return frames_rendered_;
  }

  [[nodiscard]] const std::vector<std::string>& loaded_presets() const {
    return loaded_presets_;
  }

  [[nodiscard]] const std::vector<std::string>& prepared_presets() const {
    return prepared_presets_;
  }

  [[nodiscard]] double last_transition_seconds() const {
    return last_transition_seconds_;
  }

  [[nodiscard]] core::FrameTime last_frame_time() const {
    return last_frame_time_;
  }

  [[nodiscard]] ports::RenderTarget last_target() const {
    return last_target_;
  }

  [[nodiscard]] std::uint32_t mesh_w() const {
    return mesh_w_;
  }

  [[nodiscard]] std::uint32_t mesh_h() const {
    return mesh_h_;
  }

  [[nodiscard]] const std::vector<std::pair<std::uint32_t, std::uint32_t>>& mesh_updates() const {
    return mesh_updates_;
  }

private:
  bool supports_mesh_size_ = true;
  bool catch_up_ = true;
  int bass_reaction_percent_ = 100;
  std::uint64_t audio_submissions_ = 0;
  std::uint64_t audio_samples_submitted_ = 0;
  std::vector<float> last_audio_;
  std::uint64_t frames_rendered_ = 0;
  std::vector<std::string> loaded_presets_;
  std::vector<std::string> prepared_presets_;
  double last_transition_seconds_ = 0.0;
  core::FrameTime last_frame_time_{};
  ports::RenderTarget last_target_{};
  std::uint32_t mesh_w_ = 0;
  std::uint32_t mesh_h_ = 0;
  std::vector<std::pair<std::uint32_t, std::uint32_t>> mesh_updates_;
};

} // namespace spectrae::contract
