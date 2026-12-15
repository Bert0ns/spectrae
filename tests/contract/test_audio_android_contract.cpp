#include "audio_source_contract.hpp"

#include "adapters/audio_android/android_audio_source.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

namespace spectrae {
namespace {

using adapters::audio_android::AndroidAudioConfig;
using adapters::audio_android::AndroidAudioSource;

TEST_CASE("AndroidAudioSource satisfies the IAudioSource contract with stereo PCM",
          "[contract][audio]") {
  std::vector<float> samples(512U);
  for (std::size_t i = 0; i < samples.size(); ++i) {
    samples[i] = std::sin(static_cast<float>(i) * 0.03F) * 0.5F;
  }
  samples[7] = std::numeric_limits<float>::quiet_NaN();

  AndroidAudioSource source(AndroidAudioConfig{.max_backlog_frames = 0});
  REQUIRE(source.push_pcm_f32(samples) == samples.size());
  source.mark_finished();
  contract::run_audio_source_contract(source);
}

TEST_CASE("AndroidAudioSource satisfies the IAudioSource contract when empty or multi-channel",
          "[contract][audio]") {
  AndroidAudioSource empty_source;
  contract::run_audio_source_contract(empty_source);

  AndroidAudioSource tri_source(AndroidAudioConfig{.channels = 3, .max_backlog_frames = 0});
  const std::vector<float> tri_samples(300U, 0.25F);
  REQUIRE(tri_source.push_pcm_f32(tri_samples) == tri_samples.size());
  contract::run_audio_source_contract(tri_source);
}

} // namespace
} // namespace spectrae
