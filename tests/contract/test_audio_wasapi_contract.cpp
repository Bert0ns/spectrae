#include "audio_source_contract.hpp"

#include "adapters/audio_wasapi/wasapi_audio_source.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace spectrae {
namespace {

using adapters::audio_wasapi::IWasapiBackend;
using adapters::audio_wasapi::WasapiAudioConfig;
using adapters::audio_wasapi::WasapiAudioSource;
using adapters::audio_wasapi::WasapiCallbacks;

class ContractFakeWasapiBackend final : public IWasapiBackend {
public:
  explicit ContractFakeWasapiBackend(std::vector<float> initial_samples)
      : initial_samples_(std::move(initial_samples)) {}

  bool start(WasapiCallbacks callbacks, std::string& /*error_message*/) override {
    if (!initial_samples_.empty() && callbacks.on_samples) {
      callbacks.on_samples(initial_samples_);
    }
    return true;
  }

  void stop() override {}

private:
  std::vector<float> initial_samples_;
};

TEST_CASE("WasapiAudioSource satisfies the IAudioSource contract with stereo PCM",
          "[contract][audio]") {
  std::vector<float> samples(512U);
  for (std::size_t i = 0; i < samples.size(); ++i) {
    samples[i] = std::sin(static_cast<float>(i) * 0.03F) * 0.5F;
  }
  samples[7] = std::numeric_limits<float>::quiet_NaN();

  WasapiAudioConfig cfg;
  cfg.channels = 2U;
  cfg.ring_buffer_frames = 1024U;
  cfg.max_backlog_frames = 0U;

  WasapiAudioSource source(std::make_unique<ContractFakeWasapiBackend>(std::move(samples)), cfg);
  REQUIRE(source.stats().samples_captured == 512U);
  contract::run_audio_source_contract(source);
}

TEST_CASE("WasapiAudioSource satisfies the IAudioSource contract when empty or multi-channel",
          "[contract][audio]") {
  WasapiAudioConfig empty_cfg;
  empty_cfg.channels = 2U;
  WasapiAudioSource empty_source(std::make_unique<ContractFakeWasapiBackend>(std::vector<float>{}),
                                 empty_cfg);
  contract::run_audio_source_contract(empty_source);

  // 3-channel non-power-of-two layout still honors whole-frame alignment in the ring buffer.
  std::vector<float> tri_samples(300U, 0.25F);
  WasapiAudioConfig tri_cfg;
  tri_cfg.channels = 3U;
  tri_cfg.ring_buffer_frames = 256U;
  tri_cfg.max_backlog_frames = 0U;
  WasapiAudioSource tri_source(std::make_unique<ContractFakeWasapiBackend>(std::move(tri_samples)),
                               tri_cfg);
  REQUIRE(tri_source.stats().samples_captured == 300U);
  contract::run_audio_source_contract(tri_source);
}

} // namespace
} // namespace spectrae
