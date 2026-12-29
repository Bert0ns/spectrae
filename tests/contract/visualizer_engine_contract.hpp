#pragma once

#include "core/audio_features.hpp"
#include "core/clock.hpp"
#include "ports/i_visualizer_engine.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstdint>

namespace spectrae::contract {

// Shared contract for any IVisualizerEngine adapter (NullVisualizerEngine, NativeShaderEngine,
// ProjectMEngine). Verifies capabilities, audio ingestion, preset loading, mesh updates, and
// deterministic frame rendering.
inline void run_visualizer_engine_contract(ports::IVisualizerEngine& engine,
                                           const ports::PresetRef& valid_preset,
                                           const ports::PresetRef& invalid_preset,
                                           const ports::RenderTarget& target = {0U, 320U, 240U}) {
  const ports::EngineCapabilities caps = engine.capabilities();
  REQUIRE_FALSE(caps.name.empty());

  // Empty audio submission must be safe.
  engine.submit_audio(core::AudioFrame{{}, 48000U, 2U});

  // Valid stereo audio submission must be safe.
  std::array<float, 256> stereo_pcm{};
  for (std::size_t i = 0; i < stereo_pcm.size(); i += 2) {
    const float sample = std::sin(static_cast<float>(i) * 0.05F) * 0.5F;
    stereo_pcm[i] = sample;
    stereo_pcm[i + 1] = sample;
  }
  engine.submit_audio(core::AudioFrame{stereo_pcm, 48000U, 2U});

  // Loading a valid preset succeeds for both hard cut and timed transitions.
  REQUIRE(engine.load_preset(valid_preset, ports::Transition{0.0}));
  REQUIRE(engine.load_preset(valid_preset, ports::Transition{1.5}));

  // Loading an invalid preset returns false and leaves the engine able to render.
  REQUIRE_FALSE(engine.load_preset(invalid_preset, ports::Transition{0.0}));

  // Hints about the next preset are safe, also when they are wrong, and any preset loads after
  // them.
  engine.prepare_preset(invalid_preset);
  engine.prepare_preset(ports::PresetRef{});
  engine.prepare_preset(valid_preset);
  REQUIRE_FALSE(engine.load_preset(invalid_preset, ports::Transition{0.0}));
  REQUIRE(engine.load_preset(valid_preset, ports::Transition{0.0}));
  engine.prepare_preset(valid_preset);

  // Mesh size updates are accepted without crashing when supported.
  if (caps.supports_mesh_size) {
    engine.set_mesh_size(24U, 18U);
    engine.set_mesh_size(48U, 36U);
  }

  // The whole range of the bass reaction is accepted, and so are values outside it.
  for (const int percent : {-1, 0, 200, 1000, 100}) {
    engine.set_bass_reaction_percent(percent);
  }

  engine.set_catch_up(false);
  engine.set_catch_up(true);

  // Sequential deterministic frame rendering succeeds.
  core::FixedStepClock clock(1.0 / 60.0);
  for (int frame = 0; frame < 5; ++frame) {
    engine.render_frame(clock.advance(), target);
  }
}

} // namespace spectrae::contract
