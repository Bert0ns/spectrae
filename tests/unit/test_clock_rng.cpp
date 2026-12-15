#include "core/clock.hpp"
#include "core/rng.hpp"
#include "ports/i_clock.hpp"
#include "ports/i_rng.hpp"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace spectrae {
namespace {

TEST_CASE("FixedStepClock advances by a constant step without drift", "[core][clock]") {
  core::FixedStepClock clock(1.0 / 60.0);
  REQUIRE(clock.current().frame_index == 0);
  REQUIRE(clock.current().seconds == 0.0);

  core::FrameTime time{};
  for (int i = 0; i < 600; ++i) {
    time = clock.advance();
  }
  REQUIRE(time.frame_index == 600);
  REQUIRE(time.seconds == Catch::Approx(10.0).margin(1e-12));
  REQUIRE(time.delta_seconds == Catch::Approx(1.0 / 60.0));

  clock.reset();
  REQUIRE(clock.current().frame_index == 0);
  REQUIRE(clock.advance().frame_index == 1);
}

TEST_CASE("FixedClock implements IClock", "[ports][clock]") {
  ports::FixedClock fixed(0.5);
  ports::IClock& clock = fixed;
  REQUIRE(clock.tick().seconds == 0.5);
  REQUIRE(clock.tick().seconds == 1.0);
}

TEST_CASE("SplitMix64 matches the reference sequence", "[core][rng]") {
  // Reference output of splitmix64.c (Vigna) seeded with 1234567.
  core::SplitMix64 rng(1234567);
  constexpr std::array<std::uint64_t, 5> kExpected{6457827717110365317ULL, 3203168211198807973ULL,
                                                   9817491932198370423ULL, 4593380528125082431ULL,
                                                   16408922859458223821ULL};
  for (const std::uint64_t expected : kExpected) {
    REQUIRE(rng.next_u64() == expected);
  }
}

TEST_CASE("SplitMix64 is reproducible for the same seed", "[core][rng]") {
  core::SplitMix64 a(42);
  core::SplitMix64 b(42);
  core::SplitMix64 c(43);
  bool differs = false;
  for (int i = 0; i < 100; ++i) {
    const std::uint64_t value = a.next_u64();
    REQUIRE(value == b.next_u64());
    differs = differs || value != c.next_u64();
  }
  REQUIRE(differs);

  a.seed(7);
  b.seed(7);
  REQUIRE(a.next_unit_float() == b.next_unit_float());
}

TEST_CASE("SplitMix64 floats and indices stay in bounds", "[core][rng]") {
  core::SplitMix64 rng(99);
  float min = 1.0F;
  float max = 0.0F;
  for (int i = 0; i < 10000; ++i) {
    const float value = rng.next_unit_float();
    REQUIRE(value >= 0.0F);
    REQUIRE(value < 1.0F);
    min = std::min(min, value);
    max = std::max(max, value);
  }
  REQUIRE(min < 0.01F);
  REQUIRE(max > 0.99F);

  std::vector<int> counts(7, 0);
  for (int i = 0; i < 7000; ++i) {
    const std::size_t index = rng.next_index(7);
    REQUIRE(index < 7);
    ++counts[index];
  }
  for (const int count : counts) {
    REQUIRE(count > 850);
    REQUIRE(count < 1150);
  }
  REQUIRE(rng.next_index(0) == 0);
  REQUIRE(rng.next_index(1) == 0);
}

TEST_CASE("DeterministicRng wraps SplitMix64", "[ports][rng]") {
  ports::DeterministicRng wrapped(5);
  core::SplitMix64 raw(5);
  ports::IRng& rng = wrapped;
  REQUIRE(rng.next_u64() == raw.next_u64());
  REQUIRE(rng.next_unit_float() == raw.next_unit_float());
  REQUIRE(rng.next_index(10) == raw.next_index(10));
}

} // namespace
} // namespace spectrae
