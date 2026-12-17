#include "tools/triage/flash.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <stdexcept>
#include <vector>

namespace spectrae::tools::triage {
namespace {

constexpr std::uint32_t kWidth = 160;
constexpr std::uint32_t kHeight = 90;

struct Rgb {
  std::uint8_t r = 0;
  std::uint8_t g = 0;
  std::uint8_t b = 0;
};

constexpr Rgb kBlack{0, 0, 0};
constexpr Rgb kWhite{255, 255, 255};
constexpr Rgb kRed{255, 0, 0};
constexpr Rgb kGrayLikeRed{127, 127, 127}; // The relative luminance of kRed.

// The sRGB gray of a relative luminance.
Rgb gray(double luminance) {
  const double c =
      luminance <= 0.0031308 ? 12.92 * luminance : 1.055 * std::pow(luminance, 1.0 / 2.4) - 0.055;
  const auto level = static_cast<std::uint8_t>(std::lround(c * 255.0));
  return {level, level, level};
}

// Plays `seconds` at 60 FPS; color(t, x, y) gives each pixel, with t in seconds.
template <typename Color> FlashMeter play(double seconds, Color color) {
  FlashMeter meter(kWidth, kHeight);
  std::vector<std::uint8_t> rgba(std::size_t{kWidth} * kHeight * 4, 255);
  const auto frames = static_cast<int>(std::lround(seconds * 60.0));
  for (int frame = 0; frame < frames; ++frame) {
    for (std::uint32_t y = 0; y < kHeight; ++y) {
      for (std::uint32_t x = 0; x < kWidth; ++x) {
        const Rgb c = color(frame / 60.0, x, y);
        const std::size_t at = (std::size_t{y} * kWidth + x) * 4;
        rgba[at] = c.r;
        rgba[at + 1] = c.g;
        rgba[at + 2] = c.b;
      }
    }
    meter.add_frame(rgba);
  }
  return meter;
}

// True during the first half of each period. The small offset keeps frames off the edges.
bool lit(double t, double hz) {
  return std::fmod(t * hz + 1e-6, 1.0) < 0.5;
}

FlashMeter flash_screen(double hz, Rgb a, Rgb b) {
  return play(3.0, [=](double t, std::uint32_t, std::uint32_t) { return lit(t, hz) ? a : b; });
}

TEST_CASE("Flash meter reports zero for pictures that do not flash", "[triage][flash]") {
  CHECK(FlashMeter(kWidth, kHeight).flashes_per_second() == 0);

  const FlashMeter steady =
      play(3.0, [](double, std::uint32_t x, std::uint32_t) { return x < 80 ? kWhite : kRed; });
  CHECK(steady.flashes_per_second() == 0);

  // Black to white and back every four seconds: never two opposing changes within one second.
  const FlashMeter slow_fade = play(8.0, [](double t, std::uint32_t, std::uint32_t) {
    return gray(0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * t / 4.0));
  });
  CHECK(slow_fade.flashes_per_second() == 0);
}

TEST_CASE("Flash meter counts full-screen flashes per second", "[triage][flash]") {
  CHECK(flash_screen(2.0, kWhite, kBlack).flashes_per_second() == 2);
  CHECK(flash_screen(3.0, kWhite, kBlack).flashes_per_second() == 3);
  CHECK(flash_screen(5.0, kWhite, kBlack).flashes_per_second() == 5);
  CHECK(flash_screen(30.0, kWhite, kBlack).flashes_per_second() == 30);

  // A smooth 5 Hz pulse counts like a hard one.
  const FlashMeter pulse = play(3.0, [](double t, std::uint32_t, std::uint32_t) {
    return gray(0.3 - 0.2 * std::cos(2.0 * std::numbers::pi * 5.0 * t));
  });
  CHECK(pulse.flashes_per_second() == 5);
}

TEST_CASE("Flash meter reports the worst second", "[triage][flash]") {
  const FlashMeter burst = play(6.0, [](double t, std::uint32_t, std::uint32_t) {
    return t >= 3.0 && t < 4.0 && lit(t, 5.0) ? kWhite : kBlack;
  });
  CHECK(burst.flashes_per_second() == 5);
}

TEST_CASE("Flash meter applies the luminance limits", "[triage][flash]") {
  CHECK(flash_screen(5.0, gray(0.30), gray(0.15)).general() == 5);
  CHECK(flash_screen(5.0, gray(0.30), gray(0.22)).general() == 0);
  // Both states are bright.
  CHECK(flash_screen(5.0, gray(0.98), gray(0.83)).general() == 0);
  CHECK(flash_screen(5.0, gray(0.98), gray(0.77)).general() == 5);
}

TEST_CASE("Flash meter ignores small and scattered areas", "[triage][flash]") {
  CHECK(FlashMeter(kWidth, kHeight).min_area() == 533U);

  const auto flash_square = [](std::uint32_t side) {
    return play(2.0, [side](double t, std::uint32_t x, std::uint32_t y) {
      const bool inside = x >= 40 && x < 40 + side && y >= 30 && y < 30 + side;
      return inside && lit(t, 5.0) ? kWhite : kBlack;
    });
  };
  CHECK(flash_square(23).flashes_per_second() == 0); // 529 pixels.
  CHECK(flash_square(24).flashes_per_second() == 5); // 576 pixels.

  // Two areas that are large enough only together.
  const FlashMeter apart = play(2.0, [](double t, std::uint32_t x, std::uint32_t y) {
    const bool inside = y < 20 && (x < 20 || x >= 140);
    return inside && lit(t, 5.0) ? kWhite : kBlack;
  });
  CHECK(apart.flashes_per_second() == 0);

  // WCAG exempts a fine balanced pattern that inverts.
  const FlashMeter checkerboard = play(2.0, [](double t, std::uint32_t x, std::uint32_t y) {
    return ((x + y) % 2 == 0) == lit(t, 5.0) ? kWhite : kBlack;
  });
  CHECK(checkerboard.flashes_per_second() == 0);
}

TEST_CASE("Flash meter needs the same area to flash repeatedly and together", "[triage][flash]") {
  // Six columns light up and go dark once each, one after another, within one second.
  const FlashMeter sweep = play(3.0, [](double t, std::uint32_t x, std::uint32_t) {
    return static_cast<int>(t * 8.0) == static_cast<int>(x / 26) ? kWhite : kBlack;
  });
  CHECK(sweep.flashes_per_second() == 1);

  // Every pixel blinks at 5 Hz, but thin rows take turns, so no large area changes at once.
  const FlashMeter rolling = play(3.0, [](double t, std::uint32_t, std::uint32_t y) {
    return lit(t + (y % 12) / 60.0, 5.0) ? kWhite : kBlack;
  });
  CHECK(rolling.flashes_per_second() == 0);

  // A flash that spreads over three frames still counts as one area.
  const FlashMeter spreading = play(3.0, [](double t, std::uint32_t x, std::uint32_t) {
    return lit(t + (x % 3) / 60.0, 5.0) ? kWhite : kBlack;
  });
  CHECK(spreading.flashes_per_second() == 5);
}

TEST_CASE("Flash meter finds red flashes without a luminance change", "[triage][flash]") {
  const FlashMeter red = flash_screen(5.0, kRed, kGrayLikeRed);
  CHECK(red.general() == 0);
  CHECK(red.red() == 5);
  CHECK(red.flashes_per_second() == 5);

  // A color change without a saturated red is not a red flash.
  const FlashMeter green_to_blue = flash_screen(5.0, Rgb{0, 80, 0}, Rgb{0, 0, 200});
  CHECK(green_to_blue.red() == 0);

  // Noise in an almost black picture has no visible color.
  CHECK(flash_screen(5.0, Rgb{12, 0, 0}, kBlack).flashes_per_second() == 0);

  // Two similar reds.
  CHECK(flash_screen(5.0, kRed, Rgb{240, 60, 0}).red() == 0);
}

TEST_CASE("Flash meter rejects frames of the wrong size", "[triage][flash]") {
  CHECK_THROWS_AS(FlashMeter(0, 90), std::invalid_argument);
  FlashMeter meter(16, 16);
  CHECK_THROWS_AS(meter.add_frame(std::vector<std::uint8_t>(16)), std::invalid_argument);
}

} // namespace
} // namespace spectrae::tools::triage
