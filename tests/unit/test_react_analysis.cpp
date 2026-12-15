#include "tools/react/react_analysis.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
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

TEST_CASE("write_react_fixtures produces deterministic WAVs that round-trip via WavFileSource",
          "[react][fixtures]") {
  const auto specs = default_fixture_specs();
  REQUIRE(specs.size() == 5);

  const std::filesystem::path dir_a =
      std::filesystem::temp_directory_path() / "spectrae_react_fixtures_a";
  const std::filesystem::path dir_b =
      std::filesystem::temp_directory_path() / "spectrae_react_fixtures_b";
  std::filesystem::remove_all(dir_a);
  std::filesystem::remove_all(dir_b);

  const auto paths_a = write_react_fixtures(dir_a, 60);
  const auto paths_b = write_react_fixtures(dir_b, 60);
  REQUIRE(paths_a.size() == 5);
  REQUIRE(paths_b.size() == 5);

  for (std::size_t i = 0; i < paths_a.size(); ++i) {
    std::ifstream fa(paths_a[i], std::ios::binary);
    std::ifstream fb(paths_b[i], std::ios::binary);
    const std::vector<char> bytes_a{std::istreambuf_iterator<char>(fa),
                                    std::istreambuf_iterator<char>()};
    const std::vector<char> bytes_b{std::istreambuf_iterator<char>(fb),
                                    std::istreambuf_iterator<char>()};
    CHECK(bytes_a == bytes_b);
    CHECK(core::read_wav_file(paths_a[i]).has_value());
  }

  std::filesystem::remove_all(dir_a);
  std::filesystem::remove_all(dir_b);

  CHECK(slugify_preset("native:spectrum_bars") == "native_spectrum_bars");
}

} // namespace
} // namespace spectrae
