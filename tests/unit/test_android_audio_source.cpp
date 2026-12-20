#include "adapters/audio_android/android_audio_source.hpp"

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <thread>
#include <vector>

namespace spectrae {
namespace {

using adapters::audio_android::AndroidAudioConfig;
using adapters::audio_android::AndroidAudioSource;
using adapters::audio_android::AndroidAudioStats;
using adapters::audio_android::AndroidCaptureMode;
using adapters::audio_android::kDefaultModeReason;
using Catch::Matchers::WithinAbs;

std::vector<float> read_all(AndroidAudioSource& source, std::size_t max_samples = 4096) {
  std::vector<float> out(max_samples);
  out.resize(source.read(out));
  return out;
}

TEST_CASE("push_pcm_f32 sanitizes non-finite samples and keeps whole frames", "[audio][android]") {
  AndroidAudioSource source;
  constexpr float kInf = std::numeric_limits<float>::infinity();
  const std::array<float, 7> samples{
      0.5F, std::numeric_limits<float>::quiet_NaN(), kInf, -kInf, 0.25F, -0.25F, 0.9F};

  REQUIRE(source.push_pcm_f32(samples) == 6U);
  REQUIRE(read_all(source) == std::vector<float>{0.5F, 0.0F, 0.0F, 0.0F, 0.25F, -0.25F});

  const AndroidAudioStats stats = source.stats();
  REQUIRE(stats.pushed_frames == 3U);
  REQUIRE(stats.push_calls > 0U);
  REQUIRE(stats.read_frames == 3U);
  REQUIRE(stats.sanitized_samples == 3U);
  REQUIRE(stats.overrun_dropped_frames == 0U);
}

TEST_CASE("push_pcm_i16 scales the full PCM16 range into [-1, 1]", "[audio][android]") {
  AndroidAudioSource source;
  const std::array<std::int16_t, 4> samples{std::numeric_limits<std::int16_t>::min(),
                                            std::numeric_limits<std::int16_t>::max(), 0, 16384};

  REQUIRE(source.push_pcm_i16(samples) == 4U);
  const std::vector<float> out = read_all(source);
  REQUIRE(out.size() == 4U);
  REQUIRE(out[0] == -1.0F);
  REQUIRE_THAT(out[1], WithinAbs(32767.0 / 32768.0, 1e-6));
  REQUIRE(out[2] == 0.0F);
  REQUIRE(out[3] == 0.5F);
}

TEST_CASE("push_visualizer_u8 centers on 128 and replicates mono to stereo", "[audio][android]") {
  AndroidAudioSource source;
  const std::array<std::uint8_t, 3> waveform{0, 128, 255};

  REQUIRE(source.push_visualizer_u8(waveform) == 6U);
  REQUIRE(read_all(source) ==
          std::vector<float>{-1.0F, -1.0F, 0.0F, 0.0F, 127.0F / 128.0F, 127.0F / 128.0F});
  REQUIRE(source.stats().pushed_frames == 3U);
}

TEST_CASE("AndroidAudioSource drops and counts frames that do not fit", "[audio][android]") {
  // 3 channels x 4 frames rounds up to 16 samples, so only 5 whole frames fit.
  AndroidAudioSource source(
      AndroidAudioConfig{.channels = 3, .ring_capacity_frames = 4, .max_backlog_frames = 0});
  std::vector<float> samples(24U);
  std::iota(samples.begin(), samples.end(), 0.0F);

  REQUIRE(source.push_pcm_f32(samples) == 15U);
  REQUIRE(source.stats().overrun_dropped_frames == 3U);
  REQUIRE(read_all(source) == std::vector<float>(samples.begin(), samples.begin() + 15));
}

TEST_CASE("read trims stale backlog unless max_backlog_frames is 0", "[audio][android]") {
  std::vector<float> samples(2000U); // 1000 stereo frames, more than one discard batch.
  std::iota(samples.begin(), samples.end(), 0.0F);
  std::array<float, 8> out{};

  AndroidAudioSource bounded(AndroidAudioConfig{.max_backlog_frames = 16});
  bounded.push_pcm_f32(samples);
  REQUIRE(bounded.read(out) == out.size());
  REQUIRE(out.front() == 2000.0F - 32.0F);
  REQUIRE(bounded.stats().stale_dropped_frames == 984U);

  AndroidAudioSource lossless(AndroidAudioConfig{.max_backlog_frames = 0});
  lossless.push_pcm_f32(samples);
  REQUIRE(lossless.read(out) == out.size());
  REQUIRE(out.front() == 0.0F);
  REQUIRE(lossless.stats().stale_dropped_frames == 0U);
}

TEST_CASE("capture mode drives the source label and fallback banner", "[audio][android]") {
  AndroidAudioSource source;
  REQUIRE(source.capture_mode() == AndroidCaptureMode::None);
  REQUIRE(source.audio_source_label() == "AUDIO: NONE");
  REQUIRE(source.status_banner().empty());

  source.set_capture_mode(AndroidCaptureMode::PlaybackCapture);
  REQUIRE(source.audio_source_label() == "AUDIO: PLAYBACK CAPTURE");
  REQUIRE(source.status_banner().empty());

  // Visualizer(0) is the ADR-0003 default: no fallback banner.
  source.set_capture_mode(AndroidCaptureMode::VisualizerSession0, std::string(kDefaultModeReason));
  REQUIRE(source.audio_source_label() == "AUDIO: VISUALIZER(0)");
  REQUIRE(source.status_banner().empty());
  REQUIRE(source.mode_reason() == "default");
  source.set_capture_mode(AndroidCaptureMode::VisualizerSession0);
  REQUIRE(source.status_banner().empty());

  // A downgrade from playback capture reports a status string without the old FALLBACK prefix.
  source.set_capture_mode(AndroidCaptureMode::VisualizerSession0, "playback capture is silent");
  REQUIRE(source.audio_source_label() == "AUDIO: VISUALIZER(0)");
  REQUIRE(source.status_banner() == "Visualizer API active");
  REQUIRE(source.mode_reason() == "playback capture is silent");

  source.set_capture_mode(AndroidCaptureMode::Microphone);
  REQUIRE(source.audio_source_label() == "AUDIO: MICROPHONE");
  REQUIRE(source.status_banner() == "Microphone capture active");
  REQUIRE(source.mode_reason().empty());

  source.set_capture_mode(AndroidCaptureMode::PlaybackCapture);
  REQUIRE(source.status_banner().empty());
  REQUIRE(source.stats().mode_switches == 4U);
}

TEST_CASE("mark_finished ends the stream until reset", "[audio][android]") {
  AndroidAudioSource source;
  const std::array<float, 2> frame{0.1F, 0.2F};
  source.push_pcm_f32(frame);
  source.mark_finished();

  REQUIRE_FALSE(source.finished());
  REQUIRE(source.push_pcm_f32(frame) == 0U);
  REQUIRE(read_all(source).size() == 2U);
  REQUIRE(source.finished());

  source.reset_finished();
  REQUIRE_FALSE(source.finished());
  REQUIRE(source.push_pcm_f32(frame) == 2U);
}

TEST_CASE("AndroidAudioSource keeps frames intact with concurrent producer and consumer",
          "[audio][android]") {
  AndroidAudioSource source(
      AndroidAudioConfig{.ring_capacity_frames = 256, .max_backlog_frames = 64});
  constexpr std::size_t kBlocks = 5000;
  constexpr std::size_t kBlockFrames = 37;
  std::atomic<bool> done{false};

  // Each frame carries its own index on both channels, so tearing or reordering shows up.
  std::thread producer([&] {
    std::array<float, kBlockFrames * 2> block{};
    float next = 0.0F;
    for (std::size_t b = 0; b < kBlocks; ++b) {
      for (std::size_t f = 0; f < kBlockFrames; ++f) {
        block[f * 2] = block[f * 2 + 1] = next;
        next += 1.0F;
      }
      source.push_pcm_f32(block);
    }
    done.store(true, std::memory_order_release);
  });

  std::array<float, 100> out{};
  float previous = -1.0F;
  std::uint64_t read_frames = 0;
  bool intact = true;
  for (;;) {
    const bool producer_done = done.load(std::memory_order_acquire);
    const std::size_t count = source.read(out);
    for (std::size_t i = 0; i + 1 < count; i += 2) {
      intact = intact && out[i] == out[i + 1] && out[i] > previous;
      previous = out[i];
    }
    read_frames += count / 2;
    if (producer_done && count == 0U) {
      break;
    }
  }
  producer.join();

  const AndroidAudioStats stats = source.stats();
  REQUIRE(intact);
  REQUIRE(stats.read_frames == read_frames);
  REQUIRE(stats.pushed_frames + stats.overrun_dropped_frames == kBlocks * kBlockFrames);
  REQUIRE(stats.pushed_frames == stats.read_frames + stats.stale_dropped_frames);
}

} // namespace
} // namespace spectrae
