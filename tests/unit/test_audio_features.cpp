#include "core/audio_features.hpp"
#include "core/wav.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <vector>

namespace spectrae {
namespace {

constexpr std::uint32_t kRate = 48000;
constexpr std::size_t kFramesPerVideoFrame = kRate / 60; // 800 samples per channel.

core::AudioFrame frame_of(const core::WavData& wav) {
  return {wav.samples, wav.sample_rate, wav.channels};
}

// Feeds the signal one 60 FPS video frame at a time and returns the frames flagged as beats.
std::vector<std::size_t> beat_frames(core::AudioAnalyzer& analyzer, const core::WavData& wav) {
  std::vector<std::size_t> beats;
  const std::size_t block = kFramesPerVideoFrame * wav.channels;
  const std::span<const float> samples(wav.samples);
  for (std::size_t start = 0, frame = 0; start + block <= samples.size(); start += block, ++frame) {
    if (analyzer.process({samples.subspan(start, block), wav.sample_rate, wav.channels})
            .beat_detected) {
      beats.push_back(frame);
    }
  }
  return beats;
}

std::size_t peak_bin(const core::SpectrumSnapshot& snapshot) {
  const auto& mags = snapshot.magnitudes;
  return static_cast<std::size_t>(std::max_element(mags.begin(), mags.end()) - mags.begin());
}

TEST_CASE("AudioAnalyzer puts a 440 Hz sine in the expected FFT bin", "[core][audio]") {
  core::AudioAnalyzer analyzer(1024);
  REQUIRE(analyzer.fft_size() == 1024);
  const core::WavData sine = core::generate_sine({kRate, 2, 0.1}, 440.0, 0.5F);
  const core::SpectrumSnapshot& snapshot = analyzer.process(frame_of(sine));

  REQUIRE(snapshot.magnitudes.size() == 512);
  // 440 Hz / (48000 Hz / 1024) = bin 9.39.
  const auto expected =
      static_cast<std::size_t>(std::lround(440.0 * 1024.0 / static_cast<double>(kRate)));
  REQUIRE(expected == 9);
  REQUIRE(peak_bin(snapshot) == expected);
  REQUIRE(snapshot.magnitudes[expected] > 0.3F);
  REQUIRE(snapshot.magnitudes[expected] < 0.55F);
  REQUIRE(snapshot.mid > snapshot.bass);
  REQUIRE(snapshot.mid > snapshot.treble);
  REQUIRE(snapshot.rms == Catch::Approx(0.5 / std::sqrt(2.0)).epsilon(0.01));
}

TEST_CASE("AudioAnalyzer resolves a bin-centred tone at full amplitude", "[core][audio]") {
  core::AudioAnalyzer analyzer(1024);
  const double bin_hz = static_cast<double>(kRate) / 1024.0;
  const core::WavData sine = core::generate_sine({kRate, 1, 0.1}, 64.0 * bin_hz, 1.0F);
  const core::SpectrumSnapshot& snapshot = analyzer.process(frame_of(sine));
  REQUIRE(peak_bin(snapshot) == 64);
  REQUIRE(snapshot.magnitudes[64] == Catch::Approx(1.0).epsilon(0.01));
}

TEST_CASE("AudioAnalyzer routes tones to bass, mid, and treble bands", "[core][audio]") {
  const auto bands = [](double hz) {
    core::AudioAnalyzer analyzer(1024);
    const core::WavData sine = core::generate_sine({kRate, 2, 0.1}, hz, 0.5F);
    return analyzer.process(frame_of(sine));
  };
  const core::SpectrumSnapshot low = bands(100.0);
  REQUIRE(low.bass > low.mid);
  REQUIRE(low.bass > low.treble);
  const core::SpectrumSnapshot high = bands(6000.0);
  REQUIRE(high.treble > high.mid);
  REQUIRE(high.treble > high.bass);
}

TEST_CASE("AudioAnalyzer detects a 120 BPM click train on the expected frames",
          "[core][audio][beat]") {
  core::AudioAnalyzer analyzer;
  const core::WavData clicks = core::generate_click_track({kRate, 2, 10.0}, 120.0);
  const std::vector<std::size_t> beats = beat_frames(analyzer, clicks);

  // One click every 0.5 s = every 30 video frames, starting at frame 0.
  std::vector<std::size_t> expected;
  for (std::size_t frame = 0; frame < 600; frame += 30) {
    expected.push_back(frame);
  }
  REQUIRE(beats == expected);
  REQUIRE(analyzer.snapshot().estimated_bpm == Catch::Approx(120.0).margin(5.0));
}

TEST_CASE("AudioAnalyzer estimates tempo for other rates", "[core][audio][beat]") {
  core::AudioAnalyzer analyzer;
  const core::WavData clicks = core::generate_click_track({kRate, 1, 8.0}, 90.0);
  const std::vector<std::size_t> beats = beat_frames(analyzer, clicks);
  REQUIRE(beats.size() == 12);
  REQUIRE(analyzer.snapshot().estimated_bpm == Catch::Approx(90.0).margin(5.0));
}

TEST_CASE("AudioAnalyzer reports nothing for silence", "[core][audio]") {
  core::AudioAnalyzer analyzer;
  const core::WavData silence = core::generate_silence({kRate, 2, 2.0});
  REQUIRE(beat_frames(analyzer, silence).empty());
  const core::SpectrumSnapshot& snapshot = analyzer.snapshot();
  REQUIRE(snapshot.rms == 0.0F);
  REQUIRE(snapshot.bass == 0.0F);
  REQUIRE(snapshot.mid == 0.0F);
  REQUIRE(snapshot.treble == 0.0F);
  REQUIRE(snapshot.estimated_bpm == 0.0F);
}

TEST_CASE("AudioAnalyzer is deterministic and resettable", "[core][audio]") {
  const core::WavData noise = core::generate_pink_noise({kRate, 2, 1.0}, 11);
  core::AudioAnalyzer a;
  core::AudioAnalyzer b;
  const std::vector<std::size_t> beats_a = beat_frames(a, noise);
  REQUIRE(beats_a == beat_frames(b, noise));
  REQUIRE(a.snapshot().magnitudes == b.snapshot().magnitudes);

  a.reset();
  REQUIRE(a.snapshot().rms == 0.0F);
  REQUIRE(beat_frames(a, noise) == beats_a);
}

TEST_CASE("AudioAnalyzer ignores non-finite samples and still detects beats",
          "[core][audio][beat]") {
  core::AudioAnalyzer analyzer;
  std::vector<float> bad(kFramesPerVideoFrame * 2, 0.25F);
  bad[0] = std::numeric_limits<float>::quiet_NaN();
  bad[10] = std::numeric_limits<float>::infinity();
  bad[11] = -std::numeric_limits<float>::infinity();
  const core::SpectrumSnapshot& poisoned = analyzer.process({bad, kRate, 2});
  REQUIRE(std::isfinite(poisoned.rms));
  REQUIRE(std::isfinite(poisoned.bass));
  REQUIRE(std::isfinite(poisoned.mid));
  REQUIRE(std::isfinite(poisoned.treble));
  REQUIRE(std::isfinite(poisoned.beat_energy));
  REQUIRE(std::all_of(poisoned.magnitudes.begin(), poisoned.magnitudes.end(),
                      [](float m) { return std::isfinite(m); }));

  const core::WavData clicks = core::generate_click_track({kRate, 2, 10.0}, 120.0);
  const std::vector<std::size_t> beats = beat_frames(analyzer, clicks);
  REQUIRE(beats.size() >= 18);
  REQUIRE(analyzer.snapshot().estimated_bpm == Catch::Approx(120.0).margin(5.0));
  REQUIRE(std::isfinite(analyzer.snapshot().beat_energy));
}

TEST_CASE("AudioAnalyzer leaves its window untouched when the sample rate is zero",
          "[core][audio]") {
  core::AudioAnalyzer analyzer(1024);
  const core::WavData loud = core::generate_sine({kRate, 1, 0.1}, 440.0, 1.0F);
  analyzer.process({loud.samples, 0, 1});

  core::AudioAnalyzer fresh(1024);
  const std::vector<float> silence(100, 0.0F);
  const core::SpectrumSnapshot& after = analyzer.process({silence, kRate, 1});
  const core::SpectrumSnapshot& expected = fresh.process({silence, kRate, 1});
  REQUIRE(after.magnitudes == expected.magnitudes);
  REQUIRE(after.rms == 0.0F);
}

} // namespace
} // namespace spectrae
