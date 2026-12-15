#include "ports/i_audio_source.hpp"
#include "tools/react/react_analysis.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace spectrae {
namespace {

using adapters::render_gl::ImageBuffer;
using tools::react::BeatLagResult;
using tools::react::compute_best_beat_lag;
using tools::react::default_fixture_specs;
using tools::react::sample_even_indices;
using tools::react::slugify_preset;
using tools::react::stitch_horizontal_filmstrip;
using tools::react::write_react_fixtures;

ImageBuffer make_solid(std::uint32_t w, std::uint32_t h, std::uint8_t r, std::uint8_t g,
                       std::uint8_t b) {
  ImageBuffer img{w, h, {}};
  img.rgba.reserve(std::size_t{w} * h * 4);
  for (std::uint32_t i = 0; i < w * h; ++i) {
    img.rgba.insert(img.rgba.end(), {r, g, b, 255});
  }
  return img;
}

TEST_CASE("compute_best_beat_lag detects exact and delayed beat spikes", "[react][analysis]") {
  const std::vector<std::size_t> beats{0, 30, 60, 90, 120};

  std::vector<double> motion_lag0(150, 0.001);
  for (const std::size_t b : beats) {
    if (b > 0) {
      motion_lag0[b] = 0.25;
    }
  }
  const BeatLagResult res0 = compute_best_beat_lag(motion_lag0, beats, 4);
  CHECK(res0.correlations.size() == 5);
  CHECK(res0.best_lag == 0);
  CHECK(res0.best_correlation > 0.9);

  std::vector<double> motion_lag2(150, 0.001);
  for (const std::size_t b : beats) {
    if (b > 0) {
      motion_lag2[b + 2] = 0.25;
    }
  }
  const BeatLagResult res2 = compute_best_beat_lag(motion_lag2, beats, 4);
  CHECK(res2.best_lag == 2);
  CHECK(res2.best_correlation > 0.9);

  std::vector<double> motion_lag3(150, 0.001);
  for (const std::size_t b : beats) {
    if (b > 0) {
      motion_lag3[b + 3] = 0.25;
    }
  }
  const BeatLagResult res3 = compute_best_beat_lag(motion_lag3, beats, 4);
  CHECK(res3.best_lag == 3);
  CHECK(res3.best_correlation > 0.9);

  const std::vector<double> flat_motion(150, 0.05);
  const BeatLagResult res_flat = compute_best_beat_lag(flat_motion, beats, 4);
  CHECK(res_flat.best_correlation == Catch::Approx(0.0));
  CHECK(tools::react::kMinBeatCorrelation == Catch::Approx(0.5));
  CHECK(res0.best_correlation >= tools::react::kMinBeatCorrelation);
  CHECK(res_flat.best_correlation < tools::react::kMinBeatCorrelation);
}

TEST_CASE("sample_even_indices spreads samples across the frame range", "[react][analysis]") {
  CHECK(sample_even_indices(0, 10).empty());
  CHECK(sample_even_indices(10, 0).empty());
  CHECK(sample_even_indices(300, 1) == std::vector<std::size_t>{0});
  CHECK(sample_even_indices(4, 6) == std::vector<std::size_t>{0, 1, 2, 3});

  const std::vector<std::size_t> ten = sample_even_indices(300, 10);
  REQUIRE(ten.size() == 10);
  CHECK(ten.front() == 0);
  CHECK(ten.back() == 299);
  for (std::size_t i = 1; i < ten.size(); ++i) {
    CHECK(ten[i] > ten[i - 1]);
  }
}

TEST_CASE("stitch_horizontal_filmstrip combines frames left-to-right", "[react][filmstrip]") {
  const ImageBuffer red = make_solid(2, 2, 255, 0, 0);
  const ImageBuffer green = make_solid(2, 2, 0, 255, 0);
  const std::array<ImageBuffer, 2> frames{red, green};

  const ImageBuffer strip = stitch_horizontal_filmstrip(frames);
  REQUIRE(strip.width == 4);
  REQUIRE(strip.height == 2);
  REQUIRE(strip.rgba.size() == 4 * 2 * 4);

  // Row 0: [red, red, green, green], Row 1: [red, red, green, green].
  for (std::size_t row = 0; row < 2; ++row) {
    const std::size_t base = row * 4 * 4;
    CHECK(strip.rgba[base + 0] == 255);
    CHECK(strip.rgba[base + 1] == 0);
    CHECK(strip.rgba[base + 4] == 255);
    CHECK(strip.rgba[base + 8] == 0);
    CHECK(strip.rgba[base + 9] == 255);
    CHECK(strip.rgba[base + 12] == 0);
    CHECK(strip.rgba[base + 13] == 255);
  }

  const std::array<ImageBuffer, 2> mismatched{red, make_solid(3, 2, 0, 0, 255)};
  CHECK_THROWS_AS(stitch_horizontal_filmstrip(mismatched), std::invalid_argument);
  CHECK_THROWS_AS(stitch_horizontal_filmstrip({}), std::invalid_argument);
}

struct UniqueTempDir {
  std::filesystem::path path;

