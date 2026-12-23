#include "hosts/desktop/engine_switch.hpp"

#include <string_view>
#include <utility>

namespace spectrae::hosts::desktop {

EngineSwitch::EngineSwitch(std::unique_ptr<ports::IVisualizerEngine> milkdrop,
                           std::unique_ptr<ports::IVisualizerEngine> native)
    : milkdrop_(std::move(milkdrop)), native_(std::move(native)), shown_(milkdrop_.get()) {}

void EngineSwitch::submit_audio(const core::AudioFrame& frame) {
  pcm_.assign(frame.interleaved_pcm.begin(), frame.interleaved_pcm.end());
  sample_rate_ = frame.sample_rate;
  channels_ = frame.channels;
  shown_->submit_audio(frame);
}

bool EngineSwitch::load_preset(const ports::PresetRef& preset,
                               const ports::Transition& transition) {
  const bool native = std::string_view(preset.id).starts_with("native:");
  ports::IVisualizerEngine* const next = native ? native_.get() : milkdrop_.get();
  if (next == shown_) {
    const bool ok = next->load_preset(preset, transition);
    loaded_ = loaded_ || ok;
    return ok;
  }
  if (!pcm_.empty()) {
    next->submit_audio({pcm_, sample_rate_, channels_});
  }
  if (!next->load_preset(preset, {})) {
    return false;
  }
  shown_ = next;
  returning_ = !native;
  switches_ += loaded_ ? 1U : 0U; // The first preset replaces nothing.
  loaded_ = true;
  return true;
}

void EngineSwitch::render_frame(const core::FrameTime& time, const ports::RenderTarget& target) {
  if (native_shown()) {
    native_->render_frame(time, target);
    return;
  }
  if (std::exchange(returning_, false)) {
    away_seconds_ = time.seconds - time.delta_seconds - milkdrop_seconds_;
  }
  core::FrameTime own = time;
  own.seconds -= away_seconds_;
  milkdrop_seconds_ = own.seconds;
  milkdrop_->render_frame(own, target);
}

void EngineSwitch::set_mesh_size(std::uint32_t width, std::uint32_t height) {
  milkdrop_->set_mesh_size(width, height);
  native_->set_mesh_size(width, height);
}

void EngineSwitch::set_bass_reaction_percent(int percent) {
  milkdrop_->set_bass_reaction_percent(percent);
  native_->set_bass_reaction_percent(percent);
}

void EngineSwitch::set_catch_up(bool allowed) {
  milkdrop_->set_catch_up(allowed);
  native_->set_catch_up(allowed);
}

} // namespace spectrae::hosts::desktop
