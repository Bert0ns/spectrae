#pragma once

#include "core/audio_features.hpp"
#include "core/clock.hpp"

#include <cstdint>
#include <string>

namespace spectrae::ports {

struct EngineCapabilities {
  std::string name;
  bool supports_milkdrop_presets = false;
  bool supports_mesh_size = false;
  // True if the engine applies set_bass_reaction_percent() itself. The host then leaves the audio
  // it submits untouched instead of passing it through core::BassShelf.
  bool handles_bass_reaction = false;
};

struct PresetRef {
  std::string id;
  std::string path;
};

// How to blend from the current preset to the next one. Zero duration is a hard cut.
struct Transition {
  double duration_seconds = 0.0;
};

// An already-bound GL/GLES framebuffer object owned by the host.
struct RenderTarget {
  std::uint32_t framebuffer = 0;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
};

// A visualizer backend (projectM or the native engine). Called only from the render thread.
class IVisualizerEngine {
public:
  virtual ~IVisualizerEngine() = default;

  [[nodiscard]] virtual EngineCapabilities capabilities() const = 0;

  virtual void submit_audio(const core::AudioFrame& frame) = 0;

  // Returns false if the preset could not be loaded; the current preset keeps playing.
  virtual bool load_preset(const PresetRef& preset, const Transition& transition) = 0;

  virtual void render_frame(const core::FrameTime& time, const RenderTarget& target) = 0;

  // Per-vertex mesh resolution, lowered by the adaptive resolution governor on weak GPUs.
  virtual void set_mesh_size(std::uint32_t width, std::uint32_t height) = 0;

  // The "Reaction to bass" setting, 0 to 200 (clamped), 100 meaning unchanged. Only engines whose
  // capabilities() set handles_bass_reaction act on it. Takes effect on the next frame.
  virtual void set_bass_reaction_percent(int percent) {
    static_cast<void>(percent);
  }
};

} // namespace spectrae::ports