  explicit UniqueTempDir(const std::string& prefix) {
    static std::atomic<unsigned long long> counter{0};
    std::random_device rd;
    const auto base = std::filesystem::temp_directory_path();
    for (;;) {
      const auto candidate =
          base / (prefix + std::to_string(rd()) + "_" + std::to_string(counter.fetch_add(1)));
      if (std::filesystem::create_directory(candidate)) {
        path = candidate;
        break;
      }
    }
  }

  ~UniqueTempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }

  UniqueTempDir(const UniqueTempDir&) = delete;
  UniqueTempDir& operator=(const UniqueTempDir&) = delete;
};

TEST_CASE("write_react_fixtures produces deterministic WAVs that round-trip via WavFileSource",
          "[react][fixtures]") {
  const auto specs = default_fixture_specs();
  REQUIRE(specs.size() == 5);

  UniqueTempDir dir_a("spectrae_react_fixtures_a_");
  UniqueTempDir dir_b("spectrae_react_fixtures_b_");

  constexpr std::uint32_t kFrames = 60;
  constexpr std::uint32_t kRate = 48000;
  constexpr std::uint32_t kChannels = 2;
  constexpr std::size_t kExpectedSamples = std::size_t{kRate} * kChannels;

  const auto paths_a = write_react_fixtures(dir_a.path, kFrames, kRate, kChannels);
  const auto paths_b = write_react_fixtures(dir_b.path, kFrames, kRate, kChannels);
  REQUIRE(paths_a.size() == 5);
  REQUIRE(paths_b.size() == 5);

  for (std::size_t i = 0; i < paths_a.size(); ++i) {
    INFO("fixture=" << specs[i].name);
    std::ifstream fa(paths_a[i], std::ios::binary);
    std::ifstream fb(paths_b[i], std::ios::binary);
    const std::vector<char> bytes_a{std::istreambuf_iterator<char>(fa),
                                    std::istreambuf_iterator<char>()};
    const std::vector<char> bytes_b{std::istreambuf_iterator<char>(fb),
                                    std::istreambuf_iterator<char>()};
    CHECK(bytes_a == bytes_b);

    auto source = ports::WavFileSource::open(paths_a[i]);
    REQUIRE(source.has_value());
    CHECK(source->info().sample_rate == kRate);
    CHECK(source->info().channels == kChannels);

    std::vector<float> chunk(1600);
    std::size_t total_samples = 0;
    bool has_nonzero = false;
    while (!source->finished()) {
      const std::size_t n = source->read(chunk);
      REQUIRE(n > 0);
      total_samples += n;
      for (std::size_t s = 0; s < n; ++s) {
        if (chunk[s] != 0.0F) {
          has_nonzero = true;
        }
      }
    }
    CHECK(total_samples == kExpectedSamples);
    CHECK(has_nonzero == specs[i].expect_active);
  }

  CHECK(slugify_preset("native:spectrum_bars") == "native_spectrum_bars");
}

} // namespace
} // namespace spectrae
