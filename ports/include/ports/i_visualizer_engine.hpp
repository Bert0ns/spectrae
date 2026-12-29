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

  // A hint that this preset is probably the next to load, so the engine can do part of the work
  // ahead without delaying a frame. A newer hint replaces it; an empty path clears any queued or
  // ready work. It never changes what is drawn, and any preset can be loaded without one.
  virtual void prepare_preset(const PresetRef& preset) = 0;

  virtual void render_frame(const core::FrameTime& time, const RenderTarget& target) = 0;

  // Per-vertex mesh resolution, lowered by the adaptive resolution governor on weak GPUs.
  virtual void set_mesh_size(std::uint32_t width, std::uint32_t height) = 0;

  // The "Reaction to bass" setting, UserSettings::bass_reaction_percent; 100 is the default. The
  // submitted audio already went through core::BassShelf, so only an engine that cancels the shelf,
  // as projectM does by normalizing its bass level, has to act on it.
  virtual void set_bass_reaction_percent(int percent) = 0;

  // An engine whose visuals advance in fixed steps may run more than one per frame to keep their
  // speed below 60 fps, at the cost of that many. Not allowed, they run one and slow down, which
  // frames that already cost too much need. Engines that only follow the time ignore it.
  virtual void set_catch_up(bool allowed) = 0;
};

} // namespace spectrae::ports
