#include "audio_source_contract.hpp"
#include "null_visualizer_engine.hpp"
#include "visualizer_engine_contract.hpp"

#include "core/wav.hpp"
#include "ports/i_audio_source.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <utility>
#include <vector>

namespace spectrae {
namespace {

TEST_CASE("MemoryAudioSource satisfies the IAudioSource contract", "[contract][audio]") {
  core::WavData wav;
  wav.sample_rate = 48000U;
  wav.channels = 2U;
  wav.samples.resize(1024U);
  for (std::size_t i = 0; i < wav.samples.size(); ++i) {
    wav.samples[i] = std::sin(static_cast<float>(i) * 0.02F) * 0.5F;
  }

  ports::MemoryAudioSource source(std::move(wav), "memory-stereo");
  contract::run_audio_source_contract(source);
}

TEST_CASE("NullVisualizerEngine satisfies the IVisualizerEngine contract", "[contract][engine]") {
  contract::NullVisualizerEngine engine;
  contract::run_visualizer_engine_contract(engine, ports::PresetRef{"p1", "presets/p1.milk"},
                                           ports::PresetRef{"bad", "invalid"});
}

TEST_CASE("NullVisualizerEngine without mesh support skips mesh updates in contract",
          "[contract][engine]") {
  contract::NullVisualizerEngine engine(false);
  contract::run_visualizer_engine_contract(engine, ports::PresetRef{"p1", "presets/p1.milk"},
                                           ports::PresetRef{"bad", "invalid"});
  REQUIRE(engine.mesh_updates().empty());
}

} // namespace
} // namespace spectrae
