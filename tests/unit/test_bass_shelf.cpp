#include "core/bass_shelf.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <span>
#include <vector>

namespace spectrae {
namespace {

constexpr std::uint32_t kRate = 48000;

std::vector<float> sine(double hz, double seconds, std::uint32_t rate, float amplitude,
                        std::uint32_t channels = 1) {
  const auto frames = static_cast<std::size_t>(seconds * rate);
  std::vector<float> out(frames * channels);
  for (std::size_t i = 0; i < frames; ++i) {
    const double phase = 2.0 * std::numbers::pi * hz * static_cast<double>(i) / rate;
    for (std::size_t c = 0; c < channels; ++c) {
      out[i * channels + c] = amplitude * static_cast<float>(std::sin(phase));
    }
  }
  return out;
}

void process_in_blocks(core::BassShelf& shelf, std::span<float> samples, std::size_t block) {
  for (std::size_t start = 0; start < samples.size(); start += block) {
    shelf.process(samples.subspan(start, std::min(block, samples.size() - start)));
  }
}

double rms(std::span<const float> samples) {
  double sum = 0.0;
  for (const float s : samples) {
    sum += static_cast<double>(s) * s;
  }
  return std::sqrt(sum / static_cast<double>(samples.size()));
}

// Steady-state gain in dB, measured over the second half of a one second sine.
double gain_db(core::BassShelf& shelf, double hz, std::uint32_t rate) {
  const std::vector<float> in = sine(hz, 1.0, rate, 0.25F);
  std::vector<float> out = in;
  process_in_blocks(shelf, out, rate / 60U);
  const std::size_t half = in.size() / 2;
  return 20.0 * std::log10(rms(std::span(out).subspan(half)) / rms(std::span(in).subspan(half)));
}

// The textbook second-order low shelf (Q = 1/sqrt 2, 150 Hz) the filter has to match.
double expected_db(double shelf_db, double hz) {
  const double a = std::pow(10.0, shelf_db / 40.0);
  const std::complex<double> s{0.0, hz / 150.0};
  const double damping = std::sqrt(2.0 * a);
  return 20.0 *
         std::log10(std::abs(a * (s * s + damping * s + a) / (a * s * s + damping * s + 1.0)));
}

double gain_db(int percent, double hz, std::uint32_t rate) {
  core::BassShelf shelf;
  shelf.set_format(rate, 1);
  shelf.set_percent(percent);
  return gain_db(shelf, hz, rate);
}

bool bit_equal(std::span<const float> a, std::span<const float> b) {
  return std::ranges::equal(a, b, [](float x, float y) {
    return std::bit_cast<std::uint32_t>(x) == std::bit_cast<std::uint32_t>(y);
  });
}

float max_step(std::span<const float> samples) {
  float step = 0.0F;
  for (std::size_t i = 1; i < samples.size(); ++i) {
    step = std::max(step, std::abs(samples[i] - samples[i - 1]));
  }
  return step;
}

} // namespace

TEST_CASE("bass shelf passes samples through untouched at 100%", "[core][bass]") {
  core::BassShelf shelf;
  shelf.set_format(kRate, 2);
  std::vector<float> samples = sine(60.0, 0.5, kRate, 1.0F, 2);
  samples[10] = -0.0F;
  samples[11] = 1.5F;
  samples[12] = std::numeric_limits<float>::denorm_min();
  const std::vector<float> original = samples;

  process_in_blocks(shelf, samples, 1600);
  CHECK(bit_equal(samples, original));

  // Also after a trip away from 100%, once the glide back has ended.
  shelf.set_percent(200);
  process_in_blocks(shelf, samples, 1600);
  CHECK_FALSE(bit_equal(samples, original));
  shelf.set_percent(100);
  std::vector<float> glide = original;
  process_in_blocks(shelf, glide, 1600);
  samples = original;
  process_in_blocks(shelf, samples, 1600);
  CHECK(bit_equal(samples, original));
}

TEST_CASE("bass shelf moves 60 Hz and leaves 2 kHz alone", "[core][bass]") {
  const std::uint32_t rate = GENERATE(22050U, 44100U, 48000U, 96000U);
  CAPTURE(rate);
  CHECK(gain_db(0, 60.0, rate) == Catch::Approx(expected_db(-12.0, 60.0)).margin(0.1));
  CHECK(gain_db(100, 60.0, rate) == 0.0);
  CHECK(gain_db(200, 60.0, rate) == Catch::Approx(expected_db(6.0, 60.0)).margin(0.1));
  CHECK(gain_db(0, 2000.0, rate) == Catch::Approx(0.0).margin(0.05));
  CHECK(gain_db(100, 2000.0, rate) == 0.0);
  CHECK(gain_db(200, 2000.0, rate) == Catch::Approx(0.0).margin(0.05));
}

TEST_CASE("bass shelf gain is linear in dB on each side of 100%", "[core][bass]") {
  // 10 Hz is deep enough in the shelf to read the full gain.
  CHECK(gain_db(0, 10.0, kRate) == Catch::Approx(-12.0).margin(0.1));
  CHECK(gain_db(50, 10.0, kRate) == Catch::Approx(-6.0).margin(0.1));
  CHECK(gain_db(150, 10.0, kRate) == Catch::Approx(3.0).margin(0.1));
  CHECK(gain_db(200, 10.0, kRate) == Catch::Approx(6.0).margin(0.1));
  // Half the gain, in dB, at the corner.
  CHECK(gain_db(200, 150.0, kRate) == Catch::Approx(3.0).margin(0.1));
}

TEST_CASE("bass shelf clamps an out-of-range percentage", "[core][bass]") {
  core::BassShelf shelf;
  shelf.set_percent(-50);
  CHECK(shelf.percent() == 0);
  shelf.set_percent(900);
  CHECK(shelf.percent() == 200);
}

TEST_CASE("bass shelf follows a sample rate change", "[core][bass]") {
  core::BassShelf shelf;
  shelf.set_format(48000, 1);
  shelf.set_percent(0);
  const double before = gain_db(shelf, 100.0, 48000);
  shelf.set_format(16000, 1);
  const double after = gain_db(shelf, 100.0, 16000);
  CHECK(after == Catch::Approx(before).margin(0.05));
}

TEST_CASE("bass shelf filters every channel on its own", "[core][bass]") {
  const std::uint32_t channels = GENERATE(1U, 2U, 6U);
  const std::vector<float> mono_in = sine(60.0, 0.3, kRate, 0.4F);
  std::vector<float> mono = mono_in;
  core::BassShelf reference;
  reference.set_format(kRate, 1);
  reference.set_percent(200);
  reference.process(mono);

  // Only the last channel carries sound.
  std::vector<float> samples(mono.size() * channels, 0.0F);
  for (std::size_t i = 0; i < mono.size(); ++i) {
    samples[(i + 1) * channels - 1] = mono_in[i];
  }
  core::BassShelf shelf;
  shelf.set_format(kRate, channels);
  shelf.set_percent(200);
  shelf.process(samples);
  bool same = true;
  for (std::size_t i = 0; i < mono.size(); ++i) {
    for (std::size_t c = 0; c < channels; ++c) {
      same = same && samples[i * channels + c] == (c + 1 == channels ? mono[i] : 0.0F);
    }
  }
  CHECK(same);
}

TEST_CASE("bass shelf output does not depend on the block size", "[core][bass]") {
  std::vector<float> whole = sine(80.0, 0.4, kRate, 0.5F, 2);
  std::vector<float> blocks = whole;
  for (auto* samples : {&whole, &blocks}) {
    core::BassShelf shelf;
    shelf.set_format(kRate, 2);
    shelf.set_percent(0);
    process_in_blocks(shelf, *samples, samples == &whole ? samples->size() : 74U);
  }
  CHECK(bit_equal(whole, blocks));
}

TEST_CASE("bass shelf glides for 50 ms without clicks", "[core][bass]") {
  // 7.75 cycles per block, so every second change lands on a peak of the sine.
  const std::vector<float> in = sine(62.0, 1.0, kRate, 0.4F);
  std::vector<float> out = in;
  core::BassShelf shelf;
  shelf.set_format(kRate, 1);
  const std::vector<int> percents{100, 200, 0, 100, 0, 200, 150, 100};
  const std::size_t block = out.size() / percents.size();
  for (std::size_t i = 0; i < percents.size(); ++i) {
    shelf.set_percent(percents[i]);
    process_in_blocks(shelf, std::span(out).subspan(i * block, block), 800);
  }
  // At twice the amplitude a sine also steps twice as far per sample. A click would step by the
  // change in amplitude, up to 0.4, instead of these 0.006.
  CHECK(max_step(out) < 2.2F * max_step(in));

  // The last block returned to 100%: untouched again 50 ms after the change, not before.
  const std::size_t start = (percents.size() - 1) * block;
  const std::size_t glide = kRate / 20U;
  CHECK_FALSE(bit_equal(std::span(out).subspan(start, 1600), std::span(in).subspan(start, 1600)));
  CHECK(bit_equal(std::span(out).subspan(start + glide + 800),
                  std::span(in).subspan(start + glide + 800)));
}

TEST_CASE("bass shelf output stays finite and within range", "[core][bass]") {
  const int percent = GENERATE(0, 10, 190, 200);
  CAPTURE(percent);
  core::BassShelf shelf;
  shelf.set_format(kRate, 2);
  shelf.set_percent(percent);

  std::vector<float> samples = sine(50.0, 0.5, kRate, 1.0F, 2);
  samples[2000] = std::numeric_limits<float>::quiet_NaN();
  samples[2001] = std::numeric_limits<float>::infinity();
  samples[2002] = -std::numeric_limits<float>::infinity();
  samples[2003] = std::numeric_limits<float>::max();
  process_in_blocks(shelf, samples, 1600);
  CHECK(std::ranges::all_of(samples, [](float s) { return std::isfinite(s) && std::abs(s) <= 1; }));

  // Bad samples leave no trace in the state: silence decays to silence.
  std::vector<float> silence(kRate * 2U, 0.0F);
  process_in_blocks(shelf, silence, 1600);
  CHECK(silence.back() == 0.0F);
}

TEST_CASE("bass shelf ignores audio without a format", "[core][bass]") {
  core::BassShelf shelf;
  shelf.set_percent(200);
  std::vector<float> samples(64, 0.5F);
  const std::vector<float> original = samples;
  shelf.process(samples);
  CHECK(samples == original);
  shelf.set_format(0, 2);
  shelf.process(samples);
  CHECK(samples == original);
}

} // namespace spectrae
