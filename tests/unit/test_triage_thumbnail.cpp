#include "core/wav.hpp"
#include "tools/triage/thumbnail.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace spectrae::tools::triage {
namespace {

std::vector<std::uint8_t> gray_pixels(const std::vector<std::uint8_t>& levels) {
  std::vector<std::uint8_t> rgba;
  for (const std::uint8_t level : levels) {
    rgba.insert(rgba.end(), {level, level, level, 255});
  }
  return rgba;
}

TEST_CASE("Thumbnail frame stats measure luma mean and spread", "[triage][thumbnail]") {
  const FrameStats split = frame_stats(gray_pixels({0, 255}));
  CHECK(split.mean_luminance == Catch::Approx(0.5));
  CHECK(split.contrast == Catch::Approx(0.5));

  const FrameStats flat = frame_stats(gray_pixels({51, 51, 51}));
  CHECK(flat.mean_luminance == Catch::Approx(0.2));
  CHECK(flat.contrast == Catch::Approx(0.0).margin(1e-6));

  // Alpha is not part of the picture.
  const std::vector<std::uint8_t> green = {0, 255, 0, 0};
  CHECK(frame_stats(green).mean_luminance == Catch::Approx(0.7152));

  CHECK(frame_stats({}).mean_luminance == 0.0);
  CHECK(frame_stats({}).contrast == 0.0);
}

TEST_CASE("Thumbnail score prefers contrast at a readable brightness", "[triage][thumbnail]") {
  CHECK(thumbnail_score({0.4, 0.25}) > thumbnail_score({0.4, 0.10}));
  // Inside the range only contrast counts.
  CHECK(thumbnail_score({0.1, 0.2}) == Catch::Approx(thumbnail_score({0.7, 0.2})));
  // The same contrast loses outside it, more so further out.
  CHECK(thumbnail_score({0.4, 0.2}) > thumbnail_score({0.05, 0.2}));
  CHECK(thumbnail_score({0.05, 0.2}) > thumbnail_score({0.01, 0.2}));
  CHECK(thumbnail_score({0.4, 0.2}) > thumbnail_score({0.8, 0.2}));
  // Slightly dark but detailed beats bright enough but flat.
  CHECK(thumbnail_score({0.09, 0.2}) > thumbnail_score({0.4, 0.02}));
}

TEST_CASE("Thumbnail warnings name frames that show nothing", "[triage][thumbnail]") {
  CHECK(thumbnail_warning({0.01, 0.05}) == "almost black");
  CHECK(thumbnail_warning({0.97, 0.05}) == "almost white");
  CHECK(thumbnail_warning({0.40, 0.01}) == "almost flat");
  CHECK(thumbnail_warning({0.40, 0.20}).empty());
}

TEST_CASE("Thumbnail music is deterministic, bounded, and stereo", "[triage][thumbnail]") {
  const core::SignalFormat format{48000, 2, 2.0};
  const core::WavData music = generate_thumbnail_music(format);
  REQUIRE(music.frame_count() == 96000U);
  CHECK(music.samples == generate_thumbnail_music(format).samples);
  CHECK(std::ranges::all_of(music.samples,
                            [](float s) { return std::isfinite(s) && std::abs(s) <= 1.0F; }));

  bool stereo = false;
  double energy = 0.0;
  for (std::size_t i = 0; i < music.frame_count(); ++i) {
    stereo = stereo || music.samples[i * 2] != music.samples[i * 2 + 1];
    energy += music.samples[i * 2] * music.samples[i * 2];
  }
  CHECK(stereo);
  CHECK(std::sqrt(energy / static_cast<double>(music.frame_count())) > 0.1);
}

} // namespace
} // namespace spectrae::tools::triage
